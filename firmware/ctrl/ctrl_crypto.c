/*
 * ctrl_crypto.c: the BR/EDR legacy security functions of our own controller
 * (plan 20 M5.2): SAFER+ (Ar and A'r), E1, E3 and the encryption key length
 * reduction, written from the Core Specification Vol 2 Part H (4.5, 6.1 to
 * 6.4). Byte order as ctrl_crypto.h states: byte 0 is the least significant
 * byte of every value, and SAFER+ byte j is array byte j.
 *
 * Ar (6.2): 8 rounds; round r takes the round keys K_2r-1 and K_2r:
 *   bytes 0, 3, 4, 7, 8, 11, 12, 15: e(x XOR K_2r-1) + K_2r
 *   the other bytes:                 l(x + K_2r-1) XOR K_2r
 * then four layers of the 2-PHT, (a, b) -> (2a + b, a + b) on the byte
 * pairs (0, 1), (2, 3), .., with the permutation of Figure 6.2 between them
 * (output byte i is input byte perm[i]: "position 8 is mapped on position
 * 0, 11 on 1, .."). After round 8 K_17 is applied as the odd numbered keys
 * (XOR on the bytes above, addition on the others). A'r also adds the input
 * of round 1 to the input of round 3, the same way.
 *
 * Key schedule (6.2.3, SAFER+): a 17 byte register, the key and the XOR of
 * its 16 bytes; K_1 is the key; before each further key K_p (p = 2..17)
 * every register byte is rotated left by 3 bits, and K_p[j] is register
 * byte (p - 1 + j) mod 17 plus the bias B_p[j] (Equation 17). The keys are
 * made one at a time as the rounds use them (small stack).
 *
 * Secure Simple Pairing with P-192 (plan 20 M5.3, Part H 7.6 and 7.7):
 * SHA-256 (FIPS 180-4) and HMAC-SHA-256 (RFC 2104) written here (both also
 * in pieces, for the random generator ctrl_rng.c, plan 20 M8.0), f1, g, f2
 * and f3 on top of them, the curve through micro-ecc
 * (third_party/micro-ecc/uecc_p192.c: P-192 only, no RNG). Byte order for
 * these: most significant byte first (ctrl_crypto.h).
 *
 * No allocation, no state (the tables are constants); for the main loop,
 * not the handler (an E1 is two SAFER+ runs, a P-192 point multiplication
 * takes tens of milliseconds).
 */
#include "ctrl_crypto.h"
#include "../third_party/micro-ecc/uecc_p192.h"

/* e(i) = (45^i mod 257) mod 256 and its inverse l (6.2.2), printed from that
 * definition by test/crypto_vectors.py --tables, never typed. Their bytes equal
 * BBLib2's (the same arithmetic): check.py section 15 lets them pass after
 * recomputing them (the user's decision, plan 20 M5.3); test/host_crypto.c
 * recomputes them too */
