/* ==== ota.h — ArduinoOTA (espota, porta 8266), SOB DEMANDA ====
 *
 * O ArduinoOTA nao passa por nenhum controle da pagina (sem bloqueio de
 * tentativas, sem CSRF, MD5 sem sal), entao fica DESLIGADO por padrao. Um
 * admin local libera por 10 min com POST /api/ota-arm (botao na pagina,
 * recusado pelo tunel). Senha = a da pagina (hash MD5).
 *
 * Pelo tunel o espota nem funciona (D13: o hub so deixa passar tcp/80 e o
 * masquerade impede a conexao de volta). Pelo tunel, use o upload na pagina.
 *
 *   1. pagina > Sistema > "Liberar ArduinoOTA (10 min)"
 *   2. $env:ESPWG_OTA_PASS = "<senha da pagina>"; pio run -e d1_mini-ota -t upload
 *      (o Firewall do Windows precisa liberar a host_port 8267: ver platformio.ini)
 */
#pragma once

#include "settings_store.h"

namespace ota {

void begin(const Settings &s);
void loop();
void arm(uint32_t windowMs);
uint32_t armedRemainingS();

}  // namespace ota
