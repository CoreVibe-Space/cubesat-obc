/**
 * @file ota_key.h
 * @brief Provisioned OTA signing-key fingerprint record (S3).
 *
 * The trusted OTA public key is represented by the SHA-256 fingerprint of
 * its 64-byte raw secp256k1 public key (X||Y, matching the RP2350 bootrom
 * key-hash rule). It is provisioned out-of-band in a dedicated 4 KiB
 * internal-flash sector written by the provisioning UF2 (see
 * scripts/provision.py and docs/security/PROVISIONING_V1.md).
 *
 * Record layout (little-endian, packed, 48 bytes):
 *   [0..7]    magic "OBOTAKEY"
 *   [8]       version = 1
 *   [9..11]   reserved, must be 0
 *   [12..43]  fingerprint (32 bytes)
 *   [44..47]  crc32 (CRC-32/ISO-HDLC over bytes 0..43)
 *
 * The sector is read-only for firmware/bootloader; a missing (erased) or
 * corrupt record fails closed and no signed image is accepted.
 */

#ifndef OTA_KEY_H
#define OTA_KEY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define OTA_KEY_MAGIC "OBOTAKEY"
#define OTA_KEY_RECORD_VERSION 1u
#define OTA_KEY_FINGERPRINT_SIZE 32u
#define OTA_KEY_SECTOR_SIZE 0x1000u

  typedef struct __attribute__((packed))
  {
    uint8_t magic[8];
    uint8_t version;
    uint8_t reserved[3];
    uint8_t fingerprint[OTA_KEY_FINGERPRINT_SIZE];
    uint32_t crc32;
  } ota_key_record_t;

  _Static_assert(sizeof(ota_key_record_t) == 48u, "ota_key_record_t must be 48 bytes");

  typedef enum
  {
    OTA_KEY_OK = 0,
    OTA_KEY_ERR_INVALID_ARG = -1,
    OTA_KEY_ERR_NOT_PROVISIONED = -2,
    OTA_KEY_ERR_CORRUPT = -3,
    OTA_KEY_ERR_UNSUPPORTED = -4
  } ota_key_status_t;

  /**
   * @brief Encode a fingerprint into a 4 KiB sector image (rest padded 0xFF).
   *
   * Rejects NULL arguments, short sectors and blank (all-0 or all-FF)
   * fingerprints.
   *
   * @return Record size (48) on success, 0 on invalid input.
   */
  size_t ota_key_record_encode(const uint8_t fp[OTA_KEY_FINGERPRINT_SIZE], uint8_t *sector,
                               size_t sector_len);

  /**
   * @brief Decode and validate an OTA key record from sector data.
   *
   * Returns OTA_KEY_OK and copies the fingerprint to @p out; on error @p out
   * is zeroed.
   */
  ota_key_status_t ota_key_record_decode(const uint8_t *sector, size_t sector_len,
                                         uint8_t out[OTA_KEY_FINGERPRINT_SIZE]);

  /**
   * @brief Load the provisioned OTA key fingerprint from flash (fail closed).
   */
  ota_key_status_t ota_key_load(uint8_t out[OTA_KEY_FINGERPRINT_SIZE]);

#ifndef PICO_BUILD
  /* Host-build/test helpers (not compiled into the Pico firmware/bootloader). */
  void ota_key_host_reset(void);
  bool ota_key_host_stage_sector(const uint8_t *sector);
#endif

#ifdef __cplusplus
}
#endif

#endif /* OTA_KEY_H */
