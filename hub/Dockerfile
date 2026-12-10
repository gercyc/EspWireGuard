# esp-gateway — peer NetBird dedicado + hub WireGuard puro (wg-iot) para ESPs.
# Ver README.md. A imagem base ja traz bash, iproute2 e iptables (nf_tables);
# faltam o wireguard-tools (wg / wg-quick) e o nft (firewall proprio:
# table inet espgw, ver esp-gw-firewall.sh).
#
# Entrypoint original (docker inspect, 0.84.1): /usr/local/bin/netbird-entrypoint.sh
# Cmd original: null -> nada a preservar.
FROM netbirdio/netbird:0.84.1

RUN apk add --no-cache wireguard-tools wireguard-tools-wg-quick nftables conntrack-tools

COPY esp-gw-entrypoint.sh esp-gw-firewall.sh /usr/local/bin/
RUN chmod +x /usr/local/bin/esp-gw-entrypoint.sh /usr/local/bin/esp-gw-firewall.sh

ENTRYPOINT ["/usr/local/bin/esp-gw-entrypoint.sh"]
