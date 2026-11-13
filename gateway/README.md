# Gateway (nRF7002 DK)

Connects up to 4 XIAO wearables over Bluetooth and relays them to nRF Cloud
(Memfault) over Wi-Fi:

- **Telemetry:** each XIAO's coredumps, metrics, logs and events (Memfault
  chunks over the Memfault Diagnostic Service, MDS) are uploaded to nRF Cloud
  *as that XIAO*, under its own serial.
- **XIAO updates:** the gateway asks nRF Cloud for each XIAO's release and
  streams it to the XIAO over MCUmgr SMP. No phone needed.
- **Gateway updates:** its own FOTA from nRF Cloud, as before.
- **Time:** SNTP for the gateway, served to the XIAOs over the Bluetooth
  Current Time Service so their Memfault events have real timestamps.

## Source layout

| Path | What it does |
|---|---|
| `src/main.c` | Start-up order only |
| `src/net.c` | Wi-Fi connect; tells the uplink when the Internet is reachable |
| `src/time_sync.c` | SNTP, and the Current Time Service the XIAOs read |
| `src/metrics.c` | Gateway heartbeat metrics (`memfault_metrics_heartbeat_config.def`) |
| `src/ble/central.c` | Scans for XIAOs (by the MDS UUID), connects, pairs, discovers services |
| `src/ble/link.h` | One Bluetooth connection and its GATT clients |
| `src/ble/mds_client.c` | Reads a XIAO's serial/project key, receives its chunks, pauses/resumes its stream |
| `src/ble/hrs_client.c` | Heart rate notifications (debug log) |
| `src/ble/smp_bt_client.c` | MCUmgr SMP *client* transport over GATT (Zephyr only has a server one) |
| `src/xiao/xiao.c` | Registry of XIAOs, keyed by Memfault serial; outlives connections |
| `src/xiao/xiao_ota.c` | XIAO update state machine and queue |
| `src/uplink/uplink.c` | The uplink thread: every HTTPS request to Memfault |
| `src/uplink/relay.c` | Per-XIAO chunk queues and flow control |
| `src/uplink/mflt_identity.c` | Makes Memfault requests on behalf of a XIAO (`mflt_as()`) |

Each header starts with a comment explaining its part in more detail.

## Threads

| Thread | Runs |
|---|---|
| Bluetooth RX | All Bluetooth callbacks: connection setup, chunk queueing (`relay_push`) |
| **uplink** (`src/uplink/uplink.c`) | All Memfault HTTPS (gateway data, XIAO chunks, release checks), SNTP, OTA steps |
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
server. The Bluetooth controller on the network core is configured in
`sysbuild/ipc_radio.conf` (4 connections, 251-byte packets).

Measured on NCS 3.4 (release build, `prj.conf`): app 490 KB flash (63% of
760 KB), 371 KB RAM (91% of 400 KB). The relay buffer pool
(`CONFIG_GATEWAY_RELAY_CHUNK_COUNT`, 12 KB) is the easiest RAM to trim.
The debug build (`overlay-debug.conf`) uses 89% flash, 95% RAM.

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
