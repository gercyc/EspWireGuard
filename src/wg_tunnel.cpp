#include "wg_tunnel.h"

#include <ESP8266WiFi.h>
#include <lwip/dns.h>
#include <time.h>

#include "esp_wireguard.h"
#include "time_sync.h"
#include "validation.h"
#include "wg_keys.h"
#include "wifi_manager.h"

namespace wg_tunnel {
namespace {

constexpr uint32_t kRetryMs = 500;              // ESP_ERR_RETRY (DNS do endpoint)
constexpr uint32_t kConnectTimeoutMs = 120000;  // sem 1o handshake => Stale
constexpr int32_t kStaleAfterS = 150;           // handshake mais velho que isso => Stale
constexpr uint32_t kReconnectMs = 30000;        // entre tentativas em Stale / apos erro
constexpr uint32_t kRebootAfterMs = 15UL * 60 * 1000;
constexpr uint32_t kDnsCheckMs = 5000;
constexpr uint32_t kTunnelNet = 0x0A630000u;  // 10.99.0.0/24
constexpr uint32_t kTunnelMask = 0xFFFFFF00u;

enum class Attempt : uint8_t { Ok, Retry, Fail };

// A lib guarda PONTEIROS para a config: tudo estatico, preenchido uma vez.
char addrBuf[16];
char peerPubBuf[48];
char pskBuf[48];
char endpointBuf[65];
wireguard_config_t wgCfg = ESP_WIREGUARD_CONFIG_DEFAULT();
wireguard_ctx_t wgCtx = ESP_WIREGUARD_CONTEXT_DEFAULT();

bool enabled = false;
bool inited = false;
// Rota padrao + allowed IP aplicados. O netif da lib e rastreado por
// wgCtx.netif: o connect o cria ANTES de resolver o endpoint e registrar o
// peer, entao ele existe mesmo em tentativas que falharam ou deram RETRY.
bool routed = false;
WgState st = WgState::Disabled;
const char *err = "";
uint32_t stateSinceMs = 0;
uint32_t nextActionMs = 0;  // 0 = agir ja
uint32_t lastDnsCheckMs = 0;
uint32_t seenGen = 0;
uint32_t blockedGen = 0;  // geracao do Wi-Fi em que houve colisao de subnet
uint32_t wifiReconnects = 0;
uint32_t tunnelRetries = 0;
bool forceRestart = false;  // requestReconnect: refazer mesmo com handshake "recente"
bool dnsPinned = false;
IPAddress pinnedDns;
IPAddress dhcpDns;

void setState(WgState next, const char *reason) {
  if (next == st) return;
  Serial.printf("[wg] estado %s -> %s (%s)\n", stateName(st), stateName(next), reason);
  st = next;
  stateSinceMs = millis();
  nextActionMs = 0;
}

bool due(uint32_t now) { return nextActionMs == 0 || static_cast<int32_t>(now - nextActionMs) >= 0; }

void scheduleIn(uint32_t now, uint32_t delayMs) {
  nextActionMs = now + delayMs;
  if (nextActionMs == 0) nextActionMs = 1;
}

uint32_t toHost(const IPAddress &ip) {
  return (uint32_t(ip[0]) << 24) | (uint32_t(ip[1]) << 16) | (uint32_t(ip[2]) << 8) | ip[3];
}

// Duas subnets colidem se forem iguais na mascara mais curta.
bool staCollides() {
  const uint32_t ip = toHost(wifi_manager::staIp());
  const uint32_t mask = toHost(wifi_manager::staMask());
  return validation::ipInSubnet(ip, kTunnelNet, mask & kTunnelMask);
}

IPAddress currentDns() {
  const ip_addr_t *d = dns_getserver(0);
  return d ? IPAddress(d) : IPAddress();
}

// Fixa o DNS do tunel. Guarda o do DHCP no primeiro pin e sempre que uma
// renovacao de DHCP o sobrescrever (lwIP2: LWIP_DHCP_PROVIDE_DNS_SERVERS).
void pinDns() {
  const IPAddress cur = currentDns();
  if (!dnsPinned || cur != pinnedDns) dhcpDns = cur;
  if (cur != pinnedDns) dns_setserver(0, pinnedDns);
  dnsPinned = true;
}

// Devolve o DNS do DHCP, mas so se o valor atual ainda for o nosso: depois de
// uma troca de rede o DHCP novo ja escreveu o dele e nao deve ser pisado.
void restoreDns() {
  if (!dnsPinned) return;
  dnsPinned = false;
  if (currentDns() != pinnedDns) return;
  if (dhcpDns.isSet()) dns_setserver(0, dhcpDns);
  else dns_setserver(0, IP_ADDR_ANY);
}

void doDisconnect() {
  if (wgCtx.netif != nullptr) esp_wireguard_disconnect(&wgCtx);  // restaura a rota padrao
  routed = false;
  restoreDns();
}

bool ensureInit() {
  if (inited) return true;
  wgCfg.private_key = wg_keys::privateKeyB64();
  wgCfg.public_key = peerPubBuf;
  wgCfg.preshared_key = pskBuf[0] ? pskBuf : nullptr;
  wgCfg.address = addrBuf;
  wgCfg.netmask = kWgNetmask;
  wgCfg.endpoint = endpointBuf;
  const esp_err_t e = esp_wireguard_init(&wgCfg, &wgCtx);
  if (e != ESP_OK) {
    // A lib so admite um init: nao tenta de novo nesta sessao.
    Serial.printf("[wg] init falhou: 0x%x - tunel desabilitado ate reiniciar\n", e);
    return false;
  }
  inited = true;
  return true;
}

Attempt tryConnect() {
  const esp_err_t e = esp_wireguard_connect(&wgCtx);
  if (e == ESP_ERR_RETRY) return Attempt::Retry;  // DNS do endpoint ainda resolvendo
  if (e != ESP_OK) {
    Serial.printf("[wg] connect falhou: 0x%x\n", e);
    err = "connect falhou";
    doDisconnect();  // libera o netif/peer que o connect deixou pela metade
    return Attempt::Fail;
  }
  const esp_err_t a = esp_wireguard_add_allowed_ip(&wgCtx, "0.0.0.0", "0.0.0.0");
  const esp_err_t d = a == ESP_OK ? esp_wireguard_set_default(&wgCtx) : a;
  if (a != ESP_OK || d != ESP_OK) {
    Serial.printf("[wg] rota do tunel falhou: allowed 0x%x default 0x%x\n", a, d);
    err = "rota do tunel falhou";
    doDisconnect();
    return Attempt::Fail;
  }
  routed = true;
  pinDns();
  return Attempt::Ok;
}

void schedule(Attempt a, uint32_t now) {
  scheduleIn(now, a == Attempt::Retry ? kRetryMs : kReconnectMs);
}

// Wi-Fi caiu ou reconectou: o socket da lib esta preso ao netif antigo.
// Retorna true quando o loop deve parar aqui nesta volta.
bool handleWifiChange() {
  const uint32_t gen = wifi_manager::generation();
  if (!wifi_manager::staUp()) {
    if (st != WgState::WaitWifi) {
      doDisconnect();
      setState(WgState::WaitWifi, "sem Wi-Fi");
    }
    return true;
  }
  if (gen != seenGen) {
    if (seenGen != 0) wifiReconnects++;
    seenGen = gen;
    doDisconnect();
    if (staCollides()) {
      blockedGen = gen;
      err = "subnet local colide com o tunel";
      setState(WgState::Disabled, err);
      return true;
    }
    blockedGen = 0;
    setState(WgState::WaitNtp, "Wi-Fi conectado");
  }
  return blockedGen != 0 && blockedGen == gen;  // colisao: parado ate mudar de rede
}

bool handshakeFresh() {
  const int32_t age = handshakeAgeS();
  return routed && esp_wireguard_peer_is_up(&wgCtx) == ESP_OK && age >= 0 && age <= kStaleAfterS;
}

void stepConnecting(uint32_t now) {
  if (routed && esp_wireguard_peer_is_up(&wgCtx) == ESP_OK) {
    err = "";
    setState(WgState::Up, "handshake ok");
    return;
  }
  if (now - stateSinceMs > kConnectTimeoutMs) {
    err = "sem resposta de handshake";
    setState(WgState::Stale, err);
    return;
  }
  if (!routed && due(now)) schedule(tryConnect(), now);
}

void stepUp(uint32_t now) {
  if (now - lastDnsCheckMs > kDnsCheckMs) {
    lastDnsCheckMs = now;
    pinDns();
  }
  if (!handshakeFresh()) {
    err = "sem resposta de handshake";
    setState(WgState::Stale, err);
  }
}

void stepStale(uint32_t now) {
  if (now - stateSinceMs > kRebootAfterMs) {
    Serial.println(F("[wg] TUNNEL_STALE por 15 min: reiniciando"));
    delay(100);
    ESP.restart();
  }
  // Pedido externo (requestReconnect): o handshake ainda parece recente, mas
  // a sessao esta morta no hub. Pula a checagem ate refazer o tunel.
  if (!forceRestart && handshakeFresh()) {
    err = "";
    setState(WgState::Up, "handshake voltou");
    return;
  }
  if (!due(now)) return;
  forceRestart = false;
  if (routed) {
    doDisconnect();  // sessao velha: recomeca do zero
    tunnelRetries++;
    Serial.printf("[wg] nova tentativa (%lu)\n", static_cast<unsigned long>(tunnelRetries));
  }
  schedule(tryConnect(), now);
}

}  // namespace

void begin(const Settings &s) {
  strlcpy(addrBuf, s.wgAddress.c_str(), sizeof(addrBuf));
  strlcpy(peerPubBuf, s.wgPeerPublicKey.c_str(), sizeof(peerPubBuf));
  strlcpy(pskBuf, s.wgPresharedKey.c_str(), sizeof(pskBuf));
  strlcpy(endpointBuf, s.wgEndpoint.c_str(), sizeof(endpointBuf));
  wgCfg.port = s.wgPort;
  wgCfg.persistent_keepalive = s.wgKeepalive;
  pinnedDns.fromString(s.dnsServer);  // ja validado como IPv4 em settings::fromJson

  enabled = s.wgEnabled && settings::wgConfigComplete(s) && wg_keys::privateKeyB64()[0];
  if (!enabled) {
    err = "nao provisionado";
    Serial.println(F("[wg] desabilitado (nao provisionado ou wgEnabled=false)"));
    return;
  }
  if (!ensureInit()) {
    enabled = false;
    err = "falha no init da lib";
    return;
  }
  st = WgState::WaitWifi;
  stateSinceMs = millis();
  Serial.printf("[wg] tunel %s -> %s:%u\n", addrBuf, endpointBuf, wgCfg.port);
}

void loop() {
  if (!enabled) return;
  if (handleWifiChange()) return;
  const uint32_t now = millis();
  switch (st) {
    case WgState::WaitNtp:
      if (time_sync::valid()) setState(WgState::Connecting, "relogio ok");
      break;
    case WgState::Connecting: stepConnecting(now); break;
    case WgState::Up: stepUp(now); break;
    case WgState::Stale: stepStale(now); break;
    default: break;
  }
}

WgState state() { return st; }

const char *stateName(WgState s) {
  switch (s) {
    case WgState::Disabled: return "DISABLED";
    case WgState::WaitWifi: return "WAIT_WIFI";
    case WgState::WaitNtp: return "WAIT_NTP";
    case WgState::Connecting: return "CONNECTING";
    case WgState::Up: return "TUNNEL_UP";
    case WgState::Stale: return "TUNNEL_STALE";
  }
  return "?";
}

bool up() { return st == WgState::Up; }

int32_t handshakeAgeS() {
  if (!routed) return -1;
  time_t hs = 0;
  if (esp_wireguard_latest_handshake(&wgCtx, &hs) != ESP_OK || hs <= 0) return -1;
  const time_t now = time(nullptr);
  return now >= hs ? static_cast<int32_t>(now - hs) : 0;
}

uint32_t reconnects() { return wifiReconnects; }

uint32_t retries() { return tunnelRetries; }

const char *lastError() { return err; }

void requestReconnect(const char *reason) {
  if (st != WgState::Up) return;
  err = reason;
  forceRestart = true;
  setState(WgState::Stale, reason);  // nextActionMs = 0: refaz ja no proximo loop
}

void toJson(JsonObject out) {
  out["state"] = stateName(st);
  out["up"] = up();
  out["handshakeAgeS"] = handshakeAgeS();
  out["reconnects"] = wifiReconnects;
  out["retries"] = tunnelRetries;
  out["lastError"] = err;
  out["address"] = addrBuf;
  out["endpoint"] = endpointBuf;
  out["port"] = wgCfg.port;
  out["publicKey"] = wg_keys::publicKeyB64();
}

}  // namespace wg_tunnel
