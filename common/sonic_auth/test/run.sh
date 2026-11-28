#!/usr/bin/env bash
# Build and run the host test of sonic_auth.c against a PC build of NCS's
# mbedTLS 4 + TF-PSA-Crypto. Run inside the NCS devcontainer:
#   common/sonic_auth/test/run.sh <gateway serial> <wearable serial>
# Needs pki/out with both certificates (pki/make-certs.sh gateway/wearable).
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../../.." && pwd)"
NCS="${NCS:-/home/vscode/ncs}"
MB=/tmp/sonic_auth_mbedtls

if [ ! -f "$MB/build/library/libmbedx509.a" ]; then
    rm -rf "$MB" && mkdir -p "$MB"
    cp -r "$NCS/modules/crypto/mbedtls" "$MB/mbedtls"
    rm -rf "$MB/mbedtls/tf-psa-crypto"
    cp -r "$NCS/modules/crypto/tf-psa-crypto" "$MB/mbedtls/tf-psa-crypto"
    cmake -S "$MB/mbedtls" -B "$MB/build" -DENABLE_TESTING=OFF -DENABLE_PROGRAMS=OFF \
        -DCMAKE_BUILD_TYPE=Release -DGEN_FILES=OFF >/dev/null
    cmake --build "$MB/build" -j8 >/dev/null
fi

T="$MB/mbedtls/tf-psa-crypto"
gcc -std=c11 -Wall -Wextra -Werror -O1 -g \
    -I"$REPO/common/sonic_auth" -I"$MB/mbedtls/include" -I"$T/include" \
    -I"$T/drivers/builtin/include" -I"$MB/build/tf-psa-crypto/include" -I"$MB/build/include" \
    "$HERE/host_test.c" "$REPO/common/sonic_auth/sonic_auth.c" \
    "$MB/build/library/libmbedx509.a" "$MB/build/tf-psa-crypto/core/libtfpsacrypto.a" \
    -o "$MB/host_test"
"$MB/host_test" "$REPO/pki/out" "$1" "$2"
