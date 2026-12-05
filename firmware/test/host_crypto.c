/*
 * host_crypto.c: ctrl/ctrl_crypto.c (plan 20 M5.2) on the host, against the
 * Core specification's sample data (Vol 2 Part G 1.1.1 and 10) and, for
 * random inputs, against tools/bbemu/btcrypto.py. The data is in
 * test/crypto-vectors.h, made by test/crypto_vectors.py from btcrypto.py.
 *
 * Checks: the e and l tables against their definition (Part H 6.2.2); Ar
 * (Ar(0, 0)); the A'r round 3 input of 10.1; A'r alone with the E21 and
 * E22 inputs of 10.2 to 10.4; E1 (SRES and ACO); E3; the key length
 * reduction for L = 1..16 (and an l outside 1..16 taken as 16); then Ar,
 * A'r, E1, E3 and the reduction for random inputs against btcrypto.py.
 *
 * M5.3, Secure Simple Pairing (Part G 7, FIPS 180-4, RFC 4231): SHA-256
 * (FIPS 180-4's examples, then every message length up to 130 bytes
 * against hashlib), HMAC-SHA-256 (RFC 4231 test cases 1 to 7, random keys
 * of 0 to 150 bytes against hmac; M8.0: the same in pieces, cut at every
 * point and byte by byte, for RFC 4231 test cases 1 and 2 and the random
 * keys, equal to the one call), P-192 (Part G 7.1.1: both public keys,
 * the DHKey both ways; the curve point with x = 0; public keys refused:
 * off the curve, a coordinate >= p, the point at infinity as zeros, x + p;
 * private keys outside 1..n-1 refused; nothing written on a refusal), f1,
 * g (and its six digits), f2, f3 (Part G 7.2), then random inputs against
 * btcrypto.py. Links third_party/micro-ecc/uecc_p192.c (check.sh).
 * Prints one "ok" or "FAIL" line per check, exit code 0 if all pass.
 */
#include <stdio.h>
#include <string.h>

#include "ctrl_crypto.c"
#include "crypto-vectors.h"

#define N(a) (sizeof(a) / sizeof((a)[0]))

static int failures, checks;

static void hex(const uint8_t *b, unsigned n)
{
	unsigned i;

	for (i = 0; i < n; i++)
		printf("%02x", b[i]);
}

static void same(const char *what, const char *name, const uint8_t *got, const uint8_t *want, unsigned n)
{
	int ok = !memcmp(got, want, n);

	checks++;
	if (!ok)
		failures++;
	printf("%s %s %s: ", ok ? "ok  " : "FAIL", name, what);
	hex(got, n);
	if (!ok) {
		printf(" (want ");
		hex(want, n);
		printf(")");
	}
	printf("\n");
}

static void tables(void)
{
	uint8_t e[256], l[256];
	unsigned i, v = 1;

	for (i = 0; i < 256; i++) {
		e[i] = (uint8_t)(v & 0xFF);		/* (45^i mod 257) mod 256 */
		l[e[i]] = (uint8_t)i;
		v = v * 45 % 257;
	}
	same("table", "e (6.2.2)", cr_exp, e, 256);
	same("table", "l (6.2.2)", cr_log, l, 256);
}

/* the A'r round 3 input of 10.1: rounds 1 and 2 of A'r under K~ of the
 * zero key on Ar(0, 0), then the round 1 input added */
static void round3(void)
{
	uint8_t zero[16] = { 0 }, kt[16], reg[17], x[16];

	offset_key(zero, kt);
	key_start(reg, kt);
	memcpy(x, cv_r3_in, 16);
	safer_round(x, reg, 1);
	safer_round(x, reg, 3);
	mix_odd(x, cv_r3_in);
	same("input of round 3 after adding the round 1 input", "Part G 10.1 A'r", x, cv_r3_want, 16);
}

static void safer_set(const struct cv_safer *v, unsigned n)
{
	uint8_t out[16];
	unsigned i;

	for (i = 0; i < n; i++, v++) {
		safer(v->key, v->in, v->prime, out);
		same(v->prime ? "A'r" : "Ar", v->name, out, v->out, 16);
	}
}

