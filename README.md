# EspWireGuard

Firmware para **ESP8266** (Wemos D1 mini) que entra na rede **NetBird** sem
rodar o cliente NetBird: o ESP fecha um túnel **WireGuard puro** até um hub
na VPS (`esp-gateway`), que é um peer NetBird dedicado e repassa o tráfego,
mas só para os destinos de uma allow-list.

Serve de base para firmwares que precisam alcançar serviços de casa a
partir de outro lugar. O que já vem pronto: telemetria MQTT com discovery do
Home Assistant, bridge MQTT da LAN para o broker, página web de configuração e
OTA.

- Hub (VPS): [`hub/`](hub/README.md): container `esp-gateway` (NetBird + WireGuard + allow-list em nftables), com os scripts de cadastro de ESPs
- Provisionar/revogar um ESP: [`docs/runbooks/provisionar-esp.md`](docs/runbooks/provisionar-esp.md)
- Brainstorm, plano, spike e aceite: [`docs/`](docs/)

## Como funciona

```
ESP8266  STA 192.168.x.y (LAN local: direto)
  wg0 10.99.0.N/24, rota PADRÃO = wg0 (full tunnel)
     │ UDP 51821
     ▼
VPS <VPS_IP> ── container esp-gateway
     ├─ wg-iot 10.99.0.1/24       servidor WireGuard dos ESPs
     ├─ wt0    <HUB_NETBIRD_IP>     peer NetBird "esp-gateway"
     └─ nftables "inet espgw"     allow-list (hoje: mosquitto, DNS 1.1.1.1, NTP Cloudflare)
                                  + admins NetBird -> página do ESP (tcp/80)
NetBird ── homeserver <BROKER_IP>:1883 (mosquitto) ── Home Assistant
```

- **Full tunnel.** O lwIP pré-compilado do ESP8266 não aceita rotas
  estáticas, então o túnel vira a rota padrão. A **subnet do Wi-Fi continua
  direta**. Todo o resto vai ao hub, que descarta o que não está na
  allow-list.
- **DNS** fixo em `1.1.1.1` com o túnel ativo (o DNS do DHCP poderia estar
  fora da subnet e seria descartado). **NTP**: `time.cloudflare.com`.
- **Chave WireGuard gerada no próprio ESP** (X25519 com o RNG de hardware).
  Só a pública sai do aparelho.

## Hardware

ESP8266EX (D1 mini, 4 MB, CH340). Layout `eagle.flash.4m1m`: 1 MB de sketch,
1 MB livre para OTA, 1 MB de LittleFS. O sketch atual tem ~480 KB.

## Gravar

```bash
cp include/secrets.example.h include/secrets.h   # Wi-Fi do 1º boot (fora do git)
pio run -e d1_mini -t upload                     # COM4
pio device monitor                               # 115200
```

No 1º boot o ESP:
- gera a chave WireGuard (`/wg_key`);
- gera a **senha da página** e a **senha do AP de resgate**, que aparecem no serial a cada boot;
- mostra a **chave pública**.

O cadastro no hub está no [runbook](docs/runbooks/provisionar-esp.md).

**Os `SEED_WG_*` do `secrets.h` são opcionais** (provisionamento de
desenvolvimento): valem só quando ainda não existe `settings.json`.

### Atualizar o firmware

- **Pela página** (LAN ou túnel): Firmware → enviar `.pio/build/d1_mini/firmware.bin`.
  Se o envio falhar no meio, a versão atual continua. Imagens com menos de 100 KB são recusadas.
- **ArduinoOTA (só na LAN):**
  1. pela página, Sistema → *Liberar ArduinoOTA (10 min)*;
  2. depois `$env:ESPWG_OTA_PASS="<senha da página>"; pio run -e d1_mini-ota -t upload`.

  O Firewall do Windows precisa liberar a porta 8267 (veja o `platformio.ini`).
  **Atenção:** o espota em modo debug imprime a senha no log.

### Testes

```bash
wsl -d Ubuntu -- bash scripts/test-native-wsl.sh   # lógica pura (validation), 15 testes
```

Este PC não tem GCC para Windows: o script usa o `g++` do WSL e o Unity que
o `pio test -e native` baixa em `.pio/libdeps/native`.

## Estados do túnel

