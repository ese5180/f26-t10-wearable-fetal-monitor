/*
 * Host test of sonic_auth.c: a gateway (initiator) and a wearable
 * (responder) run the handshake against each other with real certificates
 * from pki/make-certs.sh, plus the attacks it must stop. Built against a PC
 * build of the same mbedTLS 4 / TF-PSA-Crypto as NCS (see run.sh).
 *
 *   host_test <pki/out dir> <gateway serial> <wearable serial>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mbedtls/x509_crt.h>

#include "sonic_auth.h"

struct pem {
	char *buf;
	size_t len; /* including NUL */
};

static struct pem load(const char *dir, const char *name)
{
	char path[512];
	struct pem p = {0};

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	FILE *f = fopen(path, "rb");

	if (!f) {
		fprintf(stderr, "can't open %s\n", path);
		exit(2);
	}
	fseek(f, 0, SEEK_END);
	long n = ftell(f);

	fseek(f, 0, SEEK_SET);
	p.buf = calloc(1, n + 1);
	if (fread(p.buf, 1, n, f) != (size_t)n) {
		exit(2);
	}
	fclose(f);
	p.len = n + 1;
	return p;
}

static int failures;

/* The wearable's certificate as the gateway received it (DER) */
static uint8_t gw_saw_cert[1024];
static size_t gw_saw_cert_len;

static void check(const char *name, int ok)
{
	printf("%s %s\n", ok ? "ok  " : "FAIL", name);
	failures += !ok;
}

enum tamper { NONE, FLIP_M2, MITM_M1_KEY, FLIP_M3 };

/*
 * Runs a handshake. Returns 1 if both sides finished with each other's OOB
 * data, 0 if it was refused (gw_rv / w_rv: the last result on each side).
 */
static int run(const struct sonic_auth_creds *gw, const struct sonic_auth_creds *wear,
	       enum tamper t, char *gw_saw_cn, int *gw_rv, int *w_rv)
{
	static uint8_t m[SONIC_AUTH_MSG_MAX], r[SONIC_AUTH_MSG_MAX];
	uint8_t oob_g[32], oob_w[32];
	struct sonic_auth g, w;
	size_t mlen, rlen;
	int ok = 0;

	for (int i = 0; i < 32; i++) {
		oob_g[i] = (uint8_t)(0xA0 + i);
		oob_w[i] = (uint8_t)(0x50 + i);
	}
	sonic_auth_init(&g, true, gw, oob_g);
	g.peer_cert = gw_saw_cert;
	g.peer_cert_cap = sizeof(gw_saw_cert);
	sonic_auth_init(&w, false, wear, oob_w);
	*gw_rv = *w_rv = 0;

	if (sonic_auth_start(&g, m, sizeof(m), &mlen) != 0) {
		goto out;
	}
	if (t == MITM_M1_KEY) {
		/* An attacker swaps in its own one-time public key */
		struct sonic_auth evil;
		uint8_t em[SONIC_AUTH_MSG_MAX];
		size_t elen;

		sonic_auth_init(&evil, true, gw, oob_g);
		sonic_auth_start(&evil, em, sizeof(em), &elen);
		memcpy(m + 1, em + 1, 65);
		sonic_auth_free(&evil);
	}
	*w_rv = sonic_auth_process(&w, m, mlen, r, sizeof(r), &rlen); /* M1 -> M2 */
	if (*w_rv < 0) {
		goto out;
	}
	if (t == FLIP_M2) {
		r[rlen - 20] ^= 1;
	}
	*gw_rv = sonic_auth_process(&g, r, rlen, m, sizeof(m), &mlen); /* M2 -> M3 */
	if (*gw_rv < 0) {
		goto out;
	}
	if (t == FLIP_M3) {
		m[10] ^= 1;
	}
	*w_rv = sonic_auth_process(&w, m, mlen, r, sizeof(r), &rlen); /* M3 -> M4 */
	if (*w_rv != SONIC_AUTH_DONE) {
		goto out;
	}
	*gw_rv = sonic_auth_process(&g, r, rlen, m, sizeof(m), &mlen); /* M4 */
	if (*gw_rv != SONIC_AUTH_DONE) {
		goto out;
	}
	ok = memcmp(g.peer_oob, oob_w, 32) == 0 && memcmp(w.peer_oob, oob_g, 32) == 0;
	gw_saw_cert_len = g.peer_cert_len;
	strcpy(gw_saw_cn, g.peer_cn);
out:
	sonic_auth_free(&g);
	sonic_auth_free(&w);
	return ok;
}

