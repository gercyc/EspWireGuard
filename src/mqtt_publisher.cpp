#include "mqtt_publisher.h"

#include <ESP8266WiFi.h>
#include <PubSubClient.h>

#include <algorithm>

#include "wg_tunnel.h"

namespace mqtt_publisher {
namespace {

constexpr uint32_t kBackoffMinMs = 5000;
constexpr uint32_t kBackoffMaxMs = 80000;
constexpr uint16_t kSocketTimeoutS = 3;  // CONNACK sem resposta nao trava o loop
constexpr uint32_t kTcpTimeoutMs = 2000;
constexpr uint16_t kBufferSize = 1024;  // discovery com bloco device passa de 512 B
constexpr uint16_t kKeepAliveS = 30;
constexpr uint32_t kExpireMinS = 300;
constexpr const char *kOnline = "online";
constexpr const char *kOffline = "offline";
constexpr const char *kDiscPrefix = "homeassistant";

// Chute no tunel (hub reiniciado: handshake "recente" mas sessao morta). So
// para falhas de TCP/timeout, nunca com handshake fresco, no maximo 2 sem um
// MQTT bem-sucedido entre eles e com intervalo minimo: uma queda real do
// broker nao pode derrubar o tunel em loop.
constexpr uint8_t kFailsBeforeKick = 3;
constexpr uint8_t kMaxKicksWithoutSuccess = 2;
constexpr uint32_t kMinKickIntervalMs = 10UL * 60 * 1000;
constexpr int32_t kFreshHandshakeS = 30;

struct Entity {
  const char *code;
  const char *component;
  const char *name;
  const char *deviceClass;
  const char *unit;
  bool measurement;
};

constexpr Entity kEntities[] = {
    {"rssi", "sensor", "RSSI", "signal_strength", "dBm", true},
    {"uptimeS", "sensor", "Uptime", "duration", "s", false},
    {"heap", "sensor", "Heap livre", nullptr, "B", true},
    {"wgHandshakeAgeS", "sensor", "Idade do handshake WG", "duration", "s", true},
};

// Entidades que versoes anteriores publicaram: a config retida e apagada no
// connect para nao deixar entidade fantasma no HA. (wgUp: com estado so
// publicado com o tunel ativo, ele nunca ficava OFF; a availability cobre.)
struct Removed {
  const char *component;
  const char *code;
};
constexpr Removed kRemovedEntities[] = {{"binary_sensor", "wgUp"}};

WiFiClient net;
PubSubClient mqtt(net);
Settings cfg;
char nodeId[7];      // 6 hex finais do MAC
char clientId[16];   // espwg-<id>
String availTopic;
String stateTopic;
String haStatusTopic;
char buf[kBufferSize];  // payload serializado (sem String crescendo no heap)

bool enabled = false;
bool discoveryDue = true;
uint32_t nextAttemptMs = 0;
uint32_t backoffMs = kBackoffMinMs;
uint32_t lastStateMs = 0;
uint8_t consecutiveFails = 0;
uint8_t kicksWithoutSuccess = 0;
uint32_t lastKickMs = 0;
uint32_t connects = 0;
uint32_t published = 0;
uint32_t failed = 0;
int lastState = 0;

bool pubRaw(const char *topic, const char *payload, size_t len, bool retain = true) {
  const bool ok = mqtt.publish(topic, reinterpret_cast<const uint8_t *>(payload), len, retain);
  if (ok) {
    published++;
  } else {
    failed++;
    Serial.printf("[mqtt] publish falhou: %s (%u B)\n", topic, static_cast<unsigned>(len));
  }
  return ok;
}

bool pubJson(const char *topic, const JsonDocument &d) {
  const size_t n = serializeJson(d, buf, sizeof(buf));
  if (n == 0 || n >= sizeof(buf) - 1) {
    failed++;
    Serial.printf("[mqtt] payload grande demais para %s\n", topic);
    return false;
  }
  return pubRaw(topic, buf, n);
}

void configTopic(char *out, size_t len, const char *component, const char *code) {
  snprintf(out, len, "%s/%s/espwg_%s/%s/config", kDiscPrefix, component, nodeId, code);
}

uint32_t expireAfterS() { return std::max<uint32_t>(kExpireMinS, 3UL * cfg.telemetryIntervalS); }

bool publishDiscovery() {
  char topic[96];
  char scratch[96];
  for (const Removed &r : kRemovedEntities) {
    configTopic(topic, sizeof(topic), r.component, r.code);
    if (!pubRaw(topic, "", 0)) return false;
  }
  for (const Entity &e : kEntities) {
    JsonDocument d;
    d["name"] = e.name;
    snprintf(scratch, sizeof(scratch), "espwg_%s_%s", nodeId, e.code);
    d["unique_id"] = scratch;
    d["has_entity_name"] = true;
    d["state_topic"] = stateTopic;
    d["availability_topic"] = availTopic;
    d["expire_after"] = expireAfterS();
    d["entity_category"] = "diagnostic";
    snprintf(scratch, sizeof(scratch), "{{ value_json.get('%s') }}", e.code);
    d["value_template"] = scratch;
    if (e.deviceClass) d["device_class"] = e.deviceClass;
    if (e.unit) d["unit_of_measurement"] = e.unit;
    if (e.measurement) d["state_class"] = "measurement";
    JsonObject dev = d["device"].to<JsonObject>();
    snprintf(scratch, sizeof(scratch), "espwg_%s", nodeId);
    dev["identifiers"].to<JsonArray>().add(scratch);
    dev["name"] = cfg.hostname;
    dev["model"] = "ESP8266 D1 mini";
    dev["manufacturer"] = "EspWireGuard";
    dev["sw_version"] = FW_VERSION;
    JsonObject origin = d["origin"].to<JsonObject>();
    origin["name"] = "EspWireGuard";
    origin["sw_version"] = FW_VERSION;
    configTopic(topic, sizeof(topic), e.component, e.code);
    if (!pubJson(topic, d)) return false;
    yield();
  }
  Serial.println(F("[mqtt] discovery publicado"));
  return true;
}

void publishState() {
  JsonDocument d;
  d["rssi"] = WiFi.RSSI();
  d["uptimeS"] = millis() / 1000;
  d["heap"] = ESP.getFreeHeap();
  d["maxBlock"] = ESP.getMaxFreeBlockSize();
  d["wgState"] = wg_tunnel::stateName(wg_tunnel::state());
  d["wgHandshakeAgeS"] = wg_tunnel::handshakeAgeS();
  d["wgReconnects"] = wg_tunnel::reconnects();
  d["wgRetries"] = wg_tunnel::retries();
  d["fw"] = FW_VERSION;
  pubJson(stateTopic.c_str(), d);
}

void onMessage(char *topic, uint8_t *payload, unsigned int len) {
  // HA reiniciou: republica discovery e estado.
  if (haStatusTopic != topic) return;
  if (len == strlen(kOnline) && memcmp(payload, kOnline, len) == 0) {
    Serial.println(F("[mqtt] Home Assistant online: republicando discovery"));
    discoveryDue = true;
    lastStateMs = 0;
  }
}

void resetBackoff() {
  nextAttemptMs = 0;
  backoffMs = kBackoffMinMs;
  consecutiveFails = 0;
}

void scheduleRetry(uint32_t now) {
  nextAttemptMs = now + backoffMs;
  if (nextAttemptMs == 0) nextAttemptMs = 1;
  backoffMs = std::min(backoffMs * 2, kBackoffMaxMs);
}

// Falha de TCP/timeout com handshake velho: provavel sessao morta no hub.
// Recusa do broker (state > 0) prova que o tunel passa trafego: nao chuta.
void maybeKickTunnel(uint32_t now) {
  if (consecutiveFails < kFailsBeforeKick) return;
  const bool transport = lastState == MQTT_CONNECT_FAILED || lastState == MQTT_CONNECTION_TIMEOUT;
  const int32_t hs = wg_tunnel::handshakeAgeS();
  const bool rateOk = lastKickMs == 0 || now - lastKickMs >= kMinKickIntervalMs;
  if (!transport || (hs >= 0 && hs < kFreshHandshakeS) ||
      kicksWithoutSuccess >= kMaxKicksWithoutSuccess || !rateOk)
    return;
  kicksWithoutSuccess++;
  lastKickMs = now;
  consecutiveFails = 0;
  wg_tunnel::requestReconnect("MQTT sem resposta pelo tunel");
}

bool connect(uint32_t now) {
  const bool hasUser = !cfg.mqttUser.isEmpty();
  const bool ok = mqtt.connect(clientId, hasUser ? cfg.mqttUser.c_str() : nullptr,
                               hasUser ? cfg.mqttPass.c_str() : nullptr, availTopic.c_str(), 0,
                               true, kOffline);
  lastState = mqtt.state();
  if (!ok) {
    consecutiveFails++;
    Serial.printf("[mqtt] conexao com %s:%u falhou (state %d, %u seguidas, proxima em %lus)\n",
                  cfg.mqttHost.c_str(), cfg.mqttPort, lastState, consecutiveFails,
                  static_cast<unsigned long>(backoffMs / 1000));
    maybeKickTunnel(now);
    scheduleRetry(now);
    return false;
  }
  resetBackoff();
  kicksWithoutSuccess = 0;
  connects++;
  Serial.printf("[mqtt] conectado a %s:%u como %s\n", cfg.mqttHost.c_str(), cfg.mqttPort,
                clientId);
  pubRaw(availTopic.c_str(), kOnline, strlen(kOnline));
  mqtt.subscribe(haStatusTopic.c_str());
  discoveryDue = true;  // sessao nova: o broker pode ter perdido os retained
  lastStateMs = 0;
  return true;
}

}  // namespace

void begin(const Settings &s) {
  cfg = s;
  uint8_t mac[6];
  WiFi.macAddress(mac);
  snprintf(nodeId, sizeof(nodeId), "%02x%02x%02x", mac[3], mac[4], mac[5]);
  snprintf(clientId, sizeof(clientId), "espwg-%s", nodeId);
  availTopic = cfg.mqttBaseTopic + "/" + nodeId + "/availability";
  stateTopic = cfg.mqttBaseTopic + "/" + nodeId + "/state";
  haStatusTopic = String(kDiscPrefix) + "/status";

  enabled = !cfg.mqttHost.isEmpty();
  if (!enabled) {
    Serial.println(F("[mqtt] desabilitado (sem broker)"));
    return;
  }
  mqtt.setBufferSize(kBufferSize);
  mqtt.setKeepAlive(kKeepAliveS);
  mqtt.setSocketTimeout(kSocketTimeoutS);
  net.setTimeout(kTcpTimeoutMs);
  mqtt.setServer(cfg.mqttHost.c_str(), cfg.mqttPort);  // cfg e estatico e nao muda depois
  mqtt.setCallback(onMessage);
  Serial.printf("[mqtt] broker %s:%u, topicos %s/%s/...\n", cfg.mqttHost.c_str(), cfg.mqttPort,
                cfg.mqttBaseTopic.c_str(), nodeId);
}

void loop() {
  if (!enabled) return;
  if (!wg_tunnel::up()) {
    // Sem tunel o broker e inalcancavel: nao gasta tentativas; quando o tunel
    // voltar, tenta na hora (o limite de chutes segue valendo).
    if (mqtt.connected()) mqtt.disconnect();
    resetBackoff();
    return;
  }
  const uint32_t now = millis();
  if (!mqtt.connected()) {
    if (nextAttemptMs != 0 && static_cast<int32_t>(now - nextAttemptMs) < 0) return;
    if (!connect(now)) return;
  }
  mqtt.loop();
  if (discoveryDue && publishDiscovery()) discoveryDue = false;
  if (lastStateMs == 0 || now - lastStateMs >= cfg.telemetryIntervalS * 1000UL) {
    lastStateMs = now;
    publishState();
  }
}

bool connected() { return mqtt.connected(); }

bool clearDiscovery() {
  if (!mqtt.connected()) return false;
  char topic[96];
  bool ok = true;
  for (const Entity &e : kEntities) {
    configTopic(topic, sizeof(topic), e.component, e.code);
    ok &= pubRaw(topic, "", 0);
  }
  return ok;
}

bool clearNodeTopics(const String &base) {
  if (!mqtt.connected()) return false;
  const String a = base + "/" + nodeId + "/availability";
  const String s = base + "/" + nodeId + "/state";
  return pubRaw(a.c_str(), "", 0) && pubRaw(s.c_str(), "", 0);
}

void toJson(JsonObject out) {
  out["host"] = cfg.mqttHost;
  out["port"] = cfg.mqttPort;
  out["connected"] = mqtt.connected();
  out["state"] = lastState;
  out["connects"] = connects;
  out["published"] = published;
  out["failed"] = failed;
  out["stateTopic"] = stateTopic;
}

}  // namespace mqtt_publisher
