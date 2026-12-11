/* ==== mqtt_bridge.h — bridge MQTT da LAN para o broker (proxy TCP) ====
 *
 * O ESP escuta em bridgePort na LAN do Wi-Fi. Cada conexao aceita abre uma
 * conexao nova ate o broker configurado (mqttHost:mqttPort), que passa pelo
 * tunel, e os bytes sao copiados nos dois sentidos sem interpretar o MQTT.
 * Assim QoS, retain, LWT, assinaturas (comandos do HA) e a autenticacao de
 * cada dispositivo funcionam como se ele falasse direto com o broker.
 *
 * O hub nao muda: o destino e o mesmo broker da allow-list. O broker ve todos
 * os clientes vindo do IP NetBird do hub.
 *
 * Quem pode conectar: so a subnet do STA (nunca o AP de resgate nem o tunel),
 * e, se bridgeAllowFrom estiver preenchido, so essa faixa. Sem tunel ativo,
 * sem vaga ou com pouco heap a conexao e recusada na hora (o cliente MQTT
 * reconecta sozinho). Tunel caindo derruba as sessoes abertas.
 */
#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

#include "settings_store.h"

namespace mqtt_bridge {

void begin(const Settings &s);
void loop();
void toJson(JsonObject out);

}  // namespace mqtt_bridge
