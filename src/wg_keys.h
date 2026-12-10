/* ==== wg_keys.h — identidade WireGuard do ESP ====
 *
 * Par X25519 gerado NO DEVICE (RNG de hardware + libsodium) e guardado em
 * /wg_key (32 bytes), separado do settings.json. So a chave PUBLICA sai daqui
 * para logs, API e pagina; a privada vai apenas para a lib WireGuard.
 *
 * NUNCA chamar sodium_init(): no ESP8266 ele aborta (randombytes_sysrandom,
 * sem /dev/urandom). O X25519 funciona sem ele. Ver docs/spike-results.md.
 */
#pragma once

#include <Arduino.h>

namespace wg_keys {

// Carrega /wg_key ou gera um par novo. Chamar com o RF ligado (WiFi.mode ja
// executado): o RNG de hardware do ESP8266 so tem entropia assim.
bool ensure();

// Base64 da privada, em buffer estatico (a lib WG guarda o ponteiro).
// Nunca logar, nunca expor pela API.
const char *privateKeyB64();

const char *publicKeyB64();

}  // namespace wg_keys
