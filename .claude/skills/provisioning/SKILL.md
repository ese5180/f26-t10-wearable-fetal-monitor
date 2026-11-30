---
name: provisioning
description: Walk a person through setting up the Sonic Squad system or adding devices - a new integration engine (with the demo OpenEMR), a new nRF7002 DK gateway, a new XIAO wearable - and linking a wearable to a patient in OpenEMR. Interactive - the person runs the commands, the agent guides, checks each result and troubleshoots. Use when asked how to provision, onboard, register, set up or replace an engine, gateway, XIAO or OpenEMR, or why a newly set-up device isn't delivering data.
---

# Provisioning: engine, gateway, XIAO, patient

This is a guided, step-by-step process with a person at the keyboard and the
boards on their desk.

## How to run this with the person

**The person runs everything by default.** They type the commands, flash the
boards, click through OpenEMR and read the serial consoles. You explain each
step, give the exact command, say what they should see, check what they paste
back, and decide the next step. Run commands, flash, halt or reset boards, use
Docker, OpenEMR or serial ports yourself **only when the person says so**, and
only for the part they asked for. You may always read repository files to
prepare instructions.

1. **Start by finding out:**
   - which part(s) they're setting up: engine, gateway, XIAO, linking to a
     patient, or several;
   - whether the PKI already exists (`pki/out/` with the CAs). If they aren't
     sure, ask them to run `ls pki/out`;
   - the engine host's LAN address (gateways need it);
   - whether they build with the nRF Connect extension in VS Code or with
     `west` in the devcontainer, and which serial ports their boards appear on
     (`ls /dev/serial/by-id/`).
2. **One step at a time.** Give one step (or a few that belong together), with
   copy-paste commands filled in with their values. Then stop and wait.
3. **Checkpoint after each step.** Say what success looks like and ask them to
   paste the relevant output: a serial number, `engine status`, `auth status`,
   a log line, a screenshot of the card. Don't continue until it matches.
   Each step below lists its **Ask for** and **Expect**.
4. **Use their values.** Serials come from the boards (`engine status`,
   `auth status`). Carry them forward into later commands; never invent one.
5. **On a mismatch,** use the troubleshooting table at the end, explain the
   likely cause in a sentence, and give the fix as the next step.
6. **Secrets:** never ask for or repeat private keys, CA keys, `.env` contents,
   Wi-Fi passwords or the nRF Cloud project key. If they paste one, don't
   repeat it, and suggest they rotate it if it went somewhere shared. Never
   commit `pki/out/`, `.env`, `openemr-client.key`, `*/private.conf` or
   `dfu_private_key.pem`.
7. **Warn before anything irreversible:** re-running `pki/make-certs.sh init`
   makes new CAs and invalidates every provisioned device; a full chip erase
   removes a board's credentials; enabling an OpenEMR API client grants it
   every patient (check its scopes first).
8. **Finish** with the end-to-end check (below) and a short summary: which
   devices were set up, their serials, and anything left to do.

Commands run from the repository root unless noted.

## Background (explain as needed)

The chain is XIAO (wearable) → gateway (nRF7002 DK) → integration engine →
OpenEMR. Trust comes from three certificate authorities made by
`pki/make-certs.sh`:

| CA | Signs | Trusted by |
|---|---|---|
| server CA | the engine's and OpenEMR's HTTPS certificates | gateways (to find the real engine), the engine (to find the real OpenEMR) |
| gateway CA | one certificate per gateway, CN = its serial (Wi-Fi MAC) | the engine (mutual TLS), XIAOs (secure pairing) |
| wearable CA | one certificate per XIAO, CN = its serial (16 hex) | gateways (secure pairing), the engine (readings are signed) |

| | Installed once | Per new device |
|---|---|---|
| Engine | server cert, gateway CA, wearable CA, its OpenEMR client key | nothing: gateways are accepted by CA; each XIAO's certificate is forwarded by the gateway after pairing and stored |
| Gateway | its cert + key, server CA, wearable CA (TF-M Protected Storage) | nothing |
| XIAO | its cert + key, gateway CA (trusted storage, encrypted with its hardware key) | nothing |
| Nurse | | type the XIAO's serial on the patient's Fetal Heart Rate card |

So adding a gateway or XIAO never touches the engine, and a nurse only links
a serial in OpenEMR.

## 1. New engine (and demo OpenEMR)

Once per deployment. The person needs uv, openssl and Docker.

