---
name: xiao-ble-update
description: Update the XIAO wearable's firmware over Bluetooth from the host (no UF2 double-tap, works unattended), and flash the nRF7002 DK gateway over USB. Use when asked to flash, update or test new peripheral_hr (XIAO) firmware, or to flash the gateway, especially when nobody is at the boards.
---

# Updating the XIAO over Bluetooth (and flashing the gateway)

Only flash when the user has asked for it in this task; otherwise build only
(see the project memory on not flashing).

## The XIAO (peripheral_hr)

The XIAO's USB port is just its console (`/dev/ttyACM0`,
`/dev/serial/by-id/usb-Zephyr_Project_CDC_ACM_serial_backend_<serial>-if00`). A
cable flash needs a physical double-tap of reset (UF2), so update it over
Bluetooth with MCUmgr SMP instead:

1. Build into the real build directory, in the NCS devcontainer (see the
   memory on the devcontainer build environment):
   `west build -p -b xiao_ble/nrf52840/sense -d <repo>/peripheral_hr/build <repo>/peripheral_hr [-- -DEXTRA_CONF_FILE="..."]`
2. On the host: `peripheral_hr/tools/ble_update.sh`. It halts the gateway DK
   (the XIAO accepts only one connection), finds the XIAO by name (its private
   address changes on every advertising restart), and runs
   `uvx smpmgr --ble <addr> upgrade <zephyr.signed.bin>`.
3. Check: `peripheral_hr/tools/ble_update.sh --state`. The new image should be
   slot 0 and active. If it's in slot 1 and not active, the test boot reverted
   (seen once): `peripheral_hr/tools/ble_update.sh --retest <slot 1 hash>`.
4. Check the console for the startup lines: read the by-id device in a loop
   that reopens it, since it re-enumerates on every reset. The boot banner
   prints before you can attach, so prefer `--state` or a feature's own log line.

The image is a **test** boot: MCUboot reverts to the previous image on the
next XIAO reset unless it is confirmed. That is the safety net when unattended.
Confirm only when the user wants it kept (`smpmgr image state-write --confirm`).

This needs the XIAO's SMP service open to unauthenticated links
(`CONFIG_MCUMGR_TRANSPORT_BT_PERM_RW`, the default). If a build requires
authenticated links for SMP, the host can't update it this way.

## The gateway (nRF7002 DK, J-Link serial 1050700558)

In the devcontainer:
`west build -p -b nrf7002dk/nrf5340/cpuapp/ns -d <repo>/gateway/build <repo>/gateway [-- -DEXTRA_CONF_FILE="overlay-debug.conf;..."]`
then `west flash -d <repo>/gateway/build --dev-id 1050700558`. It erases only
the ranges the firmware uses, so credentials in TF-M Protected Storage
survive. Flashing also releases a halt.

Consoles (115200): `/dev/ttyACM1` (if00) is TF-M, `/dev/ttyACM2` (if02) is the
application shell (`engine status`, `kernel reboot cold`). Commands can be sent
with `printf 'cmd\r\n' > /dev/ttyACM2` while another process reads the port.

## Gotchas

- `nrfutil device list` in the devcontainer shows what's connected. The DK
  may be unplugged; check before planning a flash.
- Don't chain `sleep`s in one Bash call; loop on a condition, or run the
  console capture in the background.
- After testing, the build directories hold whatever configuration was last
  built; tell the user so they can rebuild with their usual settings.
- Secure pairing (`overlay-secure-pairing.conf`, see `common/sonic_auth/README.md`)
  must be on both boards or neither: a gateway with it drops XIAOs without it.
  A secure XIAO also needs its credentials (`auth status` on `/dev/ttyACM0`).
  The Bluetooth update path is unchanged (SMP stays open).
- Never leave the XIAO on an unconfirmed test boot before a UF2 flash. The
  UF2 flash doesn't rewrite the swap status at the end of slot0, so MCUboot
  reverts the freshly flashed app on its next reset, swapping the old image
  back in. Confirm or revert first, or flash the UF2 twice (the revert marks
  the swap done, so a second UF2 flash sticks). Every build reports version
  0.1.1, so check for a feature, e.g. whether `auth status` exists.
- With secure pairing, the first run of a new app writes the hardware unique
  key and restarts. If that run is an unconfirmed Bluetooth test boot, the
  restart reverts it; retest it once more (the key is in place by then), then
  confirm.