| Estado | Significado |
|---|---|
| `DISABLED` | não provisionado, `wgEnabled=false`, ou subnet do Wi-Fi colide com `10.99.0.0/24` (até mudar de rede) |
| `WAIT_WIFI` | sem Wi-Fi |
| `WAIT_NTP` | sem relógio válido. O handshake WireGuard usa timestamp, e o hub recusa relógio errado |
| `CONNECTING` | esperando o 1º handshake (até 120 s) |
| `TUNNEL_UP` | handshake recente |
| `TUNNEL_STALE` | sem handshake: refaz o túnel a cada 30 s e **reinicia o ESP após 15 min** |

O túnel é refeito a cada reconexão do Wi-Fi. Três falhas seguidas de TCP no
MQTT com handshake velho refazem o túnel na hora (hub reiniciado). Isso é
limitado a 2 vezes sem sucesso e a 10 min de intervalo.

## Página e API

`http://<ip-do-esp>/` pela LAN, `http://10.99.0.N/` pelo NetBird (grupo
`iot-admins`) ou `http://192.168.4.1/` pelo AP de resgate. Usuário `admin`.

| Método | Rota | |
|---|---|---|
| GET | `/` | página |
| GET | `/api/status` | Wi-Fi, túnel (estado, handshake, chave pública), MQTT, heap, versão |
| GET | `/api/settings` | configuração (segredos só como `has*`; senha do AP mascarada) |
| POST | `/api/settings` | grava (JSON parcial) e reinicia |
| POST | `/api/restart`, `/api/factory-reset` | |
| POST | `/api/firmware` | upload multipart do `.bin` |
| POST | `/api/ota-arm` | libera o ArduinoOTA por 10 min (só LAN) |
| POST | `/api/ap-pass` | senha completa do AP de resgate (só LAN) |

Todas as escritas exigem o header `X-Requested-With: 1`:

```bash
curl --digest -u admin:<senha> -H 'X-Requested-With: 1' -X POST http://<ip>/api/restart
```

### Serial (115200)

O serial vale como acesso físico, que já é confiável.

| Comando | O que faz |
|---|---|
| `s` | status |
| `k` | chave pública |
| `t` | TCP até o broker e até o gateway da LAN |
| `n` | DNS de um nome sem cache |
| `w` / `W` | derruba o Wi-Fi por 20 s / 150 s (testes) |
| `j{json}` | aplica settings com a mesma validação da API, grava e reinicia |

## MQTT

O id é formado pelos 6 hex finais do MAC (ex. `730922`), e por isso continua
o mesmo se o hostname mudar.

| Tópico | |
|---|---|
| `espwg/<id>/availability` | `online` / `offline` (LWT), retain |
| `espwg/<id>/state` | `rssi, uptimeS, heap, maxBlock, wgState, wgHandshakeAgeS, wgReconnects, wgRetries, fw`, retain |
| `homeassistant/sensor/espwg_<id>/<code>/config` | discovery: RSSI, Uptime, Heap livre, Idade do handshake WG (diagnóstico) |

O "túnel ativo" é a própria availability: o estado só é publicado pelo
túnel. O factory reset apaga o discovery, e a troca do tópico base apaga os
retidos antigos.

### Bridge MQTT (LAN → broker)

Com `bridgeEnabled`, o ESP escuta em `bridgePort` (padrão 1883) e funciona
como **proxy TCP transparente**. Cada dispositivo da LAN que conecta nele
ganha uma conexão própria até o broker configurado (`mqttHost:mqttPort`),
pelo túnel, e os bytes passam sem que o ESP interprete o MQTT.

- QoS, retain, LWT e assinaturas funcionam nos dois sentidos, então os
  comandos do Home Assistant chegam aos dispositivos.
- Cada dispositivo usa **o próprio usuário e senha do broker**. O ESP não os
  vê nem os guarda.
- O hub não muda: o destino é o mesmo broker da allow-list. O broker vê todos
  os clientes vindo do IP NetBird do hub.

No dispositivo, configure como broker o IP do ESP na LAN e a porta do bridge.

| Campo | |
|---|---|
| `bridgeEnabled` | liga o bridge (exige `mqttHost`) |
| `bridgePort` | porta na LAN; não pode ser 80 (página) nem 8266 (ArduinoOTA) |
| `bridgeAllowFrom` | IP ou faixa `a.b.c.d/n` que pode conectar; vazio = toda a subnet do Wi-Fi |