**1.1 PKI.** Only if `pki/out/` has no CAs yet (otherwise skip; see the
warning above):
```bash
pki/make-certs.sh init
```
Then give the engine's certificate the address gateways will use, and
optionally OpenEMR's the address it is opened from (a phone, another PC):
```bash
ENGINE_SANS="IP:<engine LAN IP>" pki/make-certs.sh engine
OPENEMR_SANS="IP:<host LAN IP>" pki/make-certs.sh openemr      # optional
```
- **Ask for:** `ls pki/out`.
- **Expect:** `server-ca.crt`, `gateway-ca.crt`, `wearable-ca.crt` (and their
  `.key`s), `engine.crt/.key`, `openemr.crt/.key`.

**1.2 Start OpenEMR** (`emr-demo/docker-compose.yml`: MariaDB + OpenEMR 8.5,
HTTPS on 9300 with our certificate, our module mounted):
```bash
cd emr-demo && docker compose up -d && cd -
curl --cacert pki/out/server-ca.crt -sI https://localhost:9300/ | head -1
```
The first start takes a few minutes.
- **Ask for:** the `curl` line.
- **Expect:** an `HTTP/1.1 200` or `302` line. A certificate error means the
  container started before the certificates existed: `docker compose up -d
  --force-recreate`.
- Login is admin / pass. Suggest changing it for anything beyond a local demo.

**1.3 OpenEMR settings** (the person clicks through the web UI):
- **Admin → Modules → Manage Modules → Unregistered → Register**, then
  **Install** and **Enable** "Sonic Squad Fetal Monitoring". It stores fetal
  heart rate under its own code and adds the Fetal Heart Rate card.
- **Admin → Config → Connectors**: enable OpenEMR Standard FHIR REST API and
  OpenEMR FHIR System Scopes; set Site Address to `https://localhost:9300` (or
  the address the engine uses). Save.
- **Ask for:** confirmation that the module shows as enabled.

**1.4 Engine setup** (in `integration_engine/`):
```bash
uv sync
cp .env.example .env
uv run sonic-engine openemr register
```
- **Ask for:** the `SONIC_OPENEMR_CLIENT_ID=...` line it prints. It isn't
  secret; the key stays in `openemr-client.key`.
- Have them put that line in `.env` and set `SONIC_HOSPITAL=openemr`.
- Then in OpenEMR, **Admin → System → API Clients** → "Sonic Squad integration
  engine". Ask them to read out the scopes before enabling. **Expect exactly:**
  `api:fhir system/Patient.read system/Encounter.write system/Observation.write system/DeviceAssociation.read`.
  Only then: **Enable Client**.

**1.5 Run it:**
```bash
uv run sonic-engine serve --host 0.0.0.0
```
- **Ask for:** the startup lines.
- **Expect:** it listening on port 8443 and "forwarding to openemr". It uses
  mutual TLS. Signatures are required by default, and the engine needs only
  `wearable-ca.crt` for that.

**1.6 Optional check without hardware:**
```bash
pki/make-certs.sh gateway SIMGW0001
pki/make-certs.sh wearable 5100000000000001
```
Link `5100000000000001` to a test patient (section 4) **first**, then send
live data:
```bash
cd integration_engine && uv run gateway-sim --gateway-serial SIMGW0001 --devices 1 --boot $RANDOM --count 12
```
- **Expect:** `accepted` of about 10 per batch, the card showing values within
  ~20 s, and the engine log showing batches with `0 unverified`.
- Only readings taken **after** the link reach OpenEMR. Don't use
  `--backfill` for this check: `--backfill 10 --count 10` sends only data from
  10 minutes ago, which never shows if the link is newer.
- Always pass `--boot $RANDOM`. The boot number otherwise comes from `--seed`,
  so every run reuses the same batch IDs, and the engine ignores them as
  already seen (`accepted: 0`, all `duplicates`).
- Engine on another machine: add `--url https://<engine host>:8443/v1/ingest`.
  The sim doesn't forward the XIAO's certificate like a real gateway, so copy
  `pki/out/wearables/5100000000000001.crt` (not the key) to that machine's
  `pki/out/wearables/`.

**Engine on another machine:** copy `server-ca.crt`, `engine.crt/.key`,
`gateway-ca.crt` and `wearable-ca.crt` there (never the CA keys), and point
the `SONIC_*` paths at them (`integration_engine/src/sonic_engine/config.py`).

## 2. New gateway (nRF7002 DK)

