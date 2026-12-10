/* ==== wg_tunnel.h — tunel WireGuard ate o hub (maquina de estados) ====
 *
 * Full tunnel (D3): depois do connect o wg0 vira a rota padrao; a subnet do
 * STA continua direta. Com o tunel ativo o DNS fica fixo em dnsServer (D16),
 * porque o DNS do DHCP pode estar fora da subnet do STA e seria descartado
 * pela allow-list do hub.
 *
 *   Disabled   wgEnabled=false, config incompleta, ou subnet local colide
 *              com 10.99.0.0/24 (este ultimo so ate o STA mudar de rede)
 *   WaitWifi   sem STA
 *   WaitNtp    STA ok, relogio invalido (o handshake usa TAI64N)
 *   Connecting connect feito, esperando o 1o handshake (timeout 120 s)
 *   Up         handshake recente
 *   Stale      sem handshake: disconnect + connect a cada 30 s; reboot apos 15 min
 *
 * Notas da lib (docs/spike-results.md):
 *  - esp_wireguard_init uma vez so; a config e as strings precisam ser estaticas;
 *  - o socket UDP e preso ao netif_default no connect: so conectar com o STA
 *    como default, e refazer o connect a cada reconexao do Wi-Fi;
 *  - o disconnect restaura a rota padrao e perde os allowed IPs; ele nao
 *    checa NULL, entao so e chamado com wgCtx.netif != nullptr;
 *  - o connect cria o netif ANTES de resolver o endpoint e registrar o peer:
 *    em RETRY/erro o netif ja existe e precisa de disconnect.
 */
#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

#include "settings_store.h"

enum class WgState : uint8_t { Disabled, WaitWifi, WaitNtp, Connecting, Up, Stale };

namespace wg_tunnel {

void begin(const Settings &s);
void loop();

WgState state();
const char *stateName(WgState s);
bool up();
// Segundos desde o ultimo handshake; -1 se nunca houve.
int32_t handshakeAgeS();
// Reconexoes do Wi-Fi que obrigaram a refazer o tunel.
uint32_t reconnects();
// Tentativas de refazer o tunel em TUNNEL_STALE (sem handshake).
uint32_t retries();
const char *lastError();
// Sinal externo de que o tunel parece morto apesar do handshake recente
// (ex.: hub reiniciado ate o proximo rekey; MQTT falhando seguido). Em
// TUNNEL_UP vai para TUNNEL_STALE, que refaz o tunel na hora.
void requestReconnect(const char *reason);
void toJson(JsonObject out);

}  // namespace wg_tunnel
