#include "ota.h"

#include <ArduinoOTA.h>
#include <ESP8266WiFi.h>
#include <MD5Builder.h>

#include "wifi_manager.h"

namespace ota {
namespace {

bool started = false;
uint32_t armedUntilMs = 0;  // 0 = desarmado
String hostname;
String passHash;

bool armed(uint32_t now) {
  return armedUntilMs != 0 && static_cast<int32_t>(now - armedUntilMs) < 0;
}

}  // namespace

void begin(const Settings &s) {
  hostname = s.hostname;
  MD5Builder md5;
  md5.begin();
  md5.add(s.adminPass);
  md5.calculate();
  passHash = md5.toString();  // a senha em claro nao fica guardada aqui
}

void arm(uint32_t windowMs) {
  armedUntilMs = millis() + windowMs;
  if (armedUntilMs == 0) armedUntilMs = 1;
  Serial.printf("[ota] ArduinoOTA liberado por %lu min\n",
                static_cast<unsigned long>(windowMs / 60000));
}

uint32_t armedRemainingS() {
  const uint32_t now = millis();
  return armed(now) ? (armedUntilMs - now) / 1000 : 0;
}

// O espota so e atendido dentro da janela. Fora dela o handle() nao roda:
// convites na 8266 ficam sem resposta.
void loop() {
  const uint32_t now = millis();
  if (!armed(now)) {
    if (armedUntilMs != 0) {
      armedUntilMs = 0;
      Serial.println(F("[ota] janela do ArduinoOTA encerrada"));
    }
    return;
  }
  if (!started) {
    if (!wifi_manager::staUp() && !wifi_manager::apActive()) return;
    ArduinoOTA.setHostname(hostname.c_str());
    ArduinoOTA.setPasswordHash(passHash.c_str());
    ArduinoOTA.onStart([] { Serial.println(F("[ota] recebendo firmware (espota)")); });
    ArduinoOTA.onEnd([] { Serial.println(F("[ota] concluido; reiniciando")); });
    ArduinoOTA.onError([](ota_error_t e) { Serial.printf("[ota] erro %u\n", e); });
    ArduinoOTA.begin(true);  // true = anuncia <hostname>.local via mDNS
    started = true;
    Serial.printf("[ota] ArduinoOTA na porta 8266 (%s.local)\n", hostname.c_str());
  }
  ArduinoOTA.handle();
}

}  // namespace ota
