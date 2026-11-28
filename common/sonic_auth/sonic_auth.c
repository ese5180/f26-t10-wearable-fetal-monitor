/* See sonic_auth.h. */

#include "sonic_auth.h"

#include <errno.h>
#include <string.h>
#include <mbedtls/pk.h>
#include <mbedtls/x509_crt.h>

enum { M1 = 1, M2, M3, M4 };
enum { S_IDLE, S_WAIT_M2, S_WAIT_M3, S_WAIT_M4, S_DONE, S_FAILED };

#define EPH_LEN   65
#define NONCE_LEN 32
#define KEY_LEN   16
#define IV_LEN    12
#define TAG_LEN   16
#define SIG_MAX   80 /* DER ECDSA P-256 signature: at most 72 */

static const uint8_t oid_cn[] = {0x55, 0x04, 0x03};

/* Plaintext scratch, static rather than on the (small) caller stacks. Only
 * one handshake step runs at a time: callers run all steps on one thread.
 */
static uint8_t scratch_a[SONIC_AUTH_MSG_MAX];
static uint8_t scratch_b[SONIC_AUTH_MSG_MAX];

/* ---- Small helpers ---- */

static void wipe(void *p, size_t n)
{
	volatile uint8_t *v = p;

	while (n--) {
		*v++ = 0;
	}
}

static int put16(uint8_t *p, size_t len)
{
	p[0] = (uint8_t)(len >> 8);
	p[1] = (uint8_t)len;
	return 2;
}

static size_t get16(const uint8_t *p)
{
	return ((size_t)p[0] << 8) | p[1];
}

/* th = H(th_in? | parts...) */
static int hash_parts(uint8_t out[32], const uint8_t *prefix, size_t prefix_len,
		      const uint8_t *a, size_t a_len, const uint8_t *b, size_t b_len,
		      const uint8_t *c, size_t c_len)
{
	psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
	size_t len;
	psa_status_t st = psa_hash_setup(&op, PSA_ALG_SHA_256);

	if (st == PSA_SUCCESS && prefix_len) {
		st = psa_hash_update(&op, prefix, prefix_len);
	}
	if (st == PSA_SUCCESS && a_len) {
		st = psa_hash_update(&op, a, a_len);
	}
	if (st == PSA_SUCCESS && b_len) {
		st = psa_hash_update(&op, b, b_len);
	}
	if (st == PSA_SUCCESS && c_len) {
		st = psa_hash_update(&op, c, c_len);
	}
	if (st == PSA_SUCCESS) {
		st = psa_hash_finish(&op, out, 32, &len);
	} else {
		psa_hash_abort(&op);
	}
	return st == PSA_SUCCESS ? 0 : -EIO;
}

/* AES-128 key and GCM nonce for message n, from Z and the transcript so far */
static int derive(const struct sonic_auth *a, int n, psa_key_id_t *key, uint8_t iv[IV_LEN])
{
	psa_key_derivation_operation_t op = PSA_KEY_DERIVATION_OPERATION_INIT;
	psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
	uint8_t okm[KEY_LEN + IV_LEN];
	char info[] = "SonicSigma?";
	psa_status_t st;

	info[sizeof(info) - 2] = (char)('0' + n);
	st = psa_key_derivation_setup(&op, PSA_ALG_HKDF(PSA_ALG_SHA_256));
	if (st == PSA_SUCCESS) {
		st = psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_SALT, a->th, 32);
	}
	if (st == PSA_SUCCESS) {
		st = psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_SECRET, a->z, 32);
	}
	if (st == PSA_SUCCESS) {
		st = psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_INFO,
						    (const uint8_t *)info, sizeof(info) - 1);
	}
	if (st == PSA_SUCCESS) {
		st = psa_key_derivation_output_bytes(&op, okm, sizeof(okm));
	}
	psa_key_derivation_abort(&op);
	if (st != PSA_SUCCESS) {
		wipe(okm, sizeof(okm));
		return -EIO;
	}
	psa_set_key_type(&attr, PSA_KEY_TYPE_AES);
	psa_set_key_bits(&attr, 128);
	psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_ENCRYPT | PSA_KEY_USAGE_DECRYPT);
	psa_set_key_algorithm(&attr, PSA_ALG_GCM);
	st = psa_import_key(&attr, okm, KEY_LEN, key);
	memcpy(iv, okm + KEY_LEN, IV_LEN);
	wipe(okm, sizeof(okm));
	return st == PSA_SUCCESS ? 0 : -EIO;
}

