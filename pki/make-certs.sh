#!/usr/bin/env bash
# Development PKI for the gateway, the integration engine and the demo OpenEMR.
#
# Three certificate authorities, so a certificate made for one job can't be
# used for another:
#   server CA    signs server certificates: the engine's and OpenEMR's.
#                The gateway trusts it to know it's talking to the engine;
#                the engine trusts it to know it's talking to OpenEMR.
#   gateway CA   signs gateway certificates (CN = gateway serial). The engine
#                accepts only connections with one of these, and wearables
#                pair only with gateways that prove they hold one.
#   wearable CA  signs wearable certificates (CN = the XIAO's serial).
#                Gateways pair only with wearables that prove they hold one.
#
# All keys are ECDSA P-256 (small TLS handshakes for the gateway).
# Everything is written to pki/out/ (git-ignored). The CA keys are the
# crown jewels: whoever has gateway-ca.key can mint gateways.
#
# Usage:
#   pki/make-certs.sh init                 CAs + engine + OpenEMR server certs
#   pki/make-certs.sh gateway <serial>     certificate for one gateway
#   pki/make-certs.sh wearable <serial>    certificate for one XIAO (16 hex)
#   ENGINE_SANS="DNS:mybox.local,IP:192.168.1.20" pki/make-certs.sh engine
#                                          re-issue the engine cert with extra
#                                          names (how a real gateway reaches it)
#   OPENEMR_SANS="IP:192.168.1.20" pki/make-certs.sh openemr
#                                          same for OpenEMR (e.g. to open it from
#                                          a phone); recreate its container after
set -euo pipefail

OUT="$(cd "$(dirname "$0")" && pwd)/out"
DAYS_CA=3650
DAYS_LEAF=825

mkdir -p "$OUT/gateways" "$OUT/wearables"
chmod 700 "$OUT"
umask 077

key() { openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out "$1"; }

make_ca() { # name, CN
    [[ -f "$OUT/$1.crt" ]] && { echo "$1 exists, keeping it"; return; }
    key "$OUT/$1.key"
    openssl req -x509 -new -key "$OUT/$1.key" -sha256 -days "$DAYS_CA" -subj "/O=Sonic Squad/CN=$2" \
        -addext "basicConstraints=critical,CA:TRUE,pathlen:0" \
        -addext "keyUsage=critical,keyCertSign,cRLSign" \
        -out "$OUT/$1.crt"
    chmod 644 "$OUT/$1.crt"
    echo "made $1 ($2)"
}

make_leaf() { # ca, out path (no extension), CN, extendedKeyUsage, SANs (may be empty)
    local ca=$1 out=$2 cn=$3 eku=$4 sans=$5 ext
    key "$out.key"
    ext=$(mktemp)
    {
        echo "basicConstraints=critical,CA:FALSE"
        echo "keyUsage=critical,digitalSignature"
        echo "extendedKeyUsage=$eku"
        [[ -n "$sans" ]] && echo "subjectAltName=$sans"
    } >"$ext"
    openssl req -new -key "$out.key" -subj "/O=Sonic Squad/CN=$cn" |
        openssl x509 -req -CA "$OUT/$ca.crt" -CAkey "$OUT/$ca.key" -CAcreateserial \
            -days "$DAYS_LEAF" -sha256 -extfile "$ext" -out "$out.crt" 2>/dev/null
    rm -f "$ext"
    chmod 644 "$out.crt"  # keys stay 600 (umask); root in the container can still read them
    echo "made $out.crt (CN=$cn${sans:+, $sans})"
}

openemr_cert() {
    make_leaf server-ca "$OUT/openemr" "localhost" serverAuth \
        "DNS:localhost,IP:127.0.0.1${OPENEMR_SANS:+,$OPENEMR_SANS}"
}

engine_cert() {
    make_leaf server-ca "$OUT/engine" "sonic-engine" serverAuth \
        "DNS:localhost,IP:127.0.0.1${ENGINE_SANS:+,$ENGINE_SANS}"
}

case "${1:-}" in
init)
    make_ca server-ca "Sonic Squad Server CA"
    make_ca gateway-ca "Sonic Squad Gateway CA"
    make_ca wearable-ca "Sonic Squad Wearable CA"
    engine_cert
    openemr_cert
    ;;
engine)
    engine_cert
    ;;
openemr)
    openemr_cert
    ;;
gateway)
    serial=${2:?usage: $0 gateway <serial>}
    [[ "$serial" =~ ^[A-Za-z0-9]+$ ]] || { echo "serial must be letters and digits" >&2; exit 1; }
    make_leaf gateway-ca "$OUT/gateways/$serial" "$serial" clientAuth ""
    ;;
wearable)
    serial=${2:?usage: $0 wearable <serial>}
    [[ "$serial" =~ ^[0-9A-Fa-f]{16}$ ]] || { echo "a XIAO serial is 16 hex characters" >&2; exit 1; }
    serial=${serial^^}
    make_ca wearable-ca "Sonic Squad Wearable CA"   # for PKIs made before wearables existed
    make_leaf wearable-ca "$OUT/wearables/$serial" "$serial" clientAuth ""
    ;;
*)
    sed -n '2,/^set -e/p' "$0" | sed 's/^# \{0,1\}//; /^set -e/d'
    exit 1
    ;;
esac
