#!/bin/bash
# ==== esp-gw-entrypoint.sh — sobe o wg-iot e entrega o processo ao NetBird ====
#
# 1. Se existir /etc/wireguard/wg-iot.conf, sobe o wg-iot (o PostUp aplica o
#    firewall). Sem o conf (primeiro boot), segue so com o NetBird, para o
#    peer ser registrado antes do bootstrap do wg-iot (README).
# 2. Dispara em background o "ensure" do firewall: a cada ESPGW_RECHECK_S
#    segundos confere que a tabela nftables "inet espgw" existe (e a recarrega
#    se alguem a apagou). A posicao das regras nao importa: drop em nftables
#    e final.
# 3. exec no entrypoint original da imagem (netbird service run + netbird up).
#    Sem trap: o exec o descartaria, e o netns morre junto com o container.
#
# Falha do wg-iot NAO derruba o container: o NetBird (caminho de admin) sobe
# sempre. Sem wg-iot os ESPs ficam offline, que e o estado seguro.
set -eu

CONF=/etc/wireguard/wg-iot.conf
RECHECK_S="${ESPGW_RECHECK_S:-60}"

log() { echo "$(date -Isec) [esp-gw] $*" >&2; }

if [ -f "$CONF" ]; then
  chmod 600 "$CONF"
  log "subindo wg-iot"
  wg-quick up wg-iot || log "ERRO: wg-iot NAO subiu - ESPs offline, NetBird segue (ver acima)"
else
  log "wg-iot.conf ausente - rode o bootstrap (README). Subindo so o NetBird."
fi

(
  while true; do
    sleep "$RECHECK_S"
    if [ -f "$CONF" ] && ip link show wg-iot >/dev/null 2>&1; then
      /usr/local/bin/esp-gw-firewall.sh ensure || log "ensure falhou (ver acima)"
    fi
  done
) &

exec /usr/local/bin/netbird-entrypoint.sh "$@"