/* AEAD with key n, authenticating the current transcript hash */
static int seal(const struct sonic_auth *a, int n, const uint8_t *pt, size_t pt_len, uint8_t *out,
		size_t cap, size_t *out_len)
{
	psa_key_id_t key;
	uint8_t iv[IV_LEN];
	int err = derive(a, n, &key, iv);

	if (err) {
		return err;
	}
	psa_status_t st = psa_aead_encrypt(key, PSA_ALG_GCM, iv, IV_LEN, a->th, 32, pt, pt_len, out,
					   cap, out_len);
	psa_destroy_key(key);
	return st == PSA_SUCCESS ? 0 : -EIO;
}

static int open_(const struct sonic_auth *a, int n, const uint8_t *ct, size_t ct_len, uint8_t *out,
		 size_t cap, size_t *out_len)
{
	psa_key_id_t key;
	uint8_t iv[IV_LEN];
	int err = derive(a, n, &key, iv);

	if (err) {
		return err;
	}
	psa_status_t st = psa_aead_decrypt(key, PSA_ALG_GCM, iv, IV_LEN, a->th, 32, ct, ct_len, out,
					   cap, out_len);
	psa_destroy_key(key);
	return st == PSA_SUCCESS ? 0 : -EBADMSG; /* tampered, or wrong peer */
}

static int new_ephemeral(struct sonic_auth *a)
{
	psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
	size_t len;

	psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
	psa_set_key_bits(&attr, 256);
	psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_DERIVE);
	psa_set_key_algorithm(&attr, PSA_ALG_ECDH);
	if (psa_generate_key(&attr, &a->eph) != PSA_SUCCESS ||
	    psa_export_public_key(a->eph, a->eph_pub, sizeof(a->eph_pub), &len) != PSA_SUCCESS ||
	    len != EPH_LEN || psa_generate_random(a->nonce, NONCE_LEN) != PSA_SUCCESS) {
		return -EIO;
	}
	return 0;
}

static int agree(struct sonic_auth *a)
{
	size_t len;

	if (psa_raw_key_agreement(PSA_ALG_ECDH, a->eph, a->peer_eph, EPH_LEN, a->z, sizeof(a->z),
				  &len) != PSA_SUCCESS || len != sizeof(a->z)) {
		return -EIO;
	}
	psa_destroy_key(a->eph); /* one-time: not needed after Z */
	a->eph = PSA_KEY_ID_NULL;
	return 0;
}

/* ---- Certificates and signatures ---- */

/* Our certificate as DER, written to out (with a 2-byte length) */
static int put_own_cert(const struct sonic_auth *a, uint8_t *out, size_t cap, size_t *len,
			const uint8_t **der, size_t *der_len)
{
	mbedtls_x509_crt crt;
	int err = -EINVAL;

	mbedtls_x509_crt_init(&crt);
	if (mbedtls_x509_crt_parse(&crt, (const uint8_t *)a->creds->cert, a->creds->cert_len) == 0 &&
	    crt.raw.len + 2 <= cap) {
		*len = put16(out, crt.raw.len);
		memcpy(out + *len, crt.raw.p, crt.raw.len);
		*der = out + *len;
		*der_len = crt.raw.len;
		*len += crt.raw.len;
		err = 0;
	}
	mbedtls_x509_crt_free(&crt);
	return err;
}

/* Sign H(label | th | cert) with our key; signature appended with a 1-byte length */
static int put_signature(const struct sonic_auth *a, const char *label, const uint8_t *cert,
			 size_t cert_len, uint8_t *out, size_t cap, size_t *len)
{
	mbedtls_pk_context pk;
	uint8_t digest[32];
	size_t sig_len = 0;
	int err;

	if (cap < 1 + SIG_MAX ||
	    hash_parts(digest, (const uint8_t *)label, strlen(label), a->th, 32, cert, cert_len,
		       NULL, 0)) {
		return -EIO;
	}
	mbedtls_pk_init(&pk);
	err = mbedtls_pk_parse_key(&pk, (const uint8_t *)a->creds->key, a->creds->key_len, NULL, 0);
	if (err == 0) {
		err = mbedtls_pk_sign(&pk, MBEDTLS_MD_SHA256, digest, 32, out + 1, SIG_MAX, &sig_len);
	}
	mbedtls_pk_free(&pk);
	if (err || sig_len > SIG_MAX) {
		return -EIO;
	}
	out[0] = (uint8_t)sig_len;
	*len = 1 + sig_len;
	return 0;
}

/*
 * Parse [len16 cert][len8 sig] at p (n bytes); check the certificate chains to
 * our trusted CA (dates ignored) and the signature over H(label | th | cert).
 * Records the peer's CN. Returns bytes consumed or a negative error.
 */
