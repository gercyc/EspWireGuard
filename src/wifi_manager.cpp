#include "wifi_manager.h"

#include <ESP8266WiFi.h>

namespace wifi_manager {
namespace {

// Maior que no TuyaEsp32Meter (20 s): uma queda curta do roteador nao deve
// abrir o AP de um device instalado longe.
constexpr uint32_t kApAfterMs = 120000;
constexpr uint32_t kApCloseAfterMs = 30000;

bool hasSsid = false;
bool apOn = false;
bool wasConnected = false;
uint32_t disconnectedSince = 0;
uint32_t connectedSince = 0;
uint32_t gen = 0;
String apName;
String apPass;

void startAp() {
  WiFi.mode(hasSsid ? WIFI_AP_STA : WIFI_AP);
  apOn = WiFi.softAP(apName.c_str(), apPass.c_str());
  if (!apOn) {
    // Fica apOn=false: o loop tenta de novo na proxima volta.
    Serial.printf("[wifi] ERRO: AP '%s' nao subiu\n", apName.c_str());
    return;
  }
  Serial.printf("[wifi] AP '%s' ativo em %s\n", apName.c_str(),
                WiFi.softAPIP().toString().c_str());
}

void stopAp() {
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  apOn = false;
  Serial.println(F("[wifi] AP desligado (STA estavel)"));
}

}  // namespace

void begin(const Settings &s) {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char suffix[5];
  snprintf(suffix, sizeof(suffix), "%02x%02x", mac[4], mac[5]);
  apName = String("EspWG-") + suffix;
  apPass = s.apPass;
  hasSsid = !s.wifiSsid.isEmpty();
  Serial.printf("[wifi] AP de resgate: '%s' senha '%s'\n", apName.c_str(), apPass.c_str());

  WiFi.persistent(false);  // credenciais ficam no settings.json, nao no SDK
  WiFi.setSleepMode(WIFI_NONE_SLEEP);
  WiFi.hostname(s.hostname);
  disconnectedSince = millis();

  if (!hasSsid) {
    Serial.println(F("[wifi] sem SSID configurado"));
    startAp();
    return;
  }
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(s.wifiSsid.c_str(), s.wifiPass.c_str());
  Serial.printf("[wifi] conectando a '%s'...\n", s.wifiSsid.c_str());
}

void loop() {
  const uint32_t now = millis();
  const bool connected = WiFi.status() == WL_CONNECTED;

  if (connected) {
    if (!wasConnected) {
      wasConnected = true;
      connectedSince = now;
      gen++;
      Serial.printf("[wifi] conectado: %s gw %s (RSSI %d, geracao %lu)\n",
                    WiFi.localIP().toString().c_str(), WiFi.gatewayIP().toString().c_str(),
                    WiFi.RSSI(), static_cast<unsigned long>(gen));
    }
    disconnectedSince = 0;
    if (apOn && now - connectedSince > kApCloseAfterMs && WiFi.softAPgetStationNum() == 0)
      stopAp();
    return;
  }

  if (wasConnected) Serial.println(F("[wifi] conexao perdida"));
  wasConnected = false;
  if (disconnectedSince == 0) disconnectedSince = now;
  if (!apOn && now - disconnectedSince > kApAfterMs) startAp();
}

void toJson(JsonObject out) {
  const bool connected = staUp();
  out["connected"] = connected;
  out["ssid"] = WiFi.SSID();
  out["ip"] = connected ? WiFi.localIP().toString() : String();
  out["gateway"] = connected ? WiFi.gatewayIP().toString() : String();
  out["rssi"] = connected ? WiFi.RSSI() : 0;
  out["generation"] = gen;
  out["apActive"] = apOn;
  out["apName"] = apName;
  out["apIp"] = apOn ? WiFi.softAPIP().toString() : String();
  out["mac"] = WiFi.macAddress();
}

bool staUp() { return WiFi.status() == WL_CONNECTED; }
IPAddress staIp() { return WiFi.localIP(); }
IPAddress staMask() { return WiFi.subnetMask(); }
uint32_t generation() { return gen; }
bool apActive() { return apOn; }

}  // namespace wifi_manager
