/* ndk_crypto.h - the crypto App Installer needs, no libraries: SHA-256 (FIPS 180-4), HMAC-SHA256 (RFC 2104) and
 * X25519 (RFC 7748). Our own code; checked against the RFC / NIST test vectors by tests/crypto_host.c.
 * Builds for the head unit (freestanding, qnxmini.h) and on the host. */
#ifndef NDK_CRYPTO_H
#define NDK_CRYPTO_H

#ifdef QNX_TARGET
#include "qnxmini.h"
#else
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#endif

typedef struct {
    uint32_t h[8];
    uint64_t total;
    uint8_t buf[64];
    unsigned used;
} NdkSha256;

void ndk_sha256_init(NdkSha256 *c);
void ndk_sha256_update(NdkSha256 *c, const void *data, size_t n);
void ndk_sha256_final(NdkSha256 *c, uint8_t out[32]);
void ndk_sha256(const void *data, size_t n, uint8_t out[32]);

typedef struct {
    NdkSha256 inner, outer;
} NdkHmac;

void ndk_hmac_init(NdkHmac *c, const uint8_t *key, size_t keylen);
void ndk_hmac_update(NdkHmac *c, const void *data, size_t n);
void ndk_hmac_final(NdkHmac *c, uint8_t out[32]);

/* out = X25519(scalar, point); point = 9 (ndk_x25519_base) gives the public key */
void ndk_x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]);
extern const uint8_t ndk_x25519_base[32];

/* constant-time compare, 1 when equal */
int ndk_equal(const uint8_t *a, const uint8_t *b, size_t n);

#endif