static const uint8_t cr_exp[256] = {
	0x01, 0x2d, 0xe2, 0x93, 0xbe, 0x45, 0x15, 0xae, 0x78, 0x03, 0x87, 0xa4, 0xb8, 0x38, 0xcf, 0x3f,
	0x08, 0x67, 0x09, 0x94, 0xeb, 0x26, 0xa8, 0x6b, 0xbd, 0x18, 0x34, 0x1b, 0xbb, 0xbf, 0x72, 0xf7,
	0x40, 0x35, 0x48, 0x9c, 0x51, 0x2f, 0x3b, 0x55, 0xe3, 0xc0, 0x9f, 0xd8, 0xd3, 0xf3, 0x8d, 0xb1,
	0xff, 0xa7, 0x3e, 0xdc, 0x86, 0x77, 0xd7, 0xa6, 0x11, 0xfb, 0xf4, 0xba, 0x92, 0x91, 0x64, 0x83,
	0xf1, 0x33, 0xef, 0xda, 0x2c, 0xb5, 0xb2, 0x2b, 0x88, 0xd1, 0x99, 0xcb, 0x8c, 0x84, 0x1d, 0x14,
	0x81, 0x97, 0x71, 0xca, 0x5f, 0xa3, 0x8b, 0x57, 0x3c, 0x82, 0xc4, 0x52, 0x5c, 0x1c, 0xe8, 0xa0,
	0x04, 0xb4, 0x85, 0x4a, 0xf6, 0x13, 0x54, 0xb6, 0xdf, 0x0c, 0x1a, 0x8e, 0xde, 0xe0, 0x39, 0xfc,
	0x20, 0x9b, 0x24, 0x4e, 0xa9, 0x98, 0x9e, 0xab, 0xf2, 0x60, 0xd0, 0x6c, 0xea, 0xfa, 0xc7, 0xd9,
	0x00, 0xd4, 0x1f, 0x6e, 0x43, 0xbc, 0xec, 0x53, 0x89, 0xfe, 0x7a, 0x5d, 0x49, 0xc9, 0x32, 0xc2,
	0xf9, 0x9a, 0xf8, 0x6d, 0x16, 0xdb, 0x59, 0x96, 0x44, 0xe9, 0xcd, 0xe6, 0x46, 0x42, 0x8f, 0x0a,
	0xc1, 0xcc, 0xb9, 0x65, 0xb0, 0xd2, 0xc6, 0xac, 0x1e, 0x41, 0x62, 0x29, 0x2e, 0x0e, 0x74, 0x50,
	0x02, 0x5a, 0xc3, 0x25, 0x7b, 0x8a, 0x2a, 0x5b, 0xf0, 0x06, 0x0d, 0x47, 0x6f, 0x70, 0x9d, 0x7e,
	0x10, 0xce, 0x12, 0x27, 0xd5, 0x4c, 0x4f, 0xd6, 0x79, 0x30, 0x68, 0x36, 0x75, 0x7d, 0xe4, 0xed,
	0x80, 0x6a, 0x90, 0x37, 0xa2, 0x5e, 0x76, 0xaa, 0xc5, 0x7f, 0x3d, 0xaf, 0xa5, 0xe5, 0x19, 0x61,
	0xfd, 0x4d, 0x7c, 0xb7, 0x0b, 0xee, 0xad, 0x4b, 0x22, 0xf5, 0xe7, 0x73, 0x23, 0x21, 0xc8, 0x05,
	0xe1, 0x66, 0xdd, 0xb3, 0x58, 0x69, 0x63, 0x56, 0x0f, 0xa1, 0x31, 0x95, 0x17, 0x07, 0x3a, 0x28,
};
static const uint8_t cr_log[256] = {
	0x80, 0x00, 0xb0, 0x09, 0x60, 0xef, 0xb9, 0xfd, 0x10, 0x12, 0x9f, 0xe4, 0x69, 0xba, 0xad, 0xf8,
	0xc0, 0x38, 0xc2, 0x65, 0x4f, 0x06, 0x94, 0xfc, 0x19, 0xde, 0x6a, 0x1b, 0x5d, 0x4e, 0xa8, 0x82,
	0x70, 0xed, 0xe8, 0xec, 0x72, 0xb3, 0x15, 0xc3, 0xff, 0xab, 0xb6, 0x47, 0x44, 0x01, 0xac, 0x25,
	0xc9, 0xfa, 0x8e, 0x41, 0x1a, 0x21, 0xcb, 0xd3, 0x0d, 0x6e, 0xfe, 0x26, 0x58, 0xda, 0x32, 0x0f,
	0x20, 0xa9, 0x9d, 0x84, 0x98, 0x05, 0x9c, 0xbb, 0x22, 0x8c, 0x63, 0xe7, 0xc5, 0xe1, 0x73, 0xc6,
	0xaf, 0x24, 0x5b, 0x87, 0x66, 0x27, 0xf7, 0x57, 0xf4, 0x96, 0xb1, 0xb7, 0x5c, 0x8b, 0xd5, 0x54,
	0x79, 0xdf, 0xaa, 0xf6, 0x3e, 0xa3, 0xf1, 0x11, 0xca, 0xf5, 0xd1, 0x17, 0x7b, 0x93, 0x83, 0xbc,
	0xbd, 0x52, 0x1e, 0xeb, 0xae, 0xcc, 0xd6, 0x35, 0x08, 0xc8, 0x8a, 0xb4, 0xe2, 0xcd, 0xbf, 0xd9,
	0xd0, 0x50, 0x59, 0x3f, 0x4d, 0x62, 0x34, 0x0a, 0x48, 0x88, 0xb5, 0x56, 0x4c, 0x2e, 0x6b, 0x9e,
	0xd2, 0x3d, 0x3c, 0x03, 0x13, 0xfb, 0x97, 0x51, 0x75, 0x4a, 0x91, 0x71, 0x23, 0xbe, 0x76, 0x2a,
	0x5f, 0xf9, 0xd4, 0x55, 0x0b, 0xdc, 0x37, 0x31, 0x16, 0x74, 0xd7, 0x77, 0xa7, 0xe6, 0x07, 0xdb,
	0xa4, 0x2f, 0x46, 0xf3, 0x61, 0x45, 0x67, 0xe3, 0x0c, 0xa2, 0x3b, 0x1c, 0x85, 0x18, 0x04, 0x1d,
	0x29, 0xa0, 0x8f, 0xb2, 0x5a, 0xd8, 0xa6, 0x7e, 0xee, 0x8d, 0x53, 0x4b, 0xa1, 0x9a, 0xc1, 0x0e,
	0x7a, 0x49, 0xa5, 0x2c, 0x81, 0xc4, 0xc7, 0x36, 0x2b, 0x7f, 0x43, 0x95, 0x33, 0xf2, 0x6c, 0x68,
	0x6d, 0xf0, 0x02, 0x28, 0xce, 0xdd, 0x9b, 0xea, 0x5e, 0x99, 0x7c, 0x14, 0x86, 0xcf, 0xe5, 0x42,
	0xb8, 0x40, 0x78, 0x2d, 0x3a, 0xe9, 0x64, 0x1f, 0x92, 0x90, 0x7d, 0x39, 0x6f, 0xe0, 0x89, 0x30,
};

