# Brainstorm — EspWireGuard: ESP8266 com acesso à rede NetBird via WireGuard

Data: 2026-12-10 · Status: decisões fechadas, pronto para `/pwf-plan`

## 1. What We're Building

Um firmware novo, **EspWireGuard**, para a placa ESP8266 (Wemos D1 mini com USB-C e CH340) conectada nesta máquina. Ele abre um túnel **WireGuard puro** até um hub na VPS Linode. O hub é um **peer NetBird dedicado** e repassa o tráfego para a rede NetBird. Assim o ESP alcança o que o NetBird expõe (peers `<NETBIRD_CIDR>`, a rota `home-network` `<HOME_LAN_CIDR>` e as Networks) sem rodar o cliente NetBird. Os peers NetBird também alcançam o ESP (página web e OTA) pela subnet do túnel.

Ele tem dois papéis:
- **Base reutilizável:** túnel WireGuard configurável pela página web, persistido na flash, com AP de resgate e OTA. Serve de base para outros firmwares.
- **Sensor/bridge remoto → MQTT:** o primeiro caso de uso. Um ESP instalado fora de casa publica direto no mosquitto do homeserver (`<HOMESERVER_LAN_IP>:1883`) pelo túnel, sem depender do bridge do diamond.

O protocolo WireGuard **não** será implementado do zero. Já existe e roda em ESP8266 (`esp_wireguard`, hoje `esphome/wireguard`, derivado do `wireguard-lwip`). Implementar o cliente NetBird nativo foi avaliado e descartado (ver decisão 3).

## 2. Current State

- **Hardware detectado (esptool, COM4):** `ESP8266EX`, cristal de 26 MHz, flash de 4 MB, MAC `<ESP_MAC>`, ponte USB-serial CH340 (`VID_1A86&PID_7523`). **Não** é um ESP32-C3, como se supunha.
- **Firmware irmão:** `C:\source\gercyc\TuyaLocalConnect\TuyaEsp32Meter` (PlatformIO, Arduino, `espressif32 @ 7.0.1`). Padrões a portar, não copiar, porque as APIs do ESP32 diferem:
  - `wifi_manager.*`: STA com AP de resgate e senha aleatória por placa;
  - `settings_store.*`: Preferences/NVS, que no ESP8266 vira LittleFS ou EEPROM;
  - `web_api.*` / `web_page.h`: página self-contained, Basic Auth e header anti-CSRF `X-Requested-With`;
  - `ota.*`: ArduinoOTA e upload pela página;
  - `mqtt_publisher.*`: PubSubClient com Last Will `availability`;
  - `secrets.example.h` / `secrets.h`: gitignored, com os valores do primeiro boot.
- **NetBird (homelab):** control plane self-hosted na VPS Linode `<VPS_IP>` (`<NETBIRD_DOMAIN>`). A VPS também roda o cliente como peer `vps-exit` (`<VPS_EXIT_NETBIRD_IP>`, exit node). O `homeserver` (`<BROKER_IP>`) é o routing peer de `<HOME_LAN_CIDR>`, com IP público dinâmico e sem portas abertas. Referências: `homelab/manifests/linode-vps/netbird/README.md` e `homelab/docs/arquitetura-de-rede.md`.
- **Não há** brainstorm, plano ou código anterior para este tema. `EspWireGuard/` é uma pasta nova.

## 3. Architecture & Infrastructure

```
ESP8266 (EspWireGuard)                    VPS Linode <VPS_IP>
 wg0 10.99.0.2/32  ──WireGuard udp/51821──►  container "netbird-esp-gateway"
 AllowedIPs:                                   ├─ wg-iot  10.99.0.1/24  (WireGuard puro, hub)
   <NETBIRD_CIDR>                              ├─ wt0     <netbird-ip>  (cliente NetBird, peer "esp-gateway", grupo "iot")
   <HOME_LAN_CIDR>                            └─ ip_forward + MASQUERADE wg-iot → wt0
   10.99.0.0/24                                               │
 resto do tráfego → internet direto                           ▼
                                                rede NetBird: peers, rotas (home-network), Networks
                                                Network "esp-iot" 10.99.0.0/24 → routing peer esp-gateway (volta)
```