int main(int argc, char **argv)
{
	if (argc != 4) {
		fprintf(stderr, "usage: %s <pki/out> <gateway serial> <wearable serial>\n", argv[0]);
		return 2;
	}
	const char *d = argv[1];
	char p[256];

	snprintf(p, sizeof(p), "gateways/%s.crt", argv[2]);
	struct pem gcert = load(d, p);

	snprintf(p, sizeof(p), "gateways/%s.key", argv[2]);
	struct pem gkey = load(d, p);

	snprintf(p, sizeof(p), "wearables/%s.crt", argv[3]);
	struct pem wcert = load(d, p);

	snprintf(p, sizeof(p), "wearables/%s.key", argv[3]);
	struct pem wkey = load(d, p);
	struct pem gca = load(d, "gateway-ca.crt");
	struct pem wca = load(d, "wearable-ca.crt");
	struct pem sca = load(d, "server-ca.crt");
	struct pem ecert = load(d, "engine.crt");
	struct pem ekey = load(d, "engine.key");

	/* Gateway trusts the wearable CA; wearable trusts the gateway CA */
	struct sonic_auth_creds gw = {wca.buf, wca.len, gcert.buf, gcert.len, gkey.buf, gkey.len};
	struct sonic_auth_creds wear = {gca.buf, gca.len, wcert.buf, wcert.len, wkey.buf, wkey.len};
	char cn[SONIC_AUTH_CN_MAX] = "";
	int grv, wrv;

	check("genuine gateway and wearable pair, OOB data exchanged",
	      run(&gw, &wear, NONE, cn, &grv, &wrv));
	check("gateway learns the wearable's serial from its certificate", strcmp(cn, argv[3]) == 0);
	{
		/* ...and gets the certificate itself, to forward to the engine */
		mbedtls_x509_crt c;

		mbedtls_x509_crt_init(&c);
		check("gateway receives the wearable's certificate (DER)",
		      gw_saw_cert_len > 300 &&
			      mbedtls_x509_crt_parse_der(&c, gw_saw_cert, gw_saw_cert_len) == 0);
		mbedtls_x509_crt_free(&c);
	}

	/* A device with a certificate from another CA (the engine's server cert) */
	struct sonic_auth_creds rogue_gw = {wca.buf, wca.len, ecert.buf, ecert.len, ekey.buf, ekey.len};
	struct sonic_auth_creds rogue_wear = {gca.buf, gca.len, ecert.buf, ecert.len, ekey.buf, ekey.len};

	check("wearable refuses a gateway without a gateway-CA certificate",
	      !run(&rogue_gw, &wear, NONE, cn, &grv, &wrv) && wrv < 0);
	check("gateway refuses a wearable without a wearable-CA certificate",
	      !run(&gw, &rogue_wear, NONE, cn, &grv, &wrv) && grv < 0);

	/* A gateway posing as a wearable: a real certificate, wrong role */
	struct sonic_auth_creds gw_as_wear = {gca.buf, gca.len, gcert.buf, gcert.len, gkey.buf, gkey.len};

	check("gateway refuses a gateway certificate in the wearable role",
	      !run(&gw, &gw_as_wear, NONE, cn, &grv, &wrv) && grv < 0);

	/* A device whose certificate is genuine but whose key isn't */
	struct sonic_auth_creds stolen_cert = {wca.buf, wca.len, gcert.buf, gcert.len, ekey.buf, ekey.len};

	check("wearable refuses a gateway certificate presented without its key",
	      !run(&stolen_cert, &wear, NONE, cn, &grv, &wrv) && wrv < 0);

	check("tampered M2 is refused", !run(&gw, &wear, FLIP_M2, cn, &grv, &wrv) && grv < 0);
	check("tampered M3 is refused", !run(&gw, &wear, FLIP_M3, cn, &grv, &wrv) && wrv < 0);
	check("attacker swapping in its own one-time key is refused",
	      !run(&gw, &wear, MITM_M1_KEY, cn, &grv, &wrv));

	(void)sca;
	printf("%s\n", failures ? "SOME TESTS FAILED" : "all passed");
	return failures ? 1 : 0;
}