static void e1_set(const struct cv_e1 *v, unsigned n)
{
	uint8_t sres[4], aco[12];
	unsigned i;

	for (i = 0; i < n; i++, v++) {
		cr_e1(v->key, v->rand, v->addr, sres, aco);
		same("SRES", v->name, sres, v->sres, 4);
		same("ACO", v->name, aco, v->aco, 12);
	}
}

static void e3_set(const struct cv_e3 *v, unsigned n)
{
	uint8_t kc[16];
	unsigned i;

	for (i = 0; i < n; i++, v++) {
		cr_e3(v->key, v->rand, v->cof, kc);
		same("Kc", v->name, kc, v->kc, 16);
	}
}

static void reduce_set(const struct cv_reduce *v, unsigned n)
{
	uint8_t kc_l[16];
	unsigned i;

	for (i = 0; i < n; i++, v++) {
		cr_reduce(v->kc, v->l, kc_l);
		same("Kc'", v->name, kc_l, v->kc_l, 16);
	}
}

/* an l outside 1..16 gives the full key (as L = 16: Kc unchanged) */
static void reduce_range(void)
{
	static const unsigned bad[] = { 0, 17, 255, 0xFFFFFFFFU };
	const uint8_t *kc = cv_reduce_sample[0].kc;
	uint8_t kc_l[16];
	char name[40];
	unsigned i;

	for (i = 0; i < N(bad); i++) {
		cr_reduce(kc, bad[i], kc_l);
		snprintf(name, sizeof(name), "reduction l = %u", bad[i]);
		same("Kc' (the full key)", name, kc_l, kc, 16);
	}
}

/* ---- M5.3 ---- */

static void truth(const char *what, const char *name, int ok)
{
	checks++;
	if (!ok)
		failures++;
	printf("%s %s: %s\n", ok ? "ok  " : "FAIL", name, what);
}

static void sha_set(const struct cv_sha *v, unsigned from, unsigned to)
{
	uint8_t md[32];
	unsigned i;

	for (i = from; i < to; i++) {
		cr_sha256((const uint8_t *)v[i].m, v[i].n, md);
		same("digest", v[i].name, md, v[i].md, 32);
	}
}

static void hmac_set(const struct cv_hmac *v, unsigned from, unsigned to)
{
	uint8_t mac[32];
	unsigned i;

	for (i = from; i < to; i++) {
		cr_hmac_sha256((const uint8_t *)v[i].k, v[i].kn, (const uint8_t *)v[i].m, v[i].n, mac);
		same("MAC", v[i].name, mac, v[i].mac, 32);
	}
}

/* plan 20 M8.0: cr_hmac_start/add/end against the vector and against
 * cr_hmac_sha256: the message cut in two at every point, and byte by byte */
static void hmac_pieces(const struct cv_hmac *v, unsigned from, unsigned to)
{
	struct cr_hmac m;
	uint8_t one[32], mac[32];
	const uint8_t *p;
	unsigned i, cut, bad;

	for (i = from; i < to; i++) {
		p = (const uint8_t *)v[i].m;
		cr_hmac_sha256((const uint8_t *)v[i].k, v[i].kn, p, v[i].n, one);
		bad = 0;
		for (cut = 0; cut <= v[i].n; cut++) {
			cr_hmac_start(&m, (const uint8_t *)v[i].k, v[i].kn);
			cr_hmac_add(&m, p, cut);
			cr_hmac_add(&m, p + cut, v[i].n - cut);
			cr_hmac_end(&m, mac);
			bad += memcmp(mac, one, 32) != 0;
		}
		cr_hmac_start(&m, (const uint8_t *)v[i].k, v[i].kn);
		for (cut = 0; cut < v[i].n; cut++)
			cr_hmac_add(&m, p + cut, 1);
		cr_hmac_end(&m, mac);
		bad += memcmp(mac, one, 32) != 0;
		truth("in pieces equal to the one call at every cut and byte by byte", v[i].name, !bad);
		same("MAC in pieces", v[i].name, mac, v[i].mac, 32);
	}
}

