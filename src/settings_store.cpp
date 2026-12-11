#include "settings_store.h"

#include <ESP8266WiFi.h>
#include <LittleFS.h>

#include "validation.h"

#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef SEED_WIFI_SSID
#define SEED_WIFI_SSID ""
#define SEED_WIFI_PASS ""
#endif
#ifndef SEED_MQTT_HOST
#define SEED_MQTT_HOST ""
#define SEED_MQTT_PORT 1883
#endif
#ifndef SEED_WG_ADDRESS
#define SEED_WG_ADDRESS ""
#define SEED_WG_PEER_PUB ""
#define SEED_WG_PSK ""
#define SEED_WG_ENDPOINT ""
#endif

namespace settings {
namespace {

constexpr const char *kPath = "/settings.json";
constexpr const char *kTmpPath = "/settings.tmp";
constexpr const char *kBadPath = "/settings.bad";
constexpr const char *kKeyPath = "/wg_key";
constexpr size_t kPassLen = 12;
constexpr size_t kMinAdminPass = 8;
constexpr uint16_t kMinTelemetryS = 10;
constexpr uint16_t kMaxTelemetryS = 3600;
constexpr uint16_t kMaxKeepaliveS = 600;
constexpr size_t kMaxFileBytes = 4096;  // settings.json real tem ~700 B
constexpr unsigned kMaxCredLen = 64;

// Campos aceitos pelo fromJson, por tipo. Um campo presente com tipo errado e
// recusado (o operador `|` do ArduinoJson cairia no default em silencio).
const char *const kStrFields[] = {
    "wifiSsid", "wifiPass", "hostname",   "adminPass", "ntpServer",     "dnsServer",
    "wgAddress", "wgPeerPublicKey", "wgPresharedKey", "wgEndpoint", "mqttHost",
    "mqttUser", "mqttPass", "mqttBaseTopic", "bridgeAllowFrom"};
const char *const kBoolFields[] = {"wgEnabled", "allowRemoteNetChanges", "bridgeEnabled", "wifiPassClear",
                                   "mqttPassClear", "wgPresharedKeyClear", "adminPassClear"};
const char *const kIntFields[] = {"wgPort", "wgKeepalive", "mqttPort", "telemetryIntervalS",
                                  "bridgePort"};

bool isValidAllowFrom(const String &v) {
  uint32_t net = 0, mask = 0;
  return v.isEmpty() || validation::parseCidr(v.c_str(), net, mask);
}

bool checkTypes(JsonObjectConst in, String &err) {
  for (const char *k : kStrFields)
    if (!in[k].isNull() && !in[k].is<const char *>()) {
      err = String("campo ") + k + ": esperado texto";
      return false;
    }
  for (const char *k : kBoolFields)
    if (!in[k].isNull() && !in[k].is<bool>()) {
      err = String("campo ") + k + ": esperado true/false";
      return false;
    }
  for (const char *k : kIntFields)
    if (!in[k].isNull() && !in[k].is<long>()) {
      err = String("campo ") + k + ": esperado numero inteiro";
      return false;
    }
  return true;
}

String randomPass(size_t len) {
  // Sem 0/O/1/l/I: a senha e lida na serial e digitada no celular.
  static const char kAlphabet[] = "abcdefghjkmnpqrstuvwxyz23456789";
  String out;
  out.reserve(len);
  for (size_t i = 0; i < len; i++) out += kAlphabet[ESP.random() % (sizeof(kAlphabet) - 1)];
  return out;
}

String macSuffix(size_t bytes) {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char buf[13] = {0};
  for (size_t i = 6 - bytes, p = 0; i < 6; i++, p += 2) snprintf(buf + p, 3, "%02x", mac[i]);
  return String(buf);
}

void applySeeds(Settings &s) {
  s.wifiSsid = SEED_WIFI_SSID;
  s.wifiPass = SEED_WIFI_PASS;
  s.mqttHost = SEED_MQTT_HOST;
  s.mqttPort = SEED_MQTT_PORT;
  s.wgAddress = SEED_WG_ADDRESS;
  s.wgPeerPublicKey = SEED_WG_PEER_PUB;
  s.wgPresharedKey = SEED_WG_PSK;
  s.wgEndpoint = SEED_WG_ENDPOINT;
  s.wgEnabled = wgConfigComplete(s);
}

// Senha: campo ausente ou vazio mantem a atual, ja que a pagina nunca a
// recebe de volta. Para apagar, a pagina manda a flag `<campo>Clear`.
String pickSecret(JsonObjectConst in, const char *field, const char *clearFlag,
                  const String &current) {
  if (in[clearFlag] | false) return "";
  const char *v = in[field] | "";
  return strlen(v) > 0 ? String(v) : current;
}

String pickStr(JsonObjectConst in, const char *field, const String &current) {
  String v = in[field] | current.c_str();
  v.trim();
  return v;
}

void readFrom(JsonObjectConst d, Settings &s) {
  s.wifiSsid = d["wifiSsid"] | "";
  s.wifiPass = d["wifiPass"] | "";
  s.hostname = d["hostname"] | "";
  s.adminPass = d["adminPass"] | "";
  s.apPass = d["apPass"] | "";
  s.ntpServer = d["ntpServer"] | s.ntpServer.c_str();
  s.dnsServer = d["dnsServer"] | s.dnsServer.c_str();
  s.wgEnabled = d["wgEnabled"] | false;
  s.wgAddress = d["wgAddress"] | "";
  s.wgPeerPublicKey = d["wgPeerPublicKey"] | "";
  s.wgPresharedKey = d["wgPresharedKey"] | "";
  s.wgEndpoint = d["wgEndpoint"] | s.wgEndpoint.c_str();
  s.wgPort = d["wgPort"] | s.wgPort;
  s.wgKeepalive = d["wgKeepalive"] | s.wgKeepalive;
  s.mqttHost = d["mqttHost"] | s.mqttHost.c_str();
  s.mqttPort = d["mqttPort"] | s.mqttPort;
  s.mqttUser = d["mqttUser"] | "";
  s.mqttPass = d["mqttPass"] | "";
  s.mqttBaseTopic = d["mqttBaseTopic"] | s.mqttBaseTopic.c_str();
  s.telemetryIntervalS = d["telemetryIntervalS"] | s.telemetryIntervalS;
  s.allowRemoteNetChanges = d["allowRemoteNetChanges"] | false;
  s.bridgeEnabled = d["bridgeEnabled"] | false;
  s.bridgePort = d["bridgePort"] | s.bridgePort;
  s.bridgeAllowFrom = d["bridgeAllowFrom"] | "";
}

void writeTo(const Settings &s, JsonObject d) {
  d["schemaVersion"] = kSettingsSchema;
  d["wifiSsid"] = s.wifiSsid;
  d["wifiPass"] = s.wifiPass;
  d["hostname"] = s.hostname;
  d["adminPass"] = s.adminPass;
  d["apPass"] = s.apPass;
  d["ntpServer"] = s.ntpServer;
  d["dnsServer"] = s.dnsServer;
  d["wgEnabled"] = s.wgEnabled;
  d["wgAddress"] = s.wgAddress;
  d["wgPeerPublicKey"] = s.wgPeerPublicKey;
  d["wgPresharedKey"] = s.wgPresharedKey;
  d["wgEndpoint"] = s.wgEndpoint;
  d["wgPort"] = s.wgPort;
  d["wgKeepalive"] = s.wgKeepalive;
  d["mqttHost"] = s.mqttHost;
  d["mqttPort"] = s.mqttPort;
  d["mqttUser"] = s.mqttUser;
  d["mqttPass"] = s.mqttPass;
  d["mqttBaseTopic"] = s.mqttBaseTopic;
  d["telemetryIntervalS"] = s.telemetryIntervalS;
  d["allowRemoteNetChanges"] = s.allowRemoteNetChanges;
  d["bridgeEnabled"] = s.bridgeEnabled;
  d["bridgePort"] = s.bridgePort;
  d["bridgeAllowFrom"] = s.bridgeAllowFrom;
}

// Garante os campos que nunca podem faltar. Retorna true se mudou algo.
bool fillRequired(Settings &s) {
  bool changed = false;
  if (!validation::isValidHostname(s.hostname.c_str())) {
    s.hostname = "espwg-" + macSuffix(3);
    changed = true;
  }
  // Senhas aleatorias por placa: uma fixa estaria no repositorio publico.
  // WPA2 aceita de 8 a 63 caracteres.
  if (s.apPass.length() < kMinAdminPass || s.apPass.length() > 63) {
    s.apPass = randomPass(kPassLen);
    changed = true;
  }
  if (s.adminPass.length() < kMinAdminPass) {
    s.adminPass = randomPass(kPassLen);
    changed = true;
  }
  // O arquivo da flash nao passou pelo fromJson (edicao manual, versao antiga):
  // o que estiver invalido volta ao default em vez de quebrar MQTT/tunel/NTP.
  const Settings def;
  uint32_t ip = 0;
  auto fix = [&changed](bool bad, auto &field, const auto &value, const char *name) {
    if (!bad) return;
    Serial.printf("[store] %s invalido na flash: usando o padrao\n", name);
    field = value;
    changed = true;
  };
  fix(!validation::isValidTopicSegment(s.mqttBaseTopic.c_str()), s.mqttBaseTopic, def.mqttBaseTopic,
      "mqttBaseTopic");
  fix(s.telemetryIntervalS < kMinTelemetryS || s.telemetryIntervalS > kMaxTelemetryS,
      s.telemetryIntervalS, def.telemetryIntervalS, "telemetryIntervalS");
  fix(!s.mqttHost.isEmpty() && !validation::isValidHost(s.mqttHost.c_str()), s.mqttHost,
      def.mqttHost, "mqttHost");
  fix(!validation::isValidPort(s.mqttPort), s.mqttPort, def.mqttPort, "mqttPort");
  fix(!validation::isValidHost(s.ntpServer.c_str()), s.ntpServer, def.ntpServer, "ntpServer");
  fix(!validation::parseIPv4(s.dnsServer.c_str(), ip), s.dnsServer, def.dnsServer, "dnsServer");
  fix(!s.wgEndpoint.isEmpty() && !validation::isValidHost(s.wgEndpoint.c_str()), s.wgEndpoint,
      def.wgEndpoint, "wgEndpoint");
  fix(!validation::isValidPort(s.wgPort), s.wgPort, def.wgPort, "wgPort");
  fix(s.wgKeepalive > kMaxKeepaliveS, s.wgKeepalive, def.wgKeepalive, "wgKeepalive");
  fix(!validation::isValidBridgePort(s.bridgePort), s.bridgePort, def.bridgePort, "bridgePort");
  fix(!isValidAllowFrom(s.bridgeAllowFrom), s.bridgeAllowFrom, def.bridgeAllowFrom,
      "bridgeAllowFrom");
  if (s.bridgeEnabled && s.mqttHost.isEmpty()) {
    Serial.println(F("[store] bridge sem broker na flash: bridge desligado"));
    s.bridgeEnabled = false;
    changed = true;
  }
  if (s.wgEnabled && !wgConfigComplete(s)) {
    Serial.println(F("[store] config WG incompleta na flash: tunel desabilitado"));
    s.wgEnabled = false;
    changed = true;
  }
  return changed;
}

}  // namespace

bool wgConfigComplete(const Settings &s) {
  return validation::isValidTunnelAddress(s.wgAddress.c_str()) &&
         validation::isValidWgKey(s.wgPeerPublicKey.c_str()) && !s.wgEndpoint.isEmpty() &&
         (s.wgPresharedKey.isEmpty() || validation::isValidWgKey(s.wgPresharedKey.c_str()));
}

bool load(Settings &out) {
  Settings s;
  bool fresh = true;
  File f = LittleFS.open(kPath, "r");
  if (f) {
    const char *problem = nullptr;
    JsonDocument doc;
    if (f.size() > kMaxFileBytes) {
      problem = "grande demais";  // nao parseia: esgotaria o heap no boot
    } else {
      const DeserializationError e = deserializeJson(doc, f);
      if (e) problem = e.c_str();
      else if (!doc.is<JsonObject>()) problem = "nao e um objeto";
    }
    f.close();
    if (problem != nullptr) {
      // Nao apaga: guarda para diagnostico e recomeca dos seeds.
      Serial.printf("[store] settings.json invalido (%s): movido para %s\n", problem, kBadPath);
      LittleFS.remove(kBadPath);
      LittleFS.rename(kPath, kBadPath);
    } else {
      readFrom(doc.as<JsonObjectConst>(), s);
      fresh = false;
    }
  }
  if (fresh) {
    applySeeds(s);
    Serial.println(F("[store] primeiro boot: seeds aplicados"));
  }
  const bool changed = fillRequired(s);
  out = s;
  if (fresh || changed) return save(s);
  return true;
}

bool save(const Settings &s) {
  JsonDocument doc;
  writeTo(s, doc.to<JsonObject>());
  File f = LittleFS.open(kTmpPath, "w");
  if (!f) {
    Serial.println(F("[store] ERRO: nao abriu settings.tmp"));
    return false;
  }
  const size_t expected = measureJson(doc);
  const size_t n = serializeJson(doc, f);
  f.close();
  // So troca o arquivo bom se o tmp estiver completo: flash cheia pode gravar
  // parcial e o close() nao reporta erro.
  File check = LittleFS.open(kTmpPath, "r");
  const bool complete = check && n == expected && check.size() == expected;
  if (check) check.close();
  if (!complete || !LittleFS.rename(kTmpPath, kPath)) {
    Serial.println(F("[store] ERRO: nao gravou settings.json (o anterior foi mantido)"));
    LittleFS.remove(kTmpPath);
    return false;
  }
  return true;
}

void factoryReset() {
  LittleFS.remove(kPath);
  LittleFS.remove(kTmpPath);
  LittleFS.remove(kBadPath);
  LittleFS.remove(kKeyPath);
}

void toJson(const Settings &s, JsonObject out) {
  out["wifiSsid"] = s.wifiSsid;
  out["hasWifiPass"] = !s.wifiPass.isEmpty();
  out["hostname"] = s.hostname;
  out["hasAdminPass"] = !s.adminPass.isEmpty();
  // Mascarada: a inteira so sai por POST /api/ap-pass (CSRF, nunca pelo
  // tunel) e no serial do boot. Um GET capturado/reaproveitado na LAN nao a
  // entrega.
  out["apPassHint"] = s.apPass.length() > 4
                          ? s.apPass.substring(0, 2) + "…" + s.apPass.substring(s.apPass.length() - 2)
                          : String("…");
  out["ntpServer"] = s.ntpServer;
  out["dnsServer"] = s.dnsServer;
  out["wgEnabled"] = s.wgEnabled;
  out["wgAddress"] = s.wgAddress;
  out["wgNetmask"] = kWgNetmask;
  out["wgPeerPublicKey"] = s.wgPeerPublicKey;
  out["hasWgPsk"] = !s.wgPresharedKey.isEmpty();
  out["wgEndpoint"] = s.wgEndpoint;
  out["wgPort"] = s.wgPort;
  out["wgKeepalive"] = s.wgKeepalive;
  out["mqttHost"] = s.mqttHost;
  out["mqttPort"] = s.mqttPort;
  out["mqttUser"] = s.mqttUser;
  out["hasMqttPass"] = !s.mqttPass.isEmpty();
  out["mqttBaseTopic"] = s.mqttBaseTopic;
  out["telemetryIntervalS"] = s.telemetryIntervalS;
  out["allowRemoteNetChanges"] = s.allowRemoteNetChanges;
  out["bridgeEnabled"] = s.bridgeEnabled;
  out["bridgePort"] = s.bridgePort;
  out["bridgeAllowFrom"] = s.bridgeAllowFrom;
}

bool fromJson(JsonObjectConst in, const Settings &base, Settings &out, String &err) {
  err = "";
  if (in.isNull()) {
    err = "corpo JSON precisa ser um objeto";
    return false;
  }
  if (!checkTypes(in, err)) return false;
  Settings s = base;
  s.wifiSsid = pickStr(in, "wifiSsid", base.wifiSsid);
  s.hostname = pickStr(in, "hostname", base.hostname);
  s.ntpServer = pickStr(in, "ntpServer", base.ntpServer);
  s.dnsServer = pickStr(in, "dnsServer", base.dnsServer);
  s.wgAddress = pickStr(in, "wgAddress", base.wgAddress);
  s.wgPeerPublicKey = pickStr(in, "wgPeerPublicKey", base.wgPeerPublicKey);
  s.wgEndpoint = pickStr(in, "wgEndpoint", base.wgEndpoint);
  s.mqttHost = pickStr(in, "mqttHost", base.mqttHost);
  s.mqttUser = pickStr(in, "mqttUser", base.mqttUser);
  s.mqttBaseTopic = pickStr(in, "mqttBaseTopic", base.mqttBaseTopic);
  s.wgEnabled = in["wgEnabled"] | base.wgEnabled;
  s.allowRemoteNetChanges = in["allowRemoteNetChanges"] | base.allowRemoteNetChanges;
  s.bridgeEnabled = in["bridgeEnabled"] | base.bridgeEnabled;
  s.bridgeAllowFrom = pickStr(in, "bridgeAllowFrom", base.bridgeAllowFrom);

  s.wifiPass = pickSecret(in, "wifiPass", "wifiPassClear", base.wifiPass);
  s.mqttPass = pickSecret(in, "mqttPass", "mqttPassClear", base.mqttPass);
  s.wgPresharedKey = pickSecret(in, "wgPresharedKey", "wgPresharedKeyClear", base.wgPresharedKey);
  if (in["adminPassClear"] | false) {
    err = "senha obrigatoria";
    return false;
  }
  s.adminPass = pickSecret(in, "adminPass", "adminPassClear", base.adminPass);

  const long wgPort = in["wgPort"] | long(base.wgPort);
  const long keepalive = in["wgKeepalive"] | long(base.wgKeepalive);
  const long mqttPort = in["mqttPort"] | long(base.mqttPort);
  const long interval = in["telemetryIntervalS"] | long(base.telemetryIntervalS);
  const long bridgePort = in["bridgePort"] | long(base.bridgePort);
  uint32_t ip = 0;

  if (!validation::isPrintable(s.wifiSsid.c_str(), 32)) err = "SSID: ate 32 caracteres imprimiveis";
  else if (!s.wifiPass.isEmpty() &&
           (s.wifiPass.length() < 8 || !validation::isPrintable(s.wifiPass.c_str(), 63)))
    err = "senha do Wi-Fi: vazia (rede aberta) ou de 8 a 63 caracteres";
  else if (!validation::isValidHostname(s.hostname.c_str()))
    err = "hostname: use a-z, 0-9 e '-' (ate 32)";
  else if (s.adminPass.length() < kMinAdminPass ||
           !validation::isPrintable(s.adminPass.c_str(), kMaxCredLen))
    err = "senha da pagina: de 8 a 64 caracteres imprimiveis";
  else if (!validation::isValidHost(s.ntpServer.c_str())) err = "servidor NTP invalido";
  else if (!validation::parseIPv4(s.dnsServer.c_str(), ip)) err = "DNS precisa ser um IPv4";
  else if (!s.wgAddress.isEmpty() && !validation::isValidTunnelAddress(s.wgAddress.c_str()))
    err = "endereco do tunel: 10.99.0.2 a 10.99.0.254";
  else if (!s.wgPeerPublicKey.isEmpty() && !validation::isValidWgKey(s.wgPeerPublicKey.c_str()))
    err = "chave publica do hub invalida";
  else if (!s.wgPresharedKey.isEmpty() && !validation::isValidWgKey(s.wgPresharedKey.c_str()))
    err = "PSK invalida";
  else if (!s.wgEndpoint.isEmpty() && !validation::isValidHost(s.wgEndpoint.c_str()))
    err = "endpoint do hub invalido";
  else if (!validation::isValidPort(wgPort)) err = "porta do hub invalida";
  else if (keepalive < 0 || keepalive > kMaxKeepaliveS) err = "keepalive: 0 a 600 s";
  else if (s.wgEnabled && !wgConfigComplete(s))
    err = "para ligar o tunel: endereco, chave publica do hub e endpoint";
  else if (!s.mqttHost.isEmpty() && !validation::isValidHost(s.mqttHost.c_str()))
    err = "broker MQTT invalido (vazio desliga o MQTT)";
  else if (!validation::isValidPort(mqttPort)) err = "porta MQTT invalida";
  else if (!validation::isPrintable(s.mqttUser.c_str(), kMaxCredLen) ||
           !validation::isPrintable(s.mqttPass.c_str(), kMaxCredLen))
    err = "usuario/senha MQTT: ate 64 caracteres imprimiveis";
  else if (!validation::isValidTopicSegment(s.mqttBaseTopic.c_str()))
    err = "topico base: use letras, numeros, _ ou - (ate 32)";
  else if (interval < kMinTelemetryS || interval > kMaxTelemetryS)
    err = "intervalo de telemetria: 10 a 3600 s";
  else if (!validation::isValidBridgePort(bridgePort))
    err = "porta do bridge: 1 a 65535, exceto 80 e 8266";
  else if (!isValidAllowFrom(s.bridgeAllowFrom))
    err = "origem do bridge: IP ou faixa a.b.c.d/n (vazio = subnet do Wi-Fi)";
  else if (s.bridgeEnabled && s.mqttHost.isEmpty())
    err = "para ligar o bridge: configure o broker MQTT";
  if (!err.isEmpty()) return false;

  s.wgPort = uint16_t(wgPort);
  s.wgKeepalive = uint16_t(keepalive);
  s.mqttPort = uint16_t(mqttPort);
  s.telemetryIntervalS = uint16_t(interval);
  s.bridgePort = uint16_t(bridgePort);
  out = s;
  return true;
}

}  // namespace settings
