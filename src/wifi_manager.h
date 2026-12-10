/* ==== wifi_manager.h — STA com AP de resgate ====
 *
 * Conecta como estacao (STA). Se ficar kApAfterMs sem STA (ou sem SSID
 * configurado), abre o AP "EspWG-xxxx" com a apPass da placa. O AP fecha
 * sozinho quando o STA esta estavel e nao ha clientes nele.
 *
 * generation() aumenta a cada nova conexao do STA (novo IP): e o sinal para
 * o tunel WireGuard refazer o connect (a lib prende o socket ao netif ativo).
 */
#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <IPAddress.h>

#include "settings_store.h"

namespace wifi_manager {

void begin(const Settings &s);
void loop();
void toJson(JsonObject out);

bool staUp();
IPAddress staIp();
IPAddress staMask();
// Muda a cada (re)conexao do STA; 0 = nunca conectou.
uint32_t generation();
bool apActive();

}  // namespace wifi_manager