Limites e comportamento:

- **3 sessões simultâneas.** Cada uma são 2 conexões TCP, e o heap é
  checado a cada aceite (bloco livre ≥ 12 KB). Acima disso a conexão é recusada
  e o cliente tenta de novo sozinho.
- Só aceita conexões que chegam pelo Wi-Fi (STA). AP de resgate e túnel ficam
  de fora.
- Sem túnel ativo, a conexão é recusada. Se o túnel cair, as sessões abertas
  são derrubadas.
- Um dispositivo que some sem fechar a conexão (desligado da tomada) libera
  a vaga em ~90 s, pelo keepalive TCP. Sessão sem tráfego nenhum por 15 min
  também é fechada.
- Uma conexão nova por volta do loop. O connect até o broker tem timeout de
  1,5 s, para não travar o túnel nem a página.
- O tráfego entre o dispositivo e o ESP passa **em claro na LAN**. A partir
  do ESP, vai cifrado pelo túnel.

O estado aparece em `/api/status` (`bridge`), na página e no comando serial `s`.

## Segurança

- **Página:**
  - Digest (Basic é recusado);
  - senha aleatória por placa e nunca vazia;
  - 10 falhas em 60 s bloqueiam **aquele IP** por 30 s;
  - escritas exigem `X-Requested-With`;
  - `Host` em allow-list (DNS rebinding);
  - `X-Frame-Options`, CSP e `no-store`.
- **Pelo túnel**, mesmo autenticado, não é possível:
  - mudar Wi-Fi, WireGuard ou DNS;
  - ligar a opção que libera essas mudanças;
  - fazer factory reset;
  - ver a senha do AP;
  - liberar o ArduinoOTA.

  Tudo isso exige `allowRemoteNetChanges`, que só pode ser ligado pela LAN.
  Um erro aí cortaria o acesso remoto.
- **Segredos:**
  - nenhuma resposta devolve PSK, senhas ou a chave privada;
  - o LittleFS nunca é servido;
  - `secrets.h` e `.netbird.env` ficam fora do git.
- **Hub:** a allow-list (`inet espgw`, hook prerouting) é a fronteira. O
  NetBird enxerga todos os ESPs como um único peer, e a policy Default
  (All→All) continua ativa.

### Limitações conhecidas

- **A chave privada fica em claro na flash.** O ESP8266 não tem flash
  encryption: quem pegar a placa extrai a chave. Ela só alcança o que está
  na allow-list do hub. Para revogar: `remove-peer.sh` (runbook).
- **O Digest do core ESP8266 3.1.2 permite replay.** O nonce é global e
  `nc`/`uri` não são checados: um header capturado **na LAN do ESP** pode
  ser reaproveitado. Trate essa LAN como semi-confiável e prefira o acesso
  pelo túnel, que é cifrado.
- **O core lê o corpo do POST antes da autenticação.** Um cliente hostil na
  LAN pode pressionar o heap ou segurar o loop por segundos (DoS, não
  invasão).
- **Só IPv4, um peer (o hub), full tunnel**, sem rotação automática de
  chave e sem OTA assinado.
- **Depois de um restart do hub**, o túnel pode parecer `TUNNEL_UP` por até
  ~1 min, até o MQTT acusar e o túnel ser refeito.

## Estrutura

```
src/
  main.cpp            setup/loop + comandos seriais
  settings_store.*    /settings.json (escrita atômica, validação, segredos write-only)
  validation.*        lógica pura (testada no host)
  wg_keys.*           par X25519 em /wg_key (nunca chamar sodium_init: aborta no ESP8266)
  wifi_manager.*      STA + AP de resgate (abre após 2 min, fecha 30 s após o STA voltar)
  time_sync.*         NTP com checagem de sanidade
  wg_tunnel.*         máquina de estados do túnel, DNS fixo
  mqtt_publisher.*    telemetria + discovery
  mqtt_bridge.*       bridge MQTT: proxy TCP da LAN até o broker, pelo túnel
  web_api.* / web_page.h   API e página (14 KB, PROGMEM)
  ota.*               ArduinoOTA sob demanda
```

Notas de implementação importantes (o porquê de cada decisão) estão no
[plano](docs/plans/20261210143143-esp8266-wireguard-netbird-plan.md), nos
registros de execução de cada fase, e em [`docs/spike-results.md`](docs/spike-results.md).