- **Onde a lógica vive**
  - No **ESP**: o túnel (`esp_wireguard` sobre lwIP), configuração e persistência, web, OTA e MQTT.
  - Na **VPS**: um container dedicado com o cliente NetBird (identidade própria) e o `wg-iot` no mesmo network namespace. Ele faz forward e masquerade para o `wt0`. O host `vps-exit` e o UFW/rotas do exit node não mudam.
- **Infra nova:**
  - container `netbird-esp-gateway` no compose da VPS, com `NET_ADMIN` e o módulo `wireguard` do host;
  - porta `51821/udp` liberada no UFW e no firewall da Linode;
  - peer `esp-gateway` registrado por setup key;
  - grupo `iot`;
  - Network/rota `10.99.0.0/24` com o `esp-gateway` como routing peer;
  - o `esp-gateway` incluído no grupo de distribuição da rota `home-network`;
  - manifesto novo em `homelab/manifests/linode-vps/esp-gateway/`.
- **Modelo de dados (ESP, persistido em LittleFS):**
  - Wi-Fi;
  - WireGuard: chave privada, endereço do túnel, chave pública e endpoint do hub, AllowedIPs, keepalive e PSK opcional;
  - MQTT: host, porta, usuário/senha e prefixo de tópico;
  - senha da página.
- **Segurança:**
  - As ACLs do NetBird para o grupo `iot` são mínimas: só `homeserver:1883/tcp` para começar. A volta (`10.99.0.0/24`) só é liberada para o grupo de administração.
  - A chave privada WG é gerada **no ESP** (Curve25519) e nunca sai pela API. Só a pública é exibida, para cadastro no hub.
  - O ESP8266 não tem flash encryption. Quem tiver acesso físico extrai a chave. A mitigação é revogar o peer no hub, com ACL mínima e um PSK por peer.
  - Nenhum segredo no git; os valores de primeiro boot ficam em `secrets.h` (gitignored).

## 4. Integration Impact

- **TuyaLocalConnect / TuyaEsp32Meter:** nada muda. A relação é só de reuso de padrões, e a duplicação deliberada é aceitável (ESP32 ≠ ESP8266).
- **Homelab (VPS):** adição isolada; o `vps-exit` não é tocado. Risco **baixo**:
  - a porta 51821/udp não conflita com a 51820 do NetBird;
  - o forward fica no namespace do container, não no host.
- **NetBird:**
  - Severidade **média**: o peer, o grupo, as policies e a Network são novos. Uma policy permissiva demais exporia a rede inteira a um dispositivo sem proteção física. A mitigação é começar com allow-list mínima.
  - O `esp-gateway` não pode entrar no grupo `exit-node-clients`.
- **MQTT (mosquitto do homeserver):** tópico novo (ex.: `espwg/<id>/...`). O publish é direto no `<HOMESERVER_LAN_IP>`, então o `topic` do bridge do diamond não muda.
- **Breaking changes:** nenhuma.

## 5. Key Decisions

1. ✅ DECIDED: **Hardware-alvo = ESP8266EX** que está conectado (4 MB). ESP32-C3 fica fora do escopo inicial.
2. ✅ DECIDED: **Não implementar WireGuard do zero.** Usar `esp_wireguard` (`esphome/wireguard`), que lista suporte a ESP8266.
3. ✅ DECIDED: **Não implementar o cliente NetBird nativo.** Ele exige gRPC/HTTP2 + TLS (management e signal), mensagens NaCl box, ICE/STUN, relay WebSocket/TLS e peers dinâmicos. O `NetworkMap` sozinho tem dezenas de KB, mais do que o heap livre do ESP8266 (~40 KB). Além disso, o protocolo muda entre versões (há peers em 0.77 e 0.84).
4. ✅ DECIDED: **Hub = peer NetBird dedicado em container na VPS Linode** (`esp-gateway`, grupo `iot`), com `wg-iot` e masquerade para `wt0`. Ele tem IP fixo e não exige porta aberta em casa. O ESP herda só as permissões desse peer.
5. ✅ DECIDED: **Bidirecional:** `10.99.0.0/24` publicada como Network no NetBird, para web e OTA remotos.
6. ✅ DECIDED: **Escopo funcional = base de túnel reutilizável + bridge MQTT remoto.** Gateway/NAPT para outros devices fica fora.
7. ✅ DECIDED: **Projeto em `C:\source\gercyc\EspWireGuard`**, separado do TuyaLocalConnect.
8. ~~✅ DECIDED: Split tunnel~~ → **REVISTA no `/pwf-plan` (2026-12-10): full tunnel + allow-list no hub.** O lwIP pré-compilado do ESP8266 Arduino não aceita rotas estáticas, e os AllowedIPs do `esp_wireguard` só filtram a entrada. Só a subnet do próprio túnel ou a rota padrão passam pelo WG. A LAN local continua direta, porque a subnet do STA tem prioridade sobre a rota padrão. Ver o plano.
9. ⚠️ OPEN: **Framework/stack no ESP8266.** As opções são Arduino (`espressif8266`), mais familiar e próxima do TuyaEsp32Meter, ou o ESP8266 RTOS SDK. A tendência é Arduino, mas antes é preciso confirmar que o `esp_wireguard` compila nele fora do ESPHome e qual versão/registry usar.
10. ⚠️ OPEN: **Persistência:** LittleFS (JSON) ou EEPROM emulada.
11. ⚠️ OPEN: **DNS dentro do túnel:** os nomes `*.netbird.selfhosted` só resolvem no resolver do NetBird. As opções são usar IPs, apontar o DNS para o resolver do `esp-gateway` (exposto em `10.99.0.1`) ou usar o AdGuard `<HOMESERVER_LAN_IP>`.

