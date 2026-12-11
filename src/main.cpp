/* ==== main.cpp — EspWireGuard: setup/loop ====
 *
 * Settings em LittleFS, identidade WireGuard do device, Wi-Fi com AP de
 * resgate, NTP, o tunel ate o hub (wg_tunnel), telemetria MQTT, bridge MQTT
 * da LAN para o broker (mqtt_bridge), pagina e OTA.
 *
 * Comandos seriais de diagnostico (sem segredos):
 *   s = status   k = chave publica   t = TCP ate o broker e a LAN   n = DNS sem cache
 *   w / W = derruba o Wi-Fi por 20 s / 150 s (testes de reconexao e do AP de resgate)
 *   j{json} = aplica settings parciais (validacao da API), grava e reinicia
 */
#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <LittleFS.h>
#include <lwip/dns.h>
#include <time.h>

#include "mqtt_bridge.h"
#include "mqtt_publisher.h"
#include "ota.h"
#include "settings_store.h"
#include "time_sync.h"
#include "wg_keys.h"
#include "web_api.h"
#include "wg_tunnel.h"
#include "wifi_manager.h"

namespace {

constexpr uint32_t kWifiTestDownMs = 20000;
constexpr uint32_t kWifiTestLongDownMs = 150000;  // > 2 min: abre o AP de resgate
constexpr size_t kSerialJsonMax = 512;
constexpr uint32_t kSerialTimeoutMs = 200;

Settings cfg;
bool keysOk = false;
uint32_t wifiBackAtMs = 0;

void printStatus() {
  const time_t now = time(nullptr);
  Serial.printf("[status] fw %s up %lus heap %u maxBlock %u frag %u%%\n", FW_VERSION,
                static_cast<unsigned long>(millis() / 1000), ESP.getFreeHeap(),
                ESP.getMaxFreeBlockSize(), ESP.getHeapFragmentation());
  Serial.printf("[status] wifi %s ip %s gw %s rssi %d geracao %lu ap %s\n",
                wifi_manager::staUp() ? "ok" : "--", wifi_manager::staIp().toString().c_str(),
                WiFi.gatewayIP().toString().c_str(), WiFi.RSSI(),
                static_cast<unsigned long>(wifi_manager::generation()),
                wifi_manager::apActive() ? "ligado" : "desligado");
  Serial.printf("[status] relogio %s (epoch %lld, sync ha %lus)\n",
                time_sync::valid() ? "ok" : "INVALIDO", static_cast<long long>(now),
                time_sync::syncedAtMs()
                    ? static_cast<unsigned long>((millis() - time_sync::syncedAtMs()) / 1000)
                    : 0UL);
  const ip_addr_t *dns = dns_getserver(0);
  Serial.printf(
      "[status] wg %s endereco %s hub %s:%u hs %lds reconexoes %lu tentativas %lu erro '%s' dns %s "
      "chave %s\n",
      wg_tunnel::stateName(wg_tunnel::state()), cfg.wgAddress.c_str(), cfg.wgEndpoint.c_str(),
      cfg.wgPort, static_cast<long>(wg_tunnel::handshakeAgeS()),
      static_cast<unsigned long>(wg_tunnel::reconnects()),
      static_cast<unsigned long>(wg_tunnel::retries()), wg_tunnel::lastError(),
                dns ? IPAddress(dns).toString().c_str() : "-", keysOk ? "ok" : "ERRO");
  JsonDocument m;
  mqtt_publisher::toJson(m.to<JsonObject>());
  Serial.printf("[status] mqtt %s %s:%u conexoes %lu publicados %lu falhas %lu topico %s\n",
                m["connected"].as<bool>() ? "conectado" : "--", cfg.mqttHost.c_str(), cfg.mqttPort,
                m["connects"].as<unsigned long>(), m["published"].as<unsigned long>(),
                m["failed"].as<unsigned long>(), m["stateTopic"].as<const char *>());
  JsonDocument b;
  mqtt_bridge::toJson(b.to<JsonObject>());
  Serial.printf("[status] bridge %s porta %u sessoes %u/%u aceitas %lu recusadas %lu (%s) "
                "bytes up %lu down %lu\n",
                b["enabled"].as<bool>() ? "ligado" : "desligado", b["port"].as<unsigned>(),
                b["active"].as<unsigned>(), b["max"].as<unsigned>(),
                b["accepted"].as<unsigned long>(), b["rejected"].as<unsigned long>(),
                b["lastReject"].as<const char *>(), b["bytesUp"].as<unsigned long>(),
                b["bytesDown"].as<unsigned long>());
}

void probeBroker() {
  IPAddress ip;
  if (!ip.fromString(cfg.mqttHost) && WiFi.hostByName(cfg.mqttHost.c_str(), ip, 5000) != 1) {
    Serial.println(F("[probe] broker: nome nao resolvido"));
    return;
  }
  WiFiClient c;
  c.setTimeout(3000);
  const uint32_t t0 = millis();
  const bool ok = c.connect(ip, cfg.mqttPort);
  Serial.printf("[probe] broker %s:%u -> %s (%lu ms)\n", ip.toString().c_str(), cfg.mqttPort,
                ok ? "OK" : "falhou", static_cast<unsigned long>(millis() - t0));
  c.stop();
}

void probeDns() {
  char host[48];
  snprintf(host, sizeof(host), "espwg-%lu.example.com", static_cast<unsigned long>(millis()));
  IPAddress ip;
  for (const char *h : {static_cast<const char *>(host), "cloudflare.com"}) {
    const uint32_t t0 = millis();
    const int r = WiFi.hostByName(h, ip, 5000);
    Serial.printf("[probe] dns %s -> %s (%lu ms)\n", h, r == 1 ? ip.toString().c_str() : "falhou",
                  static_cast<unsigned long>(millis() - t0));
  }
}

void probeLan() {
  WiFiClient c;
  c.setTimeout(3000);
  const uint32_t t0 = millis();
  const bool ok = c.connect(WiFi.gatewayIP(), 80);
  Serial.printf("[probe] lan %s:80 -> %s (%lu ms)\n", WiFi.gatewayIP().toString().c_str(),
                ok ? "OK" : "falhou", static_cast<unsigned long>(millis() - t0));
  c.stop();
}

// j{...}: aplica um JSON parcial de settings (mesma validacao da API web),
// grava e reinicia. Pela serial = acesso fisico, que ja e confiavel.
void applySerialJson() {
  // Buffer fixo: uma linha sem fim nao cresce no heap nem trava o loop alem
  // do timeout curto da serial.
  char line[kSerialJsonMax];
  const size_t n = Serial.readBytesUntil('\n', line, sizeof(line) - 1);
  line[n] = '\0';
  if (n == sizeof(line) - 1) {
    while (Serial.available() && Serial.read() != '\n') {}
    Serial.println(F("[cfg] linha grande demais"));
    return;
  }
  JsonDocument doc;
  if (deserializeJson(doc, line, n) || !doc.is<JsonObject>()) {
    Serial.println(F("[cfg] JSON invalido (uso: j{\"campo\":valor})"));
    return;
  }
  Settings next;
  String err;
  if (!settings::fromJson(doc.as<JsonObjectConst>(), cfg, next, err)) {
    Serial.printf("[cfg] recusado: %s\n", err.c_str());
    return;
  }
  if (!settings::save(next)) {
    Serial.println(F("[cfg] ERRO ao gravar"));
    return;
  }
  Serial.println(F("[cfg] gravado; reiniciando"));
  delay(200);
  ESP.restart();
}

void handleSerial() {
  if (!Serial.available()) return;
  const char ch = static_cast<char>(Serial.read());
  if (ch == 's') printStatus();
  else if (ch == 'k') Serial.printf("[keys] publica: %s\n", wg_keys::publicKeyB64());
  else if (ch == 't') {
    probeBroker();
    probeLan();
  } else if (ch == 'n') probeDns();
  else if (ch == 'j') applySerialJson();
  else if (ch == 'w' || ch == 'W') {
    if (cfg.wifiSsid.isEmpty()) {
      Serial.println(F("[wifi] teste: sem SSID configurado"));
      return;
    }
    const uint32_t down = ch == 'W' ? kWifiTestLongDownMs : kWifiTestDownMs;
    Serial.printf("[wifi] teste: Wi-Fi fora por %lu s (o AP de resgate abre apos 2 min)\n",
                  static_cast<unsigned long>(down / 1000));
    WiFi.disconnect(false);
    wifiBackAtMs = millis() + down;
  }
}

void serviceWifiTest() {
  if (wifiBackAtMs != 0 && static_cast<int32_t>(millis() - wifiBackAtMs) >= 0) {
    wifiBackAtMs = 0;
    Serial.println(F("[wifi] teste: reconectando"));
    // disconnect() do ESP8266 apaga o SSID da config atual: reconnect() nao
    // teria para onde ir. begin() com as credenciais das settings.
    WiFi.begin(cfg.wifiSsid.c_str(), cfg.wifiPass.c_str());
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  Serial.setTimeout(kSerialTimeoutMs);
  delay(100);
  Serial.printf("\n[boot] EspWireGuard %s, reset: %s\n", FW_VERSION,
                ESP.getResetReason().c_str());

  if (!LittleFS.begin()) {
    Serial.println(F("[fs] LittleFS invalido: formatando"));
    LittleFS.format();
    LittleFS.begin();
  }

  // RF ligado antes de qualquer ESP.random(): o RNG de hardware do ESP8266
  // so tem entropia com o radio ativo (senhas em settings::load e a chave WG).
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);

  if (!settings::load(cfg)) Serial.println(F("[store] AVISO: settings nao gravado"));
  Serial.printf("[boot] senha da pagina (admin): %s\n", cfg.adminPass.c_str());

  keysOk = wg_keys::ensure();
  wifi_manager::begin(cfg);
  time_sync::begin(cfg.ntpServer);
  wg_tunnel::begin(cfg);
  mqtt_publisher::begin(cfg);
  mqtt_bridge::begin(cfg);
  web_api::begin(cfg);
  ota::begin(cfg);
}

void loop() {
  wifi_manager::loop();
  wg_tunnel::loop();
  mqtt_publisher::loop();
  mqtt_bridge::loop();
  web_api::loop();
  ota::loop();
  handleSerial();
  serviceWifiTest();
  yield();
}