/* both public keys from the private keys, the DHKey both ways */
static void p192_set(const struct cv_p192 *v, unsigned from, unsigned to)
{
	uint8_t pub[48], dh[24];
	char name[96];
	unsigned i;

	for (i = from; i < to; i++) {
		snprintf(name, sizeof(name), "%s public key A", v[i].name);
		truth("accepted", name, cr_p192_public(v[i].priv_a, pub) == 1);
		same("= private A x G", name, pub, v[i].pub_a, 48);
		snprintf(name, sizeof(name), "%s public key B", v[i].name);
		truth("accepted", name, cr_p192_public(v[i].priv_b, pub) == 1);
		same("= private B x G", name, pub, v[i].pub_b, 48);
		snprintf(name, sizeof(name), "%s DHKey of private B and public A", v[i].name);
		truth("accepted", name, cr_p192_dhkey(v[i].pub_a, v[i].priv_b, dh) == 1);
		same("DHKey", name, dh, v[i].dhkey, 24);
		snprintf(name, sizeof(name), "%s DHKey of private A and public B", v[i].name);
		truth("accepted", name, cr_p192_dhkey(v[i].pub_b, v[i].priv_a, dh) == 1);
		same("DHKey", name, dh, v[i].dhkey, 24);
	}
}

/* refusals leave the output as it was */
static int untouched(const uint8_t *b, unsigned n)
{
	while (n--)
		if (b[n] != 0xA5)
			return 0;
	return 1;
}

static void p192_refusals(void)
{
	const struct cv_p192 *s = &cv_p192[0];
	uint8_t pub[48], dh[24];
	char name[120];
	unsigned i;

	/* the curve point with x = 0 is on the curve, but micro-ecc's ladder recovers Z
	 * through the point's x and cannot take it: refused, never a wrong DHKey */
	memset(dh, 0xA5, sizeof(dh));
	truth("refused (micro-ecc's ladder), nothing written", "P-192 the curve point with x = 0",
	      cr_p192_dhkey(cv_small_x, s->priv_a, dh) == 0 && untouched(dh, 24));
	for (i = 0; i < N(cv_ladder_priv); i++) {
		snprintf(name, sizeof(name), "P-192 private key %s", cv_ladder_priv[i].name);
		memset(pub, 0xA5, sizeof(pub));
		truth("public key refused (micro-ecc's ladder), nothing written", name,
		      cr_p192_public(cv_ladder_priv[i].priv, pub) == 0 && untouched(pub, 48));
		memset(dh, 0xA5, sizeof(dh));
		truth("DHKey refused (micro-ecc's ladder), nothing written", name,
		      cr_p192_dhkey(s->pub_b, cv_ladder_priv[i].priv, dh) == 0 && untouched(dh, 24));
	}
	for (i = 0; i < N(cv_bad_pub); i++) {
		snprintf(name, sizeof(name), "P-192 peer public key %s", cv_bad_pub[i].name);
		memset(dh, 0xA5, sizeof(dh));
		truth("refused, nothing written", name,
		      cr_p192_dhkey(cv_bad_pub[i].pub, s->priv_a, dh) == 0 && untouched(dh, 24));
	}
	for (i = 0; i < N(cv_bad_priv); i++) {
		snprintf(name, sizeof(name), "P-192 private key %s", cv_bad_priv[i].name);
		memset(pub, 0xA5, sizeof(pub));
		truth("public key refused, nothing written", name,
		      cr_p192_public(cv_bad_priv[i].priv, pub) == 0 && untouched(pub, 48));
		memset(dh, 0xA5, sizeof(dh));
		truth("DHKey refused, nothing written", name,
		      cr_p192_dhkey(s->pub_b, cv_bad_priv[i].priv, dh) == 0 && untouched(dh, 24));
	}
}