**2.1 Settings.** `gateway/private.conf`, copied from `private.conf.example`:
- the hospital Wi-Fi SSID and password (WPA2/3 personal; not eduroam);
- the nRF Cloud project key;
- `CONFIG_GATEWAY_ENGINE_HOST` = an address in the engine's certificate
  (`ENGINE_SANS`, step 1.1). It's compiled in.

Don't ask to see the file. Just confirm with them that the three are set.

**2.2 Build and flash a debug build** (it has the provisioning shell):
- board `nrf7002dk/nrf5340/cpuapp/ns`;
- extra Kconfig fragments `overlay-debug.conf;overlay-secure-pairing.conf`;
- pristine build, then **Flash**. With `west`: `west flash -d <build dir> --dev-id <J-Link serial>`.

**Ask for:** that flashing finished without errors.

**2.3 Read its serial.** The DK has two consoles; the application shell is the
second one (`/dev/serial/by-id/*J-Link*-if02`, often `/dev/ttyACM2`). In a
serial terminal at 115200, run `engine status`.
- **Ask for:** the `Gateway serial (certificate CN): ...` line.
- **Expect:** 12 hex characters (the Wi-Fi MAC), and cert/key/wca missing.

**2.4 Certificate and provisioning.** Tell them to **close the serial terminal
first**, because the script needs the port. Then:
```bash
pki/make-certs.sh gateway <gateway serial>
uv run --with pyserial gateway/tools/provision_engine.py --port <app console> --serial <gateway serial>
```
This sends ca (server CA), cert, key and wca (wearable CA) into TF-M Protected
Storage.
- **Ask for:** the script's output.
- **Expect:** `stored ca`, `stored cert`, `stored key`, `stored wca`, then the
  status. It refuses if the board's serial differs from `--serial`.

**2.5 Reset the board** (this clears the shell history that saw the key), then
run `engine status` again.
- **Ask for:** the status.
- **Expect:** ca, cert, key and wca all stored.

**2.6 Optional deployment build:** keep `overlay-secure-pairing.conf` and drop
`overlay-debug.conf`. Credentials survive reflashing; a full chip erase removes
them.

Nothing to do on the engine.

## 3. New XIAO (Seeed XIAO nRF52840 Sense)

**3.1 Settings.** `peripheral_hr/private.conf` with the nRF Cloud project key.

**3.2 Build:**
- board `xiao_ble/nrf52840/sense`;
- fragments `overlay-debug.conf;overlay-secure-pairing.conf`;
- pristine build.

**3.3 Flash by UF2:** double-tap reset, then copy `<build dir>/merged.uf2` to
the drive that appears.
- This writes MCUboot too, which loads the hardware key, so a new XIAO's first
  flash must be UF2, not Bluetooth.
- On first boot the XIAO creates its hardware key and restarts once by itself.

**3.4 Read its serial.** On its USB console (115200,
`/dev/serial/by-id/usb-Zephyr_Project_CDC_ACM_serial_backend_<serial>-if00`,
often `/dev/ttyACM0`), run `auth status`.
- **Ask for:** the `Wearable serial (certificate CN): ...` line.
- **Expect:** 16 hex characters, and gca/cert/key missing.
- If they get `auth: command not found`, the XIAO isn't running this build.
  Usually it was left on an unconfirmed Bluetooth test boot, and MCUboot rolled
  the UF2 back. Have them copy the UF2 a second time. Every build reports
  version 0.1.1, so `auth` existing is the check.

**3.5 Certificate and provisioning.** Close the serial terminal first, then:
```bash
pki/make-certs.sh wearable <xiao serial>
uv run --with pyserial gateway/tools/provision_engine.py --device xiao --port <xiao console> --serial <xiao serial>
```
This sends gca (gateway CA), cert and key into the XIAO's trusted storage.
- **Ask for:** the output.
- **Expect:** `stored gca`, `stored cert`, `stored key`.

**3.6 Reset the XIAO**, then run `auth status` and `fhr`.
- **Ask for:** both outputs.
- **Expect:** gca, cert and key stored. Being readable after a reset proves the
  hardware key is loaded. `fhr` should show "signing on".

**3.7 Heart rate source.** Ask whether this XIAO has a Doppler attached.
- **Doppler attached:** nothing to do (the Doppler is the default), or
  `fhr source doppler` to pin it.
- **Demo XIAO, no Doppler:** run `fhr source sim`. It is saved in the settings
  partition, so resets and firmware updates (FOTA, Bluetooth, UF2) keep it.
  `fhr source default` goes back to the firmware's default.
