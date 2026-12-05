#ifndef CTRL_CRYPTO_H
#define CTRL_CRYPTO_H
/*
 * ctrl_crypto.h: the BR/EDR legacy security functions of our own controller
 * (plan 20 M5.2, analysis/bt/ctrl/m5-plan.md): SAFER+ (Ar and A'r), E1, E3 and
 * the encryption key length reduction, written from the Core Specification
 * Vol 2 Part H and checked against its sample data (Vol 2 Part G, the test
 * test/host_crypto.c) and against the Python reference tools/bbemu/btcrypto.py,
 * which equals BBLib2's values in the emulator (m5-classic-trace.md 15 to 22).
 *
 * For the legacy functions every byte array is least significant byte first, as Part G section 10
 * prints the sample data and as btcrypto.py takes it; a BD_ADDR as HCI carries
 * it (LAP first). The key BBLib2 writes into the crypto context is Kc' in this
 * same order (m5-classic-trace.md, L18).
 *
 * No allocation. For the main loop, not the handler.
 */
#include <stdint.h>

/* E1 (authentication, Part H 6.1): SRES (4 bytes) and ACO (12 bytes) from the
 * link key, AU_RAND and the claimant's BD_ADDR */
void cr_e1(const uint8_t key[16], const uint8_t au_rand[16], const uint8_t bd_addr[6],
	   uint8_t sres[4], uint8_t aco[12]);

/* E3 (encryption key, Part H 6.4): Kc from the link key, EN_RAND and COF (for
 * a link between two devices the ACO of the last authentication, 12 bytes) */
void cr_e3(const uint8_t key[16], const uint8_t en_rand[16], const uint8_t cof[12], uint8_t kc[16]);

/* the encryption key length reduction (Part H 4.5): Kc' of l bytes (1..16)
 * from Kc, 16 bytes written */
void cr_reduce(const uint8_t kc[16], unsigned l, uint8_t kc_l[16]);

/*
 * Secure Simple Pairing with P-192 (plan 20 M5.3; Part H 7.6 and 7.7): the
 * stock controller's pairing (no Secure Connections). Unlike the functions
 * above, every value here is a byte string MOST significant byte first, as
 * Part H defines the functions (concatenations of integers) and Part G
 * section 7 prints the sample data: a public key is X then Y (24 bytes each),
 * a DHKey the 24 bytes of the shared point's X, a BD_ADDR the 6 bytes of the
 * 48 bit address as an integer. The callers convert to and from the byte
 * order of the LMP PDUs and HCI.
 */

/* SHA-256 (FIPS 180-4) and HMAC-SHA-256 (RFC 2104) of n bytes */
void cr_sha256(const uint8_t *m, uint32_t n, uint8_t out[32]);
void cr_hmac_sha256(const uint8_t *key, uint32_t kn, const uint8_t *m, uint32_t n, uint8_t out[32]);

/* the same in pieces (plan 20 M8.0, ctrl_rng.c: the entropy pools and
 * HMAC_DRBG): start, add any number of byte strings, end; the result
 * equals the one call over their concatenation */
struct cr_sha {				/* a hash in progress: the state, the bytes taken so far,
					 * the block being filled */
	uint32_t h[8];
	uint32_t n;
	uint8_t buf[64];
};
struct cr_hmac {
	struct cr_sha c;		/* the inner hash */
	uint8_t k[64];			/* the key padded, XOR opad: for the outer hash */
};
void cr_sha_start(struct cr_sha *c);
void cr_sha_add(struct cr_sha *c, const uint8_t *m, uint32_t n);
void cr_sha_end(struct cr_sha *c, uint8_t out[32]);
void cr_hmac_start(struct cr_hmac *m, const uint8_t *key, uint32_t kn);
void cr_hmac_add(struct cr_hmac *m, const uint8_t *p, uint32_t n);
void cr_hmac_end(struct cr_hmac *m, uint8_t out[32]);

/* P-192 (FIPS 186-4): the public key of a private key the caller drew at
 * random; 0 if the private key is not in 1..n-1 (draw again) */
int cr_p192_public(const uint8_t priv[24], uint8_t pub[48]);

/* the DHKey of our private key and the peer's public key; 0 (nothing
 * written) if the peer's key is not a point of the curve (m5-plan.md 2.4:
 * BBLib2 never checked it) */
int cr_p192_dhkey(const uint8_t peer_pub[48], const uint8_t priv[24], uint8_t dhkey[24]);

/* f1 (commitment): HMAC-SHA-256 keyed with X of U || V || Z, the 128 most
 * significant bits; u, v: public keys' X coordinates, x: a nonce, z: 0 for
 * Numeric Comparison and Just Works */
void cr_f1(const uint8_t u[24], const uint8_t v[24], const uint8_t x[16], uint8_t z, uint8_t out[16]);

/* g (numeric check value): SHA-256 of U || V || X || Y mod 2^32; the six
 * digits shown are this mod 10^6 */
uint32_t cr_g(const uint8_t u[24], const uint8_t v[24], const uint8_t x[16], const uint8_t y[16]);

/* f2 (link key): HMAC-SHA-256 keyed with W of N1 || N2 || "btlk" || A1 || A2,
 * the 128 most significant bits; w: the DHKey */
void cr_f2(const uint8_t w[24], const uint8_t n1[16], const uint8_t n2[16], const uint8_t a1[6],
	   const uint8_t a2[6], uint8_t out[16]);

/* f3 (DHKey check): HMAC-SHA-256 keyed with W of N1 || N2 || R || IOcap ||
 * A1 || A2, the 128 most significant bits */
void cr_f3(const uint8_t w[24], const uint8_t n1[16], const uint8_t n2[16], const uint8_t r[16],
	   const uint8_t iocap[3], const uint8_t a1[6], const uint8_t a2[6], uint8_t out[16]);

#endif
