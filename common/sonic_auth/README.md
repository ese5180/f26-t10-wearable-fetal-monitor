# Secure pairing between gateways and wearables

Off by default. With it on, a gateway pairs only with XIAOs that hold a
wearable certificate, and a XIAO gives its Memfault data, heart rate and
clock requests only to gateways that hold a gateway certificate. Any
genuine gateway works with any genuine XIAO (roaming), and nothing is stored
per pair.

## How it works

1. The gateway connects and exchanges the ATT MTU.
2. Before any pairing, the two run a certificate handshake (`sonic_auth.c`)
   over one unprotected characteristic on the XIAO. Each side shows its
   certificate and signs the handshake with its private key. The gateway
   accepts only certificates from the wearable CA, the XIAO only ones from
   the gateway CA. Fresh one-time keys encrypt the rest of the handshake.
3. Inside that encrypted channel each side sends its Bluetooth
   out-of-band (OOB) pairing data. The XIAO sends its data last, only after
   the gateway has proved itself.
4. The gateway pairs in LE Secure Connections OOB mode, which reaches
   security level 4 (authenticated). Someone in the middle doesn't have the
   OOB data, so they can't complete it.
5. The gateway reads the XIAO's Memfault serial and drops the link if it
   isn't the serial in the XIAO's certificate (its CN).

On the XIAO, MDS, the heart rate notifications and the gateway clock need
that level 4 link. Phones can still pair the old way (Just Works) to update
firmware with MCUmgr, but they get no patient data. SMP stays open so
`peripheral_hr/tools/ble_update.sh` keeps working; MCUboot still only boots
signed images.

Code: `gateway/src/ble/secure_pairing.c` (initiator, called from
`central.c`), `peripheral_hr/src/secure_pairing.c` (responder),
`peripheral_hr/src/wearable_creds.c` (XIAO credential storage).

## Setting it up

1. Certificates. `pki/make-certs.sh init` makes the wearable CA (if it
   doesn't exist yet). Then make one certificate per XIAO, named by its
   serial (`auth status` in the XIAO shell prints it):

       pki/make-certs.sh wearable <xiao serial>

2. Build both boards with the secure-pairing overlay (plus the debug overlay
   for the provisioning shell):

       -DEXTRA_CONF_FILE="overlay-debug.conf;overlay-secure-pairing.conf"

3. Provision. The gateway gets the wearable CA as `wca` (plus its usual engine
   credentials); the XIAO gets the gateway CA as `gca` and its own
   certificate and key:

       uv run --with pyserial gateway/tools/provision_engine.py --port /dev/ttyACM2 --serial <gateway serial>
       uv run --with pyserial gateway/tools/provision_engine.py --device xiao --port /dev/ttyACM0 --serial <xiao serial>

4. Reset both. The gateway log shows
   `Paired with XIAO <serial> (certificate verified, level 4)`, the XIAO
   console `Secure pairing: paired with gateway <serial> (level 4)`.

Both boards must have the overlay, or neither. A gateway with it drops XIAOs
without it ("no secure pairing service").

## Where the keys live

- Gateway: TF-M Protected Storage, encrypted with a key derived from the
  chip's hardware unique key, the same as the engine credentials.
- XIAO (nRF52840, no TF-M): NCS trusted storage. This is the same PSA
  Protected Storage API, stored encrypted (ChaCha20-Poly1305) in the settings
  partition. The storage key is derived from the chip's hardware unique key
  (HUK) in the CryptoCell:
  - On its first run, the app writes a random HUK to its own flash page
    (`hw_unique_key` at 0xf3000) and restarts.
  - From then on, MCUboot loads the HUK into the CryptoCell at every boot and
    locks the page until the next reset (`peripheral_hr/mcuboot_huk/`). The
    app can use the key but can't read it.
  - Adding this hook changes MCUboot, so the XIAO has to be flashed once with
    `merged.uf2`. Bluetooth updates don't replace MCUboot.
  - If the HUK page or the whole chip is erased, the stored credentials can
    no longer be read: provision again.
  - The debug port isn't locked (APPROTECT), so someone with a debugger
    could still dump the running chip. Lock it for production.

## Testing

`test/run.sh <gateway serial> <xiao serial>` (in the NCS devcontainer) runs
the handshake on the PC against the real certificates in `pki/out`. It checks
the genuine pair, wrong CAs, wrong roles, tampering and a key swap in the
middle.
