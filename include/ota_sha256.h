/**
 * @file ota_sha256.h
 * @brief Portable SHA-256 (FIPS 180-4) used by OTA signature verification.
 *
 * Kept dependency-free so the same code runs in the host tests, the OBC
 * firmware and the 64 KiB bootloader.
 */

#ifndef OTA_SHA256_H
#define OTA_SHA256_H

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define OTA_SHA256_DIGEST_SIZE 32u
#define OTA_SHA256_BLOCK_SIZE 64u

  typedef struct
  {
    uint32_t state[8];
    uint64_t bit_count;
    uint8_t buffer[OTA_SHA256_BLOCK_SIZE];
    uint32_t buffer_len;
  } ota_sha256_ctx_t;

  void ota_sha256_init(ota_sha256_ctx_t *ctx);
  void ota_sha256_update(ota_sha256_ctx_t *ctx, const uint8_t *data, uint32_t len);
  void ota_sha256_final(ota_sha256_ctx_t *ctx, uint8_t out[OTA_SHA256_DIGEST_SIZE]);
  void ota_sha256(const uint8_t *data, uint32_t len, uint8_t out[OTA_SHA256_DIGEST_SIZE]);

#ifdef __cplusplus
}
#endif

#endif /* OTA_SHA256_H */
