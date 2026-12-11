#include "mqtt_bridge.h"

#include <ESP8266WiFi.h>

#include <algorithm>

#include "validation.h"
#include "wg_tunnel.h"

namespace mqtt_bridge {
namespace {

// Cada sessao sao 2 conexoes TCP; com MSS 1460 a janela de recepcao de cada
// uma chega a ~5,8 KB. 3 sessoes + o MQTT proprio + a pagina cabem nos ~41 KB
// livres com o tunel ativo, desde que o heap seja checado a cada aceite.
constexpr uint8_t kMaxSessions = 3;
constexpr uint32_t kMinFreeBlock = 12288;
// Tudo que bloqueia trava o loop inteiro (tunel, pagina, OTA): timeouts curtos.
constexpr uint32_t kUpstreamTimeoutMs = 1500;  // connect pelo tunel (RTT tipico < 300 ms)
constexpr uint32_t kDnsTimeoutMs = 2000;
// write() so espera quando o lwIP recusa (fila cheia, heap baixo) apesar do
// availableForWrite: melhor derrubar a sessao do que segurar o loop 3-5 s.
constexpr uint32_t kIoTimeoutMs = 200;
// Keepalive TCP no lado da LAN: dispositivo desligado da tomada (sem FIN)
// libera a vaga em ~90 s em vez de prende-la ate o timeout de ociosidade.
constexpr uint16_t kKeepAliveIdleS = 60;
constexpr uint16_t kKeepAliveIntervalS = 10;
constexpr uint8_t kKeepAliveCount = 3;
// O keepalive MQTT (normalmente <= 120 s) mantem a sessao viva; isto e so a
// rede de seguranca para o que o keepalive TCP nao pegar.
constexpr uint32_t kIdleTimeoutMs = 15UL * 60 * 1000;
constexpr size_t kChunk = 512;
constexpr uint8_t kMaxPumpRounds = 4;  // por sessao e por loop: nao monopoliza o loop
constexpr uint32_t kTunnelNet = 0x0A630000u;  // 10.99.0.0/24
constexpr uint32_t kTunnelMask = 0xFFFFFF00u;

struct Session {
  WiFiClient down;  // dispositivo na LAN
  WiFiClient up;    // broker, pelo tunel
  uint32_t lastActivityMs = 0;
  bool active = false;
};

WiFiServer server(0);
Session sessions[kMaxSessions];
Settings cfg;
uint8_t buf[kChunk];

bool enabled = false;
IPAddress brokerIp;  // resolvido uma vez; refeito so quando o connect falha
bool brokerResolved = false;
bool hasAllowFrom = false;
uint32_t allowNet = 0;
uint32_t allowMask = 0;

uint32_t accepted = 0;
uint32_t rejected = 0;
uint32_t bytesUp = 0;
uint32_t bytesDown = 0;
const char *lastReject = "";

uint32_t toHost(const IPAddress &ip) {
  return (uint32_t(ip[0]) << 24) | (uint32_t(ip[1]) << 16) | (uint32_t(ip[2]) << 8) | ip[3];
}

uint8_t activeCount() {
  return static_cast<uint8_t>(
      std::count_if(std::begin(sessions), std::end(sessions), [](const Session &s) { return s.active; }));
}

Session *freeSlot() {
  for (Session &s : sessions)
    if (!s.active) return &s;
  return nullptr;
}

// Origem aceita: chegou pelo STA, vem da subnet do STA (o AP de resgate e o
// tunel ficam de fora) e, se configurado, da faixa bridgeAllowFrom.
const char *checkOrigin(WiFiClient &c) {
  if (!WiFi.isConnected()) return "sem Wi-Fi";
  const uint32_t sta = toHost(WiFi.localIP());
  const uint32_t mask = toHost(WiFi.subnetMask());
  const uint32_t remote = toHost(c.remoteIP());
  if (toHost(c.localIP()) != sta) return "fora do Wi-Fi";
  if (validation::ipInSubnet(remote, kTunnelNet, kTunnelMask)) return "origem no tunel";
  if (!validation::ipInSubnet(remote, sta, mask)) return "fora da subnet";
  if (hasAllowFrom && !validation::ipInSubnet(remote, allowNet, allowMask))
    return "fora de bridgeAllowFrom";
  return nullptr;
}

bool resolveBroker() {
  if (brokerResolved) return true;
  brokerResolved = brokerIp.fromString(cfg.mqttHost) ||
                   WiFi.hostByName(cfg.mqttHost.c_str(), brokerIp, kDnsTimeoutMs) == 1;
  return brokerResolved;
}

// abort() (RST) em vez de stop(): stop() espera o flush por ate 300 ms.
void reject(WiFiClient &c, const char *reason) {
  rejected++;
  lastReject = reason;
  Serial.printf("[bridge] recusado %s: %s\n", c.remoteIP().toString().c_str(), reason);
  c.abort();
}

void closeSession(Session &s, const char *reason) {
  if (!s.active) return;
  Serial.printf("[bridge] sessao %s encerrada: %s\n", s.down.remoteIP().toString().c_str(),
                reason);
  s.down.stop();
  s.up.stop();
  // stop() so fecha: os pbufs nao lidos so sao liberados quando o WiFiClient
  // solta o ClientContext. As sessoes sao estaticas, entao solta aqui.
  s.down = WiFiClient();
  s.up = WiFiClient();
  s.active = false;
}

void closeAll(const char *reason) {
  for (Session &s : sessions) closeSession(s, reason);
}

// No maximo UMA conexao por loop: o connect ate o broker bloqueia, e uma
// rajada de SYNs da LAN nao pode congelar o tunel e a pagina.
void acceptOne() {
  if (!server.hasClient()) return;
  WiFiClient c = server.accept();
  const char *why = checkOrigin(c);
  Session *slot = freeSlot();
  if (why == nullptr && !wg_tunnel::up()) why = "tunel fora";
  if (why == nullptr && slot == nullptr) why = "sem vaga";
  if (why == nullptr && ESP.getMaxFreeBlockSize() < kMinFreeBlock) why = "memoria baixa";
  if (why == nullptr && !resolveBroker()) why = "broker: nome nao resolvido";
  if (why != nullptr) {
    reject(c, why);
    return;
  }
  WiFiClient up;
  up.setTimeout(kUpstreamTimeoutMs);
  if (!up.connect(brokerIp, cfg.mqttPort)) {
    up.abort();
    brokerResolved = false;  // o IP pode ter mudado: resolve de novo na proxima
    reject(c, "broker inalcancavel");
    return;
  }
  up.setTimeout(kIoTimeoutMs);
  up.setNoDelay(true);
  c.setTimeout(kIoTimeoutMs);
  c.setNoDelay(true);
  c.keepAlive(kKeepAliveIdleS, kKeepAliveIntervalS, kKeepAliveCount);
  slot->down = c;
  slot->up = up;
  slot->lastActivityMs = millis();
  slot->active = true;
  accepted++;
  Serial.printf("[bridge] %s -> %s:%u (%u/%u)\n", c.remoteIP().toString().c_str(),
                brokerIp.toString().c_str(), cfg.mqttPort, activeCount(), kMaxSessions);
}

// Copia o que couber sem bloquear: le so o que o destino aceita agora. O resto
// fica no buffer do lwIP, e a janela TCP freia quem esta mandando.
// Retorna bytes copiados, ou -1 se o destino nao aceitou o que foi lido.
int pump(WiFiClient &from, WiFiClient &to) {
  const int avail = from.available();
  if (avail <= 0) return 0;
  const int room = to.availableForWrite();
  if (room <= 0) return 0;
  const size_t want = std::min<size_t>({static_cast<size_t>(avail), static_cast<size_t>(room), kChunk});
  const int n = from.read(buf, want);
  if (n <= 0) return 0;
  return to.write(buf, n) == static_cast<size_t>(n) ? n : -1;
}

void serviceSession(Session &s, uint32_t now) {
  for (uint8_t round = 0; round < kMaxPumpRounds; round++) {
    const int up = pump(s.down, s.up);
    const int down = pump(s.up, s.down);
    if (up < 0 || down < 0) {
      closeSession(s, "falha de escrita");
      return;
    }
    if (up == 0 && down == 0) break;
    bytesUp += up;
    bytesDown += down;
    s.lastActivityMs = now;
  }
  // connected() continua true enquanto houver dado por ler: o que o lado que
  // fechou mandou por ultimo (ex.: DISCONNECT) ainda e repassado antes.
  if (!s.down.connected()) closeSession(s, "cliente fechou");
  else if (!s.up.connected()) closeSession(s, "broker fechou");
  else if (now - s.lastActivityMs > kIdleTimeoutMs) closeSession(s, "ociosa");
}

}  // namespace

void begin(const Settings &s) {
  cfg = s;
  enabled = cfg.bridgeEnabled && !cfg.mqttHost.isEmpty();
  if (!enabled) {
    Serial.println(F("[bridge] desabilitado"));
    return;
  }
  hasAllowFrom = !cfg.bridgeAllowFrom.isEmpty();
  if (hasAllowFrom && !validation::parseCidr(cfg.bridgeAllowFrom.c_str(), allowNet, allowMask)) {
    // Nao deveria acontecer (settings valida); falha fechado, nunca abre a subnet.
    enabled = false;
    Serial.printf("[bridge] bridgeAllowFrom invalido (%s): bridge desligado\n",
                  cfg.bridgeAllowFrom.c_str());
    return;
  }
  server.begin(cfg.bridgePort);
  server.setNoDelay(true);
  Serial.printf("[bridge] escutando na porta %u -> %s:%u, origem %s\n", cfg.bridgePort,
                cfg.mqttHost.c_str(), cfg.mqttPort,
                hasAllowFrom ? cfg.bridgeAllowFrom.c_str() : "subnet do Wi-Fi");
}

void loop() {
  if (!enabled) return;
  if (!wg_tunnel::up()) closeAll("tunel fora");
  acceptOne();
  const uint32_t now = millis();
  for (Session &s : sessions) {
    if (!s.active) continue;
    serviceSession(s, now);
    yield();
  }
}

void toJson(JsonObject out) {
  out["enabled"] = enabled;
  out["port"] = cfg.bridgePort;
  out["allowFrom"] = cfg.bridgeAllowFrom;
  out["active"] = activeCount();
  out["max"] = kMaxSessions;
  out["accepted"] = accepted;
  out["rejected"] = rejected;
  out["lastReject"] = lastReject;
  out["bytesUp"] = bytesUp;
  out["bytesDown"] = bytesDown;
  JsonArray clients = out["clients"].to<JsonArray>();
  for (Session &s : sessions)
    if (s.active) clients.add(s.down.remoteIP().toString());
}

}  // namespace mqtt_bridge