/* SAFER+ bytes that take the odd numbered keys by XOR and the even
 * numbered ones by addition (bit j for byte j); the others the other way
 * round (Figure 6.2) */
#define XOR_FIRST       0x9999U

/* the permutation between the PHT layers (Figure 6.2) */
static const uint8_t cr_perm[16] = { 8, 11, 12, 15, 2, 1, 6, 5, 10, 9, 14, 13, 0, 7, 4, 3 };

/* the constants of K~ (Equation 15) */
static const uint8_t cr_offset[8] = { 233, 229, 223, 193, 179, 167, 149, 131 };

static int xor_first(unsigned j)
{
	return (XOR_FIRST >> j) & 1U;
}

/* x mixed with an odd numbered key k (or, for A'r, with the input of round 1) */
static void mix_odd(uint8_t x[16], const uint8_t k[16])
{
	unsigned j;

	for (j = 0; j < 16; j++)
		x[j] = xor_first(j) ? (uint8_t)(x[j] ^ k[j]) : (uint8_t)(x[j] + k[j]);
}

/* the key register: the key and the XOR of its bytes */
static void key_start(uint8_t reg[17], const uint8_t key[16])
{
	unsigned j;

	reg[16] = 0;
	for (j = 0; j < 16; j++) {
		reg[j] = key[j];
		reg[16] ^= key[j];
	}
}

/* K_p into k; called for p = 1, 2, .., 17 in turn on the same register.
 * B_p[j] = (45^(45^(17p + j + 1) mod 257) mod 257) mod 256 is e(e(17p + j +
 * 1)): 45 has order 256 modulo 257, so the inner exponent counts modulo
 * 256, and an inner value of 256 (e gives 0) and 0 both give 45^0 = 1 */
