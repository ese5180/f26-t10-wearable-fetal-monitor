/*
 * Fetal heart rate over Bluetooth: the XIAO's custom service, shared by
 * peripheral_hr/ (sends) and gateway/ (receives). Plain C, no Zephyr, so the
 * host test (test/) checks it against the engine's Python version.
 *
 * Service (UUIDs below), on the level 4 link after secure pairing:
 *
 *   Data     notify  one batch per notification (format below)
 *   Control  write   the gateway's acknowledgements (below)
 *
 * The XIAO takes one reading per second, numbered from 0 at boot (seq), and
 * keeps every reading until the gateway acknowledges it (up to
 * CONFIG_WEARABLE_FHR_BUFFER_SECS). Readings are sent in batches of
 * FHR_BATCH_LEN that start at a multiple of FHR_BATCH_LEN, so a batch sent
 * again is the same batch. The gateway acknowledges only once the
 * integration engine has accepted the readings, so nothing is lost when a
 * gateway goes away, and the engine drops readings it already has.
 *
 * Order (fhr_ledger.h): the newest batch goes first, as soon as it is
 * complete, so the current heart rate is never stuck behind a backlog; the
 * backlog follows newest to oldest, at most FHR_WINDOW readings (live
 * included) waiting for acknowledgement at a time, one batch of them kept
 * free for live data. Each batch is acknowledged individually (ranges), and
 * on a new subscription everything unacknowledged is sent again.
 *
 * Control writes:
 *
 *   [FHR_CTRL_ACK][next seq u32]          every reading before next seq
 *                                         (the first version; still accepted)
 *   [FHR_CTRL_ACK_RANGES][n u8]           n ranges, each [seq u32][count u8]:
 *                                         readings seq .. seq+count-1
 *
 * Batch (little-endian):
 *
 *   0   u8    version (FHR_WIRE_VERSION)
 *   1   u32   seq of the first reading
 *   5   i64   t0: time of the first reading, Unix ms (UTC), XIAO clock
 *   13  u16   dt_ms between readings (1000)
 *   15  u8    n readings (1..FHR_BATCH_LEN)
 *   16  u8    flags: FHR_FLAG_SIMULATED (readings made up, not measured)
 *   17  u8[n] bpm, 0 = no heart rate detected
 *   ..  u8    signature length (0: unsigned)
 *   ..  sig   ECDSA P-256 / SHA-256, DER, over FHR_SIGN_LABEL followed by
 *             bytes 0 .. 17+n (the "body"), with the XIAO's wearable key
 *
 * The flags are signed, so a simulated batch can't be passed off as measured
 * on the way to the engine. Only this version is accepted (version 1, before
 * the flags byte, is not).
 *
 * The engine checks the signature against the XIAO's certificate
 * (contract/README.md), so it doesn't need to trust the gateway (SEC 04).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FHR_WIRE_VERSION 2
#define FHR_FLAG_SIMULATED 0x01
#define FHR_BATCH_LEN    5
#define FHR_DT_MS        1000
#define FHR_WINDOW       20 /* readings in flight past the last acknowledgement */
#define FHR_SIG_MAX      72
#define FHR_BODY_MAX     (17 + FHR_BATCH_LEN)
#define FHR_MSG_MAX      (FHR_BODY_MAX + 1 + FHR_SIG_MAX)
#define FHR_SIGN_LABEL   "SonicFHR1"

#define FHR_CTRL_ACK        1
#define FHR_CTRL_ACK_LEN    5
#define FHR_CTRL_ACK_RANGES 2
#define FHR_ACK_RANGES_MAX  8
#define FHR_ACK_RANGES_LEN(n) ((size_t)(2 + 5 * (n)))

#define BT_UUID_SONIC_FHR_VAL \
	BT_UUID_128_ENCODE(0x3b8a6f10, 0x7c1e, 0x4d2b, 0x9f47, 0x5a0c2e8d1b10)
#define BT_UUID_SONIC_FHR_DATA_VAL \
	BT_UUID_128_ENCODE(0x3b8a6f10, 0x7c1e, 0x4d2b, 0x9f47, 0x5a0c2e8d1b11)
#define BT_UUID_SONIC_FHR_CTRL_VAL \
	BT_UUID_128_ENCODE(0x3b8a6f10, 0x7c1e, 0x4d2b, 0x9f47, 0x5a0c2e8d1b12)

struct fhr_range {
	uint32_t seq;
	uint8_t count;
};

struct fhr_batch {
	uint8_t flags; /* FHR_FLAG_* */
	uint32_t seq;
	int64_t t0_ms;
	uint16_t dt_ms;
	uint8_t n;
	uint8_t v[FHR_BATCH_LEN];
	uint8_t sig_len;
	uint8_t sig[FHR_SIG_MAX];
};

/* The signed part (without the label). out: FHR_BODY_MAX bytes. Returns its length. */
size_t fhr_wire_body(const struct fhr_batch *b, uint8_t *out);

/* Whole notification. out: FHR_MSG_MAX bytes. Returns its length, 0 if b is invalid. */
size_t fhr_wire_encode(const struct fhr_batch *b, uint8_t *out);

/* Parse a notification. False if malformed. */
bool fhr_wire_decode(const uint8_t *in, size_t len, struct fhr_batch *b);

/* Control write: acknowledge every reading before next_seq. out: FHR_CTRL_ACK_LEN bytes. */
void fhr_wire_ack(uint32_t next_seq, uint8_t *out);

/* Parse a control write. False if malformed. */
bool fhr_wire_parse_ack(const uint8_t *in, size_t len, uint32_t *next_seq);

/* Control write: acknowledge n ranges (n <= FHR_ACK_RANGES_MAX). out:
 * FHR_ACK_RANGES_LEN(n) bytes. Returns the length.
 */
size_t fhr_wire_ack_ranges(const struct fhr_range *r, size_t n, uint8_t *out);

/*
 * Parse either kind of control write into ranges (a cumulative ack is
 * returned as *cumulative = true with ranges[0].seq = next seq, count 0).
 * False if malformed.
 */
bool fhr_wire_parse_ctrl(const uint8_t *in, size_t len, struct fhr_range *ranges, size_t *n,
			 bool *cumulative);
