#include "web_api.h"

#include <ESP8266WebServer.h>
#include <ESP8266WiFi.h>
#include <Updater.h>
#include <WiFiUdp.h>

#include "mqtt_bridge.h"
#include "mqtt_publisher.h"
#include "ota.h"
#include "time_sync.h"
#include "validation.h"
#include "web_page.h"
#include "wg_keys.h"
#include "wg_tunnel.h"
#include "wifi_manager.h"

namespace web_api {
namespace {

constexpr uint32_t kRestartDelayMs = 800;  // tempo para a resposta sair
constexpr const char *kJson = "application/json";
constexpr const char *kCsrfHeader = "X-Requested-With";
constexpr const char *kRealm = "EspWireGuard";
constexpr const char *kUser = "admin";
constexpr uint32_t kMinFreeBlock = 8192;
constexpr uint8_t kMaxAuthFails = 10;
constexpr uint32_t kAuthWindowMs = 60000;
constexpr uint32_t kLockoutMs = 30000;
constexpr uint32_t kRecentOkMs = 5UL * 60 * 1000;  // IP que acabou de autenticar: nonce velho nao conta
constexpr size_t kAuthSlots = 4;
constexpr size_t kMinFirmwareBytes = 100 * 1024;    // imagem menor que isso nao e este firmware
constexpr uint32_t kOtaArmMs = 10UL * 60 * 1000;
constexpr uint32_t kTunnelNet = 0x0A630000u;  // 10.99.0.0/24
constexpr uint32_t kTunnelMask = 0xFFFFFF00u;
const IPAddress kApIp(192, 168, 4, 1);

ESP8266WebServer server(80);
Settings cfg;
uint32_t restartAtMs = 0;

// Lockout POR IP (LRU de 4): um host da LAN nao tranca o admin de outro IP
// nem os admins do tunel (todos chegam como 10.99.0.1, um balde proprio).
struct AuthSlot {
  uint32_t ip = 0;
  uint8_t fails = 0;
  uint32_t windowStartMs = 0;
  uint32_t lockedUntilMs = 0;
  uint32_t lastOkMs = 0;
  uint32_t lastSeenMs = 0;
};
AuthSlot slots[kAuthSlots];

/* ---------------- respostas ---------------- */

// Sem iframe (clickjacking), sem cache, sem sniffing; a pagina so fala com
// a propria origem.
void securityHeaders() {
  server.sendHeader("X-Frame-Options", "DENY");
  server.sendHeader("X-Content-Type-Options", "nosniff");
  server.sendHeader("Cache-Control", "no-store");
  server.sendHeader("Content-Security-Policy",
                    "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
                    "connect-src 'self'; img-src 'self'; frame-ancestors 'none'; base-uri 'none'; "
                    "form-action 'none'");
}

// Os headers de seguranca ja foram enfileirados em authorized(), por onde
// passam todas as rotas.
void sendJson(int code, const JsonDocument &doc) {
  String out;
  out.reserve(measureJson(doc) + 1);
  serializeJson(doc, out);
  server.send(code, kJson, out);
}

void sendError(int code, const char *msg) {
  JsonDocument doc;
  doc["ok"] = false;
  doc["error"] = msg;
  sendJson(code, doc);
}

void sendOk() { server.send(200, kJson, R"({"ok":true})"); }

void scheduleRestart() {
  restartAtMs = millis() + kRestartDelayMs;
  if (restartAtMs == 0) restartAtMs = 1;
}

/* ---------------- guardas ---------------- */

uint32_t toHost(const IPAddress &ip) {
  return (uint32_t(ip[0]) << 24) | (uint32_t(ip[1]) << 16) | (uint32_t(ip[2]) << 8) | ip[3];
}

bool fromTunnel() {
  return validation::ipInSubnet(toHost(server.client().remoteIP()), kTunnelNet, kTunnelMask);
}

// Host aceito: IP do STA, IP do tunel, hostname(.local), IP do AP. Um nome
// qualquer apontando para o ESP (DNS rebinding) seria a forma de um site
// externo falar com a API usando o navegador de quem esta na LAN.
bool hostOk() {
  String host = server.hostHeader();
  const int colon = host.indexOf(':');
  if (colon >= 0) host.remove(colon);
  host.toLowerCase();
  if (host.isEmpty()) return false;
  if (host == WiFi.localIP().toString() || host == cfg.wgAddress || host == cfg.hostname ||
      host == cfg.hostname + ".local")
    return true;
  return wifi_manager::apActive() && host == kApIp.toString();
}

bool heapOk() { return ESP.getMaxFreeBlockSize() >= kMinFreeBlock; }

AuthSlot &slotFor(uint32_t ip, uint32_t now) {
  AuthSlot *oldest = &slots[0];
  for (AuthSlot &sl : slots) {
    if (sl.ip == ip) {
      sl.lastSeenMs = now;
      return sl;
    }
    if (now - sl.lastSeenMs > now - oldest->lastSeenMs) oldest = &sl;
  }
  *oldest = AuthSlot{};
  oldest->ip = ip;
  oldest->lastSeenMs = now;
  return *oldest;
}

bool lockedOut(const AuthSlot &sl, uint32_t now) {
  return sl.lockedUntilMs != 0 && static_cast<int32_t>(now - sl.lockedUntilMs) < 0;
}

void noteAuthFailure(AuthSlot &sl, uint32_t now) {
  // A propria pagina pode chegar com nonce velho (outro cliente pediu um
  // desafio novo): nao pune um IP que autenticou ha pouco.
  if (sl.lastOkMs != 0 && now - sl.lastOkMs < kRecentOkMs) return;
  if (now - sl.windowStartMs > kAuthWindowMs) {
    sl.windowStartMs = now;
    sl.fails = 0;
  }
  if (++sl.fails >= kMaxAuthFails) {
    sl.lockedUntilMs = now + kLockoutMs;
    sl.fails = 0;
    Serial.printf("[web] %u falhas de senha: %s bloqueado por %lus\n", kMaxAuthFails,
                  server.client().remoteIP().toString().c_str(),
                  static_cast<unsigned long>(kLockoutMs / 1000));
  }
}

// So Digest: o Basic mandaria a senha em claro. (Limitacao conhecida do
// core 3.1.2: o nonce e global e nc/uri nao sao checados, entao um header
// Digest capturado na LAN pode ser reaproveitado. Ver README.)
bool checkPassword() {
  if (!server.hasHeader("Authorization")) return false;
  if (!server.header("Authorization").startsWith("Digest ")) return false;
  return server.authenticate(kUser, cfg.adminPass.c_str());
}

// Ordem: Host, heap, bloqueio por forca bruta, senha.
bool authorized() {
  securityHeaders();
  if (!hostOk()) {
    server.send(400, "text/plain", "host invalido");
    return false;
  }
  if (!heapOk()) {
    server.send(503, "text/plain", "memoria baixa, tente de novo");
    return false;
  }
  const uint32_t now = millis();
  AuthSlot &sl = slotFor(toHost(server.client().remoteIP()), now);
  if (lockedOut(sl, now)) {
    server.send(429, "text/plain", "muitas tentativas; aguarde 30 s");
    return false;
  }
  if (cfg.adminPass.isEmpty()) {  // D17: nao deveria acontecer; nunca abre
    server.send(403, "text/plain", "senha da pagina ausente");
    return false;
  }
  if (checkPassword()) {
    sl.lastOkMs = now;
    sl.fails = 0;
    return true;
  }
  // O 1o pedido (sem Authorization) e so o desafio do navegador: nao conta.
  if (server.hasHeader("Authorization")) noteAuthFailure(sl, now);
  server.requestAuthentication(DIGEST_AUTH, kRealm);
  return false;
}

// Escritas exigem um header que o navegador so manda cross-origin apos um
// preflight CORS, que este servidor nunca aprova.
bool authorizedWrite() {
  if (!authorized()) return false;
  if (server.header(kCsrfHeader) == "1") return true;
  sendError(403, "header X-Requested-With ausente");
  return false;
}

bool readBody(JsonDocument &doc) {
  if (!server.hasArg("plain") || deserializeJson(doc, server.arg("plain")) ||
      !doc.is<JsonObject>()) {
    sendError(400, "corpo JSON invalido");
    return false;
  }
  return true;
}

// Mudancas que podem cortar o acesso remoto (D12).
bool changesNetwork(const Settings &a, const Settings &b) {
  return a.wifiSsid != b.wifiSsid || a.wifiPass != b.wifiPass || a.wgEnabled != b.wgEnabled ||
         a.wgAddress != b.wgAddress || a.wgPeerPublicKey != b.wgPeerPublicKey ||
         a.wgPresharedKey != b.wgPresharedKey || a.wgEndpoint != b.wgEndpoint ||
         a.wgPort != b.wgPort || a.wgKeepalive != b.wgKeepalive || a.dnsServer != b.dnsServer ||
         a.allowRemoteNetChanges != b.allowRemoteNetChanges;
}

/* ---------------- rotas ---------------- */

void handleRoot() {
  if (!authorized()) return;  // authorized() ja mandou os headers de seguranca
  server.send_P(200, "text/html; charset=utf-8", kWebPage);
}

void handleStatus() {
  if (!authorized()) return;
  JsonDocument doc;
  doc["fw"] = FW_VERSION;
  doc["hostname"] = cfg.hostname;
  doc["uptimeS"] = millis() / 1000;
  doc["heap"] = ESP.getFreeHeap();
  doc["maxBlock"] = ESP.getMaxFreeBlockSize();
  doc["clockOk"] = time_sync::valid();
  doc["clientViaTunnel"] = fromTunnel();
  doc["allowRemoteNetChanges"] = cfg.allowRemoteNetChanges;
  doc["otaArmedS"] = ota::armedRemainingS();
  wifi_manager::toJson(doc["wifi"].to<JsonObject>());
  wg_tunnel::toJson(doc["wg"].to<JsonObject>());
  mqtt_publisher::toJson(doc["mqtt"].to<JsonObject>());
  mqtt_bridge::toJson(doc["bridge"].to<JsonObject>());
  sendJson(200, doc);
}

void handleGetSettings() {
  if (!authorized()) return;
  JsonDocument doc;
  settings::toJson(cfg, doc.to<JsonObject>());
  sendJson(200, doc);
}

void handleSaveSettings() {
  if (!authorizedWrite()) return;
  JsonDocument body;
  if (!readBody(body)) return;
  Settings next;
  String err;
  if (!settings::fromJson(body.as<JsonObjectConst>(), cfg, next, err)) {
    sendError(400, err.c_str());
    return;
  }
  if (fromTunnel() && !cfg.allowRemoteNetChanges && changesNetwork(cfg, next)) {
    sendError(403, "acao bloqueada via tunel");
    return;
  }
  if (!settings::save(next)) {
    sendError(500, "falha ao gravar");
    return;
  }
  // Troca do topico base: apaga availability/state retidos do antigo.
  if (next.mqttBaseTopic != cfg.mqttBaseTopic) mqtt_publisher::clearNodeTopics(cfg.mqttBaseTopic);
  Serial.println(F("[web] settings salvos; reiniciando"));
  sendOk();
  scheduleRestart();
}

void handleRestart() {
  if (!authorizedWrite()) return;
  sendOk();
  scheduleRestart();
}

void handleFactoryReset() {
  if (!authorizedWrite()) return;
  if (fromTunnel() && !cfg.allowRemoteNetChanges) {
    sendError(403, "acao bloqueada via tunel");
    return;
  }
  mqtt_publisher::clearDiscovery();  // sem isso ficam entidades fantasma no HA
  settings::factoryReset();
  Serial.println(F("[web] factory reset; reiniciando"));
  sendOk();
  scheduleRestart();
}

/* ---------------- firmware (upload do .bin) ---------------- */

// O corpo chega em pedacos antes do handler final: Host, heap, bloqueio,
// senha e CSRF sao checados no 1o pedaco. Negado => a conexao e fechada ali
// (o core para de ler o corpo), e nada e gravado.
bool uploadAllowed = false;
bool uploadEnded = false;  // Update.end(true) ok (isFinished() e true em repouso)
bool udpStopped = false;   // WiFiUDP::stopAll derrubou WG/NTP/mDNS: so com restart
String uploadError;

void resetUpload() {
  uploadAllowed = false;
  uploadEnded = false;
  uploadError = "";
}

void handleFirmwareChunk() {
  HTTPUpload &up = server.upload();
  switch (up.status) {
    case UPLOAD_FILE_START: {
      resetUpload();
      const uint32_t now = millis();
      AuthSlot &sl = slotFor(toHost(server.client().remoteIP()), now);
      uploadAllowed = hostOk() && heapOk() && !lockedOut(sl, now) && !cfg.adminPass.isEmpty() &&
                      server.header(kCsrfHeader) == "1" && checkPassword();
      if (!uploadAllowed) {
        server.client().stop();
        return;
      }
      if (Update.isRunning()) Update.end(false);  // sobra de um upload anterior
      Serial.printf("[web] firmware: recebendo %s\n", up.filename.c_str());
      WiFiUDP::stopAll();
      udpStopped = true;
      const uint32_t maxSketch = (ESP.getFreeSketchSpace() - 0x1000) & 0xFFFFF000;
      if (!Update.begin(maxSketch)) uploadError = Update.getErrorString();
      break;
    }
    case UPLOAD_FILE_WRITE:
      if (uploadAllowed && uploadError.isEmpty() &&
          Update.write(up.buf, up.currentSize) != up.currentSize)
        uploadError = Update.getErrorString();  // inclui .bin sem o magic do ESP8266
      break;
    case UPLOAD_FILE_END:
      if (!uploadAllowed || !uploadError.isEmpty()) break;
      if (up.totalSize < kMinFirmwareBytes) {
        uploadError = "imagem pequena demais";
        Update.end(false);
      } else if (Update.end(true)) {
        uploadEnded = true;
      } else {
        uploadError = Update.getErrorString();
      }
      break;
    default:  // UPLOAD_FILE_ABORTED
      uploadError = "upload interrompido";
      if (Update.isRunning()) Update.end(false);
      // Os sockets UDP (tunel, NTP, mDNS) ja cairam: sem restart o ESP ficaria
      // sem acesso remoto ate alguem desligar da tomada.
      if (udpStopped) scheduleRestart();
      break;
  }
  yield();
}

void handleFirmwareDone() {
  if (!authorizedWrite()) {
    if (udpStopped) scheduleRestart();
    resetUpload();
    return;
  }
  const bool ok = uploadAllowed && uploadEnded && uploadError.isEmpty();
  if (!ok) {
    if (Update.isRunning()) Update.end(false);  // descarta; o firmware atual segue
    const String msg =
        "firmware recusado: " + (uploadError.isEmpty() ? String("incompleto") : uploadError);
    sendError(400, msg.c_str());
  } else {
    Serial.println(F("[web] firmware gravado; reiniciando"));
    sendOk();
  }
  // Com ou sem sucesso, depois do stopAll so um restart traz o tunel de volta.
  if (ok || udpStopped) scheduleRestart();
  resetUpload();
}

/* ---------------- OTA sob demanda e senha do AP ---------------- */

// ArduinoOTA (8266) nao tem bloqueio nem CSRF: fica desligado ate um admin
// local pedir, e so por 10 min. Pelo tunel o espota nem funciona (D13).
void handleOtaArm() {
  if (!authorizedWrite()) return;
  if (fromTunnel()) {
    sendError(403, "acao bloqueada via tunel");
    return;
  }
  ota::arm(kOtaArmMs);
  sendOk();
}

// A senha do AP de resgate so sai inteira por POST (CSRF), e nunca pelo tunel.
void handleApPass() {
  if (!authorizedWrite()) return;
  if (fromTunnel()) {
    sendError(403, "acao bloqueada via tunel");
    return;
  }
  JsonDocument doc;
  doc["ok"] = true;
  doc["apPass"] = cfg.apPass;
  sendJson(200, doc);
}

}  // namespace

void begin(const Settings &s) {
  cfg = s;
  server.collectHeaders(kCsrfHeader, "Authorization");  // core 3.x: variadico
  server.on("/", HTTP_GET, handleRoot);
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/settings", HTTP_GET, handleGetSettings);
  server.on("/api/settings", HTTP_POST, handleSaveSettings);
  server.on("/api/restart", HTTP_POST, handleRestart);
  server.on("/api/factory-reset", HTTP_POST, handleFactoryReset);
  server.on("/api/firmware", HTTP_POST, handleFirmwareDone, handleFirmwareChunk);
  server.on("/api/ota-arm", HTTP_POST, handleOtaArm);
  server.on("/api/ap-pass", HTTP_POST, handleApPass);
  server.onNotFound([] {
    securityHeaders();
    server.send(404, "text/plain", "nao encontrado");
  });
  server.begin();
  Serial.println(F("[web] pagina em http://<ip>/ (usuario admin)"));
}

void loop() {
  server.handleClient();
  if (restartAtMs != 0 && static_cast<int32_t>(millis() - restartAtMs) >= 0) ESP.restart();
}

}  // namespace web_api
