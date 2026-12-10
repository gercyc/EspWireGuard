#!/bin/bash
# ==== remove-peer.sh — revoga um ESP do wg-iot ====
#
# Roda no HOST da VPS, em /opt/esp-gateway.
#
#   ./remove-peer.sh <device-id>
#
# Remove o bloco "# <device-id> ..." ate a proxima linha vazia e aplica a
# quente. Lembre de limpar os retained do MQTT (espwg/<id>/#), se houver.
set -euo pipefail
cd "$(dirname "$0")"
umask 077

CONF=wg-iot/wg-iot.conf
CONTAINER=esp-gateway

die() { echo "erro: $*" >&2; exit 1; }

[ $# -eq 1 ] || { echo "uso: $0 <device-id>" >&2; exit 2; }
id=$1
[[ "$id" =~ ^[a-z0-9-]{1,32}$ ]] || die "device-id invalido"
[ -f "$CONF" ] || die "$CONF ausente"

exec 9>wg-iot/.lock
flock -n 9 || die "outro add/remove-peer em andamento"

grep -qE "^# $id( |\$)" "$CONF" || die "device-id '$id' nao encontrado"

tmp=$(mktemp wg-iot/.wg-iot.conf.XXXXXX)
awk -v id="$id" '
  skip && /^[[:space:]]*$/ { skip = 0; next }
  $0 ~ ("^# " id "( |$)")  { skip = 1; next }
  !skip                    { print }
' "$CONF" >"$tmp"
chmod 600 "$tmp"
cp -p "$CONF" "$CONF.bak"
trap 'mv -f "$CONF.bak" "$CONF"; echo "erro: falhou ao aplicar - wg-iot.conf restaurado" >&2' ERR
mv "$tmp" "$CONF"

docker exec "$CONTAINER" bash -c 'wg syncconf wg-iot <(wg-quick strip wg-iot)'
trap - ERR
rm -f "$CONF.bak"
echo "peer '$id' removido."
