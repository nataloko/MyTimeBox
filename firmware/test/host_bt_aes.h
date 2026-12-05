/*
 * host_bt_aes.h: AES-128 encryption of one block, small and written for
 * clarity (the fake controller's LE_Encrypt and the scripted LE peer's
 * Security Manager functions c1 and s1 in test/host_bt.c). Big endian
 * byte order as in FIPS 197; the self check is the zero key and zero
 * plaintext vector 66e94bd4ef8a2c3b884cfa59ca342b2e.
 */
#ifndef HOST_BT_AES_H
#define HOST_BT_AES_H

#include <stdint.h>
#include <string.h>

static uint8_t aes_sbox[256];
static int aes_ready;

static uint8_t aes_xt(uint8_t x)
{
	return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1B : 0));
}

static void aes_init(void)
{
	uint8_t p = 1, q = 1, x;
	int i;

	if (aes_ready)
		return;
	/* the S box from the multiplicative inverse in GF(2^8) and the affine
	 * transform (the loop walks the field with generators 3 and its
	 * inverse) */
	do {
		p = (uint8_t)(p ^ aes_xt(p));		/* p * 3 */
		q ^= (uint8_t)(q << 1);			/* q / 3 */
		q ^= (uint8_t)(q << 2);
		q ^= (uint8_t)(q << 4);
		if (q & 0x80)
			q ^= 0x09;
		x = (uint8_t)(q ^ (q << 1 | q >> 7) ^ (q << 2 | q >> 6) ^ (q << 3 | q >> 5) ^
			      (q << 4 | q >> 4));
		aes_sbox[p] = (uint8_t)(x ^ 0x63);
	} while (p != 1);
	aes_sbox[0] = 0x63;
	(void)i;
	aes_ready = 1;
}

/* out = AES-128(key, in), all 16 bytes big endian; out may equal in */
static void aes128(const uint8_t key[16], const uint8_t in[16], uint8_t out[16])
{
	uint8_t rk[176], s[16], t[16], rcon = 1;
	int i, r, c;

	aes_init();
	memcpy(rk, key, 16);
	for (i = 16; i < 176; i += 4) {
		uint8_t w[4];

		memcpy(w, rk + i - 4, 4);
		if (i % 16 == 0) {
			uint8_t k = w[0];

			w[0] = (uint8_t)(aes_sbox[w[1]] ^ rcon);
			w[1] = aes_sbox[w[2]];
			w[2] = aes_sbox[w[3]];
			w[3] = aes_sbox[k];
			rcon = aes_xt(rcon);
		}
		for (c = 0; c < 4; c++)
			rk[i + c] = (uint8_t)(rk[i + c - 16] ^ w[c]);
	}
	for (i = 0; i < 16; i++)
		s[i] = (uint8_t)(in[i] ^ rk[i]);
	for (r = 1; r <= 10; r++) {
		for (i = 0; i < 16; i++)
			t[i] = aes_sbox[s[i]];
		/* ShiftRows: byte (row, col) at index col * 4 + row */
		for (c = 0; c < 4; c++)
			for (i = 0; i < 4; i++)
				s[c * 4 + i] = t[((c + i) & 3) * 4 + i];
		if (r < 10)
			for (c = 0; c < 4; c++) {
				uint8_t *a = s + c * 4, a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3];

				a[0] = (uint8_t)(aes_xt(a0) ^ (aes_xt(a1) ^ a1) ^ a2 ^ a3);
				a[1] = (uint8_t)(a0 ^ aes_xt(a1) ^ (aes_xt(a2) ^ a2) ^ a3);
				a[2] = (uint8_t)(a0 ^ a1 ^ aes_xt(a2) ^ (aes_xt(a3) ^ a3));
				a[3] = (uint8_t)((aes_xt(a0) ^ a0) ^ a1 ^ a2 ^ aes_xt(a3));
			}
		for (i = 0; i < 16; i++)
			s[i] = (uint8_t)(s[i] ^ rk[r * 16 + i]);
	}
	memcpy(out, s, 16);
}

#endif