static void f1_set(const struct cv_f1 *v, unsigned from, unsigned to)
{
	uint8_t out[16];
	unsigned i;

	for (i = from; i < to; i++) {
		cr_f1(v[i].u, v[i].v, v[i].x, v[i].z, out);
		same("f1", v[i].name, out, v[i].out, 16);
	}
}

static void g_set(const struct cv_g *v, unsigned from, unsigned to)
{
	unsigned i;

	for (i = from; i < to; i++) {
		uint32_t r = cr_g(v[i].u, v[i].v, v[i].x, v[i].y);

		checks++;
		if (r != v[i].out || r % 1000000U != v[i].six)
			failures++;
		printf("%s %s: g %08x, six digits %06u", r == v[i].out && r % 1000000U == v[i].six ?
		       "ok  " : "FAIL", v[i].name, (unsigned)r, (unsigned)(r % 1000000U));
		if (r != v[i].out || r % 1000000U != v[i].six)
			printf(" (want %08x, %06u)", (unsigned)v[i].out, (unsigned)v[i].six);
		printf("\n");
	}
}

static void f2_set(const struct cv_f2 *v, unsigned from, unsigned to)
{
	uint8_t out[16];
	unsigned i;

	for (i = from; i < to; i++) {
		cr_f2(v[i].w, v[i].n1, v[i].n2, v[i].a1, v[i].a2, out);
		same("f2", v[i].name, out, v[i].out, 16);
	}
}

static void f3_set(const struct cv_f3 *v, unsigned from, unsigned to)
{
	uint8_t out[16];
	unsigned i;

	for (i = from; i < to; i++) {
		cr_f3(v[i].w, v[i].n1, v[i].n2, v[i].r, v[i].iocap, v[i].a1, v[i].a2, out);
		same("f3", v[i].name, out, v[i].out, 16);
	}
}

int main(void)
{
	int sample;

	tables();
	round3();
	safer_set(cv_safer_sample, N(cv_safer_sample));
	e1_set(cv_e1_sample, N(cv_e1_sample));
	e3_set(cv_e3_sample, N(cv_e3_sample));
	reduce_set(cv_reduce_sample, N(cv_reduce_sample));
	reduce_range();
	sha_set(cv_sha, 0, CV_SHA_SAMPLES);
	hmac_set(cv_hmac, 0, CV_HMAC_SAMPLES);
	hmac_pieces(cv_hmac, 0, 2);	/* RFC 4231 test cases 1 and 2 */
	p192_set(cv_p192, 0, CV_P192_SAMPLES);
	p192_refusals();
	f1_set(cv_f1, 0, CV_F1_SAMPLES);
	g_set(cv_g, 0, CV_G_SAMPLES);
	f2_set(cv_f2, 0, CV_F2_SAMPLES);
	f3_set(cv_f3, 0, CV_F3_SAMPLES);
	sample = checks;
	safer_set(cv_safer_cross, N(cv_safer_cross));
	e1_set(cv_e1_cross, N(cv_e1_cross));
	e3_set(cv_e3_cross, N(cv_e3_cross));
	reduce_set(cv_reduce_cross, N(cv_reduce_cross));
	sha_set(cv_sha, CV_SHA_SAMPLES, N(cv_sha));
	hmac_set(cv_hmac, CV_HMAC_SAMPLES, N(cv_hmac));
	hmac_pieces(cv_hmac, CV_HMAC_SAMPLES, N(cv_hmac));
	p192_set(cv_p192, CV_P192_SAMPLES, N(cv_p192));
	f1_set(cv_f1, CV_F1_SAMPLES, N(cv_f1));
	g_set(cv_g, CV_G_SAMPLES, N(cv_g));
	f2_set(cv_f2, CV_F2_SAMPLES, N(cv_f2));
	f3_set(cv_f3, CV_F3_SAMPLES, N(cv_f3));
	printf("host crypto: %d sample data and definition checks, %d against btcrypto.py, %d failed\n",
	       sample, checks - sample, failures);
	return failures ? 1 : 0;
}
