/*
 * uecc_p192.c: micro-ecc (uECC.c, unmodified, tools/UPSTREAM.md) as our
 * controller builds it (plan 20 M5.3): P-192 (secp192r1) only, for
 * ctrl/ctrl_crypto.c's cr_p192_public and cr_p192_dhkey. This file is ours;
 * build.sh compiles it to build/own/ctrl_uecc.o (in .ctrl with the rest of
 * the controller), check.sh links it into every host test that links
 * ctrl/ctrl_crypto.c.
 *
 * Configuration, the same on the target and the host, so the host tests
 * run the code the unit runs:
 *   - secp192r1 only, no compressed points, no ECDSA use (gc drops it)
 *   - the portable C code (uECC_arch_other) with 32 bit words: micro-ecc's
 *     ARM assembly is for ARMv6 and Thumb-2 or Thumb-1 (the latter
 *     without a 32 x 32 -> 64 bit multiply); build.sh compiles this file in
 *     ARM state (-marm), where GCC turns the C 64 bit products into UMULL
 *     and UMLAL (ARMv5TE has them in ARM state, not in Thumb-1)
 *   - optimisation level 2 (curve specific fast reduction mod p), the
 *     square function on (about a third fewer multiplies per squaring)
 *   - no RNG: the caller draws the private key; uECC_shared_secret's and
 *     uECC_compute_public_key's random initial Z (a side channel
 *     blinding) stays off because no RNG is set. micro-ecc would pick
 *     /dev/urandom by itself on a Unix host (platform-specific.inc); the
 *     #undefs below keep that out, so the host takes the target's path
 *   - most significant byte first byte strings (uECC_VLI_NATIVE_LITTLE_ENDIAN
 *     0), as ctrl_crypto.h's P-192 functions take them
 */
#include <stdint.h>

#define uECC_PLATFORM                   uECC_arch_other
#define uECC_WORD_SIZE                  4
#define uECC_OPTIMIZATION_LEVEL         2
#define uECC_SQUARE_FUNC                1
#define uECC_VLI_NATIVE_LITTLE_ENDIAN   0
#define uECC_SUPPORTS_secp160r1         0
#define uECC_SUPPORTS_secp192r1         1
#define uECC_SUPPORTS_secp224r1         0
#define uECC_SUPPORTS_secp256r1         0
#define uECC_SUPPORTS_secp256k1         0
#define uECC_SUPPORT_COMPRESSED_POINT   0
#define uECC_ENABLE_VLI_API             0

#undef unix
#undef __unix
#undef __unix__
#undef __linux__
#undef __APPLE__

#include "uECC.c"

#include "uecc_p192.h"

#if default_RNG_defined
#error "micro-ecc picked a default RNG: the target has none, the host must not differ"
#endif

/* the private key priv (24 bytes, most significant first) is in 1..n-1, as
 * uECC_compute_public_key requires (uECC_shared_secret does not check it) */
int uecc_p192_key_ok(const uint8_t priv[24])
{
	uECC_word_t k[num_words_secp192r1];

	uECC_vli_bytesToNative(k, priv, num_bytes_secp192r1);
	return !uECC_vli_isZero(k, num_words_secp192r1) &&
	       uECC_vli_cmp_unsafe(curve_secp192r1.n, k, num_words_secp192r1) == 1;
}
