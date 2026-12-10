# hub/ — `esp-gateway`: hub WireGuard para ESPs dentro do NetBird

Container que faz duas coisas ao mesmo tempo:

1. é um **peer NetBird dedicado** (`esp-gateway`, grupo `iot-gateway`);
2. é um **servidor WireGuard puro** (`wg-iot`, `10.99.0.1/24`, `51821/udp`) para microcontroladores que não rodam o cliente NetBird.

Os ESPs ([firmware](../README.md)) fecham um túnel WireGuard comum com o
`wg-iot`. O container roteia esse tráfego para o NetBird (mascarado como
`esp-gateway`), mas **só para os destinos da allow-list**. Em sentido
contrário, uma Network do NetBird leva os admins até a página web dos ESPs.

Roda em qualquer host Linux com Docker e o módulo `wireguard` no kernel
(testado num Ubuntu 24.04 com kernel 6.8 e Docker 29). O host pode ter o
próprio cliente NetBird: o container tem netns próprio e usa outra porta.

## Topologia

```
ESP (full tunnel)  ──udp/51821──►  host eth0 ─DNAT─► container esp-gateway (bridge esp-gw-net)
  10.99.0.N/24                                       ├─ wg-iot 10.99.0.1/24  (kernel WG, wg-quick, MTU 1280)
                                                     ├─ wt0    <netbird-ip>   (NetBird, porta 51822)
                                                     └─ nftables "table inet espgw" (atômica):
                                                          esp_pre  (PREROUTING) ESP -> allow-list | DNS/NTP fixos
                                                                   | hub, ESP<->ESP, IPv6: DROP
                                                                   * -> ESPs: respostas + tcp/80 dos IPs "admin"
                                                          esp_post (POSTROUTING) 2ª barreira + clamp de MSS
                                                          esp_nat  MASQUERADE 10.99.0.0/24 -o wt0 / eth0
```

### Por que nftables próprio, nos hooks prerouting/postrouting

Medido com `nft monitor trace`. O NetBird (gerenciador nftables nativo, com
as tabelas `ip netbird` e `ip6 netbird`) **injeta `iifname "wt0" accept` no
topo de toda base chain de filtro nos hooks input/forward que encontra**,
inclusive nas tabelas dos outros. Um filtro nosso em forward/input nunca
veria o tráfego vindo do `wt0`. Em prerouting e postrouting ele não injeta
nada. Em nftables um drop numa base chain é final, seja qual for o ACCEPT de
outra tabela; a carga é atômica (`nft -f`) e a família `inet` cobre IPv6.

Para conferir: `docker exec esp-gateway nft list table inet espgw | grep 'iifname "wt0" accept'` deve voltar vazio.
**Nunca** ponha regras de filtro em chains de input/forward.

## Arquivos

| Arquivo | O que é |
|---|---|
| `Dockerfile` | `FROM netbirdio/netbird:0.84.1` + `wireguard-tools`, `nftables` e `conntrack-tools`; entrypoint próprio |
| `esp-gw-entrypoint.sh` | sobe o `wg-iot` (se houver conf; se falhar, o NetBird sobe mesmo assim), roda o `ensure` periódico e faz `exec` no entrypoint original do NetBird |
| `esp-gw-firewall.sh` | gera e carrega a `table inet espgw`: `up` / `reload` / `ensure` / `down`. Valida com `nft -c` antes; serializado com `flock`; o `reload` apaga o conntrack dos ESPs |
| `docker-compose.yml` | portas 51821/51822, volume da identidade NetBird, `mem_limit 160m` |
| `add-peer.sh` / `remove-peer.sh` | cadastra/revoga um ESP (rodam no **host**, via `docker exec`; PSK por peer, lock, rollback) |
| `*.example` | modelos de `.env`, `wg-iot.conf` e `allowlist.txt` |

No host, em `/opt/esp-gateway/` (nada disso vai para o git):

| Caminho | Conteúdo |
|---|---|
| `.env` | `NB_MANAGEMENT_URL`, `NB_SETUP_KEY` (**vazio** depois do registro), `HUB_ENDPOINT` |
| `wg-iot/wg-iot.conf` | chave privada do hub + um `[Peer]` por ESP (com PSK), 0600 |
| `wg-iot/hub.key`, `hub.pub` | par de chaves do hub |
| `wg-iot/allowlist.txt` | destinos liberados |
| volume `esp-gateway_esp_gateway_nb` | identidade do peer NetBird |

Perder o volume = perder o peer (vira outro peer). Perder o `wg-iot/` =
reprovisionar todos os ESPs (a pública do hub muda).

## NetBird: o que configurar

1. **Grupo** `iot-gateway`.
2. **Setup key**:
   - **One-off**;
   - **não ephemeral**, porque um peer efêmero é apagado quando fica offline;
   - auto-group `iot-gateway`;
   - expiração curta.
3. **Grupo** `mqtt-broker` (ou o nome que preferir) com o peer onde roda o broker.
   **Policy** `iot-gateway` → `mqtt-broker`, TCP 1883.
