#pragma once
// Host stand-in for the ESP AES driver, backed by OpenSSL.
#include <openssl/aes.h>
#include <cstdint>
typedef struct { AES_KEY k; } esp_aes_context;
inline void esp_aes_init(esp_aes_context *) {}
inline void esp_aes_free(esp_aes_context *) {}
inline int esp_aes_setkey(esp_aes_context *c, const unsigned char *key, unsigned bits) { return AES_set_encrypt_key(key, bits, &c->k); }
inline int esp_aes_crypt_ecb(esp_aes_context *c, int, const unsigned char in[16], unsigned char out[16]) { AES_encrypt(in, out, &c->k); return 0; }
