# Gateway (nRF7002 DK)

Connects up to 4 XIAO wearables over Bluetooth and relays them to nRF Cloud
(Memfault) over Wi-Fi:

- **Telemetry:** each XIAO's coredumps, metrics, logs and events (Memfault
  chunks over the Memfault Diagnostic Service, MDS) are uploaded to nRF Cloud
  *as that XIAO*, under its own serial.
- **XIAO updates:** the gateway asks nRF Cloud for each XIAO's release and
  streams it to the XIAO over MCUmgr SMP. No phone needed.
- **Gateway updates:** its own FOTA from nRF Cloud, as before.
- **Fetal heart rate:** each XIAO's signed readings (its own fetal heart rate
  service) go to the integration engine (`../integration_engine/`) every 10
  seconds, over HTTPS with mutual TLS, and are acknowledged back to the XIAO
  once the engine has them.
- **Time:** SNTP for the gateway, served to the XIAOs over the Bluetooth
  Current Time Service so their Memfault events and heart rate readings have
  real timestamps.

## Source layout

| Path | What it does |
|---|---|
| `src/main.c` | Start-up order only |
| `src/net.c` | Wi-Fi connect; tells the uplink when the Internet is reachable |
| `src/time_sync.c` | SNTP, and the Current Time Service the XIAOs read |
| `src/metrics.c` | Gateway heartbeat metrics (`memfault_metrics_heartbeat_config.def`) |
| `src/ble/central.c` | Scans for XIAOs (by our fetal heart rate service UUID; other teams' devices share the MDS UUID), connects, pairs, discovers services |
| `src/ble/link.h` | One Bluetooth connection and its GATT clients |
| `src/ble/mds_client.c` | Reads a XIAO's serial/project key, receives its chunks, pauses/resumes its stream |
| `src/ble/fhr_client.c` | The XIAO's fetal heart rate service: signed batches into `uplink/vitals.c`, acknowledgements back |
| `src/ble/smp_bt_client.c` | MCUmgr SMP *client* transport over GATT (Zephyr only has a server one) |
| `src/xiao/xiao.c` | Registry of XIAOs, keyed by Memfault serial; outlives connections |
| `src/xiao/xiao_ota.c` | XIAO update state machine and queue |
| `src/uplink/uplink.c` | The uplink thread: every HTTPS request to Memfault |
| `src/uplink/relay.c` | Per-XIAO chunk queues and flow control |
| `src/uplink/mflt_identity.c` | Makes Memfault requests on behalf of a XIAO (`mflt_as()`) |
| `src/uplink/vitals.c` | Fetal heart rate queues, batches, POST to the integration engine |
| `src/uplink/vitals_json.c` | Batch JSON (contract), host-tested in `tests/vitals_json/` |
| `src/uplink/engine_creds.c` | Engine TLS credentials in TF-M Protected Storage |
| `src/uplink/engine_shell.c` | `engine` shell commands (debug build) |

Each header starts with a comment explaining its part in more detail.

## Threads

| Thread | Runs |
|---|---|
| Bluetooth RX | All Bluetooth callbacks: connection setup, chunk queueing (`relay_push`), fetal heart rate batches (`vitals_record_batch`) |
| **uplink** (`src/uplink/uplink.c`) | All Memfault HTTPS (gateway data, XIAO chunks, release checks), SNTP, OTA steps, integration engine batches |
| fota_download | Firmware downloads (gateway's own, or streaming a XIAO image) |
| MCUmgr SMP work queue | SMP requests and responses for XIAO updates |
| System work queue | MDS stream pause/resume writes |

Only the uplink thread talks to Memfault. That keeps the gateway's and the
XIAOs' identities from mixing (see `src/uplink/mflt_identity.h`), keeps at
most one TLS connection open from it (the second TLS context is for a
download), and keeps long HTTPS requests off the system work queue. It
replaces the Memfault SDK's periodic upload thread.

## Telemetry relay

```
XIAO ──MDS notify──▶ BT RX: relay_push() ──per-XIAO FIFO──▶ uplink: drain round
                                                             1. gateway's own data
                                                             2. ≤8 chunks per XIAO, as that XIAO
```

- One TLS connection per round; the identity switches per XIAO.
- Each XIAO's chunks stay in order; all XIAOs share a pool of 48 chunk buffers.
- MDS has no acknowledgements, so instead of dropping chunks when the pool
  fills, the gateway pauses a XIAO's stream (high water 16 chunks, or fewer
  than 6 buffers free) and resumes it at 4. While paused, data waits on the XIAO.
- A XIAO that disconnects keeps its registry record, so its queued chunks are
  still uploaded and it gets the same record when it reconnects.
- If Wi-Fi drops, uploads retry with backoff (30 s up to 10 min).

## Fetal heart rate to the integration engine

```
XIAO ──FHR notify──▶ BT RX: vitals_record_batch() ──per-XIAO queue──▶ uplink, every 10 s:
     ◀──acknowledge─────────────────────────────────────────────────  one batch (contract JSON),
                                                                       POST https://<engine>:8443/v1/ingest
```

- The XIAO's own fetal heart rate service (`../common/fhr_wire/fhr_wire.h`)
  sends one reading per second in batches of 5. The XIAO numbers,
  timestamps and signs each batch (SEC 04), and the gateway passes them on
  unchanged; the engine checks the signatures. The engine makes the live
  trace and the per-minute summaries for OpenEMR: the gateway does no
  averaging and needs no clock of its own for the readings.
- **Nothing is lost:** the XIAO keeps its readings (3 hours) until the gateway
  acknowledges them, and the gateway acknowledges only after the engine
  accepted the POST that carried them. If the gateway loses power or the
  connection drops first, the XIAO resends on its next connection (to this
  or another gateway) and the engine drops the repeats (contract
  "Delivery"). The XIAO sends at most 20 readings past its last
  acknowledgement, so each XIAO's queue here holds 4 batches.
- **Live first, then catching up:** after a gap, the XIAO sends its newest
  batch first, then the backlog newest to oldest, a few batches per
  acknowledgement; each batch is acknowledged on its own. While a POST holds
  old readings (or a full backlog window), the next one goes after 1 s
  (`CONFIG_GATEWAY_VITALS_CATCHUP_MS`) instead of 10 s, so a backlog drains
  at several times real time while the current value stays live.
- **Wearable certificates:** right after a XIAO's handshake, the gateway
  posts the certificate it received to the engine (`/v1/wearables`), so the
  engine can check that XIAO's signatures without any setup. One shared slot
  (560 B), as handshakes run one at a time.
- The batch format is `../contract/README.md`; `tests/vitals_json/run.py`
  checks the gateway's JSON against the contract schema on the host.
- A batch is kept unchanged (same `batch_id`, `<serial>-<boot>-<seq>`) until
  the engine accepts it. 400/413/422 drop it (the engine will never take it;
  its readings are acknowledged too, so the XIAO doesn't resend them
  forever); anything else is retried after 30 s, doubling to 10 min, while
  the XIAOs keep their readings. Batches go every 10 s
  (`CONFIG_GATEWAY_VITALS_PERIOD_SECS`).
- **Mutual TLS.** The gateway checks that the engine's certificate chains to
  our server CA and names `CONFIG_GATEWAY_ENGINE_HOST`, and presents its own
  certificate, whose CN must be the gateway's serial (its Wi-Fi MAC, as in
  Memfault). ECDSA P-256, TLS 1.2.