static int check_peer(struct sonic_auth *a, const char *label, const uint8_t *p, size_t n,
		      const uint8_t **cert_out, size_t *cert_len_out, const uint8_t **sig_out,
		      size_t *sig_len_out)
{
	mbedtls_x509_crt crt, ca;
	uint8_t digest[32];
	uint32_t flags = 0;
	size_t cert_len, sig_len;
	int err = -EACCES;

	if (n < 2 || (cert_len = get16(p)) == 0 || 2 + cert_len + 1 > n) {
		return -EBADMSG;
	}
	sig_len = p[2 + cert_len];
	if (2 + cert_len + 1 + sig_len > n || sig_len == 0) {
		return -EBADMSG;
	}
	const uint8_t *cert = p + 2;
	const uint8_t *sig = p + 2 + cert_len + 1;

	mbedtls_x509_crt_init(&crt);
	mbedtls_x509_crt_init(&ca);
	if (mbedtls_x509_crt_parse_der(&crt, cert, cert_len) != 0 ||
	    mbedtls_x509_crt_parse(&ca, (const uint8_t *)a->creds->ca, a->creds->ca_len) != 0) {
		goto out;
	}
	int rv = mbedtls_x509_crt_verify(&crt, &ca, NULL, NULL, &flags, NULL, NULL);

	flags &= ~(uint32_t)(MBEDTLS_X509_BADCERT_EXPIRED | MBEDTLS_X509_BADCERT_FUTURE);
	if ((rv != 0 && rv != MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) || flags != 0) {
		goto out; /* not signed by the CA we trust for this role */
	}
	if (hash_parts(digest, (const uint8_t *)label, strlen(label), a->th, 32, cert, cert_len,
		       NULL, 0) ||
	    mbedtls_pk_verify(&crt.pk, MBEDTLS_MD_SHA256, digest, 32, sig, sig_len) != 0) {
		goto out; /* not signed by the holder of this certificate */
	}
	a->peer_cn[0] = '\0';
	for (const mbedtls_x509_name *nm = &crt.subject; nm != NULL; nm = nm->next) {
		if (nm->oid.len == sizeof(oid_cn) && memcmp(nm->oid.p, oid_cn, sizeof(oid_cn)) == 0 &&
		    nm->val.len < sizeof(a->peer_cn)) {
			memcpy(a->peer_cn, nm->val.p, nm->val.len);
			a->peer_cn[nm->val.len] = '\0';
		}
	}
	if (a->peer_cert != NULL && cert_len <= a->peer_cert_cap) {
		memcpy(a->peer_cert, cert, cert_len);
		a->peer_cert_len = cert_len;
	}
	*cert_out = cert;
	*cert_len_out = cert_len;
	*sig_out = sig - 1; /* with its length byte, as it went into the transcript */
	*sig_len_out = sig_len + 1;
	err = (int)(2 + cert_len + 1 + sig_len);
out:
	mbedtls_x509_crt_free(&crt);
	mbedtls_x509_crt_free(&ca);
	return err;
}

/* ---- Messages ---- */

void sonic_auth_init(struct sonic_auth *a, bool initiator, const struct sonic_auth_creds *creds,
		     const uint8_t oob[SONIC_AUTH_OOB_LEN])
{
	memset(a, 0, sizeof(*a));
	a->initiator = initiator;
	a->creds = creds;
	a->eph = PSA_KEY_ID_NULL;
	memcpy(a->oob, oob, SONIC_AUTH_OOB_LEN);
	a->state = S_IDLE;
	(void)psa_crypto_init();
}

int sonic_auth_start(struct sonic_auth *a, uint8_t *out, size_t cap, size_t *out_len)
{
	if (!a->initiator || a->state != S_IDLE || cap < 1 + EPH_LEN + NONCE_LEN) {
		return -EINVAL;
	}
	if (new_ephemeral(a)) {
		a->state = S_FAILED;
		return -EIO;
	}
	out[0] = M1;
	memcpy(out + 1, a->eph_pub, EPH_LEN);
	memcpy(out + 1 + EPH_LEN, a->nonce, NONCE_LEN);
	*out_len = 1 + EPH_LEN + NONCE_LEN;
	a->state = S_WAIT_M2;
	return 0;
}

