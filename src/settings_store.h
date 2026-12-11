/* ==== settings_store.h — configuracao persistente (LittleFS) ====
 *
 * Um unico /settings.json, gravado de forma atomica (tmp + rename). A chave
 * WireGuard do ESP NAO fica aqui: ela vive em /wg_key (wg_keys.h), para um
 * settings corrompido nao destruir a identidade do device.
 *
 * Segredos (senhas, PSK) nunca saem por toJson(): so flags has*.
 */
#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

constexpr const char *kWgNetmask = "255.255.255.0";  // D4: /32 quebra TCP no ESP8266
constexpr uint8_t kSettingsSchema = 1;

struct Settings {
  String wifiSsid;
  String wifiPass;
  String hostname;     // espwg-<mac6>
  String adminPass;    // pagina + OTA; gerada no 1o boot, nunca vazia (D17)
  String apPass;       // AP de resgate; gerada no 1o boot
  String ntpServer = "time.cloudflare.com";
  String dnsServer = "1.1.1.1";  // usado com o tunel ativo (D16)

  bool wgEnabled = false;
  String wgAddress;        // 10.99.0.N
  String wgPeerPublicKey;  // publica do hub
  String wgPresharedKey;   // write-only
  String wgEndpoint;  // IP/host publico do hub (secrets.h ou pagina)
  uint16_t wgPort = 51821;
  uint16_t wgKeepalive = 25;

  String mqttHost;    // vazio = MQTT desligado
  uint16_t mqttPort = 1883;
  String mqttUser;
  String mqttPass;
  String mqttBaseTopic = "espwg";
  uint16_t telemetryIntervalS = 60;

  // Bridge MQTT (mqtt_bridge.h): porta na LAN repassada ao broker acima.
  bool bridgeEnabled = false;
  uint16_t bridgePort = 1883;
  String bridgeAllowFrom;  // CIDR/IP de origem; vazio = toda a subnet do Wi-Fi

  bool allowRemoteNetChanges = false;
};

namespace settings {

// Le /settings.json; na primeira vez aplica os seeds do secrets.h, gera as
// senhas e grava. Retorna false so se nao conseguiu gravar o arquivo novo.
bool load(Settings &out);
bool save(const Settings &s);
// Apaga settings e chave WG: o proximo boot volta aos seeds com identidade nova.
void factoryReset();

void toJson(const Settings &s, JsonObject out);
// Aplica um JSON parcial sobre `base`. Campos ausentes mantem o valor atual;
// segredos vazios mantem o atual, <campo>Clear:true apaga (exceto adminPass).
bool fromJson(JsonObjectConst in, const Settings &base, Settings &out, String &err);

// Config WG completa e valida (endereco, publica do hub, endpoint).
bool wgConfigComplete(const Settings &s);

}  // namespace settings
