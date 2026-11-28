#!/usr/bin/env bash
# Host tests of the fetal heart rate wire format and the XIAO's ledger:
#   common/fhr_wire/test/run.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="$(mktemp -d)"
FLAGS=(-std=c11 -Wall -Wextra -Werror -g -I"$HERE/..")
if gcc -fsanitize=address,undefined -x c -o /dev/null - <<<'int main(void){return 0;}' 2>/dev/null; then
    FLAGS+=(-fsanitize=address,undefined)
fi
gcc "${FLAGS[@]}" "$HERE/host_test.c" "$HERE/../fhr_wire.c" -o "$OUT/wire"
gcc "${FLAGS[@]}" "$HERE/ledger_test.c" "$HERE/../fhr_ledger.c" "$HERE/../fhr_wire.c" -o "$OUT/ledger"
"$OUT/wire"
"$OUT/ledger"