/* Responder: M1 in, M2 out */
static int on_m1(struct sonic_auth *a, const uint8_t *in, size_t n, uint8_t *out, size_t cap,
		 size_t *out_len)
{
	uint8_t *pt = scratch_a;
	const uint8_t *cert;
	size_t cert_len, pt_len, sig_len, ct_len;

	if (n != 1 + EPH_LEN + NONCE_LEN) {
		return -EBADMSG;
	}
	memcpy(a->peer_eph, in + 1, EPH_LEN);
	memcpy(a->peer_nonce, in + 1 + EPH_LEN, NONCE_LEN);
	if (new_ephemeral(a) || agree(a) ||
	    hash_parts(a->th, in, n, a->eph_pub, EPH_LEN, a->nonce, NONCE_LEN, NULL, 0)) {
		return -EIO;
	}
	/* TH1 = H(M1 | eW | nW) */
	if (put_own_cert(a, pt, SONIC_AUTH_MSG_MAX, &pt_len, &cert, &cert_len) ||
	    put_signature(a, "SonicSigma2", cert, cert_len, pt + pt_len, SONIC_AUTH_MSG_MAX - pt_len,
			  &sig_len)) {
		return -EIO;
	}
	pt_len += sig_len;

	size_t hdr = 1 + EPH_LEN + NONCE_LEN;

	if (cap < hdr + pt_len + TAG_LEN) {
		return -ENOMEM;
	}
	out[0] = M2;
	memcpy(out + 1, a->eph_pub, EPH_LEN);
	memcpy(out + 1 + EPH_LEN, a->nonce, NONCE_LEN);
	if (seal(a, 2, pt, pt_len, out + hdr, cap - hdr, &ct_len)) {
		return -EIO;
	}
	*out_len = hdr + ct_len;
	/* TH2 = H(TH1 | certW | sigW) */
	int err = hash_parts(a->th, a->th, 32, cert, cert_len, pt + 2 + cert_len, sig_len, NULL, 0);

	wipe(pt, SONIC_AUTH_MSG_MAX);
	a->state = S_WAIT_M3;
	return err ? -EIO : SONIC_AUTH_CONTINUE;
}

/* Initiator: M2 in, M3 out */
static int on_m2(struct sonic_auth *a, const uint8_t *in, size_t n, uint8_t *out, size_t cap,
		 size_t *out_len)
{
	uint8_t *pt = scratch_a;
	size_t hdr = 1 + EPH_LEN + NONCE_LEN, pt_len;
	const uint8_t *cert, *sig;
	size_t cert_len, sig_len;
	int used, err;

	if (n <= hdr + TAG_LEN) {
		return -EBADMSG;
	}
	memcpy(a->peer_eph, in + 1, EPH_LEN);
	memcpy(a->peer_nonce, in + 1 + EPH_LEN, NONCE_LEN);
	/* TH1 = H(M1 | eW | nW); M1 rebuilt from our own values */
	uint8_t m1[1 + EPH_LEN + NONCE_LEN];

	m1[0] = M1;
	memcpy(m1 + 1, a->eph_pub, EPH_LEN);
	memcpy(m1 + 1 + EPH_LEN, a->nonce, NONCE_LEN);
	if (agree(a) ||
	    hash_parts(a->th, m1, sizeof(m1), a->peer_eph, EPH_LEN, a->peer_nonce, NONCE_LEN, NULL,
		       0)) {
		return -EIO;
	}
	err = open_(a, 2, in + hdr, n - hdr, pt, SONIC_AUTH_MSG_MAX, &pt_len);
	if (err) {
		return err;
	}
	used = check_peer(a, "SonicSigma2", pt, pt_len, &cert, &cert_len, &sig, &sig_len);
	if (used < 0) {
		wipe(pt, SONIC_AUTH_MSG_MAX);
		return used;
	}
	/* TH2 = H(TH1 | certW | sigW) */
	if (hash_parts(a->th, a->th, 32, cert, cert_len, sig, sig_len, NULL, 0)) {
		return -EIO;
	}

	/* M3 = AEAD_K3(certG | sigG | oobG) */
	uint8_t *pt3 = scratch_b;
	const uint8_t *own;
	size_t own_len, p3, sl, ct_len;

	if (put_own_cert(a, pt3, SONIC_AUTH_MSG_MAX, &p3, &own, &own_len) ||
	    put_signature(a, "SonicSigma3", own, own_len, pt3 + p3, SONIC_AUTH_MSG_MAX - p3, &sl) ||
	    p3 + sl + SONIC_AUTH_OOB_LEN > SONIC_AUTH_MSG_MAX) {
		return -EIO;
	}
	const uint8_t *own_sig = pt3 + p3;

	p3 += sl;
	memcpy(pt3 + p3, a->oob, SONIC_AUTH_OOB_LEN);
	p3 += SONIC_AUTH_OOB_LEN;
	if (cap < 1 + p3 + TAG_LEN) {
		return -ENOMEM;
	}
	out[0] = M3;
	err = seal(a, 3, pt3, p3, out + 1, cap - 1, &ct_len);
	/* TH3 = H(TH2 | certG | sigG) */
	if (!err) {
		err = hash_parts(a->th, a->th, 32, own, own_len, own_sig, sl, NULL, 0);
	}
	wipe(pt, SONIC_AUTH_MSG_MAX);
	wipe(pt3, SONIC_AUTH_MSG_MAX);
	if (err) {
		return -EIO;
	}
	*out_len = 1 + ct_len;
	a->state = S_WAIT_M4;
	return SONIC_AUTH_CONTINUE;
}