## 6. Open Questions

**Todas respondidas na implementação** (2026-12-10). Detalhes no plano [`docs/plans/20261210143143-esp8266-wireguard-netbird-plan.md`](../plans/20261210143143-esp8266-wireguard-netbird-plan.md) e em [`docs/spike-results.md`](../spike-results.md).

1. **`esp_wireguard` no Arduino ESP8266 / heap.** Sim: `esphome/wireguard@0.4.8` no core 3.1.2. Heap em regime com túnel, MQTT e web: ~30 KB livres. **Não chamar `sodium_init()`** (aborta).
2. **Relógio.** NTP direto antes do túnel; estado `WAIT_NTP` até o relógio passar na sanidade (data do build ≤ agora < +20 anos).
3. **MTU.** `wg-iot` com MTU 1280 + clamp de MSS no hub; OTA de 480 KB pelo túnel ok.
4. **Reconexão.** Máquina de estados (`wg_tunnel`): refaz o túnel a cada reconexão do Wi-Fi, `TUNNEL_STALE` com retentativas e reboot após 15 min, e chute pelo MQTT quando o hub reinicia.
5. **Cadastro no hub.** `add-peer.sh` / `remove-peer.sh` (PSK por peer, validação, aplicação a quente). Runbook em [`docs/runbooks/provisionar-esp.md`](../runbooks/provisionar-esp.md).
6. **Imagem do container.** `FROM netbirdio/netbird:0.84.1` + `wireguard-tools`/`nftables`/`conntrack-tools`. A identidade fica no volume e o `wg-iot` num bind mount.
7. **Primeiro payload MQTT.** Telemetria do próprio nó (RSSI, uptime, heap, estado do túnel), com discovery do HA.

**Decisões revistas durante o plano:**
- split tunnel → **full tunnel + allow-list no hub** (o lwIP do ESP8266 não aceita rotas estáticas);
- MQTT pelo IP NetBird do homeserver, sem a rota `home-network`;
- o firewall do hub saiu do iptables para **nftables no hook prerouting** (o NetBird injeta accepts em input/forward).

## 7. Next Steps

- Rodar `/pwf-plan C:\source\gercyc\EspWireGuard\docs\brainstorms\20261210141639-esp8266-wireguard-netbird-brainstorm.md`.
- **Spike primeiro, na fase 0 do plano:** um firmware mínimo com Wi-Fi + NTP + `esp_wireguard` + ping/TCP até `10.99.0.1`, medindo o heap. Ele valida as decisões 2 e 9 antes de qualquer página ou MQTT. Para testar o túnel, um `wg-iot` provisório pode subir antes do container definitivo.
- **Pré-requisitos no homelab:**
  - acesso SSH à VPS;
  - setup key do NetBird para o `esp-gateway`;
  - grupo `iot` e policies mínimas;
  - liberar 51821/udp no UFW e no firewall da Linode.
- Investigar no plano: o lado VPS (compose, namespace, iptables) também vira entrega, com manifesto em `homelab/manifests/linode-vps/esp-gateway/`.