static void key_next(uint8_t reg[17], unsigned p, uint8_t k[16])
{
	unsigned j, i;

	if (p > 1)
		for (j = 0; j < 17; j++)
			reg[j] = (uint8_t)((reg[j] << 3) | (reg[j] >> 5));
	i = p - 1;
	for (j = 0; j < 16; j++) {
		k[j] = reg[i];
		if (p > 1)
			k[j] = (uint8_t)(k[j] + cr_exp[cr_exp[(17U * p + j + 1U) & 0xFFU]]);
		if (++i == 17)
			i = 0;
	}
}

/* round (p + 1) / 2 with the keys K_p and K_p+1 (p odd) */
static void safer_round(uint8_t x[16], uint8_t reg[17], unsigned p)
{
	uint8_t k[16], t[16];
	unsigned j, layer;

	key_next(reg, p, k);
	for (j = 0; j < 16; j++)
		x[j] = xor_first(j) ? cr_exp[x[j] ^ k[j]] : cr_log[(uint8_t)(x[j] + k[j])];
	key_next(reg, p + 1, k);
	for (j = 0; j < 16; j++)
		x[j] = xor_first(j) ? (uint8_t)(x[j] + k[j]) : (uint8_t)(x[j] ^ k[j]);
	for (layer = 0; layer < 4; layer++) {
		for (j = 0; j < 16; j += 2) {
			uint8_t a = x[j], b = x[j + 1];

			x[j] = (uint8_t)(2U * a + b);
			x[j + 1] = (uint8_t)(a + b);
		}
		if (layer == 3)
			break;
		for (j = 0; j < 16; j++)
			t[j] = x[cr_perm[j]];
		for (j = 0; j < 16; j++)
			x[j] = t[j];
	}
}

/* Ar (prime 0) or A'r (prime 1) of the block in under key; out may be in */
static void safer(const uint8_t key[16], const uint8_t in[16], int prime, uint8_t out[16])
{
	uint8_t reg[17], x[16], first[16], k[16];
	unsigned j, p;

	key_start(reg, key);
	for (j = 0; j < 16; j++)
		x[j] = first[j] = in[j];
	for (p = 1; p < 17; p += 2) {
		if (prime && p == 5)
			mix_odd(x, first);
		safer_round(x, reg, p);
	}
	key_next(reg, 17, k);
	mix_odd(x, k);
	for (j = 0; j < 16; j++)
		out[j] = x[j];
}

/* K~ (Equation 15): bytes 0..7 add, XOR, add, ..; bytes 8..15 XOR, add, XOR, .. */
static void offset_key(const uint8_t key[16], uint8_t kt[16])
{
	unsigned j;

	for (j = 0; j < 16; j++) {
		uint8_t c = cr_offset[j & 7U];
		int add = (j < 8) == ((j & 1U) == 0);

		kt[j] = add ? (uint8_t)(key[j] + c) : (uint8_t)(key[j] ^ c);
	}
}

/* Hash(K, I1, I2, L) = A'r(K~, E(I2, L) +16 (Ar(K, I1) XOR16 I1)) (Equations
 * 13 and 14: E(I2, L) is I2 of L bytes repeated to 16) */
static void cr_hash(const uint8_t key[16], const uint8_t i1[16], const uint8_t *i2, unsigned n,
		    uint8_t out[16])
{
	uint8_t a[16], kt[16];
	unsigned j, m = 0;

	safer(key, i1, 0, a);
	for (j = 0; j < 16; j++) {
		a[j] = (uint8_t)((a[j] ^ i1[j]) + i2[m]);
		if (++m == n)
			m = 0;
	}
	offset_key(key, kt);
	safer(kt, a, 1, out);
}

void cr_e1(const uint8_t key[16], const uint8_t au_rand[16], const uint8_t bd_addr[6],
	   uint8_t sres[4], uint8_t aco[12])
{
	uint8_t h[16];
	unsigned j;

	cr_hash(key, au_rand, bd_addr, 6, h);
	for (j = 0; j < 4; j++)
		sres[j] = h[j];
	for (j = 0; j < 12; j++)
		aco[j] = h[4 + j];
}

void cr_e3(const uint8_t key[16], const uint8_t en_rand[16], const uint8_t cof[12], uint8_t kc[16])
{
	cr_hash(key, en_rand, cof, 12, kc);
}