- **Credentials in secure storage (SEC 03).** The server CA, the gateway's
  certificate and its private key are in TF-M Protected Storage (encrypted
  with a key derived from the chip's hardware unique key), never in the
  firmware image. They survive reboots and firmware updates; a full chip
  erase removes them. At boot they are loaded into the TLS credential store
  (`src/uplink/engine_creds.c`), which also keeps the boot counter.

### Setting it up

1. Certificates (on the computer, see `../pki/make-certs.sh`): the engine's
   must name the address the gateway uses, and the gateway's is named after
   its serial (a debug build prints it at boot, or run `engine status`):
   ```bash
   ENGINE_SANS="IP:10.0.0.64" pki/make-certs.sh engine
   pki/make-certs.sh gateway <gateway serial>
   ```
2. `private.conf`: `CONFIG_GATEWAY_ENGINE_HOST="10.0.0.64"`.
3. Flash a **debug** build (it has the shell), then provision once:
   ```bash
   uv run --with pyserial gateway/tools/provision_engine.py --port /dev/ttyACM1 --serial <gateway serial>
   ```
   Reset the board afterwards. The release build uses the stored credentials.
4. Run the engine so the gateway can reach it:
   `uv run sonic-engine serve --host 0.0.0.0` (in `../integration_engine/`).

Shell (debug build): `engine status`, `engine send` (a batch now),
`engine cred begin|line|end|delete`. There is no command that reads a
credential back.

## XIAO updates

One XIAO at a time (fota_download and the SMP client are single instances).
Every hour, and when a XIAO connects, the gateway reads the XIAO's hardware
version, software type and version over SMP (Memfault MCUmgr group 128) and
asks nRF Cloud for a release as that XIAO. XIAOs with an update wait in a
queue while one is updated; their telemetry keeps flowing.

```
IDLE ─release found─▶ QUEUED ─its turn─▶ ACTIVE ─image sent, reset─▶ REBOOTING
  ▲                                                                      │
  └──────────── reconnects: new version → confirm / old version → reverted
```

- The image streams from nRF Cloud straight into the XIAO's slot 1 (no copy
  on the gateway). The download URL is fetched right before, since it expires.
