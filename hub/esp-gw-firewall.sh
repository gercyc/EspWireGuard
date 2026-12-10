#!/bin/bash
# ==== esp-gw-firewall.sh — firewall do hub wg-iot (up | reload | ensure | down) ====
#
# O NetBird enxerga todos os ESPs como um unico peer (esp-gateway), e a policy
# Default (All->All) segue ativa. A fronteira de seguranca dos ESPs e ESTA
# tabela nftables propria:  table inet espgw
#
# Por que nftables proprio, no hook PREROUTING:
#  - o NetBird (gerenciador nftables nativo) insere "iifname wt0 accept" no
#    TOPO de toda base chain de filtro nos hooks input/forward que encontra,
#    inclusive nas de outras tabelas (visto com nft monitor trace: ele entrou
#    na nossa esp_fwd). Um accept encerra a chain, entao um filtro nosso em
#    forward/input nunca veria o trafego vindo do wt0;
#  - em prerouting ele nao injeta nada. Ali (prioridade -150, depois do
#    conntrack e antes do dstnat) ainda nao ha interface de saida: a decisao e
#    por endereco de destino, e "fib daddr type local" identifica o proprio hub;
#  - em nftables um DROP numa base chain e FINAL, nao importa o que outra
#    tabela aceite. A carga e atomica (nft -f) e a familia inet cobre IPv6.
#
# Regras (allowlist.txt, uma por linha):
#   tcp|udp <ip[/mask]> <porta>  ESP -> destino (NetBird ou internet, conforme a rota)
#   dns <ip>                     ESP -> DNS fixo (udp+tcp 53) via internet
#   ntp <ip>                     ESP -> servidor NTP (udp 123) via internet
#   admin <ip>                   peer NetBird que pode abrir a pagina do ESP (tcp/80)
#
# Trafego ORIGINADO pelo ESP e checado contra a allow-list a cada pacote (so
# as RESPOSTAS passam por conntrack), entao remover um destino corta tambem
# as conexoes ja abertas.
#
# Modos: up | reload (carrega tudo), ensure (recarrega so se a tabela sumiu),
#        down (apaga a tabela).
set -euo pipefail

ALLOWLIST="${ESPGW_ALLOWLIST:-/etc/wireguard/allowlist.txt}"
WG_IF=wg-iot
NB_IF=wt0
WAN_IF=eth0
SUBNET=10.99.0.0/24
ESP_RANGE=10.99.0.2-10.99.0.254   # .1 e o proprio hub
HUB_IP=10.99.0.1
WG_MSS=1240                         # MTU do wg-iot (1280) - 40
TABLE="inet espgw"

log() { echo "$(date -Isec) [esp-gw-fw] $*" >&2; }
die() { log "ERRO: $*"; exit 1; }

# Serializa up/reload/ensure/down (PostUp, PostDown e o loop do entrypoint).
exec 8>/run/esp-gw-fw.lock
flock 8

