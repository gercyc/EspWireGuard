---
title: "EspWireGuard — ESP8266 com acesso à rede NetBird via hub WireGuard"
type: enhancement
status: completed
date: 2026-12-10
phased: true
---

# EspWireGuard — Plano de implementação

Brainstorm de origem: `docs/brainstorms/20261210141639-esp8266-wireguard-netbird-brainstorm.md`

## 1. Overview

**Problema.** Um ESP8266 instalado fora de casa precisa alcançar recursos da rede NetBird, a começar pelo mosquitto do homeserver. O cliente NetBird não cabe num microcontrolador: exige gRPC/TLS, signal, ICE e relay.

**O que construímos.** Duas entregas:
1. **Hub `esp-gateway`** na VPS Linode: um container que é um peer NetBird dedicado e também um servidor WireGuard puro (`wg-iot`). Ele roteia o tráfego dos ESPs para dentro do NetBird, mas só para os destinos de uma allow-list.
2. **Firmware `EspWireGuard`** (PlatformIO, Arduino, ESP8266). Ele abre o túnel WireGuard com o `esphome/wireguard`, publica telemetria MQTT pelo túnel e tem página web, OTA e AP de resgate. Serve de base para outros firmwares.

**Para quem.** O dono do homelab: ele opera o hub e instala ESPs remotos que publicam no HA.

**Hardware.** ESP8266EX com 4 MB de flash e CH340 em COM4 (Wemos D1 mini, MAC `<ESP_MAC>`).

## 2. Scope / Work Breakdown

| Grupo | Requisitos | Fase |
|---|---|---|
| Hub/NetBird | container NetBird dedicado; `wg-iot`; firewall com allow-list; Network `10.99.0.0/24`; policies; chaves (guiado) | 1 |
| Spike/Go-No-Go | lib compila no Arduino 3.1.2; full tunnel funciona; TCP até `<BROKER_IP>:1883`; heap medido | 2 |
| Base do firmware | settings em LittleFS; chave WG gerada no device; Wi-Fi + AP de resgate; NTP | 3 |
| Túnel | máquina de estados; reconexão; status | 4 |
| MQTT | telemetria + availability/LWT + discovery HA | 5 |
| Web/OTA | página + API (Digest, CSRF, Host check, rate-limit); upload OTA; ArduinoOTA só na LAN; proteção de ações remotas | 6 |
| Docs/aceite | READMEs, runbook de provisionamento/revogação, testes de aceite em hardware | 7 |

**Fora de escopo (MVP):**
- rotação de chave com auto-revert;
- OTA assinado (RSA);
- gateway/NAPT para outros devices;
- IPv6;
- ESP32-C3;
- usuário MQTT por device no mosquitto (o firmware suporta usuário/senha, mas a configuração do broker fica fora).

Esses itens ficam registrados em §8.

## 3. Proposed Solution

### 3.1 Topologia

```
ESP8266  STA 192.168.x.y (LAN local: direto)
  wg0 10.99.0.N / 255.255.255.0, rota PADRÃO = wg0 (full tunnel)
     │ UDP 51821 (socket preso ao STA)
     ▼
VPS <VPS_IP> ── container esp-gateway (netns próprio, bridge dedicada "esp-gw-net")
     ├─ wg-iot 10.99.0.1/24  :51821/udp  (kernel WG, wg-quick, MTU 1280)
     ├─ wt0    <netbird-ip>   :51822/udp  (NetBird 0.84.1, peer "esp-gateway", grupo "iot-gateway")
     ├─ chain ESPGW_FWD (só -i wg-iot): allow-list → wt0; NTP → eth0; resto DROP
     └─ MASQUERADE 10.99.0.0/24 -o wt0 (ESP aparece como esp-gateway no NetBird)
                                  -o eth0 (só NTP; o Docker mascara de novo no host)
NetBird: policy iot-gateway → homeserver tcp/1883
         Network "iot-wg" 10.99.0.0/24, routing peer esp-gateway (masquerade on)
         policy admins → iot-wg tcp/80
```

### 3.2 Decisões (consolidadas)

