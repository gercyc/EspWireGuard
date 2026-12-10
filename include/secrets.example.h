/* ==== secrets.example.h — valores de primeiro boot ====
 *
 * Copie para include/secrets.h (fora do git) e preencha. Valem so no primeiro
 * boot (ou depois de um factory reset): depois disso as settings ficam na
 * flash e sao editadas pela pagina.
 *
 * A chave PRIVADA WireGuard do ESP nunca vai aqui: ela e gerada no proprio
 * device. Os SEED_WG_* abaixo sao a parte do hub, impressa pelo add-peer.sh
 * (hub/add-peer.sh). Deixe-os vazios para o ESP so
 * gerar e mostrar a chave publica.
 */
#pragma once

#define SEED_WIFI_SSID  ""
#define SEED_WIFI_PASS  ""

#define SEED_MQTT_HOST  ""                  // broker MQTT alcancavel pelo tunel (ex.: IP NetBird); vazio = sem MQTT
#define SEED_MQTT_PORT  1883

// Seed de desenvolvimento do WireGuard (opcional; ver add-peer.sh)
#define SEED_WG_ADDRESS   ""                // ex. "10.99.0.2"
#define SEED_WG_PEER_PUB  ""                // publica do hub (wg-iot)
#define SEED_WG_PSK       ""                // PSK deste ESP
#define SEED_WG_ENDPOINT  ""              // IP/host publico do hub (porta 51821)
