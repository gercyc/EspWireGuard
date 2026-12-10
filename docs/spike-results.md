# Spike da fase 2 — resultados (Go/No-Go)

Data: 2026-12-10 · Placa: ESP8266EX (D1 mini, 4 MB, CH340, COM4), MAC `<ESP_MAC>`
Firmware: `src/main.cpp` (spike, descartado na fase 3) · Hub: `esp-gateway` na VPS Linode

## Veredito: **GO**

Todos os critérios de No-Go ficaram longe do limite: compila, o full tunnel não quebra a LAN local e o `maxBlock` com o túnel ativo é ~41 KB (limite: 12 KB).

## Medições

| Item | Resultado |
|---|---|
| Compila no Arduino ESP8266 3.1.2 (`espressif8266@4.2.1`) | ✅ só warnings da lib (variáveis não usadas) |
| Tamanho do sketch | 359 KB de flash (34% do 1 MB do `eagle.flash.4m1m`); RAM estática 35 KB (43%) |
| Lib | `esphome/wireguard@0.4.8` + `esphome/libsodium@1.10021.12` + `esp_mbedtls_esp8266@2.22300.2` (puxadas sozinhas) |
| Flags | só as previstas: `CONFIG_WIREGUARD_MAX_SRC_IPS=2` e `LWIP2_HIGHER_BANDWIDTH_LOW_FLASH` |
| Keygen X25519 (`crypto_scalarmult_curve25519_base`, 160 MHz) | **19,5 ms**, sem risco de watchdog |
| Chave estável entre reboots | ✅ (`/wg_key` no LittleFS) |
| NTP (`time.cloudflare.com`, direto, antes do túnel) | ~200 ms |
| Handshake no hub (`wg show wg-iot`) | ✅ em segundos; endpoint visto `<ESP_SITE_PUBLIC_IP>` (NAT da rede do diamond) |
| TCP `<BROKER_IP>:1883` pelo túnel | ✅ ~265 ms (VPS nos EUA → NetBird → homeserver) |
| TCP para o gateway da LAN local (`<ESP_LAN_GATEWAY>:80`) com o túnel ativo | ✅ ~5 ms, **direto** (AC8) |
| Internet fora da allow-list com o túnel ativo (`1.1.1.1:80`) | bloqueada pelo hub (`esp-fora-da-allowlist`): prova do full tunnel |
| DNS de um nome novo (sem cache) pelo hub | ✅ ~140 ms; contador `dport 53` do hub sobe |
| Heap / maxBlock **antes** do túnel | 43,7 KB / 43,3 KB |
| Heap / maxBlock **com o túnel ativo** | **~41,6 KB / ~41 KB**, fragmentação 1–5% |
| `esp_wireguard_disconnect` | a internet direta volta sozinha: a lib restaura a rota padrão (**não** precisa de `netif_set_default`) |
| Reconnect (`connect` de novo depois do disconnect) | ✅ handshake em ~5 s |
| Hub reiniciado (container recriado) | o ESP refaz o handshake sozinho em ~10 s (keepalive 25 s) |
| Admin NetBird → `http://10.99.0.2/` | ✅ 200; o ESP vê o cliente como `10.99.0.1` (masquerade do NetBird) |

## Descobertas que mudam o código das próximas fases

1. **Não chamar `sodium_init()` no ESP8266.** Ele cai em `randombytes_sysrandom_buf` e **aborta** (crash-loop no boot: não há `/dev/urandom`). O X25519 não precisa dele, e a lib WG usa o RNG da plataforma. Entropia da chave: `ESP.random()` (RNG de hardware) com o RF ligado.
2. **Rota padrão depois do `disconnect`:** a lib já restaura. O T026 não precisa de `netif_set_default`.
3. **O ESP só reconecta sozinho a um hub reiniciado se a sessão continuar viva** (keepalive/rekey). Depois de uma queda de Wi-Fi, a lib **não** refaz o `connect`. O `wg_tunnel` (T026) continua necessário.
4. **Nesta rede (diamond) o DHCP já entrega `1.1.1.1` como DNS.** O AC9b (DNS do DHCP fora da subnet) precisa ser testado em outra rede, ou com um roteador configurado para isso.
5. **Do lado do hub (corrigido nesta fase):** o NetBird **injeta `iifname "wt0" accept` no topo de toda base chain de filtro em input/forward**, inclusive nas da nossa tabela `inet espgw`. Visto com `nft monitor trace`: o filtro de admins na porta 80 estava sendo pulado. O filtro do hub foi para o hook **prerouting**, onde o NetBird não injeta nada. Retestado: sem o IP do admin na allow-list, o acesso é bloqueado pelo nosso drop (`entrada-nao-admin` sobe), mesmo com a ACL do NetBird permitindo. Detalhes no README do hub.

## Como reproduzir

```bash
pio run -e d1_mini -t upload
# serial 115200; comandos: s = status, n = DNS sem cache, d = disconnect, c = connect
ssh root@<VPS_IP> 'docker exec esp-gateway wg show wg-iot latest-handshakes'
ssh root@<VPS_IP> 'docker exec esp-gateway nft list table inet espgw'   # contadores
curl -m5 http://10.99.0.2/        # de um peer do iot-admins
```

Peer no hub: `espwg-730922` → `10.99.0.2`, pública `RUZ+WhRJJk/BUn+pH/SrLNtNzXpiq4AMYVwkbHAz8is=`.
