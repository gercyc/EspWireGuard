/* ==== validation.h — validacoes puras (sem Arduino) ====
 *
 * Tudo aqui compila no host (pio test -e native): nada de String, nada de
 * headers do core. O codigo Arduino chama com s.c_str().
 */
#pragma once

#include <cstdint>

namespace validation {

// Chave WireGuard em base64: 44 caracteres, 32 bytes, termina em '='.
// O 43o caractere so pode ser um dos que deixam os 2 bits finais zerados.
bool isValidWgKey(const char *s);

// IPv4 estrito: 4 octetos decimais 0..255, sem zero a esquerda, sem sobra.
// out = a<<24 | b<<16 | c<<8 | d (ordem do host).
bool parseIPv4(const char *s, uint32_t &out);

bool ipInSubnet(uint32_t ip, uint32_t net, uint32_t mask);

// Segmento de topico MQTT / hostname: [A-Za-z0-9_-], 1..32.
bool isValidTopicSegment(const char *s);

// Hostname: [a-z0-9-], 1..32, sem '-' nas pontas.
bool isValidHostname(const char *s);

bool isValidPort(long p);

// Endereco do ESP no tunel: dentro de 10.99.0.0/24, de .2 a .254 (.1 e o hub).
bool isValidTunnelAddress(const char *s);

// Host para NTP / endpoint / broker: IPv4 estrito ou nome DNS
// ([A-Za-z0-9.-], 1..64, sem '.'/'-' nas pontas, sem '..').
bool isValidHost(const char *s);

// Faixa IPv4 "a.b.c.d/n" (n de 1 a 32) ou um IP sozinho (= /32). /0 e
// recusado: "qualquer um" e o campo vazio. net sai normalizado (ip & mask).
bool parseCidr(const char *s, uint32_t &net, uint32_t &mask);

// Porta do bridge MQTT: valida e sem colidir com a pagina (80) nem com o
// ArduinoOTA (8266).
bool isValidBridgePort(long p);

// Texto livre (usuario/senha): so caracteres imprimiveis ASCII, ate maxLen.
bool isPrintable(const char *s, unsigned maxLen);

}  // namespace validation