- The XIAO's MDS stream is paused during the transfer.
- MCUboot runs the new image in test mode; the gateway confirms it once the
  XIAO reconnects with the new version. If it comes back on the old version,
  MCUboot reverted it, and the gateway won't retry that update for 24 hours.
- An interrupted transfer (disconnect, network) is retried after 5 minutes.
- The gateway's own update waits while a XIAO update is in progress, and
  queued XIAO chunks are uploaded before the gateway reboots into its update.

Release setup in nRF Cloud: hardware version `xiao_ble`, software type
`wearable` (from `peripheral_hr/prj.conf`), and upload the XIAO's
`zephyr.elf` for each version so its coredumps can be decoded.

## Configuration

Tunables are in `Kconfig` (menu "Gateway"): number of XIAOs, relay buffer
sizes and watermarks, tick and release-check intervals, OTA timeouts, SNTP
server, and the integration engine (host, port, slot length, backlog, batch
period and buffer). The Bluetooth controller on the network core is configured in
`sysbuild/ipc_radio.conf` (4 connections, 251-byte packets).

Measured on NCS 3.4 (release build, `prj.conf`): app 496 KB flash (64% of
760 KB), 377 KB RAM (92% of 400 KB); TF-M 127 KB of its 127.5 KB region
(99.6%, ECDSA for the engine link added 16 KB). The debug build
(`overlay-debug.conf`) uses 90% flash, 97.5% RAM. The relay buffer pool
(`CONFIG_GATEWAY_RELAY_CHUNK_COUNT`, 12 KB) is the easiest RAM to trim; TF-M
needs its region enlarged in `boards/nrf7002dk_nrf5340_cpuapp_ns.overlay`
before anything else is added to the secure side.

## Building

```
west build -b nrf7002dk/nrf5340/cpuapp/ns gateway
west build -b nrf7002dk/nrf5340/cpuapp/ns gateway -- -DEXTRA_CONF_FILE=overlay-debug.conf
```

`private.conf` (git-ignored, see `private.conf.example`) holds the Wi-Fi
credentials and nRF Cloud project key. The debug overlay adds shells (Wi-Fi,
net, `mflt`), full logging, and the per-XIAO log messages.

## Known limits

- MDS serves one client at a time, and the XIAO accepts one connection, so
  nRF Connect Device Manager can't reach a XIAO while the gateway holds it.
- The XIAO's "sync success" metrics can't tell whether its data reached
  nRF Cloud: MDS has no acknowledgement back to the XIAO.
- The debug shell's `mflt` commands use the gateway's project key. If a XIAO
  were ever in a different nRF Cloud project, don't run them during uploads.
- Queued XIAO chunks are in RAM: a gateway reset loses them (they were
  already sent by the XIAO).