valid_ipv4() { # ip ou ip/mask com octetos 0..255
  local ip=${1%/*} mask o
  [[ "$1" == */* ]] && { mask=${1#*/}; [[ "$mask" =~ ^[0-9]{1,2}$ ]] && [ "$mask" -le 32 ] || return 1; }
  [[ "$ip" =~ ^[0-9]{1,3}(\.[0-9]{1,3}){3}$ ]] || return 1
  IFS=. read -r -a o <<<"$ip"
  for x in "${o[@]}"; do [ "$((10#$x))" -le 255 ] || return 1; done
}
valid_port() { [[ "$1" =~ ^[0-9]{1,5}$ ]] && [ "$1" -ge 1 ] && [ "$1" -le 65535 ]; }

ALLOW=() DNS=() NTP=() ADMINS=()
parse_allowlist() {
  [ -f "$ALLOWLIST" ] || die "allowlist ausente: $ALLOWLIST"
  local n=0 line kind ip port extra
  while IFS= read -r line || [ -n "$line" ]; do
    n=$((n + 1))
    line="${line%%#*}"
    [[ "$line" =~ ^[[:space:]]*$ ]] && continue
    kind= ip= port= extra=
    read -r kind ip port extra <<<"$line"
    case "$kind" in
      tcp|udp)
        valid_ipv4 "$ip" || die "linha $n: ip invalido '$ip'"
        valid_port "$port" || die "linha $n: porta invalida '$port'"
        [ -z "$extra" ] || die "linha $n: campos a mais"
        ALLOW+=("$kind $ip $port") ;;
      dns|ntp|admin)
        valid_ipv4 "$ip" && [[ "$ip" != */* ]] || die "linha $n: '$kind' precisa de um IP"
        [ -z "$port" ] || die "linha $n: campos a mais"
        case "$kind" in dns) DNS+=("$ip");; ntp) NTP+=("$ip");; admin) ADMINS+=("$ip");; esac ;;
      *) die "linha $n: tipo invalido '$kind' (tcp|udp|dns|ntp|admin)" ;;
    esac
  done <"$ALLOWLIST"
  log "allowlist: ${#ALLOW[@]} destino(s), ${#DNS[@]} dns, ${#NTP[@]} ntp, ${#ADMINS[@]} admin(s)"
}

render() {
  local r kind ip port
  echo "table $TABLE"
  echo "delete table $TABLE"
  echo "table $TABLE {"
  # Filtro unico em PREROUTING (ver cabecalho: o NetBird injeta accepts em
  # input/forward). Prioridade mangle (-150): depois do conntrack (-200),
  # antes do dstnat (-100) - respostas de fluxos mascarados ainda tem o
  # destino mascarado aqui e passam pela policy.
  echo "  chain esp_pre {"
  echo "    type filter hook prerouting priority mangle; policy accept;"
  # --- ESP -> qualquer lugar
  echo "    iifname \"$WG_IF\" ct direction reply accept"
  echo "    iifname \"$WG_IF\" meta nfproto ipv6 counter drop comment \"esp-ipv6\""
  echo "    iifname \"$WG_IF\" ip daddr $HUB_IP icmp type echo-request accept"
  echo "    iifname \"$WG_IF\" fib daddr type local counter drop comment \"servicos-do-hub\""
  echo "    iifname \"$WG_IF\" ip daddr $SUBNET counter drop comment \"esp<->esp\""
  for r in "${ALLOW[@]}"; do
    read -r kind ip port <<<"$r"
    echo "    iifname \"$WG_IF\" ip daddr $ip $kind dport $port counter accept"
  done
  for ip in "${DNS[@]}"; do
    echo "    iifname \"$WG_IF\" ip daddr $ip meta l4proto { tcp, udp } th dport 53 counter accept"
  done
  for ip in "${NTP[@]}"; do
    echo "    iifname \"$WG_IF\" ip daddr $ip udp dport 123 counter accept"
  done
  echo "    iifname \"$WG_IF\" counter drop comment \"esp-fora-da-allowlist\""
  # --- qualquer lugar -> ESPs (10.99.0.2-254; o .1 e o proprio hub)
  echo "    ip daddr $ESP_RANGE ct direction reply accept"
  for ip in "${ADMINS[@]}"; do
    echo "    iifname \"$NB_IF\" ip saddr $ip ip daddr $ESP_RANGE tcp dport 80 counter accept"
  done
  echo "    ip daddr $ESP_RANGE counter drop comment \"entrada-nao-admin\""
  echo "  }"
  # POSTROUTING (o NetBird tambem nao injeta aqui; prioridade mangle, antes do
  # srcnat, entao a origem ainda e a original). Segunda barreira para o que
  # SAI pelo wg-iot: pega o trafego gerado dentro do proprio container e
  # qualquer DNAT futuro, que o esp_pre (antes do dstnat) nao ve.
  echo "  chain esp_post {"
  echo "    type filter hook postrouting priority mangle; policy accept;"
  echo "    iifname \"$WG_IF\" tcp flags syn tcp option maxseg size set $WG_MSS"
  echo "    oifname \"$WG_IF\" tcp flags syn tcp option maxseg size set rt mtu"
  echo "    oifname \"$WG_IF\" ct direction reply accept"
  for ip in "${ADMINS[@]}"; do
    echo "    oifname \"$WG_IF\" iifname \"$NB_IF\" ip saddr $ip tcp dport 80 accept"
  done
  echo "    oifname \"$WG_IF\" counter drop comment \"saida-wg-nao-autorizada\""
  echo "  }"
  echo "  chain esp_nat {"
  echo "    type nat hook postrouting priority srcnat; policy accept;"
  echo "    ip saddr $SUBNET oifname { \"$NB_IF\", \"$WAN_IF\" } masquerade"
  echo "  }"
  echo "}"
}

do_up() {
  parse_allowlist
  local rules
  rules="$(render)"
  nft -c -f - <<<"$rules" || die "ruleset invalido (nada foi alterado)"
  nft -f - <<<"$rules"
  # Corta os fluxos ja abertos dos ESPs: sem isso, o lado remoto de um destino
  # recem-removido seguiria passando como "resposta" pelo conntrack. Os fluxos
  # ainda permitidos se refazem sozinhos.
  conntrack -D -s "$SUBNET" >/dev/null 2>&1 || true
  log "tabela $TABLE carregada"
}

do_ensure() {
  ip link show "$WG_IF" >/dev/null 2>&1 || exit 0   # wg-iot desceu: nada a garantir
  nft list table $TABLE >/dev/null 2>&1 && return 0
  log "ALERTA: tabela $TABLE sumiu (ESPs sem filtro ate agora) - recarregando"
  do_up
}

do_down() {
  nft delete table $TABLE 2>/dev/null || true
  log "tabela $TABLE removida"
}

case "${1:-}" in
  up|reload) do_up ;;
  ensure)    do_ensure ;;
  down)      do_down ;;
  *) echo "uso: $0 up|reload|ensure|down" >&2; exit 2 ;;
esac
