# Runbook — provisionar, revogar e diagnosticar um ESP

Valores atuais do hub:

| Item | Valor |
|---|---|
| Endpoint | `<VPS_IP>:51821` |
| Pública do hub | `zaOIfvb3TuU73RystnuJq3dgtlA7vca6n0fAKpdqQh0=` |
| Subnet | `10.99.0.0/24`: `.1` é o hub, `.2–.249` são devices, `.250–.253` são testes (`--test`) |
| Scripts | `/opt/esp-gateway/add-peer.sh` e `remove-peer.sh` (rodam no host da VPS) |

Detalhes do hub: [`hub/README.md`](../../hub/README.md).

## 1. Provisionar um ESP novo

1. **Gravar a placa** (USB):
   ```bash
   cp include/secrets.example.h include/secrets.h   # SSID/senha do Wi-Fi onde a placa vai ficar
   pio run -e d1_mini -t upload
   pio device monitor
   ```
   No boot, anote no serial a **senha da página** (`[boot] senha da pagina (admin): ...`) e a do AP de resgate.
2. **Pegar a chave pública**: serial `[keys] publica: ...` (ou o comando `k`), ou na página, em *Identidade WireGuard*.
   A página também mostra o comando `add-peer.sh` pronto, só falta o número.
3. **Cadastrar no hub**. Escolha um `N` livre entre 2 e 249:
   ```bash
   ssh root@<VPS_IP>
   cd /opt/esp-gateway
   ./add-peer.sh espwg-<id> <chave-publica-do-esp> <N>
   ```
   O script valida a chave e o IP, recusa duplicados, gera a **PSK** e aplica a quente.
   Ele imprime **uma vez** o endereço, a pública do hub, a PSK e o endpoint.
4. **Configurar o ESP pela página, na LAN** (`http://<ip-do-esp>/`, usuário `admin`), em *Configuração → WireGuard*:
   - *Túnel habilitado*: marcado;
   - *Endereço no túnel*: `10.99.0.N`;
   - *Chave pública do hub* e *PSK*: o que o script imprimiu;
   - *Endpoint* `<VPS_IP>`, *porta* `51821`.

   Salve; o ESP reinicia.

   Sem página: pelo serial, `j{"wgEnabled":true,"wgAddress":"10.99.0.N","wgPeerPublicKey":"...","wgPresharedKey":"...","wgEndpoint":"<VPS_IP>"}`.
5. **Conferir:**
   - página (ou serial `s`): túnel em `TUNNEL_UP`, MQTT conectado;
   - hub: `docker exec esp-gateway wg show wg-iot latest-handshakes` mostra o handshake;
   - broker: `ssh homeserver 'docker exec mosquito-broker mosquitto_sub -h localhost -v -t "espwg/#"'` mostra `availability online` e o `state`;
   - Home Assistant: dispositivo `espwg-<id>` com 4 sensores de diagnóstico;
   - acesso remoto: de um dispositivo do grupo NetBird `iot-admins`, abrir `http://10.99.0.N/`.

   Um admin novo precisa entrar no grupo **e** ganhar uma linha `admin <ip-netbird>` no `allowlist.txt` do hub.
6. **Trocar a senha da página** (opcional): *Sistema → Nova senha da página*.

## 2. Revogar / remover um ESP

1. Antes, se o ESP ainda estiver online e acessível **pela LAN**, faça o *Factory reset* pela página. Ele apaga o discovery do HA e a chave.
2. No hub:
   ```bash
   cd /opt/esp-gateway && ./remove-peer.sh espwg-<id>
   ```
   O peer cai na hora. O ESP fica tentando para sempre (sem efeito) e reinicia a cada 15 min em `TUNNEL_STALE`.
3. Limpar os retidos do MQTT (se o factory reset não rodou):
   ```bash
   ssh homeserver 'docker exec mosquito-broker sh -c "for t in espwg/<id>/availability espwg/<id>/state; do mosquitto_pub -h localhost -r -n -t \$t; done; for c in rssi uptimeS heap wgHandshakeAgeS; do mosquitto_pub -h localhost -r -n -t homeassistant/sensor/espwg_<id>/\$c/config; done"'
   ```
4. Placa perdida ou roubada: o passo 2 basta (a chave dela deixa de valer). Troque também qualquer segredo que a placa conhecesse e que valha em outro lugar.

## 3. Diagnóstico

| Sintoma | Verificar |
|---|---|
| `WAIT_NTP` parado | o NTP sai **direto** pela LAN antes do túnel: a rede bloqueia `udp/123`? `ntpServer` resolve? |
| `CONNECTING` → `TUNNEL_STALE` ("sem resposta de handshake") | 1. a pública do ESP está no `wg-iot.conf` (`wg show wg-iot peers`)? 2. PSK igual nos dois lados? 3. pública do hub certa no ESP? 4. relógio certo? 5. a rede do ESP deixa sair `udp/51821`? 6. Cloud Firewall da Linode com `51821/udp` liberada? (`tcpdump -ni eth0 udp port 51821` na VPS: se nada chega, o bloqueio é antes dela) |
| `DISABLED` "subnet local colide" | a LAN do ESP usa `10.99.0.0/24`: mude a LAN ou a subnet do hub |
| `TUNNEL_UP`, mas MQTT não conecta | allow-list do hub (`docker exec esp-gateway nft list chain inet espgw esp_pre`: contador `esp-fora-da-allowlist` subindo?), policy `iot-to-mqtt` no NetBird, mosquitto no ar |
| Página inacessível pelo túnel | o IP NetBird do admin está numa linha `admin` do `allowlist.txt` **e** no grupo `iot-admins`? Contador `entrada-nao-admin` |
| 429 na página | 10 senhas erradas a partir daquele IP: espere 30 s |
| Sem Wi-Fi por mais de 2 min | o ESP abre o AP `EspWG-xxxx` (senha no serial, ou *Mostrar senha do AP* na página): conecte-se a ele e corrija em `http://192.168.4.1/` |

### Lockout por timestamp (TAI64N)

O hub recusa um handshake cujo timestamp não seja **maior** que o último
que ele viu daquele peer. Se o ESP já mandou um handshake com relógio muito
adiantado (NTP forjado ou errado), handshakes com a hora certa ficam
recusados até o relógio alcançar.

O `time_sync` só aceita datas entre a do build e 20 anos depois, o que
limita o problema. Para recuperar:
- reiniciar o hub (`cd /opt/esp-gateway && docker compose restart`), que zera o estado do peer; ou
- trocar a chave do ESP: factory reset pela LAN, depois `remove-peer.sh` e `add-peer.sh` com a pública nova.

### Mudar algo da rede de um ESP remoto

Pelo túnel, Wi-Fi, WireGuard, DNS e factory reset são **bloqueados**. Opções:
- alguém na LAN do ESP liga *Permitir mudanças de rede pelo túnel* (só pela LAN);
- ou a mudança é feita localmente (LAN, AP de resgate ou serial `j{...}`).

O upload de firmware pelo túnel é permitido. Teste a versão nova numa placa
local antes: uma versão que não sobe o túnel corta o acesso remoto.
