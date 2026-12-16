#pragma once
// Host stand-in for the one PSA call the Tile HMAC uses, backed by OpenSSL's SHA-256.
#include <openssl/sha.h>
#include <cstddef>
#include <cstdint>
typedef int psa_status_t;
typedef int psa_algorithm_t;
#define PSA_SUCCESS 0
#define PSA_ALG_SHA_256 1
inline psa_status_t psa_crypto_init() { return PSA_SUCCESS; }
inline psa_status_t psa_hash_compute(psa_algorithm_t, const uint8_t *in, size_t n, uint8_t *out, size_t outSize,
                                     size_t *len) {
    if (outSize < 32) return -1;
    SHA256(in, n, out);
    *len = 32;
    return PSA_SUCCESS;
}
