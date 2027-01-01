/**
 * @file ota_verify.h
 * @brief RP2350 picotool-compatible signed firmware image verification.
 *
 * Verifies a sealed firmware image (raw image followed by a PICOBIN
 * IMAGE_DEF block produced by `picotool seal --hash --sign ...`) against a
 * provisioned SHA-256 fingerprint of the 64-byte raw secp256k1 public key.
 *
 * Verification follows the RP2350 bootrom hash rule:
 *   digest = SHA-256(LOAD_MAP data || block words up to HASH_DEF)
 * and accepts only when:
 *   - the block structure and markers are valid;
 *   - LOAD_MAP data entries cover the whole payload (no gaps/overlaps);
 *   - the HASH_DEF covers the block up to and including itself;
 *   - the SIGNATURE item is outside the hashed block region;
 *   - the embedded public key fingerprint matches the trusted fingerprint;
 *   - the ECDSA secp256k1/SHA-256 signature is valid;
 *   - the VERSION item carries a rollback version (anti-rollback input).
 *
 * The verifier is transport-agnostic: callers provide a read callback so the
 * same code works over XIP flash (bootloader slots) and W25Q64 staging
 * (firmware upload).
 */

#ifndef OTA_VERIFY_H
#define OTA_VERIFY_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define OTA_VERIFY_FINGERPRINT_SIZE 32u
#define OTA_VERIFY_PUBKEY_SIZE 64u
#define OTA_VERIFY_SIGNATURE_SIZE 64u
#define OTA_VERIFY_HASH_SIZE 32u
#define OTA_VERIFY_BLOCK_MAX_BYTES 0x280u
#define OTA_VERIFY_MIN_IMAGE_BYTES 32u
#define OTA_VERIFY_MAX_LOAD_ENTRIES 16u

  typedef enum
  {
    OTA_VERIFY_OK = 0,
    OTA_VERIFY_ERR_INVALID_ARG = -1,
    OTA_VERIFY_ERR_TOO_SMALL = -2,
    OTA_VERIFY_ERR_BLOCK_FORMAT = -3,
    OTA_VERIFY_ERR_MISSING_ITEM = -4,
    OTA_VERIFY_ERR_UNSUPPORTED = -5,
    OTA_VERIFY_ERR_LOAD_MAP = -6,
    OTA_VERIFY_ERR_HASH_DEF = -7,
    OTA_VERIFY_ERR_HASH_VALUE = -8,
    OTA_VERIFY_ERR_FINGERPRINT = -9,
    OTA_VERIFY_ERR_SIGNATURE = -10,
    OTA_VERIFY_ERR_NO_ROLLBACK = -11,
    OTA_VERIFY_ERR_READ = -12
  } ota_verify_status_t;

  /**
   * @brief Read callback for the image transport.
   *
   * Must copy @p len bytes starting at @p offset into @p buf and return 0,
   * or return non-zero on access failure. @p ctx is caller-defined (may be
   * NULL).
   */
  typedef int (*ota_read_fn)(void *ctx, uint32_t offset, uint8_t *buf, uint32_t len);

  typedef struct
  {
    uint16_t major;         /**< Signed major version              */
    uint16_t minor;         /**< Signed minor version              */
    uint16_t rollback;      /**< Signed monotonic rollback version */
    bool has_rollback;      /**< true when the VERSION item has rollback */
    uint32_t payload_size;  /**< Bytes covered by LOAD_MAP (before block)  */
    uint32_t block_size;    /**< Signature block size in bytes     */
    uint8_t key_fingerprint[OTA_VERIFY_FINGERPRINT_SIZE]; /**< SHA-256 of raw pubkey */
  } ota_image_info_t;

  /**
   * @brief Verify a sealed image through a read callback.
   *
   * @param ctx         Callback context (may be NULL).
   * @param read_fn     Read callback (must not be NULL).
   * @param total_size  Exact image size in bytes (payload + signature block).
   * @param trusted_fp  Provisioned SHA-256 fingerprint of the raw public key.
   * @param info        Optional output metadata (required by this API).
   * @return OTA_VERIFY_OK on success or a negative error code.
   */
  ota_verify_status_t ota_verify_reader(void *ctx, ota_read_fn read_fn, uint32_t total_size,
                                        const uint8_t trusted_fp[OTA_VERIFY_FINGERPRINT_SIZE],
                                        ota_image_info_t *info);

  /**
   * @brief Verify a sealed image held in contiguous memory.
   *
   * Convenience wrapper around ota_verify_reader() for XIP slots and buffers.
   */
  ota_verify_status_t ota_verify_image(const uint8_t *image, uint32_t total_size,
                                       const uint8_t trusted_fp[OTA_VERIFY_FINGERPRINT_SIZE],
                                       ota_image_info_t *info);

  /**
   * @brief Compute the trusted fingerprint (SHA-256) of a 64-byte raw pubkey.
   */
  void ota_verify_fingerprint(const uint8_t pubkey[OTA_VERIFY_PUBKEY_SIZE],
                              uint8_t out[OTA_VERIFY_FINGERPRINT_SIZE]);

  /**
   * @brief Human-readable name for a verification status (diagnostics only).
   */
  const char *ota_verify_status_name(ota_verify_status_t status);

#ifdef __cplusplus
}
#endif

#endif /* OTA_VERIFY_H */