/* ---- the key length reduction (4.5, Equation 10) ---------------------------- */

/* g1(L) and g2(L) of Table 4.4, one row per L: g2's 16 bytes, most
 * significant first, then g1's two bytes, least significant first (g1 is
 * x^8L plus this polynomial). A byte table of numbers, listed as such in
 * check.py (BYTE_TABLES): no byte order keeps every word of it out of the
 * flash window; taken from the table's text by a script and checked against
 * tools/bbemu/btcrypto.py's copy; the test's samples cover every L. */
static const uint8_t cr_gpoly[16][18] = {
	{ 0x00, 0xe2, 0x75, 0xa0, 0xab, 0xd2, 0x18, 0xd4, 0xcf, 0x92, 0x8b, 0x9b, 0xbf, 0x6c, 0xb0, 0x8f, 0x1d, 0x00 },	/* L = 1 */
	{ 0x00, 0x01, 0xe3, 0xf6, 0x3d, 0x76, 0x59, 0xb3, 0x7f, 0x18, 0xc2, 0x58, 0xcf, 0xf6, 0xef, 0xef, 0x3f, 0x00 },	/* L = 2 */
	{ 0x00, 0x00, 0x01, 0xbe, 0xf6, 0x6c, 0x6c, 0x3a, 0xb1, 0x03, 0x0a, 0x5a, 0x19, 0x19, 0x80, 0x8b, 0xdb, 0x00 },	/* L = 3 */
	{ 0x00, 0x00, 0x00, 0x01, 0x6a, 0xb8, 0x99, 0x69, 0xde, 0x17, 0x46, 0x7f, 0xd3, 0x73, 0x6a, 0xd9, 0xaf, 0x00 },	/* L = 4 */
	{ 0x00, 0x00, 0x00, 0x00, 0x01, 0x63, 0x06, 0x32, 0x91, 0xda, 0x50, 0xec, 0x55, 0x71, 0x52, 0x47, 0x39, 0x00 },	/* L = 5 */
	{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2c, 0x93, 0x52, 0xaa, 0x6c, 0xc0, 0x54, 0x46, 0x83, 0x11, 0x91, 0x02 },	/* L = 6 */
	{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xb3, 0xf7, 0xff, 0xfc, 0xe2, 0x79, 0xf3, 0xa0, 0x73, 0x95, 0x00 },	/* L = 7 */
	{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xa1, 0xab, 0x81, 0x5b, 0xc7, 0xec, 0x80, 0x25, 0x1b, 0x00 },	/* L = 8 */
	{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0xc9, 0x80, 0x11, 0xd8, 0xb0, 0x4d, 0x09, 0x06 },	/* L = 9 */
	{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x8e, 0x24, 0xf9, 0xa4, 0xbb, 0x15, 0x02 },	/* L = 10 */
	{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0c, 0xa7, 0x60, 0x24, 0xd7, 0x3b, 0x01 },	/* L = 11 */
	{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1c, 0x9c, 0x26, 0xb9, 0xdd, 0x00 },	/* L = 12 */
	{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x26, 0xd9, 0xe3, 0x9d, 0x04 },	/* L = 13 */
	{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x43, 0x77, 0x4f, 0x01 },	/* L = 14 */
	{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x89, 0xe7, 0x00 },	/* L = 15 */
	{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00 },	/* L = 16 */
};

/* bit i of a polynomial held as 16 bytes, least significant first */
static unsigned bit16(const uint8_t v[16], unsigned i)
{
	return (v[i >> 3] >> (i & 7U)) & 1U;
}

static void flip16(uint8_t v[16], unsigned i)
{
	v[i >> 3] ^= (uint8_t)(1U << (i & 7U));
}

/* K_session(x) = g2(L)(x) (K_enc(x) mod g1(L)(x)) over GF(2), bit i of the
 * 128 bit key the coefficient of x^i. deg g1 = 8L and deg g2 <= 128 - 8L,
 * so the product fits in 128 bits. An l outside 1..16 is taken as 16 (the
 * full key, never a shorter one than asked) */
