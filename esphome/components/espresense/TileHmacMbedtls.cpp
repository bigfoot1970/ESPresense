#include "TileResolver.h"

#include <string.h>

// ESPHome port: mbedtls 4 (ESP-IDF 6) keeps mbedtls_md_hmac private, so HMAC is built here on the
// PSA hash API, which ESP-IDF 5.x and 6.x both offer.
#include "psa/crypto.h"

namespace TileResolver {
// privateId = HMAC-SHA256(seed, pad32(uint32_le ctr))[:8]
void HmacMbedtls(const uint8_t seed[16], uint32_t ctr, uint8_t out[8]) {
    static bool psaReady = psa_crypto_init() == PSA_SUCCESS;
    uint8_t msg[32] = {0};
    msg[0] = ctr & 0xff;
    msg[1] = (ctr >> 8) & 0xff;
    msg[2] = (ctr >> 16) & 0xff;
    msg[3] = (ctr >> 24) & 0xff;

    uint8_t buf[64 + 32];
    uint8_t inner[32], mac[32];
    size_t len = 0;
    memset(out, 0, 8);
    if (!psaReady) return;

    // inner = SHA256((K ^ ipad) || msg)
    memset(buf, 0x36, 64);
    for (int i = 0; i < 16; i++) buf[i] ^= seed[i];
    memcpy(buf + 64, msg, 32);
    if (psa_hash_compute(PSA_ALG_SHA_256, buf, sizeof buf, inner, sizeof inner, &len) != PSA_SUCCESS) return;

    // mac = SHA256((K ^ opad) || inner)
    memset(buf, 0x5c, 64);
    for (int i = 0; i < 16; i++) buf[i] ^= seed[i];
    memcpy(buf + 64, inner, 32);
    if (psa_hash_compute(PSA_ALG_SHA_256, buf, sizeof buf, mac, sizeof mac, &len) != PSA_SUCCESS) return;
    memcpy(out, mac, 8);
}
}  // namespace TileResolver
