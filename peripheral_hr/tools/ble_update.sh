#!/usr/bin/env bash
# Update the XIAO's firmware over Bluetooth from this computer (no UF2
# double-tap needed). Runs on the host, next to the boards.
#
#   peripheral_hr/tools/ble_update.sh [image]          upload + test boot
#   peripheral_hr/tools/ble_update.sh --state          show the image slots
#   peripheral_hr/tools/ble_update.sh --retest <hash>  test-boot slot 1 again
#
# image defaults to peripheral_hr/build/peripheral_hr/zephyr/zephyr.signed.bin.
#
# How it works:
#  - The XIAO accepts one Bluetooth connection. If the gateway (nRF7002 DK)
#    holds it, both of the DK's cores are halted first (through the NCS
#    devcontainer's nrfutil). Flash the DK, or "nrfutil device go", or reset it
#    to start it again.
#  - The XIAO uses a private address that changes every time it restarts
#    advertising, so it is found by name before each command.
#  - smpmgr (Python, from PyPI via uvx) uploads the image over MCUmgr SMP and
#    marks it for a TEST boot: MCUboot reverts to the previous image on the
#    next reset unless the new one is confirmed (by the gateway after an OTA
#    it ran, or "smpmgr image state-write --confirm"). A power cycle is
#    therefore a safe way back.
#  - This only works while the XIAO's SMP service is open to unauthenticated
#    links (CONFIG_MCUMGR_TRANSPORT_BT_PERM_RW, the default).
#
# Needs: bluetoothctl (BlueZ), uv, docker (only to halt the DK).
set -euo pipefail

REPO="$(cd "$(dirname "$0")/../.." && pwd)"
NAME="Zephyr Heartrate Sensor"   # CONFIG_BT_DEVICE_NAME in peripheral_hr/prj.conf
DK_SERIAL="${DK_SERIAL:-1050700558}"
SMPMGR=(uvx smpmgr)

find_xiao() {
    bluetoothctl devices | awk -v n="$NAME" '$0 ~ n {print $2}' | while read -r a; do
        bluetoothctl remove "$a" >/dev/null 2>&1 || true
    done
    timeout 20 bluetoothctl --timeout 15 scan on >/dev/null 2>&1 || true
    bluetoothctl devices | awk -v n="$NAME" '$0 ~ n {a=$2} END {print a}'
}

ncs_container() {
    for id in $(docker ps -q); do
        if docker exec "$id" test -d /home/vscode/ncs/projects/sonic-squad 2>/dev/null; then
            echo "$id"; return
        fi
    done
}

halt_gateway() {
    local c
    c="$(ncs_container)"
    if [ -z "$c" ]; then
        echo "NCS devcontainer not running: can't halt the DK. Make sure the gateway isn't connected to the XIAO." >&2
        return
    fi
    for core in Network Application; do
        docker exec "$c" bash -c "source /tmp/ncsenv.sh >/dev/null 2>&1 || true; nrfutil device halt --serial-number $DK_SERIAL --core $core" >/dev/null 2>&1 \
            && echo "Halted DK $core core" || echo "Couldn't halt DK $core core (not connected?)"
    done
    sleep 8   # let the XIAO's link time out so it advertises again
}

xiao() {
    local addr
    addr="$(find_xiao)"
    if [ -z "$addr" ]; then
        echo "XIAO ('$NAME') not advertising. Is the gateway still connected to it?" >&2
        exit 1
    fi
    echo "XIAO at $addr"
    "${SMPMGR[@]}" --ble "$addr" --timeout 30 "$@"
}

case "${1:-}" in
--state)
    halt_gateway
    xiao image state-read
    ;;
--retest)
    hash="${2:?usage: $0 --retest <slot 1 hash>}"
    halt_gateway
    xiao image state-write "$hash"
    xiao os reset
    ;;
*)
    image="${1:-$REPO/peripheral_hr/build/peripheral_hr/zephyr/zephyr.signed.bin}"
    [ -f "$image" ] || { echo "$image not found: build peripheral_hr first" >&2; exit 1; }
    halt_gateway
    xiao upgrade "$image"
    echo "Uploaded; the XIAO is test-booting it. Check with: $0 --state"
    echo "If slot 1 shows the new image but not active, the test boot reverted: $0 --retest <its hash>"
    ;;
esac
