# Resultados de aceite (§5 do plano)

Placa: ESP8266EX D1 mini (MAC `<ESP_MAC>`, peer `espwg-730922`, `10.99.0.2`).
Hub: `esp-gateway` (VPS Linode). Firmware final: **0.5.2**. Datas: 2026-12-10.

**Regressão final (0.5.2), nesta fase:**
- hub conectado ao NetBird (`esp-gateway.netbird.selfhosted`, `<HUB_NETBIRD_IP>`), `wg-iot` escutando em 51821, 6 regras de drop, 24 MiB;
- ESP: boot → `TUNNEL_UP` em ~8 s;
- MQTT conectado; broker pelo túnel em 265 ms; LAN direta em 6 ms;
- broker: `availability online` + `state`;
- web: 401 sem login, 400 com `Host` forjado, 200 para o admin pelo túnel, 403 sem CSRF.

| AC | Resultado | Evidência / fase |
|---|---|---|
| AC1 hub conectado, `wg-iot` em 51821 | ✅ | `netbird status`, `wg show` (fases 1 e 7) |
| AC2 só a allow-list passa | ✅ | teste de fumaça e ESP real: 1883/DNS/NTP ok; roteador de casa, SSH do vps-exit e do homeserver, DNS do hub, DNS/NTP de terceiros, `1.1.1.1:80` descartados. Vale depois de restart e de `netbird down/up` (fases 1, 2 e 6) |
| AC3 só admins abrem a página pelo túnel | ✅ | admin → 200; IP fora da allow-list → descartado em `entrada-nao-admin`, mesmo com a ACL do NetBird permitindo (fases 2 e 6) |
| AC4 hub reiniciado, ESP volta sozinho (≤ 4 min) | ✅ | rekey em < 2 min (fase 4); com o chute do MQTT, < 1 min (fase 5) |
| AC5 boot → `TUNNEL_UP` ≤ 30 s | ✅ | ~8 s |
| AC6 sem NTP: sem handshake, `WAIT_NTP` | ✅ | fase 4 |
| AC7 Wi-Fi fora 60 s → túnel volta ≤ 90 s, +1 reconexão | ✅ | queda de 20 s e de 150 s, túnel de volta ~1 s depois do Wi-Fi, `reconexoes 1` (fases 4 e 6) |
| AC8 LAN direta com o túnel ativo | ✅ | gateway ~5 ms, fora do túnel |
| AC9 PSK errada → `TUNNEL_STALE` em 120 s | ✅ | com retentativas a cada 30 s (fase 4) |
| AC9b DNS do DHCP fora da subnet | ⚠️ **não testado** | a rede de teste entrega `1.1.1.1` pelo DHCP. Código: DNS re-fixado a cada 5 s em `TUNNEL_UP`; DNS por `1.1.1.1` via hub provado com nome sem cache (fase 2) |
| AC10 chave pública estável entre reboots | ✅ | a mesma `RUZ+…` desde a fase 2, depois de dezenas de reboots e OTAs |
| AC11 nenhuma resposta com segredos | ✅ | só as chaves públicas (ESP e hub); `has*`; `apPass` mascarado (fase 6) |
| AC12 POST sem CSRF → 403 | ✅ | |
| AC13 10 senhas erradas → 429 por 30 s | ✅ | **por IP**: a LAN bloqueada e o túnel entrando ao mesmo tempo (fase 6) |
| AC14 pelo túnel: sem mudanças de rede nem factory reset | ✅ | inclusive ligar `allowRemoteNetChanges` → 403 |
| AC15 `Host` inválido → 400 | ✅ | |
| AC15b sem login → 401; `adminPassClear` → 400 | ✅ | também: Basic recusado |
| AC16 telemetria e discovery no broker | ✅ | broker do homeserver; **as entidades no HA ainda precisam de conferência visual do usuário** (a consulta à API do HA foi negada) |
| AC17 broker fora → reconecta sem reset | ✅ (adaptado) | o broker foi bloqueado **só para os ESPs** (o mosquitto de produção atende o HA); backoff de 5–80 s, sem reset (fase 5) |
| AC18 OTA pelo túnel; interrompido mantém a versão | ✅ | 0.5.0 → 0.5.1 → 0.5.2 pelo túnel; upload interrompido mantém a versão anterior |
| AC19 espota pelo túnel bloqueado; pela LAN ok | ✅ / ⚠️ | `udp/8266` pelo túnel descartado no hub. **Pela LAN: autentica, mas o Firewall do Windows bloqueia a conexão de volta (porta 8267)**: falta o usuário liberar a regra |
| AP de resgate (fase 3) | ✅ | abre 121 s depois da queda; fecha 30 s depois de o STA voltar |

## Pendências

1. **AC9b**: testar numa rede cujo DHCP entregue um DNS fora da subnet, e deixar rodando 24 h.
2. **AC16**: confirmar no HA o dispositivo `espwg-730922` com 4 sensores.
3. **AC19 (LAN)**: liberar a porta 8267 no Firewall do Windows e repetir `pio run -e d1_mini-ota -t upload`.
4. **Trocar a senha da página**: ela apareceu uma vez no log de debug do espota (só local).
