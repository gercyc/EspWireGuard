#!/bin/bash
# Roda os testes nativos (logica pura) com o g++ do WSL, sem precisar do
# PlatformIO no Linux. Equivale a `pio test -e native` numa maquina com GCC.
#
#   wsl -d Ubuntu -- bash scripts/test-native-wsl.sh
#
# Pre-requisito: o Unity baixado uma vez pelo PlatformIO do Windows
# (`pio test -e native` falha no build sem GCC, mas baixa o pacote antes).
set -euo pipefail
cd "$(dirname "$0")/.."
UNITY=.pio/libdeps/native/Unity/src
[ -f "$UNITY/unity.c" ] || { echo "Unity ausente: rode 'pio test -e native' no Windows uma vez" >&2; exit 1; }
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
status=0
for t in test/test_*/; do
  name=$(basename "$t")
  gcc -c -I"$UNITY" "$UNITY/unity.c" -o "$OUT/unity.o"
  g++ -std=gnu++17 -Wall -Wextra -Werror -Isrc -I"$UNITY" \
      "$t"/*.cpp src/validation.cpp "$OUT/unity.o" -o "$OUT/$name"
  echo "== $name"
  "$OUT/$name" || status=1
done
exit $status
