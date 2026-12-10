#!/bin/bash
# ==== add-peer.sh — cadastra um ESP no wg-iot ====
#
# Roda no HOST da VPS, em /opt/esp-gateway (o host nao precisa de
# wireguard-tools: tudo que e "wg" roda dentro do container).
#
#   ./add-peer.sh [--test] <device-id> <publica-do-esp> <ip-final>
#
# ip-final: 2..249 para devices; 250..253 so com --test (faixa de testes).
# Imprime UMA vez o que vai para o ESP (IP, publica do hub, PSK, endpoint).
set -euo pipefail
cd "$(dirname "$0")"
umask 077

CONF=wg-iot/wg-iot.conf
CONTAINER=esp-gateway
# Endpoint publico do hub (o que vai para o ESP): HUB_ENDPOINT no .env.
[ -f .env ] && { set -a; . ./.env; set +a; }
ENDPOINT="${HUB_ENDPOINT:?defina HUB_ENDPOINT=<ip-publico-do-hub>:51821 no .env}"

die() { echo "erro: $*" >&2; exit 1; }
usage() { echo "uso: $0 [--test] <device-id> <publica-do-esp> <ip-final>" >&2; exit 2; }

test_mode=0
if [ "${1:-}" = --test ]; then test_mode=1; shift; fi
[ $# -eq 3 ] || usage
id=$1 pub=$2 n=$3

[[ "$id" =~ ^[a-z0-9-]{1,32}$ ]] || die "device-id invalido (a-z, 0-9, '-', ate 32)"
[[ "$pub" =~ ^[A-Za-z0-9+/]{42}[AEIMQUYcgkosw048]=$ ]] || die "chave publica invalida (base64 de 32 bytes)"
[[ "$n" =~ ^[1-9][0-9]{0,2}$ ]] || die "ip-final invalido (sem zero a esquerda)"
if [ "$test_mode" -eq 1 ]; then
  { [ "$n" -ge 250 ] && [ "$n" -le 253 ]; } || die "--test aceita so 250..253"
else
  { [ "$n" -ge 2 ] && [ "$n" -le 249 ]; } || die "ip-final de device: 2..249 (250..253 = --test)"
fi
[ -f "$CONF" ] || die "$CONF ausente - rode o bootstrap do README"

exec 9>wg-iot/.lock
flock -n 9 || die "outro add/remove-peer em andamento"

grep -qE "^AllowedIPs = 10\.99\.0\.$n/32\$" "$CONF" && die "10.99.0.$n ja esta em uso"
grep -qF "PublicKey = $pub" "$CONF" && die "essa chave publica ja esta cadastrada"
grep -qE "^# $id( |\$)" "$CONF" && die "device-id '$id' ja existe"

psk=$(docker exec "$CONTAINER" wg genpsk)
hubpub=$(docker exec "$CONTAINER" cat /etc/wireguard/hub.pub)

# Se a aplicacao falhar, o conf volta ao que era: um bloco ruim no arquivo
# impediria o wg-iot de subir no proximo restart.
cp -p "$CONF" "$CONF.bak"
trap 'mv -f "$CONF.bak" "$CONF"; echo "erro: falhou ao aplicar - wg-iot.conf restaurado" >&2' ERR

printf '\n# %s %s\n[Peer]\nPublicKey = %s\nPresharedKey = %s\nAllowedIPs = 10.99.0.%s/32\n' \
  "$id" "$(date -u +%F)" "$pub" "$psk" "$n" >>"$CONF"
chmod 600 "$CONF"

docker exec "$CONTAINER" bash -c 'wg syncconf wg-iot <(wg-quick strip wg-iot)'
trap - ERR
rm -f "$CONF.bak"

cat <<EOF
peer '$id' cadastrado. Configure no ESP (pagina ou SEED_WG_* do secrets.h):
  wgAddress        10.99.0.$n
  wgNetmask        255.255.255.0
  wgPeerPublicKey  $hubpub
  wgPresharedKey   $psk
  wgEndpoint       ${ENDPOINT%:*}
  wgPort           ${ENDPOINT#*:}
A PSK nao e mostrada de novo (fica so no wg-iot.conf).
EOF
