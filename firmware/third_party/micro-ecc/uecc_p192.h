#ifndef UECC_P192_H
#define UECC_P192_H
/*
 * uecc_p192.h: micro-ecc as our controller builds it (uecc_p192.c: P-192
 * only, no RNG, byte strings most significant byte first), for
 * ctrl/ctrl_crypto.c. uECC.h declares the curve and the functions used
 * (uECC_secp192r1, uECC_compute_public_key, uECC_valid_public_key,
 * uECC_shared_secret).
 */
#include <stdint.h>

#define uECC_SUPPORTS_secp160r1         0
#define uECC_SUPPORTS_secp192r1         1
#define uECC_SUPPORTS_secp224r1         0
#define uECC_SUPPORTS_secp256r1         0
#define uECC_SUPPORTS_secp256k1         0
#define uECC_SUPPORT_COMPRESSED_POINT   0
#include "uECC.h"

/* 1 if priv is in 1..n-1 */
int uecc_p192_key_ok(const uint8_t priv[24]);

#endif
