/**
 * @file sl1_crypto.h
 * @brief Minimal RFC 8439 ChaCha20-Poly1305 + HKDF-SHA-256 primitives.
 *
 * Portable C (host + Pico). Used only by secure_link.c; verified against
 * RFC test vectors and the shared Secure Link v1 vectors.
 */

#ifndef SL1_CRYPTO_H
#define SL1_CRYPTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define SL1_AEAD_KEY_SIZE 32u
#define SL1_AEAD_NONCE_SIZE 12u
#define SL1_AEAD_TAG_SIZE 16u

  void sl1_sha256(const uint8_t *data, size_t len, uint8_t out[32]);
  void sl1_hmac_sha256(const uint8_t *key, size_t key_len, const uint8_t *data, size_t len,
                       uint8_t out[32]);
  void sl1_hkdf_sha256(const uint8_t *ikm, size_t ikm_len, const uint8_t *salt, size_t salt_len,
                       const uint8_t *info, size_t info_len, uint8_t *out, size_t out_len);

  bool sl1_chacha20_poly1305_encrypt(const uint8_t key[SL1_AEAD_KEY_SIZE],
                                     const uint8_t nonce[SL1_AEAD_NONCE_SIZE], const uint8_t *aad,
                                     size_t aad_len, const uint8_t *plain, size_t plain_len,
                                     uint8_t *cipher, uint8_t tag[SL1_AEAD_TAG_SIZE]);

  bool sl1_chacha20_poly1305_decrypt(const uint8_t key[SL1_AEAD_KEY_SIZE],
                                     const uint8_t nonce[SL1_AEAD_NONCE_SIZE], const uint8_t *aad,
                                     size_t aad_len, const uint8_t *cipher, size_t cipher_len,
                                     const uint8_t tag[SL1_AEAD_TAG_SIZE], uint8_t *plain);

  bool sl1_constant_time_equal(const uint8_t *a, const uint8_t *b, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* SL1_CRYPTO_H */
