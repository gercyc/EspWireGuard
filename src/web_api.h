/* ==== web_api.h — pagina e API REST (porta 80) ====
 *
 * Acesso: pela LAN do ESP, pelo AP de resgate (192.168.4.1) e, pelo tunel,
 * pelos admins do NetBird (chegam como 10.99.0.1, por causa do masquerade).
 *
 * Protecoes (plano, D12/D17):
 *  - Digest auth (usuario "admin", senha adminPass, que nunca e vazia);
 *  - 10 falhas de senha em 60 s => 429 por 30 s;
 *  - escritas exigem o header X-Requested-With: 1 (anti-CSRF);
 *  - Host precisa ser o IP do STA, o IP do tunel, o hostname ou o IP do AP
 *    (anti DNS-rebinding);
 *  - vindo do tunel: nada de mudar Wi-Fi/WG/DNS nem factory reset, salvo
 *    allowRemoteNetChanges (que tambem nao pode ser ligado pelo tunel);
 *  - heap: maxFreeBlock < 8 KB => 503;
 *  - nenhuma resposta ecoa segredos; o LittleFS NUNCA e servido (/wg_key e
 *    /settings.json tem segredos em claro).
 */
#pragma once

#include "settings_store.h"

namespace web_api {

void begin(const Settings &s);
void loop();

}  // namespace web_api