void cr_reduce(const uint8_t kc[16], unsigned l, uint8_t kc_l[16])
{
	const uint8_t *g;
	uint8_t r[16];
	unsigned d, i, j, g1;

	if (l < 1 || l > 16)
		l = 16;
	g = cr_gpoly[l - 1];
	g1 = g[16] | (unsigned)g[17] << 8;
	d = 8 * l;
	for (j = 0; j < 16; j++) {
		r[j] = kc[j];
		kc_l[j] = 0;
	}
	/* r mod g1: from the top down, each set bit i >= d cleared by adding
	 * g1 times x^(i - d) (its low part lies below bit i) */
	for (i = 128; i-- > d;) {
		if (!bit16(r, i))
			continue;
		flip16(r, i);
		for (j = 0; j < 16; j++)
			if ((g1 >> j) & 1U)
				flip16(r, i - d + j);
	}
	/* times g2 */
	for (i = 0; i < d; i++) {
		if (!bit16(r, i))
			continue;
		for (j = 0; j + d <= 128; j++)
			if ((g[15 - (j >> 3)] >> (j & 7U)) & 1U)
				flip16(kc_l, i + j);
	}
}

/* ---- Secure Simple Pairing (plan 20 M5.3): SHA-256, HMAC, f1, g, f2, f3, P-192 ---- */

/* SHA-256's round constants K (FIPS 180-4 4.2.2: the first 32 bits of the
 * fractional parts of the cube roots of the first 64 primes) and initial
 * hash value H(0) (5.3.3: of the square roots of the first 8 primes),
 * printed from that definition by test/crypto_vectors.py --tables, never
 * typed; check.py section 15 recomputes both (BBLib2 holds the same words) */
static const uint32_t cr_sha_k[64] = {
	0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
	0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
	0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
	0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
	0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
	0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
	0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
	0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U,
};
static const uint32_t cr_sha_h0[8] = {
	0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU, 0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U,
};

#define ROR(x, n)       ((x) >> (n) | (x) << (32 - (n)))

/* one 64 byte block (6.2.2), the message schedule kept as a ring of 16 words */
static void sha_block(uint32_t h[8], const uint8_t b[64])
{
	uint32_t w[16], s[8];
	unsigned i, j;

	for (i = 0; i < 8; i++)
		s[i] = h[i];
	for (i = 0; i < 64; i++) {
		uint32_t t1, t2, *wi = &w[i & 15U];

		if (i < 16) {
			*wi = (uint32_t)b[4 * i] << 24 | (uint32_t)b[4 * i + 1] << 16 |
			      (uint32_t)b[4 * i + 2] << 8 | b[4 * i + 3];
		} else {
			/* W_t = s1(W_t-2) + W_t-7 + s0(W_t-15) + W_t-16 (*wi holds W_t-16) */
			uint32_t a = w[(i + 1) & 15U], c = w[(i + 14) & 15U];

			*wi += (ROR(c, 17) ^ ROR(c, 19) ^ c >> 10) + w[(i + 9) & 15U] +
			       (ROR(a, 7) ^ ROR(a, 18) ^ a >> 3);
		}
		t1 = s[7] + (ROR(s[4], 6) ^ ROR(s[4], 11) ^ ROR(s[4], 25)) +
		     ((s[4] & s[5]) ^ (~s[4] & s[6])) + cr_sha_k[i] + *wi;
		t2 = (ROR(s[0], 2) ^ ROR(s[0], 13) ^ ROR(s[0], 22)) +
		     ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
		for (j = 7; j > 0; j--)
			s[j] = s[j - 1];	/* h = g, .., e = d, .., b = a */
		s[4] += t1;
		s[0] = t1 + t2;
	}
	for (i = 0; i < 8; i++)
		h[i] += s[i];
}

/* H(0) read from its table: the empty asm hides the table's contents from
 * the compiler, which would otherwise put the eight words into this
 * function's literal pool, outside the object check.py verifies */