4. **Network** `iot-wg`:
   - recurso `10.99.0.0/24` num grupo `iot-devices`;
   - routing peer `esp-gateway`;
   - masquerade ligado.
5. **Grupo** `iot-admins` com os seus dispositivos e **policy** `iot-admins` → recurso `iot-devices`, TCP 80.
   Os IPs NetBird desses dispositivos também entram no `allowlist.txt` como `admin <ip>`.
6. **Não** coloque o `esp-gateway` em grupos de exit node nem em rotas de LAN inteira.

Se a policy **Default (All→All)** estiver ativa, o NetBird não restringe o
`esp-gateway`. Para os ESPs isso não muda nada: **a fronteira deles é a
allow-list deste container**, a única camada capaz de distinguir ESPs,
porque para o NetBird todos são o mesmo peer.

## Bootstrap

```bash
install -d -m 700 /opt/esp-gateway /opt/esp-gateway/wg-iot
# copie os arquivos desta pasta para /opt/esp-gateway, e então:
cd /opt/esp-gateway
cp .env.example .env && chmod 600 .env                   # NB_MANAGEMENT_URL, NB_SETUP_KEY, HUB_ENDPOINT
cp allowlist.txt.example wg-iot/allowlist.txt && chmod 600 wg-iot/allowlist.txt   # ajuste os IPs
chmod 700 *.sh
docker compose up -d --build          # sobe só o NetBird (ainda sem wg-iot.conf)
docker exec esp-gateway netbird status   # Management: Connected

# a identidade está no volume: tire a setup key
sed -i 's/^NB_SETUP_KEY=.*/NB_SETUP_KEY=/' .env && docker compose up -d --force-recreate

# chaves do wg-iot (a privada não passa pelo terminal)
docker exec esp-gateway sh -c 'umask 077; wg genkey | tee /etc/wireguard/hub.key | wg pubkey > /etc/wireguard/hub.pub'
umask 077
printf '[Interface]\nAddress = 10.99.0.1/24\nListenPort = 51821\nMTU = 1280\nPrivateKey = %s\nPostUp = /usr/local/bin/esp-gw-firewall.sh up\nPostDown = /usr/local/bin/esp-gw-firewall.sh down\n' \
  "$(cat wg-iot/hub.key)" > wg-iot/wg-iot.conf
docker compose restart
docker exec esp-gateway wg show wg-iot
```

**Libere `51821/udp`** (ESPs) e, de preferência, `51822/udp` (P2P do
NetBird) no firewall do provedor. **Portas publicadas pelo Docker contornam
o UFW**: o `ufw status` não as mostra.

## Cadastrar / revogar um ESP

```bash
cd /opt/esp-gateway
./add-peer.sh espwg-<id> <chave-publica-do-esp> <N>   # N = 2..249  -> 10.99.0.N
./remove-peer.sh espwg-<id>
```

- `250..253` são reservados para testes (`./add-peer.sh --test ...`).
- O `add-peer.sh` imprime **uma vez** o que vai para o ESP (endereço,
  pública do hub, PSK e endpoint) e aplica a quente, sem derrubar os outros
  peers. Se a aplicação falhar, o `wg-iot.conf` volta ao estado anterior.

Passo a passo completo, dos dois lados: [`../docs/runbooks/provisionar-esp.md`](../docs/runbooks/provisionar-esp.md).

## Allow-list

`wg-iot/allowlist.txt`, uma regra por linha (`tcp|udp <ip[/mask]> <porta>`,
`dns <ip>`, `ntp <ip>`, `admin <ip>`). Veja o `allowlist.txt.example`.
Depois de editar: `docker exec esp-gateway esp-gw-firewall.sh reload`.

- Linha inválida (inclusive octeto acima de 255): o script recusa e **nada muda**.
- O tráfego originado pelo ESP é conferido a cada pacote: remover um destino corta também as conexões abertas.

## Armadilhas

- **Teste de dentro do próprio host:** um cliente na **mesma** bridge do
  container não consegue usar `<ip-publico>:51821`, porque o DNAT do Docker
  exclui o tráfego da própria bridge. Use outra rede Docker (`--network bridge`)
  ou o nome `esp-gateway:51821`.
- **Firewall do provedor stateful:** com a porta fechada, o
  `tcpdump -ni eth0 udp port 51821` no host não vê nada. O tráfego que o
  próprio container inicia passa, o que confunde o diagnóstico.
- **MTU 1280** no `wg-iot` (igual ao `wt0`) e clamp de MSS.
- `docker compose restart` preserva tudo; `docker compose down -v` **apaga a identidade** do peer.

## Verificação rápida

```bash
docker exec esp-gateway netbird status | grep -E 'Management|NetBird IP'
docker exec esp-gateway wg show wg-iot latest-handshakes
docker exec esp-gateway nft list table inet espgw        # regras + contadores dos drops
docker stats --no-stream esp-gateway                     # ~25-30 MiB
```