- **Ask for:** the output of `fhr`.
- **Expect:** `Source: simulated (saved setting)` or `Source: Doppler (...)`.
  Simulated readings reach OpenEMR labelled as simulated (dashed orange line,
  SIMULATED badge, "Fetal Heart rate (simulated)" rows).

**3.8** Suggest labelling the XIAO with its serial for the nurse.

Nothing to do on the engine: the gateway forwards the XIAO's certificate on
its first pairing (`POST /v1/wearables`). Later firmware updates go through the
gateway (nRF Cloud release) or `peripheral_hr/tools/ble_update.sh` (see the
`xiao-ble-update` skill).

## 4. Link a wearable to a patient (OpenEMR)

**4.1** The patient exists in OpenEMR (Patient → New/Search).

**4.2 Pairing.** Put the XIAO in range of a provisioned gateway; it pairs by
itself.
- **Ask for:** what the XIAO's **blue** LED is doing.
- **Expect:** solid. Blinking means it's still looking for a gateway; off for
  10 s means a pairing was refused. The green LED by USB is the charger.
- If it doesn't go solid, ask for the gateway log.

**4.3 Link.** Open the patient. On the dashboard **Fetal Heart Rate** card,
enter the XIAO's serial and link it. OpenEMR is the source of truth; the engine
syncs links every 15 s.

**4.4 Check.**
- **Ask for:** what the card shows after about 20 s.
- **Expect:** a current value and the last 10 minutes; **Full trace** opens the
  whole trace.
- Readings are filed under the patient from the link time on; data taken
  before linking stays with the engine.
- Per-minute summaries go into the encounter "Continuous fetal monitoring"
  (Observation form, LOINC 55283-6).

**4.5 Unlink.** When monitoring ends, use **Unlink** on the same card. The XIAO
can then be linked to another patient.

## End-to-end check

Ask for these (whichever apply) before calling the setup done:

| Where | Expect |
|---|---|
| Gateway log | `Paired with XIAO <serial> (certificate verified, level 4)`, `Engine has XIAO <serial>'s certificate`, `XIAO <serial> ready`, `Engine accepted batch …` every 10 s |
| XIAO console | `Secure pairing: paired with gateway <serial> (level 4)`; `fhr`: waiting under ~20, signing on, gateway subscribed |
| Engine log | `certificate registered`, then batches with `0 unverified` |
| `uv run sonic-engine devices` (in `integration_engine/`) | the XIAO, its patient, recent latest values, nothing failed |
| OpenEMR | the card updating every 5 s |

## Troubleshooting

| Symptom (what they paste) | Cause / next step |
|---|---|
| Provisioning: `device reports readiness to read but returned no data`, or port busy | A serial terminal (VS Code) holds the port: close it and rerun |
| Provisioning: `serial is X, not Y` | Certificate made for another board: `make-certs.sh` with the serial the board printed |
| XIAO: `auth: command not found` | Not running the secure build (old image, or a UF2 rolled back by MCUboot): copy the UF2 again |
| XIAO resets (Memfault reboot reason 0x800B) on `auth cred end` | Old build with 2 KB stacks: rebuild from current sources (the overlays set 4 KB) |
| Gateway: `Failed to parse certificate … -0x2180` | Old build without PEM parsing: rebuild from current sources |
| Gateway drops the XIAO: `no secure pairing service` | The XIAO was built without `overlay-secure-pairing.conf` (both sides need it, or neither) |
| Gateway: `XIAO refused: … not provisioned` | The XIAO has no credentials: step 3.5 |
| Engine: `unverified` readings | Signed by the wrong key, altered, or unsigned (XIAO without credentials). `held` readings: the certificate hasn't arrived yet; it comes with the XIAO's next pairing (held 1 h) |
| Engine 401 from OpenEMR, or nothing in OpenEMR | API client not enabled, scopes differ, or `SONIC_OPENEMR_CLIENT_ID` wrong (step 1.4) |
| Gateway can't reach the engine | `CONFIG_GATEWAY_ENGINE_HOST` isn't in the engine certificate's SANs, the engine isn't on `--host 0.0.0.0`, or a firewall blocks 8443 |
| Data gaps after an engine outage | Should fill in by themselves (the XIAO buffers 3 h and resends anything unacknowledged for 30 s). If not, the XIAO runs older firmware |

More detail: `contract/README.md` (data and delivery),
`common/sonic_auth/README.md` (secure pairing, key storage),
`gateway/README.md`, `integration_engine/README.md`,
`emr-demo/oe-module-sonic/README.md`.
