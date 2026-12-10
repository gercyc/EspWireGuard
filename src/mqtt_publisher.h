/* ==== mqtt_publisher.h — telemetria do no via MQTT (pelo tunel) ====
 *
 * Port simplificado do mqtt_publisher do TuyaEsp32Meter: um unico device (o
 * proprio ESP), estado em JSON e discovery do Home Assistant.
 *
 * Topicos (id = 6 hex finais do MAC, estavel mesmo se o hostname mudar):
 *   <base>/<id>/availability   online/offline (LWT), retain
 *   <base>/<id>/state          JSON de telemetria, retain
 *   homeassistant/sensor/espwg_<id>/<code>/config
 *   (o "tunel ativo" e a availability: estado so e publicado pelo tunel)
 *
 * So conecta com o tunel em TUNNEL_UP: o broker (IP NetBird do servidor) so e
 * alcancavel por ele. Falhas seguidas de conexao com o tunel "UP" pedem ao
 * wg_tunnel para refazer o tunel (hub reiniciado ate o proximo rekey).
 */
#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

#include "settings_store.h"

namespace mqtt_publisher {

void begin(const Settings &s);
void loop();
bool connected();
void toJson(JsonObject out);

// Apaga (retained vazio) as configs de discovery: chamar antes de factory
// reset ou de desligar o MQTT, para nao deixar entidades fantasma no HA.
bool clearDiscovery();
// Apaga availability/state retidos de um topico base antigo (troca de base).
bool clearNodeTopics(const String &base);

}  // namespace mqtt_publisher