/* Responder: M3 in (gateway verified), M4 out */
static int on_m3(struct sonic_auth *a, const uint8_t *in, size_t n, uint8_t *out, size_t cap,
		 size_t *out_len)
{
	uint8_t *pt = scratch_a;
	const uint8_t *cert, *sig;
	size_t pt_len, cert_len, sig_len, ct_len;
	int used, err;

	if (n <= 1 + TAG_LEN) {
		return -EBADMSG;
	}
	err = open_(a, 3, in + 1, n - 1, pt, SONIC_AUTH_MSG_MAX, &pt_len);
	if (err) {
		return err;
	}
	used = check_peer(a, "SonicSigma3", pt, pt_len, &cert, &cert_len, &sig, &sig_len);
	if (used < 0 || (size_t)used + SONIC_AUTH_OOB_LEN != pt_len) {
		wipe(pt, SONIC_AUTH_MSG_MAX);
		return used < 0 ? used : -EBADMSG;
	}
	memcpy(a->peer_oob, pt + used, SONIC_AUTH_OOB_LEN);
	/* TH3 = H(TH2 | certG | sigG) */
	err = hash_parts(a->th, a->th, 32, cert, cert_len, sig, sig_len, NULL, 0);
	wipe(pt, SONIC_AUTH_MSG_MAX);
	if (err || cap < 1 + SONIC_AUTH_OOB_LEN + TAG_LEN) {
		return -EIO;
	}
	/* Only now, with the gateway verified, does our OOB data leave */
	out[0] = M4;
	if (seal(a, 4, a->oob, SONIC_AUTH_OOB_LEN, out + 1, cap - 1, &ct_len)) {
		return -EIO;
	}
	*out_len = 1 + ct_len;
	a->state = S_DONE;
	return SONIC_AUTH_DONE;
}

/* Initiator: M4 in */
static int on_m4(struct sonic_auth *a, const uint8_t *in, size_t n)
{
	size_t len;

	if (n != 1 + SONIC_AUTH_OOB_LEN + TAG_LEN ||
	    open_(a, 4, in + 1, n - 1, a->peer_oob, sizeof(a->peer_oob), &len) ||
	    len != SONIC_AUTH_OOB_LEN) {
		return -EBADMSG;
	}
	a->state = S_DONE;
	return SONIC_AUTH_DONE;
}

int sonic_auth_process(struct sonic_auth *a, const uint8_t *in, size_t in_len, uint8_t *out,
		       size_t cap, size_t *out_len)
{
	int rv = -EPROTO;

	*out_len = 0;
	if (in_len < 1) {
		return -EBADMSG;
	}
	if (!a->initiator && a->state == S_IDLE && in[0] == M1) {
		rv = on_m1(a, in, in_len, out, cap, out_len);
	} else if (a->initiator && a->state == S_WAIT_M2 && in[0] == M2) {
		rv = on_m2(a, in, in_len, out, cap, out_len);
	} else if (!a->initiator && a->state == S_WAIT_M3 && in[0] == M3) {
		rv = on_m3(a, in, in_len, out, cap, out_len);
	} else if (a->initiator && a->state == S_WAIT_M4 && in[0] == M4) {
		rv = on_m4(a, in, in_len);
	}
	if (rv < 0) {
		a->state = S_FAILED;
		*out_len = 0;
	}
	return rv;
}

void sonic_auth_free(struct sonic_auth *a)
{
	if (a->eph != PSA_KEY_ID_NULL) {
		psa_destroy_key(a->eph);
		a->eph = PSA_KEY_ID_NULL;
	}
	wipe(a->z, sizeof(a->z));
	wipe(a->th, sizeof(a->th));
	wipe(a->oob, sizeof(a->oob));
	wipe(a->peer_oob, sizeof(a->peer_oob));
}