static void sha_start(struct cr_sha *c)
{
	const uint32_t *h0 = cr_sha_h0;
	unsigned i;

	__asm__("" : "+r"(h0));
	for (i = 0; i < 8; i++)
		c->h[i] = h0[i];
	c->n = 0;
}

static void sha_add(struct cr_sha *c, const uint8_t *m, uint32_t n)
{
	while (n--) {
		c->buf[c->n++ & 63U] = *m++;
		if (!(c->n & 63U))
			sha_block(c->h, c->buf);
	}
}

/* the padding (5.1.1): 0x80, zeros up to 56 mod 64, the message length in
 * bits as 64 bits; then H as bytes, most significant first */
static void sha_end(struct cr_sha *c, uint8_t out[32])
{
	uint8_t len[8], b = 0x80;
	uint32_t hi = c->n >> 29, lo = c->n << 3;
	unsigned i;

	for (i = 0; i < 4; i++) {
		len[i] = (uint8_t)(hi >> (24 - 8 * i));
		len[4 + i] = (uint8_t)(lo >> (24 - 8 * i));
	}
	sha_add(c, &b, 1);
	b = 0;
	while ((c->n & 63U) != 56)
		sha_add(c, &b, 1);
	sha_add(c, len, 8);
	for (i = 0; i < 32; i++)
		out[i] = (uint8_t)(c->h[i >> 2] >> (24 - 8 * (i & 3U)));
}

void cr_sha256(const uint8_t *m, uint32_t n, uint8_t out[32])
{
	struct cr_sha c;

	sha_start(&c);
	sha_add(&c, m, n);
	sha_end(&c, out);
}

/* RFC 2104: H((K XOR opad) || H((K XOR ipad) || m)), K the key padded with
 * zeros to the 64 byte block, or its hash if longer */
void cr_hmac_sha256(const uint8_t *key, uint32_t kn, const uint8_t *m, uint32_t n, uint8_t out[32])
{
	struct cr_sha c;
	uint8_t k[64], inner[32];
	unsigned i;

	for (i = 0; i < 64; i++)
		k[i] = 0;
	if (kn > 64)
		cr_sha256(key, kn, k);
	else
		for (i = 0; i < kn; i++)
			k[i] = key[i];
	for (i = 0; i < 64; i++)
		k[i] ^= 0x36;
	sha_start(&c);
	sha_add(&c, k, 64);
	sha_add(&c, m, n);
	sha_end(&c, inner);
	for (i = 0; i < 64; i++)
		k[i] ^= 0x36 ^ 0x5C;
	sha_start(&c);
	sha_add(&c, k, 64);
	sha_add(&c, inner, 32);
	sha_end(&c, out);
}

/* plan 20 M8.0: the same two in pieces (ctrl_rng.c) */
void cr_sha_start(struct cr_sha *c)
{
	sha_start(c);
}

void cr_sha_add(struct cr_sha *c, const uint8_t *m, uint32_t n)
{
	sha_add(c, m, n);
}

void cr_sha_end(struct cr_sha *c, uint8_t out[32])
{
	sha_end(c, out);
}

void cr_hmac_start(struct cr_hmac *m, const uint8_t *key, uint32_t kn)
{
	unsigned i;

	for (i = 0; i < 64; i++)
		m->k[i] = 0;
	if (kn > 64)
		cr_sha256(key, kn, m->k);
	else
		for (i = 0; i < kn; i++)
			m->k[i] = key[i];
	for (i = 0; i < 64; i++)
		m->k[i] ^= 0x36;
	sha_start(&m->c);
	sha_add(&m->c, m->k, 64);
	for (i = 0; i < 64; i++)
		m->k[i] ^= 0x36 ^ 0x5C;
}

void cr_hmac_add(struct cr_hmac *m, const uint8_t *p, uint32_t n)
{
	sha_add(&m->c, p, n);
}

void cr_hmac_end(struct cr_hmac *m, uint8_t out[32])
{
	uint8_t inner[32];

	sha_end(&m->c, inner);
	sha_start(&m->c);
	sha_add(&m->c, m->k, 64);
	sha_add(&m->c, inner, 32);
	sha_end(&m->c, out);
}