| # | Decisão | Origem |
|---|---|---|
| D1 | Hardware ESP8266EX; lib `esphome/wireguard @ ^0.4.8` (ex-`droscy/esp_wireguard`). Não reimplementar WG nem o cliente NetBird | brainstorm 1–3 |
| D2 | Hub = container `FROM netbirdio/netbird:0.84.1` + `wireguard-tools`, numa imagem só (sem sidecar `network_mode: service:`, que perde o netns quando o container é recriado) | pesquisa NetBird |
| D3 | **Full tunnel:** `esp_wireguard_set_default()` depois do connect. O lwIP pré-compilado não aceita rotas estáticas, e os AllowedIPs da lib só filtram a entrada. A subnet do STA continua direta | usuário, 2026-12-10 (revê o brainstorm 8) |
| D4 | Endereço do ESP `10.99.0.N` com **máscara /24** (com /32 o TCP quebra no ESP8266, esphome/issues#5786) | pesquisa lib |
| D5 | MQTT em `<BROKER_IP>:1883` (IP NetBird do homeserver). O `esp-gateway` **não** entra na rota `home-network`. **Revê o brainstorm §3/§4**, que previa a distribuição da `home-network`; o motivo é o menor privilégio | pesquisa NetBird + segurança |
| D6 | Firewall do hub, com regras idempotentes (`iptables -C || -I`) e modo `ensure` reaplicado depois que o NetBird conecta. A policy global do FORWARD não muda (não atropela as chains do NetBird). Duas chains: **`ESPGW_FWD`** (`-i wg-iot`): allow-list do `allowlist.txt` via `wt0`, NTP e DNS fixo via `eth0`, `wg-iot → wg-iot` DROP, resto DROP. **`ESPGW_IN`** (`-o wg-iot`): só ESTABLISHED/RELATED e `-i wt0 tcp/80`, resto DROP. INPUT de `wg-iot`: só ICMP | segurança C1 + revisão |
| D16 | **DNS no full tunnel:** com o túnel ativo, o ESP fixa o DNS em `dnsServer` (default `1.1.1.1`, via `dns_setserver`), e o hub libera `udp/tcp 53` só para esse IP via `eth0`. Com o túnel fora, volta o DNS do DHCP. Motivo: o DNS do DHCP pode estar fora da subnet do STA e seria descartado no hub | revisão |
| D17 | **`adminPass` aleatória no 1º boot** (12 caracteres, mostrada no serial, como a `apPass`). Sem `adminPass` não há `wgEnabled=true` nem upload de firmware | revisão (segurança) |
| D18 | **Seed de desenvolvimento do WG** em `secrets.h` (`SEED_WG_ADDRESS`, `SEED_WG_PEER_PUB`, `SEED_WG_PSK`, `SEED_WG_ENDPOINT`), aplicado só quando `/settings.json` não existe. Permite validar as fases 4–5 antes da página. A chave **privada** nunca vai para o `secrets.h` | revisão |
| D7 | NetBird do container em `51822/udp`, publicada com o mesmo número dos dois lados | pesquisa NetBird |
| D8 | Bidirecional: Network `iot-wg` (`10.99.0.0/24`) com masquerade; o ESP vê os acessos remotos vindo de `10.99.0.1` | brainstorm 5 |
| D9 | Chave privada WG gerada **no ESP** (libsodium `crypto_scalarmult_curve25519_base` + `os_get_random` com o RF ligado), num arquivo separado `/wg_key`. Nunca sai pela API; só a pública é exposta | segurança H1/M1 |
| D10 | PSK por peer gerada no hub (`wg genpsk`), gravada no ESP como write-only | segurança M5 |
| D11 | NTP sincronizado (`time > build time`) **antes** de cada `esp_wireguard_connect` (TAI64N). O NTP inicial sai direto (o túnel ainda não existe); depois sai pelo túnel, e o hub libera `udp/123` | pesquisa lib + D3 |
| D12 | Web: **Digest auth** (usuário `admin`), header `X-Requested-With: 1` nas escritas, checagem do `Host` (anti DNS-rebinding), rate-limit de login. Vindas do túnel (`remoteIP ∈ 10.99.0.0/24`) **não** podem fazer factory reset nem mudar Wi-Fi/WG, salvo `allowRemoteNetChanges` | segurança H5/C-12 |
| D13 | OTA pelo túnel = só upload HTTP pela página. O ArduinoOTA (porta 8266) fica sempre ligado, com senha (`setPasswordHash`). Na prática ele só funciona na LAN do ESP, por causa da rede: a `ESPGW_IN` só deixa passar `tcp/80` vindo do NetBird, e o masquerade impede a conexão de volta do espota. O `onStart` do ESP8266 não expõe o IP remoto nem permite abortar, então o filtro **não** fica no firmware | segurança + revisão |
| D14 | Persistência em LittleFS: `/settings.json` (escrita atômica: tmp + rename) e `/wg_key` (32 bytes) | port map |
| D15 | Projeto em `C:\source\gercyc\EspWireGuard` (git init na fase 2); manifesto do hub em `C:\source\gercyc\homelab\manifests\linode-vps\esp-gateway\` (deploy em `/opt/esp-gateway`) | brainstorm 7 |

### 3.3 Modelo de dados do firmware

`struct Settings` (`src/settings_store.h`):

| Campo | Tipo | Default |
|---|---|---|
| `wifiSsid`, `wifiPass` | String | seed do `secrets.h` |
| `hostname` | String | `espwg-<mac6>` |
| `adminPass`, `apPass` | String | as duas aleatórias (12 caracteres) no 1º boot (D17) |
| `ntpServer` | String | `time.cloudflare.com` (o hub só libera NTP para `162.159.200.1` e `162.159.200.123`; ver o registro da fase 1) |
| `dnsServer` | String | `1.1.1.1` (usado com o túnel ativo, D16; precisa bater com o `allowlist.txt` do hub) |
| `wgEnabled` | bool | true se o seed D18 estiver completo; senão false até ser provisionado |
| `wgAddress` | String | seed `SEED_WG_ADDRESS` ou `""` (ex. `10.99.0.2`) |
| `wgNetmask` | String | `255.255.255.0` |
| `wgPeerPublicKey` | String | seed ou `""` (base64, 44 caracteres) |
| `wgPresharedKey` | String | seed ou `""` (write-only) |
| `wgEndpoint` | String | `<VPS_IP>` |
| `wgPort` | uint16 | `51821` |
| `wgKeepalive` | uint16 | `25` |
| `mqttHost` | String | `<BROKER_IP>` |
| `mqttPort` | uint16 | `1883` |
| `mqttUser`, `mqttPass` | String | `""` |
| `mqttBaseTopic` | String | `espwg` |
| `telemetryIntervalS` | uint16 | `60` |
| `allowRemoteNetChanges` | bool | `false` |
| `schemaVersion` | uint8 | `1` |

### 3.4 Chaves e segredos (o usuário é guiado na fase 1)

| Segredo | Onde nasce | Onde fica |
|---|---|---|
| Setup key NetBird | dashboard NetBird (usuário) | `.env` na VPS (`/opt/esp-gateway/.env`, 0600). Depois do registro não é mais necessária |
| Par de chaves do hub `wg-iot` | `wg genkey` dentro do container | `/opt/esp-gateway/wg-iot/wg-iot.conf` (0600, fora do git) |
| Par de chaves do ESP | gerado no ESP | `/wg_key` no LittleFS do ESP |
| PSK por peer | `wg genpsk` no hub | `wg-iot.conf` + write-only no ESP |
| Senha da página/OTA (`adminPass`) | gerada no ESP no 1º boot (D17), trocável pela página | `/settings.json` do ESP |

## 4. Technical Considerations

- **Convenções do projeto irmão** (TuyaEsp32Meter), mantidas:
  - módulos como `namespace` com funções livres e estado em namespace anônimo; constantes `kCamelCase`; membros `foo_`;
  - logs `Serial.printf("[tag] ...")`; comentários e mensagens em português sem acento no código;
  - envelope de resposta `{"ok":true}` / `{"ok":false,"error":"..."}`; `fromJson(..., String &err)`;
  - banner `/* ==== nome — propósito ==== */`; build flag `FW_VERSION`.
- **Port, não cópia:** Preferences → LittleFS; `WebServer` → `ESP8266WebServer`; `esp_random` → `os_get_random`/`ESP.random`; sem mutex/FreeRTOS (loop único); ArduinoOTA na porta 8266 com `begin(true)` para mDNS; Updater com `Update.begin((ESP.getFreeSketchSpace()-0x1000)&0xFFFFF000)` e `WiFiUDP::stopAll()`.
- **Build:**
  - `platform = espressif8266@4.2.1` (core 3.1.2), `board = d1_mini`, `board_build.filesystem = littlefs`, `board_build.ldscript = eagle.flash.4m1m.ld`, `board_build.f_cpu = 160000000L`;
  - `-DCONFIG_WIREGUARD_MAX_SRC_IPS=2`: com full tunnel só entra uma faixa extra (`0.0.0.0/0`), e o +1 é o endereço do próprio ESP;
  - `-DPIO_FRAMEWORK_ARDUINO_LWIP2_HIGHER_BANDWIDTH_LOW_FLASH` (igual ao ESPHome).
- **Lib `esp_wireguard`:**
  - `wireguard_config_t` e as strings precisam ser **estáticos** (o contexto guarda ponteiro);
  - `esp_wireguard_init` só uma vez; `connect` pode devolver `ESP_ERR_RETRY` (DNS);
  - `disconnect` sem NULL check: só depois de um connect bem-sucedido;
  - os allowed IPs são perdidos no disconnect; a lib não reconecta sozinha (o padrão do ESPHome vale aqui);
  - MTU interno 1420; o hub faz clamp de MSS e usa MTU 1280.
- **Heap:** acompanhar `ESP.getFreeHeap()` e `ESP.getMaxFreeBlockSize()`. A página é servida de PROGMEM com `send_P`. Requisições web e OTA são recusadas com `maxFreeBlock < 8192`.
- **Watchdog:** a geração de chave roda no `setup()` com `yield()`. MQTT com `setSocketTimeout(3)`. Sem `delay` longo no loop.
- **Flash:** só grava em save explícito. Nunca grava contadores.
- **Segredos:**
  - `include/secrets.h` (gitignored), com seeds de Wi-Fi/MQTT e o seed de desenvolvimento do WG (D18: endereço, pública do hub, PSK, endpoint). A chave privada do ESP nunca vai para ele;
  - nada de segredo no serial, exceto a senha do AP de resgate e a `adminPass` gerada (D17), impressas a cada boot. Quem tem o serial tem acesso físico, e com ele já extrairia a flash;
  - `homelab` versiona só templates (`*.example`); `.env` e `wg-iot.conf` ficam só na VPS.
- **Hub:**
  - `cap_add: [NET_ADMIN, SYS_ADMIN, SYS_RESOURCE]`; sem `privileged`, sem socket Docker;
  - `mem_limit: 160m` (a VPS tem ~400 MB livres);
  - portas publicadas **contornam o UFW**: o controle real é a allow-list do container mais o fato de o WG não responder a pacotes não autenticados. Conferir também o Cloud Firewall da Linode, se estiver ativo.
- **Não há `docs/solutions/`** neste projeto (novo); os aprendizados relevantes vieram do TuyaEsp32Meter e do README do NetBird no homelab.
- **Testes:** testes nativos (`pio test -e native`, Unity) para a lógica pura: validação de config, chave base64, `ipInSubnet`. A API de `validation` usa `const char*`/`std::string`, sem Arduino; os wrappers com `String` ficam no código Arduino. **Pré-requisito no Windows:** GCC do host (MSYS2/MinGW no PATH). O resto se aceita em hardware real (§5).
- **lwIP depois do `disconnect`:** a lib restaura a rota padrão no `esp_wireguard_disconnect`. O spike (T019) confirma que o STA volta a ser o default; se não voltar, o `wg_tunnel` chama `netif_set_default` no netif do STA.

## 5. Acceptance Criteria

**Hub/NetBird**
- AC1. Given o container `esp-gateway` no ar, when `netbird status` roda dentro dele, then aparece `Management: Connected`, FQDN `esp-gateway.netbird.selfhosted`, e `wg show wg-iot` lista `listening port: 51821`.
- AC2. Given um ESP com túnel ativo, when ele tenta `<HOME_ROUTER_IP>:80`, `<VPS_EXIT_NETBIRD_IP>:22`, `172.17.0.1` ou outro `10.99.0.y`, then tudo é descartado (o contador do DROP do `ESPGW_FWD` sobe), e só passam `<BROKER_IP>:1883/tcp`, `udp/123` e `53` para o `dnsServer`. Vale também depois de `docker compose restart` (as regras voltam pelo `ensure`).
- AC3. Given um peer NetBird fora do grupo admin, when ele abre `http://10.99.0.N/`, then a conexão expira. Um peer admin recebe 401 e depois 200 ao autenticar.
- AC4. Given `docker compose restart esp-gateway`, when o container volta, then o peer NetBird é o mesmo (sem peer duplicado no dashboard), o `wg-iot` volta com os mesmos peers e o ESP refaz o handshake em ≤ 4 min sem ação manual (Stale em 150 s + reconnect a cada 30 s + handshake).

**Túnel**
- AC5. Given um ESP provisionado e NTP ok, when ele dá boot, then em ≤ 30 s o `wg show wg-iot latest-handshakes` mostra a pública dele e a página mostra `TUNNEL_UP`.
- AC6. Given o NTP inalcançável, when o ESP dá boot, then nenhum handshake sai (o `tcpdump udp port 51821` no host não mostra nada) e a página mostra `WAIT_NTP`.
- AC7. Given `TUNNEL_UP`, when o AP Wi-Fi some por 60 s e volta, then o túnel volta em ≤ 90 s sem reboot, e `wgReconnects` aumenta em 1.
- AC8. Given `TUNNEL_UP`, when o ESP acessa um IP da LAN local, then o tráfego sai direto pelo Wi-Fi (não aparece no `wg-iot`).
- AC9. Given uma PSK errada no ESP, when ele tenta conectar, then o hub não registra handshake, e após 2 min em `Connecting` a página (ou o serial, antes da fase 6) mostra `TUNNEL_STALE` com o motivo "sem resposta de handshake".
- AC9b. Given um DHCP que entrega DNS fora da subnet do STA (ex. `8.8.8.8`), when o túnel está ativo e o ESP resolve `time.cloudflare.com`, then a resolução funciona pelo `dnsServer` via hub, e o re-sync de NTP acontece. A resolução continua funcionando depois de uma renovação de DHCP (lease curto no roteador de teste, ex. 5 min, e checar após 15 min) e depois de 24 h ligado.

**Provisionamento**
- AC10. Given um flash limpo, when o primeiro boot termina, then a página e o serial mostram uma chave pública base64 de 44 caracteres, e ela é a mesma depois de 3 reboots.
- AC11. Given um login válido, when todos os GET são chamados e o config é POSTado, then nenhum corpo de resposta contém a chave privada, a PSK, `mqttPass` ou `adminPass`.

**Web/Segurança**
- AC12. Given um POST sem `X-Requested-With: 1` (mesmo autenticado), when ele chega, then a resposta é 403 e nada muda.
- AC13. Given 10 senhas erradas em 60 s, when chega a 11ª tentativa, then a resposta é 429 por 30 s.
- AC14. Given uma requisição vinda de `10.99.0.0/24` com `allowRemoteNetChanges=false`, when ela pede factory reset ou mudança de Wi-Fi/WG, then a resposta é 403 com `"acao bloqueada via tunel"`.
- AC15. Given um header `Host` que não é o IP do STA, o IP do túnel nem o hostname, when uma requisição chega, then a resposta é 400.
- AC15b. Given um flash limpo, when o boot termina, then o serial mostra a `adminPass` gerada, e um GET em `/` sem credencial recebe 401 (não existe modo aberto). Given um POST com `adminPassClear:true`, when ele chega, then a resposta é 400 ("senha obrigatoria").

**MQTT**
- AC16. Given o túnel ativo, when 60 s passam, then `mosquitto_sub -h <HOMESERVER_LAN_IP> -t 'espwg/#' -v` (no homeserver) recebe `espwg/<id>/state` com `rssi`, `uptime`, `heap`, `maxBlock`, `wgState`, `wgHandshakeAge`, e `espwg/<id>/availability = online` (retain).
- AC17. Given o mosquitto parado por 5 min, when ele volta, then o ESP reconecta sem reset de watchdog (`ESP.getResetReason()` sem mudança) e o HA mostra as entidades de novo.

**OTA**
- AC18. Given só o túnel, when um `firmware.bin` válido é enviado pela página, then o ESP volta na versão nova e o túnel sobe. Se o upload cair no meio, a versão antiga segue rodando.
- AC19. Given um peer NetBird admin, when ele tenta `udp/8266` ou qualquer porta diferente de `tcp/80` em `10.99.0.N`, then o pacote é descartado na `ESPGW_IN` (o contador sobe). Given um PC na LAN do ESP, when ele roda `pio run -e d1_mini-ota -t upload` com a senha, then o upload funciona.

## 6. Implementation Plan

| Phase | Name | Depends On | Status |
|-------|------|------------|--------|
| 1 | Hub `esp-gateway` na VPS + NetBird (guiado) | None | ✅ Completed |
| 2 | Spike de firmware: túnel full + TCP até o broker (Go/No-Go) | Phase 1 | ✅ Completed (GO) |
| 3 | Base do firmware: settings, chave no device, Wi-Fi/AP, NTP | Phase 2 | ✅ Completed |
| 4 | Gerenciador do túnel (máquina de estados) | Phase 3 | ✅ Completed |
| 5 | Telemetria MQTT + discovery HA | Phase 4 | ✅ Completed |
| 6 | Página web, API e OTA | Phase 5 | ✅ Completed |
| 7 | Documentação, runbook e aceite em hardware | Phase 6 | ✅ Completed |

---

### Phase 1: Hub `esp-gateway` na VPS + NetBird

**Status**: ✅ Completed (2026-12-10)
**Objective**: Ter na VPS um container que é o peer NetBird `esp-gateway` e o servidor WireGuard `wg-iot`, com allow-list, Network e policies configuradas.
**Dependencies**: None. Acesso SSH `root@<VPS_IP>` já liberado.

> **Ordem de execução:** T001–T004 + T013 → T005 → T006 → T007 → T008 → T009 → T010 → T011 → T012 → T014.
>
> **PAUSA GUIADA (pedido do usuário):** nas tarefas T005 e T011 o executor **para e orienta o usuário passo a passo** no dashboard NetBird: o que clicar, quais valores usar e o que colar de volta. Nenhuma chave é inventada ou commitada. A setup key só vai para o `.env` na VPS, via SSH.

**Tasks**:

- [x] T001 [US1] Criar `C:\source\gercyc\homelab\manifests\linode-vps\esp-gateway\Dockerfile`
  - Antes, na VPS: `docker pull netbirdio/netbird:0.84.1 && docker inspect --format '{{json .Config.Entrypoint}} {{json .Config.Cmd}}' netbirdio/netbird:0.84.1`. Anotar o entrypoint original (`<ORIG_EP>`) e o `Cmd`.
  - `FROM netbirdio/netbird:0.84.1`
  - `RUN apk add --no-cache wireguard-tools wireguard-tools-wg-quick iproute2 bash` (o `ip` do busybox não cria interface `wireguard`)
  - `COPY esp-gw-entrypoint.sh esp-gw-firewall.sh /usr/local/bin/` + `chmod +x`
  - `ENTRYPOINT ["/usr/local/bin/esp-gw-entrypoint.sh"]` e **`CMD` igual ao `Cmd` original** (o `ENTRYPOINT` novo zera o `CMD` herdado)
- [x] T002 [US1] Criar `C:\source\gercyc\homelab\manifests\linode-vps\esp-gateway\esp-gw-entrypoint.sh`
  - `#!/bin/bash`, `set -eu`.
  - Se `/etc/wireguard/wg-iot.conf` não existir: logar `[esp-gw] wg-iot.conf ausente - rode o bootstrap (README)` e seguir **sem** `wg-iot` (o NetBird sobe para o registro).
  - Se existir: `chmod 600` no conf e `wg-quick up wg-iot`. O `PostUp` roda o `esp-gw-firewall.sh up`.
  - Antes do exec, disparar em background o re-apply:
    ```bash
    ( for i in $(seq 1 120); do ip link show wt0 >/dev/null 2>&1 && netbird status 2>/dev/null | grep -q 'Management: Connected' && break; sleep 2; done
      [ -f /etc/wireguard/wg-iot.conf ] && /usr/local/bin/esp-gw-firewall.sh ensure ) &
    ```
  - `exec <ORIG_EP> "$@"`. Sem `trap`: o `exec` o descarta, e o netns é destruído junto com o container.
- [x] T003 [US1] Criar `C:\source\gercyc\homelab\manifests\linode-vps\esp-gateway\esp-gw-firewall.sh` (modos `up` | `ensure` | `down`; chamado pelo `PostUp`/`PostDown` e pelo entrypoint)
  - Logar o backend no início, com `iptables -V` (`nf_tables` ou `legacy`). O NetBird usa o mesmo binário, e o T008 confere.
  - Helpers (copiar exatamente estes; **toda** regra passa por eles):
    ```bash
    add() { local t=filter; [ "$1" = -t ] && { t=$2; shift 2; }; local c=$1; shift
            iptables -t "$t" -C "$c" "$@" 2>/dev/null || iptables -t "$t" -A "$c" "$@"; }
    ins() { local t=filter; [ "$1" = -t ] && { t=$2; shift 2; }; local c=$1; shift
            iptables -t "$t" -C "$c" "$@" 2>/dev/null || iptables -t "$t" -I "$c" 1 "$@"; }
    del() { local t=filter; [ "$1" = -t ] && { t=$2; shift 2; }; local c=$1; shift
            while iptables -t "$t" -C "$c" "$@" 2>/dev/null; do iptables -t "$t" -D "$c" "$@"; done; }
    ```
    Uso: `add ESPGW_FWD -o wt0 ...`, `ins FORWARD -i wg-iot -j ESPGW_FWD`, `add -t nat POSTROUTING -s 10.99.0.0/24 -o wt0 -j MASQUERADE`.
  - **`up` / `ensure`** (mesmo código; o `ensure` também garante que os jumps estejam na posição 1):
    - **Chains:** `iptables -N ESPGW_FWD 2>/dev/null || true`; `iptables -N ESPGW_IN 2>/dev/null || true`. Repovoar as duas com `-F` + regras (assim o flush não duplica).
    - **Jumps:** `ins FORWARD -o wg-iot -j ESPGW_IN` e `ins FORWARD -i wg-iot -j ESPGW_FWD`. No `ensure`, se os jumps não estiverem nas posições 1–2 (`iptables -S FORWARD | sed -n 2,3p`), `del` e de novo `ins`.
    - **`ESPGW_FWD`:**
      - `-m conntrack --ctstate ESTABLISHED,RELATED -j ACCEPT`;
      - `-o wg-iot -j DROP` (ESP↔ESP);
      - para cada linha `proto ip[/mask] port` do `/etc/wireguard/allowlist.txt`: `-o wt0 -p $proto -d $ip --dport $port -j ACCEPT`;
      - para cada linha `dns <ip>`: `-o eth0 -p udp -d <ip> --dport 53 -j ACCEPT` e o mesmo com `tcp`;
      - `-o eth0 -p udp --dport 123 -j ACCEPT` (NTP);
      - `-j DROP`.
    - **`ESPGW_IN`:** `-m conntrack --ctstate ESTABLISHED,RELATED -j ACCEPT`; `-i wt0 -p tcp --dport 80 -j ACCEPT`; `-j DROP`.
    - **INPUT:** `ins INPUT -i wg-iot -j DROP` e depois `ins INPUT -i wg-iot -p icmp -j ACCEPT` (o ICMP fica acima do DROP).
    - **NAT/mangle:** `add -t nat POSTROUTING -s 10.99.0.0/24 -o wt0 -j MASQUERADE`; idem `-o eth0`; `add -t mangle FORWARD -p tcp --tcp-flags SYN,RST SYN -j TCPMSS --clamp-mss-to-pmtu`.
  - **`down`:** `del` em cada jump e em cada regra de INPUT/NAT/mangle; depois `iptables -F` e `-X` das chains `ESPGW_FWD`/`ESPGW_IN`.
  - O parser ignora linhas vazias e `#`. Uma linha inválida derruba o `up` com erro (fail-fast).
- [x] T004 [P] [US1] Criar `docker-compose.yml`, `.env.example`, `wg-iot.conf.example` e `allowlist.txt.example` em `C:\source\gercyc\homelab\manifests\linode-vps\esp-gateway\`
  - Compose:
    - serviço `esp-gateway` com `build: .`, `container_name: esp-gateway`, `hostname: esp-gateway`, `restart: unless-stopped`;
    - `cap_add: [NET_ADMIN, SYS_ADMIN, SYS_RESOURCE]`, `devices: [/dev/net/tun]`, `sysctls: [net.ipv4.ip_forward=1]`;
    - env `NB_SETUP_KEY=${NB_SETUP_KEY}`, `NB_MANAGEMENT_URL=https://<NETBIRD_DOMAIN>`, `NB_HOSTNAME=esp-gateway`, `NB_WIREGUARD_PORT=51822`, `NB_LOG_LEVEL=info`, `NB_LOG_FILE=console`;
    - `ports: ["51821:51821/udp","51822:51822/udp"]`;
    - volumes `esp_gateway_nb:/var/lib/netbird` e `./wg-iot:/etc/wireguard`;
    - `mem_limit: 160m`; rede dedicada `esp-gw-net` (bridge).
  - `.env.example`: `NB_SETUP_KEY=`.
  - `wg-iot.conf.example`:
    - `[Interface] Address = 10.99.0.1/24`, `ListenPort = 51821`, `MTU = 1280`, `PrivateKey = <wg genkey>`;
    - `PostUp = /usr/local/bin/esp-gw-firewall.sh up`, `PostDown = /usr/local/bin/esp-gw-firewall.sh down`;
    - bloco `[Peer]` comentado com `PublicKey`, `PresharedKey` e `AllowedIPs = 10.99.0.N/32`.
  - `allowlist.txt.example`: `tcp <BROKER_IP> 1883` e `dns 1.1.1.1` (precisa bater com o `dnsServer` do ESP, D16).
  - Acrescentar ao `.gitignore` do homelab: `manifests/linode-vps/esp-gateway/.env` e `manifests/linode-vps/esp-gateway/wg-iot/`.
- [x] T005 [US1] **PAUSA GUIADA: NetBird, parte 1** (dashboard `https://<NETBIRD_DOMAIN>`)
  - Orientar o usuário:
    1. Teams/Groups: criar o grupo `iot-gateway`.
    2. Setup Keys → Create: nome `esp-gateway`, **One-off** (uso 1), **não** ephemeral, expiração 1 dia, auto-assign group `iot-gateway`. Copiar a chave.
    3. Access Control → Policies: conferir se a policy **Default (All→All)** está ativa. Se estiver, ela daria ao `esp-gateway` acesso total. Combinar com o usuário: desativar a Default (e conferir se as outras policies cobrem o uso atual) ou restringir a origem para excluir `iot-gateway`. Registrar a escolha no README (T014).
  - Antes de guiar o usuário, o executor cria os diretórios: `ssh root@<VPS_IP> 'install -d -m 700 /opt/esp-gateway /opt/esp-gateway/wg-iot'`.
  - O usuário cola a setup key **direto** no `.env` da VPS: `ssh root@<VPS_IP>` → `nano /opt/esp-gateway/.env` (`NB_SETUP_KEY=...`) → `chmod 600 /opt/esp-gateway/.env`. Ela não passa pelo chat.
- [x] T006 [US1] Deploy inicial: copiar `Dockerfile`, `docker-compose.yml`, `esp-gw-entrypoint.sh`, `esp-gw-firewall.sh`, `add-peer.sh` e `remove-peer.sh` (T013) para `/opt/esp-gateway/` com `scp`; `allowlist.txt.example` vai como `/opt/esp-gateway/wg-iot/allowlist.txt`; `docker compose build && docker compose up -d`
  - Verificar:
    - `docker logs esp-gateway` sem erro;
    - `docker exec esp-gateway netbird status` com `Management: Connected` e `NetBird IP`; anotar o IP;
    - `docker exec esp-gateway wg show wt0` (kernel);
    - `docker exec esp-gateway ip link add wgtest type wireguard && docker exec esp-gateway ip link del wgtest` (prova do `iproute2` + kernel no netns).
  - Depois do registro: **remover `NB_SETUP_KEY` do `.env`** (a identidade já está no volume `esp_gateway_nb`) e recriar com `docker compose up -d`, para a chave sumir do `docker inspect`. Revogar a setup key no dashboard, se ainda estiver válida.
- [x] T007 [US1] Bootstrap do `wg-iot` (na VPS, dentro do container)
  - `docker exec esp-gateway sh -c 'umask 077; wg genkey | tee /etc/wireguard/hub.key | wg pubkey > /etc/wireguard/hub.pub'`.
  - Montar `/opt/esp-gateway/wg-iot/wg-iot.conf` (0600) a partir do example, com `PrivateKey` = `hub.key`. O `allowlist.txt` já está lá (T006).
  - `docker compose restart`. Verificar com `wg show wg-iot` e `iptables -S ESPGW_FWD`.
  - Anotar a **pública do hub** (`hub.pub`): ela vai para o ESP.
- [x] T008 [US1] Verificar a coexistência com as regras do NetBird
  - `docker exec esp-gateway sh -c 'iptables -V; iptables-save; nft list ruleset 2>/dev/null | head -80'`: identificar o backend que o NetBird usa e confirmar que é o mesmo do `iptables` do script. Com `nf_tables`, um DROP em qualquer tabela vence, então a allow-list continua autoritativa. Com `legacy`, os jumps `ESPGW_*` precisam ficar na posição 1 do FORWARD, e o `ensure` cuida disso.
  - Rodar `docker compose restart`, esperar o NetBird conectar e conferir `iptables -S FORWARD | head -3` (jumps no topo) e `iptables -L ESPGW_FWD -v` (sem duplicatas).
  - Se o NetBird reinserir as próprias regras acima dos jumps algum tempo depois, transformar o job de background do T002 num re-check a cada 60 s (`while sleep 60; do esp-gw-firewall.sh ensure; done &`).
  - **Critério de saída:** o AC2 é validado no T012 (teste de fumaça) **depois** de um restart.
- [x] T009 [US1] Conferir a RAM e o `vps-exit`
  - `docker stats --no-stream esp-gateway` < 160 MB.
  - No host: `netbird status` continua `Connected` e o exit node segue funcionando, ou seja, o `ufw status` não mudou.
- [x] T010 [US1] Conferir o firewall da Linode (Cloud Firewall)
  - Se houver Cloud Firewall na Linode, liberar `51821/udp` e `51822/udp` (orientar o usuário no painel).
  - Se não houver, registrar no README que as portas publicadas pelo Docker contornam o UFW.
- [x] T011 [US1] **PAUSA GUIADA: NetBird, parte 2** (depois do T006, com o peer `esp-gateway` visível)
  1. Policy `iot-to-mqtt`: origem `iot-gateway` → destino o grupo do peer `homeserver`, TCP 1883, unidirecional.
  2. Networks → Add Network `iot-wg`, recurso `10.99.0.0/24` no grupo `iot-devices`, routing peer `esp-gateway`, masquerade **on**.
  3. Policy `admin-to-iot`: origem o grupo admin existente (confirmar o nome com o usuário) → recurso `iot-devices`, TCP 80.
  4. Confirmar que o `esp-gateway` **não** está em `exit-node-clients` nem na distribuição da `home-network`.
  - Verificação do retorno: fica para o T012 e a fase 2 (`curl -m5 http://10.99.0.N/` de um peer admin, quando houver ESP). Não usar ping: a policy só libera TCP 80, e o ICMP vindo do NetBird entra pelo `wt0`, não pelo `wg-iot`.
  - Ressalva: o mosquitto é porta publicada pelo Docker no homeserver, então confirmar que um peer fora da policy de fato não alcança `<BROKER_IP>:1883`.
- [x] T012 [US1] Teste de fumaça do hub com um peer WireGuard temporário (**depois** do T011)
  - Só do **notebook do usuário fora da LAN de casa** (ex.: hotspot do celular). Nunca do homeserver: um full tunnel nele derruba o routing peer da LAN.
  - Gerar um par descartável e cadastrá-lo com `./add-peer.sh --test smoke-test <pub> 250`.
  - Cliente com `AllowedIPs = <BROKER_IP>/32, <HOME_ROUTER_IP>/32, <VPS_EXIT_NETBIRD_IP>/32, 10.99.0.0/24, 1.1.1.1/32` (sem full tunnel; basta para testar a allow-list).
  - Validar:
    - `nc -vz <BROKER_IP> 1883` passa;
    - `curl -m5 <HOME_ROUTER_IP>` e `nc -vz -w5 <VPS_EXIT_NETBIRD_IP> 22` são bloqueados;
    - `nslookup example.com 1.1.1.1` passa;
    - os contadores de `ESPGW_FWD` sobem (AC2).
  - Repetir os mesmos testes depois de `docker compose restart` (fecha o T008).
  - No fim, `./remove-peer.sh smoke-test`.
- [x] T013 [P] [US1] Criar `C:\source\gercyc\homelab\manifests\linode-vps\esp-gateway\add-peer.sh` e `remove-peer.sh` (**escrever junto com T001–T004, antes do T006**, que faz o deploy deles; rodam **no host** da VPS, em `/opt/esp-gateway`; o host não precisa de `wireguard-tools`)
  - `#!/bin/bash`, `set -euo pipefail`, `cd "$(dirname "$0")"`, `umask 077`, lock com `flock wg-iot/.lock`.
  - `add-peer.sh [--test] <device-id> <esp-pubkey> <ip-final>`:
    - valida o `device-id` (`[a-z0-9-]{1,32}`), a pubkey (base64 de 44 caracteres terminando em `=`) e o IP: `2..249` para devices, `250..253` só com `--test` (faixa reservada para testes, registrada no README do T014); o IP precisa estar livre (`grep -q "AllowedIPs = 10.99.0.<n>/32" wg-iot/wg-iot.conf` → erro) e a pubkey não pode estar repetida;
    - `PSK=$(docker exec esp-gateway wg genpsk)`;
    - acrescenta ao `wg-iot/wg-iot.conf` (via bind mount) o bloco `# <device-id> <data>` com `[Peer]`, `PublicKey`, `PresharedKey`, `AllowedIPs = 10.99.0.<n>/32`;
    - aplica a quente: `docker exec esp-gateway bash -c 'wg syncconf wg-iot <(wg-quick strip wg-iot)'`;
    - imprime **uma vez**: o IP do ESP, a pública do hub (`docker exec esp-gateway cat /etc/wireguard/hub.pub`), a PSK, o endpoint `<VPS_IP>:51821`.
  - `remove-peer.sh <device-id>`: remove o bloco do comentário até a próxima linha vazia (`awk`, num arquivo temp + `mv`, mantendo 0600) e faz o mesmo `syncconf`.
- [x] T014 [US1] Criar `C:\source\gercyc\homelab\manifests\linode-vps\esp-gateway\README.md` e atualizar `C:\source\gercyc\homelab\docs\arquitetura-de-rede.md` (seção NetBird: novo peer `esp-gateway`, subnet `10.99.0.0/24`, portas 51821/51822)
  - Seções do README: topologia, arquivos, bootstrap, chaves (onde ficam), add/remove de peer, allow-list, a escolha sobre a policy Default (T005), armadilhas (UFW contornado, MTU 1280, backend do firewall).

**Registro de execução (2026-12-10)**. Fatos que as próximas fases usam:

| Item | Valor real |
|---|---|
| Peer NetBird | `esp-gateway` · `<HUB_NETBIRD_IP>` · grupos `All`, `iot-gateway` |
| Pública do hub (`wgPeerPublicKey` do ESP) | `zaOIfvb3TuU73RystnuJq3dgtlA7vca6n0fAKpdqQh0=` |
| Endpoint | `<VPS_IP>:51821` |
| Allow-list (`inet espgw`) | `tcp <BROKER_IP> 1883`, `dns 1.1.1.1`, `ntp 162.159.200.1`, `ntp 162.159.200.123`, 4× `admin` (IPs do `iot-admins`) |
| Grupos/policies novos | `mqtt-broker`, `iot-devices`, `iot-admins` (<admin-device-1>, <admin-device-2>, <admin-device-3>, <admin-device-4>); `iot-to-mqtt`, `admin-to-iot`; Network `iot-wg` |
| RAM do container | ~30 MiB |

Desvios em relação ao plano:
- **T001:** a imagem base já traz `bash` e `iproute2`; só o `wireguard-tools` foi adicionado. O `Cmd` original é `null`, então não havia CMD a preservar.
- **T002/T008:** o `ensure` roda **periodicamente desde o início** (`ESPGW_RECHECK_S`, 60 s), em vez de esperar um problema aparecer. Na prática o NetBird **insere** regras no topo do FORWARD ao subir, e o `ensure` as reposiciona ~2 s depois. O NetBird do container usa um **gerenciador nftables nativo** (não as chains do iptables); o teste de fumaça provou que ele não descarta o tráfego `wg-iot → wt0`.
- **T003:** novo modo `reload` (= `up`, depois de editar a allow-list). O `ensure` só reconstrói as chains se elas tiverem sumido. Durante o rebuild há uma guarda DROP temporária.
- **T005:** o usuário criou a setup key, o grupo `iot-gateway` e um access token (em `EspWireGuard/.netbird.env`, fora do git). O resto foi feito pela API. A setup key foi revogada depois do registro.
- **T005 (policy Default):** **mantida ativa.** Ela sustenta a mesh inteira. A fronteira de segurança dos ESPs é a `ESPGW_FWD`, como já estava no plano (o NetBird não distingue ESPs).
- **T010:** **existe um Cloud Firewall stateful da Linode**. As portas 51821 e 51822 udp foram liberadas pelo usuário. Antes disso, pacotes externos nem chegavam à `eth0`.
- **Revisão de segurança (depois do T012), mudança de desenho:** a allow-list saiu das chains do iptables (`ESPGW_FWD`/`ESPGW_IN`) e foi para uma **tabela nftables própria, `inet espgw`**, carregada de forma atômica com `nft -f`. Motivo: o NetBird insere ACCEPTs no topo do FORWARD do iptables a cada (re)conexão, o que abria uma janela de até 60 s em que os ESPs alcançariam a mesh inteira (com a Default ativa). Em nftables, um drop é final. Também mudou:
  - o tráfego **originado pelo ESP** é conferido a cada pacote (só as respostas usam conntrack);
  - **NTP só para `time.cloudflare.com`** (`ntp 162.159.200.1` e `ntp 162.159.200.123`), em vez de qualquer IP. **Impacto no firmware: `ntpServer` padrão = `time.cloudflare.com`** (§3.3);
  - a porta 80 dos ESPs só aceita os IPs NetBird do `iot-admins` (linhas `admin <ip>`);
  - a allow-list valida octetos e passa por `nft -c` antes de carregar;
  - se o `wg-iot` falhar, o NetBird sobe mesmo assim;
  - `add-peer`/`remove-peer` restauram o conf quando a aplicação falha e recusam `ip-final` com zero à esquerda.

  Com isso, nos ACs, onde se lê "contador do `ESPGW_FWD`/`ESPGW_IN`", leia os contadores de `nft list table inet espgw` (comentários `esp-fora-da-allowlist` e `entrada-nao-admin`). Retestado: allow-list, `netbird down/up` (a allow-list segue valendo), `ensure` recriando a tabela apagada, e handshake e MQTT externos.
- **T012:** o teste rodou em **containers descartáveis**: na VPS (rede `bridge`, porque a própria `esp-gw-net` não faz hairpin pelo DNAT) e, para o teste externo, no homeserver. Nenhum dos dois mexeu na rede dos hosts. Resultado: mosquitto aberto; roteador de casa e SSH do vps-exit e do homeserver bloqueados; DNS ok; tudo igual depois de um restart; handshake externo ok.

**After completing this phase**:
1. Validar com `docker compose config` e `bash -n` nos scripts; AC1 e AC2 (T012).
2. Commit no homelab (branch `feat/esp-gateway`): só os templates e scripts; **conferir que nenhum `.env` ou `wg-iot.conf` entrou**.
3. Marcar a Phase 1 como `✅ Completed`.

---

### Phase 2: Spike de firmware — Go/No-Go

**Status**: ✅ Completed (2026-12-10) — **GO**. Resultados: `docs/spike-results.md`
**Objective**: Provar na placa real que o `esphome/wireguard` compila no Arduino 3.1.2, que o full tunnel funciona e que um TCP até `<BROKER_IP>:1883` passa. Medir o heap.
**Dependencies**: Phase 1.

- [x] T015 [US2] Criar `C:\source\gercyc\EspWireGuard\platformio.ini`
  - `[env:d1_mini]`:
    - `platform = espressif8266@4.2.1`, `board = d1_mini`, `framework = arduino`;
    - `board_build.f_cpu = 160000000L`, `board_build.filesystem = littlefs`, `board_build.ldscript = eagle.flash.4m1m.ld`;
    - `monitor_speed = 115200`, `monitor_filters = esp8266_exception_decoder`, `upload_port = COM4`, `upload_speed = 460800`.
  - `lib_deps = esphome/wireguard@^0.4.8, bblanchon/ArduinoJson@^7.1.0, knolleary/PubSubClient@^2.8`.
  - `build_flags = -DCONFIG_WIREGUARD_MAX_SRC_IPS=2 -DPIO_FRAMEWORK_ARDUINO_LWIP2_HIGHER_BANDWIDTH_LOW_FLASH -DFW_VERSION='"0.1.0"'`.
  - `[env:native]` com `platform = native`, `test_framework = unity`, `build_src_filter = +<validation.cpp>`, `test_build_src = yes`, `build_flags = -std=gnu++17` (só os testes de lógica pura, fase 3; exige GCC do host no PATH, ver §4).
- [x] T016 [US2] Criar `C:\source\gercyc\EspWireGuard\.gitignore` (`.pio/`, `.vscode/`, `include/secrets.h`, `*.bin`) e `include/secrets.example.h`
  - `SEED_WIFI_SSID`, `SEED_WIFI_PASS`, `SEED_MQTT_HOST "<BROKER_IP>"`, `SEED_MQTT_PORT 1883`.
  - Seed de desenvolvimento do WG (D18), opcional, usado pelo spike e pelas fases 3–5: `SEED_WG_ADDRESS` (ex. `"10.99.0.2"`), `SEED_WG_PEER_PUB`, `SEED_WG_PSK`, `SEED_WG_ENDPOINT "<VPS_IP>"`. Comentário no arquivo: "a chave privada do ESP nunca vai aqui: ela é gerada no device".
  - `git init` em `C:\source\gercyc\EspWireGuard` (branch `main`).
- [x] T017 [US2] Criar `C:\source\gercyc\EspWireGuard\src\main.cpp` (spike)
  - Wi-Fi STA com seed; `configTime(0, 0, "time.cloudflare.com")`; esperar `time(nullptr) > 1700000000` (timeout 30 s).
  - Gerar ou carregar o par de chaves de 32 bytes em `/wg_key` (LittleFS): `os_get_random(sk,32)`, clamp `sk[0]&=248; sk[31]=(sk[31]&127)|64`, `crypto_scalarmult_curve25519_base(pk, sk)` (`#include <sodium.h>`), base64 com `base64::encode` do core.
  - Imprimir a **pública**.
  - Montar um `static wireguard_config_t` com os seeds `SEED_WG_*`, `netmask "255.255.255.0"`, `port 51821`, `persistent_keepalive 25`.
  - `esp_wireguard_init`, então `connect` em loop enquanto `ESP_ERR_RETRY`, então `esp_wireguard_add_allowed_ip(ctx,"0.0.0.0","0.0.0.0")`, então `esp_wireguard_set_default`, então DNS em `1.1.1.1` (`IPAddress dns(1,1,1,1); dns_setserver(0, dns)` de `lwip/dns.h`).
  - A cada 10 s, logar `[spike] up=%d heap=%u maxBlock=%u`, mais o resultado de `WiFiClient.connect("<BROKER_IP>",1883)`, de um TCP para o gateway da LAN local (prova do AC8) e de `WiFi.hostByName("time.cloudflare.com")` (prova do D16).
  - Comando serial `d`: chama `esp_wireguard_disconnect` e testa se a internet direta volta (`hostByName` com o DNS do DHCP restaurado + TCP para um IP público). Prova o comportamento do default route depois do disconnect (§4).
- [x] T018 [US2] Provisionar o ESP no hub com o `add-peer.sh` (T013), usando a pública impressa num 1º flash (com os `SEED_WG_*` vazios o spike só gera e imprime a chave). Preencher os `SEED_WG_*` do `secrets.h` com o IP, a PSK e a pública do hub; `pio run -t upload && pio device monitor`. De um peer admin: `curl -m5 http://10.99.0.N/` chega ao ESP (o spike responde `200 ok` num `WiFiServer` mínimo na porta 80), o que fecha a verificação de retorno do T011.
- [x] T019 [US2] **Gate Go/No-Go**: registrar em `C:\source\gercyc\EspWireGuard\docs\spike-results.md`:
  - Itens a medir:
    - compila? tamanho do sketch;
    - handshake (`wg show wg-iot latest-handshakes`);
    - TCP 1883 ok;
    - TCP para a LAN local ok e fora do túnel;
    - `heap` e `maxBlock` com o túnel ativo;
    - tempo do keygen;
    - DNS por `1.1.1.1` via hub;
    - internet direta de volta depois do `disconnect` (se não voltar, anotar: o T026 vai precisar de `netif_set_default`).
  - **No-Go** se não compilar, se o full tunnel quebrar a LAN local ou se o `maxBlock` ficar abaixo de 12 KB com o túnel ativo. Nesse caso, parar e voltar ao usuário com as alternativas: ESP32-C3, ou o modo DNAT em `10.99.0.x` sem full tunnel.
  - Se compilar só com ajuste de flags, registrar as flags.

**Registro de execução (2026-12-10).** Veredito **GO**; números em `docs/spike-results.md`. O que muda nas próximas fases:
- **Nunca chamar `sodium_init()`.** No ESP8266 ele aborta em `randombytes_sysrandom_buf`, sem `/dev/urandom` (crash-loop no boot). O X25519 funciona sem ele (19,5 ms). Vale para o T021.
- **T026:** a lib já restaura a rota padrão no `esp_wireguard_disconnect`, então **não** precisa de `netif_set_default`. Ela não refaz o `connect` sozinha depois de uma queda de Wi-Fi; um hub reiniciado com a sessão viva volta em ~10 s.
- **Heap com o túnel ativo: ~41,6 KB livres, maxBlock ~41 KB.** Folga para web + MQTT nas fases 5–6.
- **AC9b:** nesta rede o DHCP já entrega `1.1.1.1`. O teste do "DNS do DHCP fora da subnet" precisa de outra rede.
- **Hub (homelab):** o NetBird injeta `iifname "wt0" accept` em toda base chain input/forward, inclusive nas nossas. O filtro da `inet espgw` foi para o **prerouting** (chain `esp_pre`), onde ele não injeta nada. Nos ACs, os contadores estão em `nft list chain inet espgw esp_pre` (`esp-fora-da-allowlist`, `entrada-nao-admin`, `servicos-do-hub`, `esp<->esp`).
- **T018:** o peer `espwg-730922` está em `10.99.0.2`. Os `SEED_WG_*` do `include/secrets.h` local já estão preenchidos (com a PSK) e servem às fases 3–5.

**After completing this phase**: `pio run` ok; o gate decide se a Phase 3 começa. Marcar a fase.

---

### Phase 3: Base do firmware

**Status**: ✅ Completed (2026-12-10)
**Objective**: Estrutura definitiva: settings persistentes, identidade WG gerada no device, Wi-Fi com AP de resgate e NTP com checagem de sanidade.
**Dependencies**: Phase 2 (Go).

- [x] T020 [US3] Criar `C:\source\gercyc\EspWireGuard\src\settings_store.h/.cpp` (port de `TuyaEsp32Meter/src/settings_store.*`, com storage reescrito)
  - Campos: `struct Settings` de §3.3.
  - Namespace `settings`:
    - `bool load(Settings &out)`: lê `/settings.json`; se ausente, aplica os seeds (incluindo os `SEED_WG_*` com `__has_include`/`#ifdef`; `wgEnabled = true` só se endereço, pública e endpoint vierem preenchidos e válidos) e grava. Gera **`apPass` e `adminPass`** com `randomPass(12)` usando `ESP.random()` e o alfabeto sem ambíguos do projeto irmão. As duas aparecem no serial a cada boot: `[boot] senha da pagina (admin): ...`.
    - `bool save(const Settings &s)`: grava `/settings.tmp` e depois `LittleFS.rename`.
    - `void factoryReset()`: remove `/settings.json` e `/wg_key`.
    - `void toJson(const Settings&, JsonObject)`: secrets só como `hasWifiPass`, `hasAdminPass`, `hasMqttPass`, `hasWgPsk`; `apPass` em claro, como no irmão.
    - `bool fromJson(JsonObjectConst in, const Settings &base, Settings &out, String &err)` com `pickSecret` (vazio mantém o atual; `<campo>Clear:true` apaga). **Exceção:** `adminPassClear` é recusado (`err = "senha obrigatoria"`), e a nova `adminPass` precisa ter pelo menos 8 caracteres (D17). `dnsServer` precisa ser um IPv4 literal.
  - Validações em `src/validation.h/.cpp` (lógica pura, **sem Arduino**, testável no `native`):
    - `bool isValidWgKey(const char*)` (base64 de 44 caracteres terminando em `=`);
    - `bool parseIPv4(const char*, uint32_t&)`;
    - `bool ipInSubnet(uint32_t ip, uint32_t net, uint32_t mask)`;
    - `bool isValidTopicSegment(const char*)`;
    - no código Arduino, chamar com `s.c_str()`; nenhum `String` no header;
    - portas `1..65535`;
    - `wgAddress` obrigatoriamente dentro de `10.99.0.0/24`;
    - `wgNetmask == 255.255.255.0` (D4).
- [x] T021 [P] [US3] Criar `C:\source\gercyc\EspWireGuard\src\wg_keys.h/.cpp`
  - `namespace wg_keys`:
    - `bool ensure()`: se `/wg_key` não existir, gera como em T017 (só com o Wi-Fi/RF ligado, chamado depois do `WiFi.mode`) e grava;
    - `const char* privateKeyB64()`: buffer estático, nunca logado;
    - `String publicKeyB64()`.
  - Logar só `[keys] publica: <b64>`.
- [x] T022 [US3] Criar `C:\source\gercyc\EspWireGuard\src\wifi_manager.h/.cpp` (port de `TuyaEsp32Meter/src/wifi_manager.*`)
  - `begin(const Settings&)`, `loop()`, `toJson(JsonObject)`, `bool staUp()`, `IPAddress staIp()`, `IPAddress staMask()`, `uint32_t generation()` (aumenta a cada GOT_IP, sinal para o túnel).
  - AP `EspWG-<mac4>` com `apPass`, aberto só depois de `kApAfterMs = 120000` sem STA (grace maior que no projeto irmão, para quedas curtas). Fecha 30 s depois que o STA sobe e o AP fica sem clientes.
  - `WiFi.persistent(false)`, `WiFi.setSleepMode(WIFI_NONE_SLEEP)`, `WiFi.hostname(s.hostname)`.
  - Logar a senha do AP no boot, como no projeto irmão.
- [x] T023 [P] [US3] Criar `C:\source\gercyc\EspWireGuard\src\time_sync.h/.cpp`
  - `begin(const String& server)`: `configTime(0,0,server)`.
  - `bool valid()`: `time(nullptr) >= kBuildEpoch`, com `kBuildEpoch` vindo de `-DBUILD_EPOCH=$UNIX_TIME` no `platformio.ini` (ou fallback `1765000000`), e `< kBuildEpoch + 20 anos`.
  - `uint32_t syncedAtMs()`.
- [x] T024 [US3] Reescrever `C:\source\gercyc\EspWireGuard\src\main.cpp`
  - `setup()`: Serial, `[boot] EspWireGuard FW_VERSION`, `LittleFS.begin()` (formata se falhar), `settings::load`, `wifi_manager::begin`, `wg_keys::ensure`, `time_sync::begin`.
  - `loop()`: `wifi_manager::loop()`, `yield()`.
  - Remover o código do spike (o `WiFiServer` mínimo e o comando serial `d`). Os `SEED_WG_*` continuam valendo pelo `settings::load` (D18).
  - Comandos seriais de diagnóstico, sem segredos: `s` imprime o status (Wi-Fi, estado do túnel, heap) e `k` imprime a chave pública. Servem para validar as fases 4–5 antes da página.
- [x] T025 [P] [US3] Criar `C:\source\gercyc\EspWireGuard\test\test_validation\test_main.cpp` (Unity, env `native`)
  - Casos para `isValidWgKey`, `parseIPv4`, `ipInSubnet` (dentro/fora, bordas), `isValidTopicSegment`, todos com `const char*`.

**Registro de execução (2026-12-10).**
- **Feito e verificado na placa:**
  - boot com seeds aplicados (WG já habilitado em `10.99.0.2`);
  - mesma chave pública do spike (`RUZ+…`), então o cadastro no hub continua válido;
  - chave estável entre reboots (AC10);
  - `adminPass`/`apPass` geradas no 1º boot e **persistidas** (hash igual entre boots);
  - relógio válido em ~7 s;
  - heap livre ~47 KB (antes do túnel);
  - sketch de 333 KB, RAM estática de 31 KB.
- **Desvios:**
  - o `main` liga o RF (`WiFi.mode(WIFI_STA)`) **antes** do `settings::load`, porque as senhas também usam o RNG de hardware;
  - `wgNetmask` é constante (`kWgNetmask`), não campo, já que D4 o fixa em /24;
  - `apPass` também tem no mínimo 8 caracteres;
  - novos validadores: `isValidHostname` e `isValidTunnelAddress` (`.2`–`.254`; `.1` é o hub).
- **Testes nativos:** não há GCC no Windows. O WSL (Ubuntu) tem `g++` 13.3, mas não `python3-venv` (instalar exigiria sudo). Por isso `scripts/test-native-wsl.sh` compila com o `g++` do WSL usando o Unity que o `pio test -e native` do Windows baixa em `.pio/libdeps/native` (o build falha por falta de GCC, mas o download acontece antes). Rodar com `wsl -d Ubuntu -- bash scripts/test-native-wsl.sh`. **10/10 passam** com `-Wall -Wextra -Werror`.
- **Pendente:** o teste do AP de resgate (só depois de 2 min sem STA) passa para a fase 6. Testá-lo agora exigiria apagar a flash e perder a identidade registrada no hub; com a página, basta trocar o SSID por um inexistente.

**After completing this phase**: `pio run -e d1_mini` e `pio test -e native` passam; flash na placa: boot, chave estável após reboot (AC10), AP de resgate só depois de 2 min sem STA. Marcar a fase.

---

### Phase 4: Gerenciador do túnel

**Status**: ✅ Completed (2026-12-10)
**Objective**: Túnel robusto, com estados explícitos, reconexão após queda de Wi-Fi ou do hub e status consultável.
**Dependencies**: Phase 3.

- [x] T026 [US2] Criar `C:\source\gercyc\EspWireGuard\src\wg_tunnel.h/.cpp`
  - `enum class WgState { Disabled, WaitWifi, WaitNtp, Connecting, Up, Stale }`.
  - `namespace wg_tunnel`: `begin(const Settings&)`, `loop()`, `WgState state()`, `bool up()`, `int32_t handshakeAgeS()` (via `esp_wireguard_latest_handshake`), `uint32_t reconnects()`, `const char* lastError()`, `void toJson(JsonObject)`.
  - O `static wireguard_config_t` e as cópias estáticas das strings são preenchidos uma vez a partir de `Settings` e de `wg_keys::privateKeyB64()`.
  - `esp_wireguard_init` só uma vez, flag `inited_`.
  - Transições:
    - `Disabled` se `!wgEnabled` ou se a config está incompleta (`lastError` = "nao provisionado");
    - `WaitWifi → WaitNtp` quando `staUp()`;
    - `WaitNtp → Connecting` quando `time_sync::valid()`;
    - `Connecting`: `esp_wireguard_connect`, de novo em `ESP_ERR_RETRY` a cada 500 ms; no sucesso, `add_allowed_ip("0.0.0.0","0.0.0.0")`, `set_default`, **guardar o DNS do DHCP** em `dhcpDns_` (lido com `WiFi.dnsIP(0)` *antes* de sobrescrever; atualizado também a cada nova `wifi_manager::generation()`) e fixar o DNS em `dnsServer` (`dns_setserver(0, ...)`, D16); o estado vira `Up` quando `peer_is_up` responde;
    - `Up`: a cada 5 s, se `dns_getserver(0)` for diferente de `dnsServer` (uma renovação de DHCP sobrescreveu, já que o lwIP2 tem `LWIP_DHCP_PROVIDE_DNS_SERVERS`), guardar o valor novo em `dhcpDns_` e fixar `dnsServer` de novo;
    - `Connecting → Stale` depois de `kConnectTimeoutMs = 120000` sem handshake; `lastError` = "sem resposta de handshake" (AC9);
    - `Up → Stale` quando `handshakeAge > 150` s ou o peer cai; mesmo `lastError`;
    - `Stale`: `disconnect` (restaura o DNS com `dns_setserver(0, dhcpDns_)` e, se o T019 mostrou que precisa, `netif_set_default` no STA) e reconnect a cada `kReconnectMs = 30000`;
    - mudança de `wifi_manager::generation()`: `disconnect` (só se conectado), depois `WaitWifi`, `++reconnects`;
    - `Stale` por mais de `kRebootAfterMs = 15 min`: `ESP.restart()`, como o `reboot_timeout` do ESPHome.
  - Antes do `set_default`, conferir se a subnet do STA colide com `10.99.0.0/24`. Se colidir: `lastError` = "subnet local colide com o tunel" e `Disabled`.
- [x] T027 [US2] Integrar em `C:\source\gercyc\EspWireGuard\src\main.cpp`: `wg_tunnel::begin(s)` no `setup`, `wg_tunnel::loop()` no `loop`; log de transição `[wg] estado A -> B (motivo)`

**Registro de execução (2026-12-10).** Validado na placa, pelo serial:

| AC | Resultado |
|---|---|
| AC5 | boot → `WAIT_WIFI → WAIT_NTP → CONNECTING → TUNNEL_UP` em segundos; broker pelo túnel ~265 ms |
| AC8 | gateway da LAN direto (~4 ms) com o túnel ativo |
| AC7 | Wi-Fi fora por 20 s (comando `w`): `TUNNEL_UP → WAIT_WIFI`; na volta (geração 2), o túnel refaz o ciclo até `TUNNEL_UP`, `reconexoes 1`, broker ok |
| AC4 | hub recriado (`docker compose restart`): o ESP **nem chegou a `TUNNEL_STALE`**. O handshake novo veio pelo rekey (≤ 120 s), o MQTT voltou e ficou dentro dos 4 min |
| AC9 | PSK errada (via `j{...}`): `CONNECTING → TUNNEL_STALE` em 120 s, "sem resposta de handshake", retentativas a cada 30 s |
| AC6 | NTP inalcançável: fica em `WAIT_NTP` (depois de um restart o relógio volta ao epoch ~0), sem connect e sem handshake |
| AC9b | **não testado**: nesta rede o DHCP já entrega `1.1.1.1`. O código re-fixa o DNS a cada 5 s em `TUNNEL_UP` (ver `pinDns`) |

**Desvios e acréscimos:**
- **Colisão de subnet** (STA dentro de `10.99.0.0/24`): `DISABLED` com o erro, **só até o STA mudar de rede** (`blockedGen`), em vez de permanente.
- **Comandos seriais novos** (acesso físico = confiável):
  - `j{json}`: aplica settings parciais com a **mesma validação** do `fromJson` da API, grava e reinicia. Também serve como provisionamento sem a página;
  - `w`: derruba o Wi-Fi por 20 s (teste);
  - `t`: TCP até o broker e o gateway da LAN;
  - `n`: DNS sem cache.
- **Limitação conhecida:** depois de um restart do hub, o estado fica `TUNNEL_UP` por até ~2 min com o túnel parado, até o próximo rekey (o hub perdeu a sessão). Para um MQTT de telemetria é aceitável. Se incomodar, a fase 5 pode tratar falhas seguidas de MQTT como sinal para forçar um reconnect.
- **Armadilha de teste:** `WiFi.disconnect()` no ESP8266 **apaga o SSID** da config atual, e um `WiFi.reconnect()` depois não conecta. O comando `w` refaz `WiFi.begin(ssid, senha)`.
- **Revisão de código (aplicada e retestada):**
  - o `connect` da lib cria o netif **antes** de resolver o endpoint e registrar o peer, então o `disconnect` agora é guiado por `wgCtx.netif != nullptr`, e não por uma flag nossa. Ele também roda em toda falha de connect;
  - retorno de `add_allowed_ip`/`set_default` checado;
  - o DNS só é restaurado se o valor fixado ainda for o nosso (não pisa no DNS de uma rede nova) e trata DHCP sem DNS;
  - o reboot de 15 min conta a partir da entrada em `TUNNEL_STALE`;
  - contadores separados: `reconnects` (Wi-Fi) e `retries` (túnel em Stale);
  - backoff de 30 s em erro real (500 ms só no `RETRY`);
  - init da lib com falha é fatal na sessão;
  - `j` com buffer fixo de 512 B e timeout serial de 200 ms.
- **Regressão depois da revisão:** caminho feliz, AC7 (`reconexoes 1`), AC9 (`TUNNEL_STALE` + `tentativas 2` a cada 30 s), restauração da PSK, broker/LAN/DNS — tudo ok.
- RAM estática 38 KB (46%), sketch 387 KB (37%).

**After completing this phase**: build ok; com a placa (status pelo comando serial `s`), validar AC5, AC6 (apontar `ntpServer` para um IP inválido), AC7, AC8, AC9 (PSK errada via seed), AC9b e AC4 (com o hub). Marcar a fase.

---

### Phase 5: Telemetria MQTT + discovery HA

**Status**: ✅ Completed (2026-12-10)
**Objective**: Publicar o estado do nó pelo túnel, com availability/LWT e discovery do HA.
**Dependencies**: Phase 4.

- [x] T028 [US4] Criar `C:\source\gercyc\EspWireGuard\src\mqtt_publisher.h/.cpp` (port simplificado de `TuyaEsp32Meter/src/mqtt_publisher.*`)
  - Classe `MqttPublisher`: `begin(const Settings&)`, `loop()`, `toJson(JsonObject)`.
  - Client id `espwg-<mac6>`; `setBufferSize(1024)`, `setKeepAlive(30)`, `setSocketTimeout(3)`, `net_.setTimeout(3)`.
  - Conecta só com `wg_tunnel::up()`. Backoff exponencial de 5 s a 5 min.
  - LWT `<base>/<id>/availability` = `offline` (retain); depois do connect, `online` (retain).
  - A cada `telemetryIntervalS`: `<base>/<id>/state` (retain) com `{rssi, uptimeS, heap, maxBlock, wgState, wgHandshakeAgeS, wgReconnects, fw}`, montado com um `JsonDocument` local.
  - Discovery em `homeassistant/sensor/espwg_<id>/<code>/config` para `rssi` (dBm, signal_strength), `uptimeS` (s, duration), `heap` (B), `wgHandshakeAgeS` (s) e `binary_sensor` `wgUp` (connectivity).
    - `unique_id espwg_<id>_<code>`, `has_entity_name`, `value_template` com `.get()`, `expire_after = max(300, 3×intervalo)`.
    - `device{identifiers:[espwg_<id>], name: hostname, model:"ESP8266 D1 mini", manufacturer:"EspWireGuard"}`, `origin{name:"EspWireGuard", sw_version: FW_VERSION}`.
  - Republica o discovery a cada reconnect e quando chega `homeassistant/status = online` (subscribe).
- [x] T029 [US4] Integrar o `MqttPublisher` em `C:\source\gercyc\EspWireGuard\src\main.cpp` (instância global, `begin`/`loop`)

**Registro de execução (2026-12-10).**

| AC | Resultado |
|---|---|
| AC16 | no broker do homeserver: `espwg/730922/availability = online` e `espwg/730922/state` com `rssi, uptimeS, heap, maxBlock, wgState, wgUp, wgHandshakeAgeS, wgReconnects, wgRetries, fw`, mais as 5 configs de discovery (`homeassistant/{sensor,binary_sensor}/espwg_730922/<code>/config`), tudo retido. **Entidades no HA: conferência visual pendente com o usuário** (a consulta à API do HA foi negada pelo classificador de permissões) |
| AC17 | **adaptado**: parar o mosquitto derrubaria o HA de produção, então o broker ficou inalcançável **só para os ESPs** (linha do MQTT fora da allow-list do hub por 3 min). Backoff de 5 s até 80 s, sem reset de watchdog (reset reason inalterado), reconexão sozinha, discovery republicado |

**Desvios e acréscimos:**
- **Id dos tópicos = 6 hex finais do MAC** (`730922`), não o hostname: estável se o hostname mudar pela página (evita entidades duplicadas no HA).
- **Módulo como `namespace mqtt_publisher`** (padrão do projeto), não classe.
- O broker aceita conexão anônima (`allow_anonymous true`); usuário/senha continuam suportados.
- **Resolve a limitação da fase 4:** 3 falhas seguidas de conexão MQTT com o túnel em `TUNNEL_UP` chamam `wg_tunnel::requestReconnect()`, que refaz o túnel **de fato** (flag `forceRestart`; sem ela o `Stale` voltava na hora para `Up` porque o handshake ainda parecia recente, bug pego no teste). Com o hub reiniciado: MQTT falha ×3, túnel refeito (`tentativas 1`), MQTT de volta em menos de 1 min.
- Sem `object_id` no discovery (obsoleto no HA recente).
- **Revisão de código (aplicada e retestada):**
  - o chute no túnel só dispara em falha de TCP/timeout (`-2`/`-4`, nunca com o broker recusando), não com handshake de menos de 30 s, no máximo 2 sem um MQTT bem-sucedido, e com no mínimo 10 min entre chutes. Uma queda real do broker não derruba o túnel em loop;
  - backoff e contadores zerados quando o túnel cai (teto de 80 s);
  - `publishDiscovery` refeito se algum publish falhar;
  - JSON serializado num buffer estático de 1 KB, ids com `snprintf` (sem `String` crescendo no heap);
  - TCP com timeout de 2 s;
  - `fillRequired` revalida tópico, intervalo, hosts, portas e config WG vindos da flash;
  - **entidade `wgUp` removida** (só era publicada com o túnel ativo, então nunca ficava OFF; a availability cobre). A config retida dela é apagada no connect (`kRemovedEntities`).
- **Para a fase 6:** `mqtt_publisher::clearDiscovery()` antes do factory reset, e `clearNodeTopics(<base antiga>)` ao trocar `mqttBaseTopic`. Os dois exigem MQTT conectado e evitam entidades e tópicos fantasmas.
- Retestado: 4 entidades no broker, config do `wgUp` apagada, hub reiniciado → chute → túnel e MQTT de volta. Heap em regime ~33,7 KB livres (maxBlock ~33 KB). Sketch 400 KB (38%), RAM estática 40,6 KB.
- Testar no broker: `ssh homeserver 'docker exec mosquito-broker mosquitto_sub -h localhost -v -t "espwg/#"'` (o host não tem `mosquitto_sub`).

**After completing this phase**: build; AC16 e AC17 com `mosquitto_sub` no homeserver (`ssh homeserver`); entidades visíveis no HA. Marcar a fase.

---

### Phase 6: Página web, API e OTA

**Status**: ✅ Completed (2026-12-10)
**Objective**: Configurar e provisionar pela página (LAN e túnel) com as proteções de D12/D13, e atualizar o firmware pelo túnel.
**Dependencies**: Phase 5.

- [x] T030 [US5] Criar `C:\source\gercyc\EspWireGuard\src\web_api.h/.cpp` (port de `TuyaEsp32Meter/src/web_api.*`, sem as rotas de device)
  - `ESP8266WebServer server(80)`; `collectHeaders({"X-Requested-With","Host"})`.
  - `bool authorized()`:
    - a `adminPass` sempre existe (D17); não há modo aberto;
    - `server.authenticate("admin", pass)`, senão `requestAuthentication(DIGEST_AUTH, "EspWireGuard")`;
    - defesa extra: se por algum motivo a `adminPass` estiver vazia, `/api/firmware` e qualquer POST com `wgEnabled=true` respondem 403;
    - rate-limit: 10 falhas em 60 s → 429 por 30 s (contador em RAM).
  - `bool hostOk()`: `Host` ∈ {IP do STA, `wgAddress`, `hostname`, `hostname.local`, `192.168.4.1`}, senão 400 (AC15).
  - `bool authorizedWrite()`: `authorized()` + `X-Requested-With == "1"`, senão 403 (AC12).
  - `bool fromTunnel()`: `ipInSubnet(remoteIP, 10.99.0.0/24)`.
  - Guarda de heap: `ESP.getMaxFreeBlockSize() < 8192` → 503.
  - Rotas:
    - `GET /` (`send_P` de `kWebPage`);
    - `GET /api/status` (wifi, wg com `publicKey`, mqtt, heap, fw, `clientViaTunnel`);
    - `GET /api/settings`;
    - `POST /api/settings`: se `fromTunnel() && !allowRemoteNetChanges` e o POST muda Wi-Fi ou `wg*`, 403 `"acao bloqueada via tunel"` (AC14); salva e agenda restart em 800 ms;
    - `POST /api/restart`;
    - `POST /api/factory-reset` (bloqueado via túnel);
    - `POST /api/firmware` (multipart).
  - Respostas nunca ecoam o corpo nem segredos (AC11).
  - Factory reset: chamar `mqtt_publisher::clearDiscovery()` antes; troca de `mqttBaseTopic`: `mqtt_publisher::clearNodeTopics(<base antiga>)` antes de reiniciar (fase 5).
  - **Nunca** usar `server.serveStatic` nem expor o LittleFS: `/wg_key` é a chave privada crua, e `/settings.json`/`/settings.bad` têm senhas em claro (revisão da fase 3).
- [x] T031 [US5] Implementar o OTA HTTP em `C:\source\gercyc\EspWireGuard\src\web_api.cpp` (handlers de upload)
  - `UPLOAD_FILE_START`: checa auth, CSRF e heap; `WiFiUDP::stopAll()`; `Update.begin((ESP.getFreeSketchSpace()-0x1000)&0xFFFFF000)`; registra o erro com `Update.getErrorString()`.
  - `WRITE`: `Update.write`.
  - `END`: `Update.end(true)`.
  - `ABORTED`: `Update.end(false)`. Conferir se existe `abort()` no core 3.1.2; se não existir, usar `end(false)`.
  - Sucesso: restart agendado. AC18.
- [x] T032 [P] [US5] Criar `C:\source\gercyc\EspWireGuard\src\web_page.h` (PROGMEM, `R"HTML(...)HTML"`, mecanismo do `TuyaEsp32Meter/src/web_page.h`)
  - Seções:
    - **Status**: Wi-Fi, túnel (estado, idade do handshake, motivo), MQTT, heap;
    - **Identidade WireGuard**: chave pública com botão copiar, e o comando sugerido `add-peer.sh <hostname> <pub> <N>`;
    - **Configuração**: Wi-Fi, WG (endereço, pública do hub, PSK write-only, endpoint, porta, keepalive, enabled), MQTT, NTP, senha;
    - **Firmware** (upload);
    - **Sistema** (restart, factory reset).
  - Aviso visível quando `clientViaTunnel`: campos de rede bloqueados.
  - `api()` sempre manda `X-Requested-With: 1`; polling do status a cada 5 s.
  - Meta < 16 KB.
- [x] T033 [P] [US5] Criar `C:\source\gercyc\EspWireGuard\src\ota.h/.cpp` (port de `TuyaEsp32Meter/src/ota.*`)
  - `ArduinoOTA.setHostname(hostname)`; `setPasswordHash(md5(adminPass ou apPass))`; `begin(true)` com STA ou AP já de pé.
  - Sempre ligado e com senha. **Sem** filtro por IP no firmware: o `onStart` do ESP8266 não expõe o IP remoto nem permite abortar. O bloqueio pelo túnel vem da `ESPGW_IN` do hub (só `tcp/80`) e do masquerade (D13). Callbacks `onStart`/`onError` só logam (`[ota] ...`). AC19.
  - `[env:d1_mini-ota]` no `platformio.ini`: `upload_protocol = espota`, `upload_port` = IP da LAN, `upload_flags = --auth=${sysenv.ESPWG_OTA_PASS}`.
- [x] T034 [US5] Integrar `web_api` e `ota` em `C:\source\gercyc\EspWireGuard\src\main.cpp` e expor `wifi_manager::toJson`, `wg_tunnel::toJson` e `mqtt.toJson` no `/api/status`

**Registro de execução (2026-12-10).** Validado na placa com `curl --digest` (senha lida de arquivo temporário, nunca exibida):

| AC | Resultado |
|---|---|
| AC15b | `GET /` sem credencial → 401; com Digest → 200 (página de 13,5 KB); `adminPassClear` → 400 "senha obrigatoria" |
| AC15 | `Host: evil.example.com` → 400; `Host: espwg-730922.local` → 200 |
| AC12 | POST sem `X-Requested-With` → 403 |
| AC11 | `/api/status` + `/api/settings`: PSK e senha ausentes; só as chaves **públicas** (ESP e hub); segredos como `has*` |
| AC13 | 10 senhas erradas → a 11ª (certa) recebe 429; depois de 31 s → 200 |
| AC3 | admin pelo túnel (`http://10.99.0.2`) → 200, `clientViaTunnel: true` |
| AC14 | pelo túnel: trocar SSID, **ligar `allowRemoteNetChanges`** e factory reset → 403 "acao bloqueada via tunel" |
| AC18 | upload interrompido no meio pelo túnel → a 0.5.0 segue rodando; upload completo pelo túnel → 0.5.1 em ~10 s, túnel de volta |
| AC19 | `udp/8266` pelo túnel → descartado no hub (`entrada-nao-admin` +3). **ArduinoOTA pela LAN: autentica, mas falha em "No response from device"**: o ESP abre conexão de volta para o PC e o Firewall do Windows bloqueia. `host_port` fixado em 8267; o usuário precisa liberar essa porta (comando no `platformio.ini`). Pendente do usuário |
| Fase 3 (AP) | comando `W` (Wi-Fi fora por 150 s): **AP abre 121 s depois** da queda, o túnel volta com o AP aberto (AP+STA), **AP fecha 30 s depois** do STA estável |

**Desvios e acréscimos:**
- **`allowRemoteNetChanges` também conta como mudança de rede**: pelo túnel não dá para ligá-lo e se liberar sozinho.
- **Mudar `mqttBaseTopic` chama `clearNodeTopics(<antiga>)`; o factory reset chama `clearDiscovery()`** (fase 5).
- `collectHeaders` no core 3.x é variádico (`collectHeaders("A","B")`), não array.
- Sketch 480 KB (46%, cabe OTA); RAM estática 42,5 KB.
- **Incidente:** o espota em modo debug **imprime a senha em claro** (`'auth': ...`) no log. Aconteceu uma vez nesta sessão (só local). Recomendação ao usuário: trocar a senha da página. O aviso está no `platformio.ini`.
- Novo comando serial `W` (Wi-Fi fora por 150 s, teste do AP de resgate).
- **Revisão de segurança (4 HIGH, 4 MEDIUM): aplicado e retestado na 0.5.2 (subida pelo túnel):**
  - **só Digest:** `Authorization` que não começa com `Digest ` é recusado. Basic com a senha certa → 401;
  - **lockout por IP** (LRU de 4): um host da LAN não tranca o admin de outro IP nem o túnel (o `10.99.0.1` é um balde próprio). Um IP que autenticou nos últimos 5 min não acumula falhas (nonce velho da própria página depois do desafio de outro cliente);
  - **upload negado fecha a conexão** no 1º pedaço (corte em ~165 ms, o core para de ler); `uploadEnded` substitui `isFinished()` (que é `true` em repouso); flags zeradas a cada upload; `end(false)` se havia um pendente; imagem com menos de 100 KB é recusada; **restart em qualquer falha depois do `WiFiUDP::stopAll()`**, que derruba túnel/NTP/mDNS;
  - **ArduinoOTA sob demanda:** desligado por padrão; `POST /api/ota-arm` (CSRF, 403 pelo túnel) libera 10 min (botão na página);
  - **headers:** `X-Frame-Options: DENY`, CSP restrita, `nosniff`, `Cache-Control: no-store`;
  - **`apPass` mascarado** no GET (`apPassHint`, ex. `na…42`); a completa só por `POST /api/ap-pass` (CSRF, 403 pelo túnel).
- **Limites conhecidos (documentar no README da fase 7):**
  - o Digest do core 3.1.2 tem **nonce global, sem checagem de `nc`/`uri`**: um header capturado na LAN do ESP pode ser reaproveitado até o próximo desafio. Tratar a LAN do ESP como semi-confiável e preferir o acesso pelo túnel (cifrado pelo WireGuard e pelo NetBird);
  - o corpo de um POST "plain" é lido pelo core **antes** da autenticação (um corpo grande pressiona o heap; o `malloc` falha sem travar). Um cliente lento segura o loop único por até 5 s por leitura. Corrigir exigiria manter um fork do `ESP8266WebServer`;
  - o upload pelo túnel continua permitido mesmo com `allowRemoteNetChanges=false` (é o AC18). A flag protege contra erro operacional, não é fronteira de segurança.
- Página 14,4 KB; sketch 479 KB (46%); RAM estática 43 KB.

**After completing this phase**: build; o sketch cabe em `eagle.flash.4m1m` com folga para OTA (sketch < 50% de ~1 MB); AC11–AC15b, AC18 e AC19 na placa, pela LAN e por um peer admin via NetBird. **Pendente da fase 3:** pela página (LAN), trocar o SSID por um inexistente e confirmar que o AP `EspWG-xxxx` só abre depois de ~2 min sem STA e fecha ~30 s depois que o STA volta, sem clientes no AP. Depois restaurar o SSID. Marcar a fase.

---

### Phase 7: Documentação, runbook e aceite

**Status**: ✅ Completed (2026-12-10)
**Objective**: Deixar o sistema operável por quem não acompanhou a implementação e fechar os ACs.
**Dependencies**: Phase 6.

- [x] T035 [US6] Criar `C:\source\gercyc\EspWireGuard\README.md`
  - Seções: o que é; diagrama (§3.1); hardware; gravar (`secrets.h`, `pio run -t upload`); estados do túnel; API (tabela de rotas); MQTT (tópicos e entidades); segurança (chave em claro na flash, Digest, ações bloqueadas via túnel, ArduinoOTA só na LAN); limitações (full tunnel, IPv4, um peer, sem rotação automática).
- [x] T036 [P] [US6] Criar `C:\source\gercyc\EspWireGuard\docs\runbooks\provisionar-esp.md`
  - Passo a passo:
    1. gravar a placa;
    2. pegar a pública (serial ou página);
    3. rodar `add-peer.sh` na VPS;
    4. colar o IP, a pública do hub e a PSK na página pela LAN;
    5. conferir `TUNNEL_UP` e as entidades no HA.
  - Revogação: `remove-peer.sh` e limpeza dos retained `espwg/<id>/#`.
  - Diagnóstico de `TUNNEL_STALE`: relógio, pública, PSK, firewall da Linode, `wg show`. Recuperação de lockout TAI64N: reiniciar o hub ou trocar a chave.
- [x] T037 [US6] Rodar todos os ACs (§5) na placa e no hub e registrar resultado e evidência em `C:\source\gercyc\EspWireGuard\docs\acceptance-results.md`
- [x] T038 [US6] Atualizar `C:\source\gercyc\EspWireGuard\docs\brainstorms\20261210141639-esp8266-wireguard-netbird-brainstorm.md` §6 (perguntas respondidas, com link para o plano) e marcar este plano como `status: completed`

**Registro de execução (2026-12-10).** Feitos o README, o runbook e o `docs/acceptance-results.md`, com regressão final na 0.5.2: hub, ESP, broker e web todos ok. Pendências do usuário estão em `acceptance-results.md`:
- **AC9b** não testado (precisa de outra rede);
- conferência visual do **AC16** no HA;
- liberar a porta 8267 no Firewall do Windows para o **AC19 pela LAN**;
- trocar a senha da página.

**After completing this phase**: commits finais nos dois repositórios (EspWireGuard e homelab). Marcar a fase.

## 7. ✅ Master Checklist

### Phase 1: Hub `esp-gateway` + NetBird
- [x] T001 [US1] Dockerfile
- [x] T002 [US1] entrypoint
- [x] T003 [US1] firewall/allow-list
- [x] T004 [P] [US1] compose + examples + gitignore
- [x] T005 [US1] PAUSA: grupo, setup key, policy Default
- [x] T006 [US1] deploy + registro NetBird
- [x] T007 [US1] bootstrap das chaves do `wg-iot`
- [x] T008 [US1] coexistência com o firewall do NetBird
- [x] T009 [US1] RAM / `vps-exit` intacto
- [x] T010 [US1] Cloud Firewall da Linode
- [x] T011 [US1] PAUSA: policies + Network `iot-wg`
- [x] T012 [US1] teste de fumaça com peer temporário (fora da LAN de casa, também depois de um restart)
- [x] T013 [P] [US1] `add-peer.sh` / `remove-peer.sh` (escrito antes do T006)
- [x] T014 [US1] README do hub + arquitetura-de-rede
- [x] Validação + commit no homelab sem segredos

### Phase 2: Spike Go/No-Go
- [x] T015 [US2] `platformio.ini`
- [x] T016 [US2] `.gitignore` + `secrets.example.h` + git init
- [x] T017 [US2] `main.cpp` do spike
- [x] T018 [US2] provisionar + gravar
- [x] T019 [US2] gate + `spike-results.md`
- [x] Build passa

### Phase 3: Base do firmware
- [x] T020 [US3] `settings_store` + `validation`
- [x] T021 [P] [US3] `wg_keys`
- [x] T022 [US3] `wifi_manager`
- [x] T023 [P] [US3] `time_sync`
- [x] T024 [US3] `main.cpp`
- [x] T025 [P] [US3] testes nativos
- [x] Build + testes passam

### Phase 4: Túnel
- [x] T026 [US2] `wg_tunnel`
- [x] T027 [US2] integração
- [x] Build + AC4–AC9b

### Phase 5: MQTT
- [x] T028 [US4] `mqtt_publisher`
- [x] T029 [US4] integração
- [x] Build + AC16–AC17

### Phase 6: Web/OTA
- [x] T030 [US5] `web_api`
- [x] T031 [US5] OTA HTTP
- [x] T032 [P] [US5] `web_page.h`
- [x] T033 [P] [US5] ArduinoOTA só na LAN
- [x] T034 [US5] integração
- [x] Build + AC11–AC15b, AC18–AC19

### Phase 7: Docs/aceite
- [x] T035 [US6] README
- [x] T036 [P] [US6] runbook
- [x] T037 [US6] aceite completo
- [x] T038 [US6] fechar brainstorm/plano

## 8. Clarifications e pendências

Sem artefato de clarifications separado: as perguntas desta etapa foram respondidas no próprio chat (full tunnel, 2026-12-10).

- ✅ Resolvido (fase 1): a policy Default (All→All) foi **mantida**. A allow-list do hub é a fronteira dos ESPs (ver o README do hub).
- ✅ Resolvido (fase 1): não havia grupo admin. Foi criado `iot-admins` (<admin-device-1>, <admin-device-2>, <admin-device-3>, <admin-device-4>).
- Pendente fora do MVP: rotação de chave com auto-revert; OTA assinado (RSA, `-DSIGNING`), recomendado antes de instalar ESPs em locais sem confiança física; usuário/ACL MQTT por device no mosquitto; suporte a ESP32-C3.
