/*
 * aes128.c: AES-128 encryption of one block in software (FIPS-197), for the
 * controller's one-shot AES runs (the LE session key, HCI LE Encrypt) in
 * place of the hardware engine at 0x4F0D02: plan 20 M8.2 S3 (m8-plan.md
 * 10.10, 10.11): device 1's engine hung busy (0x4F0D02 = 0x3780, start and
 * busy, never done) when a run started while an A2DP stream played, and only
 * a radio restart freed it; every LE encryption failed until then. The
 * links' packet encryption (AES-CCM) stays in hardware.
 *
 * Written from FIPS-197 (sections 5.1 and 5.2), byte arrays most significant
 * byte first as the standard numbers them. The S-box is built at each call on
 * the stack from its definition (5.1.1: the inverse in GF(2^8), then the
 * affine transformation), not stored: the image check (check.py) refuses any
 * run of bytes found in BBLib2, and BBLib2 holds the standard table. Not in the controller's flash
 * window (the linker script takes only own/ctrl_*.o there): this object is
 * aes128.o.
 */
#include <stdint.h>
#include "ctrl.h"

/* multiplication by x in GF(2^8) modulo x^8 + x^4 + x^3 + x + 1 (FIPS-197 4.2.1) */
static uint8_t xtime(uint8_t b)
{
	return (uint8_t)((b << 1) ^ (b & 0x80U ? 0x1BU : 0U));
}

/* the S-box (FIPS-197 5.1.1): p runs through every nonzero element as powers
 * of 3 (a generator of GF(2^8)'s multiplicative group), q through the matching
 * powers of 3's inverse, so q = p^-1; then the affine transformation */
static void sbox_build(uint8_t sbox[256])
{
	uint8_t p = 1, q = 1, x;

	do {
		p = (uint8_t)(p ^ xtime(p));		/* p x 3 */
		q ^= (uint8_t)(q << 1);			/* q / 3 */
		q ^= (uint8_t)(q << 2);
		q ^= (uint8_t)(q << 4);
		if (q & 0x80U)
			q ^= 0x09U;
		x = (uint8_t)(q ^ (uint8_t)(q << 1 | q >> 7) ^ (uint8_t)(q << 2 | q >> 6) ^
			      (uint8_t)(q << 3 | q >> 5) ^ (uint8_t)(q << 4 | q >> 4));
		sbox[p] = (uint8_t)(x ^ 0x63U);
	} while (p != 1);
	sbox[0] = 0x63U;			/* 0 has no inverse: 0 */
}

void aes128_encrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16])
{
	uint8_t sbox[256], w[176], s[16], t[16], rcon = 1;
	uint32_t i, r, c;

	sbox_build(sbox);

	/* the key expansion (5.2): 44 words */
	for (i = 0; i < 16; i++)
		w[i] = key[i];
	for (i = 16; i < 176; i += 4) {
		uint8_t a = w[i - 4], b = w[i - 3], d = w[i - 2], e = w[i - 1];

		if (!(i % 16)) {	/* RotWord, SubWord, Rcon */
			uint8_t x = a;

			a = (uint8_t)(sbox[b] ^ rcon);
			b = sbox[d];
			d = sbox[e];
			e = sbox[x];
			rcon = xtime(rcon);
		}
		w[i] = (uint8_t)(w[i - 16] ^ a);
		w[i + 1] = (uint8_t)(w[i - 15] ^ b);
		w[i + 2] = (uint8_t)(w[i - 14] ^ d);
		w[i + 3] = (uint8_t)(w[i - 13] ^ e);
	}
	/* the cipher (5.1); the state column by column: s[4 c + r] */
	for (i = 0; i < 16; i++)
		s[i] = (uint8_t)(in[i] ^ w[i]);
	for (r = 1; r <= 10; r++) {
		for (i = 0; i < 16; i++)	/* SubBytes and ShiftRows: row k moves left by k */
			t[i] = sbox[s[(i + 4U * (i % 4U)) % 16U]];
		if (r < 10) {
			for (c = 0; c < 16; c += 4) {	/* MixColumns */
				uint8_t a0 = t[c], a1 = t[c + 1], a2 = t[c + 2], a3 = t[c + 3];
				uint8_t x = (uint8_t)(a0 ^ a1 ^ a2 ^ a3);

				t[c] = (uint8_t)(a0 ^ x ^ xtime((uint8_t)(a0 ^ a1)));
				t[c + 1] = (uint8_t)(a1 ^ x ^ xtime((uint8_t)(a1 ^ a2)));
				t[c + 2] = (uint8_t)(a2 ^ x ^ xtime((uint8_t)(a2 ^ a3)));
				t[c + 3] = (uint8_t)(a3 ^ x ^ xtime((uint8_t)(a3 ^ a0)));
			}
		}
		for (i = 0; i < 16; i++)	/* AddRoundKey */
			s[i] = (uint8_t)(t[i] ^ w[16U * r + i]);
	}
	for (i = 0; i < 16; i++)
		out[i] = s[i];
}