/* n bytes of s at d; returns the end */
static uint8_t *put(uint8_t *d, const uint8_t *s, unsigned n)
{
	while (n--)
		*d++ = *s++;
	return d;
}

/* the 128 most significant bits of HMAC-SHA-256 */
static void hmac128(const uint8_t *key, uint32_t kn, const uint8_t *m, uint32_t n, uint8_t out[16])
{
	uint8_t mac[32];

	cr_hmac_sha256(key, kn, m, n, mac);
	put(out, mac, 16);
}

void cr_f1(const uint8_t u[24], const uint8_t v[24], const uint8_t x[16], uint8_t z, uint8_t out[16])
{
	uint8_t m[24 + 24 + 1];

	put(put(m, u, 24), v, 24)[0] = z;
	hmac128(x, 16, m, sizeof(m), out);
}

uint32_t cr_g(const uint8_t u[24], const uint8_t v[24], const uint8_t x[16], const uint8_t y[16])
{
	uint8_t m[24 + 24 + 16 + 16], d[32];

	put(put(put(put(m, u, 24), v, 24), x, 16), y, 16);
	cr_sha256(m, sizeof(m), d);
	return (uint32_t)d[28] << 24 | (uint32_t)d[29] << 16 | (uint32_t)d[30] << 8 | d[31];
}

/* the keyID of f2 for a link key (7.7.3): "btlk", 0x62746C6B */
static const uint8_t cr_btlk[4] = { 'b', 't', 'l', 'k' };

void cr_f2(const uint8_t w[24], const uint8_t n1[16], const uint8_t n2[16], const uint8_t a1[6],
	   const uint8_t a2[6], uint8_t out[16])
{
	uint8_t m[16 + 16 + 4 + 6 + 6];

	put(put(put(put(put(m, n1, 16), n2, 16), cr_btlk, 4), a1, 6), a2, 6);
	hmac128(w, 24, m, sizeof(m), out);
}

void cr_f3(const uint8_t w[24], const uint8_t n1[16], const uint8_t n2[16], const uint8_t r[16],
	   const uint8_t iocap[3], const uint8_t a1[6], const uint8_t a2[6], uint8_t out[16])
{
	uint8_t m[16 + 16 + 16 + 3 + 6 + 6];

	put(put(put(put(put(put(m, n1, 16), n2, 16), r, 16), iocap, 3), a1, 6), a2, 6);
	hmac128(w, 24, m, sizeof(m), out);
}

/*
 * uECC_compute_public_key refuses a private key outside 1..n-1 itself and
 * then writes nothing. micro-ecc's Montgomery ladder (co-Z, over k + n or
 * k + 2n) cannot pass through the point at infinity, so it also refuses
 * the three keys 1, n - 2 and n - 1, and cr_p192_dhkey a peer point with
 * x = 0 (it recovers Z through the point's x): 0, never a wrong point
 * (test/host_crypto.c; a sweep of 626 edge keys against btcrypto.py found
 * no other). For a random draw that is 3 in 2^192; the caller draws again
 * as for a key out of range.
 */
int cr_p192_public(const uint8_t priv[24], uint8_t pub[48])
{
	return uECC_compute_public_key(priv, pub, uECC_secp192r1()) ? 1 : 0;
}

/* uECC_shared_secret checks neither key: the peer's must not be the point
 * at infinity (all zeros), both coordinates must be below p and the point
 * on the curve (uECC_valid_public_key); ours must be in 1..n-1 (it came
 * from cr_p192_public, so this only guards against a caller's mistake) */
int cr_p192_dhkey(const uint8_t peer_pub[48], const uint8_t priv[24], uint8_t dhkey[24])
{
	uECC_Curve curve = uECC_secp192r1();
	uint8_t x[24];

	if (!uecc_p192_key_ok(priv) || !uECC_valid_public_key(peer_pub, curve) ||
	    !uECC_shared_secret(peer_pub, priv, x, curve))
		return 0;
	put(dhkey, x, 24);
	return 1;
}
