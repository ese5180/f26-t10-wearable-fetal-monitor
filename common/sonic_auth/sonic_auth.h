/*
 * Certificate handshake between a gateway and a wearable, ending with each
 * side holding the other's Bluetooth out-of-band (OOB) pairing data. Pairing
 * with that data in LE Secure Connections' OOB mode then authenticates the
 * Bluetooth link itself (security level 4), so every GATT service on it is
 * protected against an attacker in the middle, and any genuine gateway can
 * pair with any genuine wearable (roaming; nothing is stored between
 * connections).
 *
 * Shared by gateway/ (initiator) and peripheral_hr/ (responder); transport
 * is the caller's job. README.md here is the plain-English version and the
 * setup steps; this is SIGMA-I (the key exchange of IKEv2, TLS 1.3 and Matter's
 * certificate sessions), with ECDH P-256, ECDSA P-256 / SHA-256 signatures,
 * HKDF-SHA256 and AES-128-GCM:
 *
 *   M1 G->W  eG, nG
 *   M2 W->G  eW, nW, AEAD_K2( certW, sigW )          sigW over H(TH1, certW)
 *   M3 G->W  AEAD_K3( certG, sigG, oobG )            sigG over H(TH2, certG)
 *   M4 W->G  AEAD_K4( oobW )                         sent only once G is verified
 *
 *   e*: one-time ECDH keys; n*: random; Z = ECDH(eG, eW)
 *   TH1 = H(M1 | eW | nW), TH2 = H(TH1 | certW | sigW), TH3 = H(TH2 | certG | sigG)
 *   Kn = HKDF(Z, salt = THn-1, info = "SonicSigma<n>") -> AES key + nonce;
 *   each AEAD also authenticates its transcript hash.
 *
 * Each signature covers both one-time keys (through the transcript), so a
 * relay in the middle can't reuse it, and the certificates must chain to the
 * expected CA: a gateway accepts only wearable-CA certificates, a wearable only
 * gateway-CA ones. Validity dates are not checked (devices may not know the
 * date yet; certificate lifetime is out of scope).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <psa/crypto.h>

#define SONIC_AUTH_OOB_LEN 32 /* struct bt_le_oob_sc_data: r (16) + c (16) */
#define SONIC_AUTH_MSG_MAX 1024
#define SONIC_AUTH_CN_MAX  40

/* sonic_auth_process() results */
#define SONIC_AUTH_CONTINUE 0 /* send out (if any) and wait for the next message */
#define SONIC_AUTH_DONE     1 /* finished: peer verified, peer_oob valid (send out if any) */

/* PEM credentials, each NUL-terminated, lengths including the NUL */
struct sonic_auth_creds {
	const char *ca;   /* the CA the PEER's certificate must chain to */
	size_t ca_len;
	const char *cert; /* our certificate */
	size_t cert_len;
	const char *key;  /* our private key */
	size_t key_len;
};

struct sonic_auth {
	bool initiator;
	int state;
	const struct sonic_auth_creds *creds;
	psa_key_id_t eph;
	uint8_t eph_pub[65];
	uint8_t peer_eph[65];
	uint8_t nonce[32];
	uint8_t peer_nonce[32];
	uint8_t z[32];
	uint8_t th[32];
	uint8_t oob[SONIC_AUTH_OOB_LEN];      /* ours, given to sonic_auth_init() */
	uint8_t peer_oob[SONIC_AUTH_OOB_LEN]; /* valid after SONIC_AUTH_DONE */
	char peer_cn[SONIC_AUTH_CN_MAX];      /* peer certificate's CN (its serial) */
	/*
	 * Optional, set by the caller after sonic_auth_init(): where to copy the
	 * peer's certificate (DER) once it has been verified. peer_cert_len
	 * stays 0 if it didn't fit. (The gateway forwards the wearable's to the
	 * integration engine.)
	 */
	uint8_t *peer_cert;
	size_t peer_cert_cap;
	size_t peer_cert_len;
};

/* oob: our LE SC OOB data (r then c) from bt_le_oob_get_local() */
void sonic_auth_init(struct sonic_auth *a, bool initiator, const struct sonic_auth_creds *creds,
		     const uint8_t oob[SONIC_AUTH_OOB_LEN]);

/* Initiator: build M1 */
int sonic_auth_start(struct sonic_auth *a, uint8_t *out, size_t cap, size_t *out_len);

/*
 * Handle the peer's next message; *out_len bytes of out are to be sent
 * (0: nothing). Returns SONIC_AUTH_CONTINUE, SONIC_AUTH_DONE, or a negative
 * error: the handshake failed and the connection should be dropped.
 */
int sonic_auth_process(struct sonic_auth *a, const uint8_t *in, size_t in_len, uint8_t *out,
		       size_t cap, size_t *out_len);

/* Wipe keys and secrets (always call, also after failure) */
void sonic_auth_free(struct sonic_auth *a);
