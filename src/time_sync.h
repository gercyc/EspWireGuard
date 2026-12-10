/* ==== time_sync.h — relogio via NTP com checagem de sanidade ====
 *
 * O handshake WireGuard carrega um timestamp TAI64N, e o hub recusa um
 * handshake com timestamp menor que o ultimo que viu desse peer. Sem RTC, o
 * ESP acorda em 1970: o tunel so pode conectar depois de valid().
 *
 * valid() exige build_time <= agora < build_time + 20 anos: um NTP forjado
 * muito no futuro travaria o peer no hub ate o relogio alcancar (ou o hub
 * reiniciar). O BUILD_EPOCH vem do platformio.ini ($UNIX_TIME).
 */
#pragma once

#include <Arduino.h>

namespace time_sync {

void begin(const String &server);
bool valid();
// millis() do ultimo ajuste de relogio recebido (0 = nunca).
uint32_t syncedAtMs();

}  // namespace time_sync
