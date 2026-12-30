/**
 * @file key_store.h
 * @brief Protected SL1 key provisioning record and persistent boot_id store.
 *
 * Security MVP v1 — S1b (issue #94). Out-of-band provisioning data for
 * Secure Link v1 lives in two dedicated 4 KB internal-flash sectors at the
 * start of the reserved region (see internal_flash_layout.h):
 *
 *   KEY_STORE_PROVISIONING_BASE   PSK record (written by provisioning UF2)
 *   KEY_STORE_BOOT_ID_BASE        boot_id record (0 at provisioning, then
 *                                 incremented on every boot by SL1 S2)
 *
 * The PSK record is created only by `scripts/provision.py image` (out-of-band
 * via BOOTSEL/UF2). Firmware never writes the provisioning sector; it only
 * reads and validates it. No key material is ever printed or logged.
 *
 * Record format (little-endian, packed; CRC32/ISO-HDLC over all preceding
 * record bytes):
 *
 *   key_store_record_t (104 bytes):
 *     [0..7]    magic "OBSPROV1"
 *     [8]       version = 1
 *     [9]       num_keys (1..2; keys[0] primary, keys[1] secondary during
 *               rotation)
 *     [10..11]  reserved, must be 0
 *     [12..27]  sat_id ASCII, NUL-padded (1..15 chars)
 *     [28..99]  keys[2]: each { key_id (1), reserved[3] (0), psk[32] } (36 B)
 *     [100..103] crc32
 *
 *   key_store_boot_id_record_t (32 bytes):
 *     [0..7]    magic "OBBSID01"
 *     [8..11]   boot_id (uint32 LE)
 *     [12..27]  reserved, must be 0
 *     [28..31]  crc32
 *
 * Spec ref: docs/security/PROVISIONING_V1.md, SECURE_LINK_V1.md §6.
 */

#ifndef KEY_STORE_H
#define KEY_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define KEY_STORE_RECORD_MAGIC "OBSPROV1"
#define KEY_STORE_BOOT_ID_MAGIC "OBBSID01"
#define KEY_STORE_RECORD_VERSION 1u
#define KEY_STORE_MAX_KEYS 2u
#define KEY_STORE_PSK_SIZE 32u
#define KEY_STORE_SAT_ID_FIELD_SIZE 16u
#define KEY_STORE_SAT_ID_MAX (KEY_STORE_SAT_ID_FIELD_SIZE - 1u)
#define KEY_STORE_KEY_ID_MIN 1u
#define KEY_STORE_KEY_ID_MAX 255u

  typedef struct __attribute__((packed))
  {
    uint8_t key_id;
    uint8_t reserved[3];
    uint8_t psk[KEY_STORE_PSK_SIZE];
  } key_store_key_entry_t;

  typedef struct __attribute__((packed))
  {
    uint8_t magic[8];
    uint8_t version;
    uint8_t num_keys;
    uint8_t reserved[2];
    char sat_id[KEY_STORE_SAT_ID_FIELD_SIZE];
    key_store_key_entry_t keys[KEY_STORE_MAX_KEYS];
    uint32_t crc32;
  } key_store_record_t;

  typedef struct __attribute__((packed))
  {
    uint8_t magic[8];
    uint32_t boot_id;
    uint8_t reserved[16];
    uint32_t crc32;
  } key_store_boot_id_record_t;

  _Static_assert(sizeof(key_store_key_entry_t) == 36u, "key entry size mismatch");
  _Static_assert(sizeof(key_store_record_t) == 104u, "key record size mismatch");
  _Static_assert(sizeof(key_store_boot_id_record_t) == 32u, "boot_id record size mismatch");

  /** Decoded key store contents (caller must zeroize when done). */
  typedef struct
  {
    char sat_id[KEY_STORE_SAT_ID_FIELD_SIZE]; /**< NUL-terminated ASCII */
    uint8_t num_keys;                         /**< 1..KEY_STORE_MAX_KEYS */
    key_store_key_entry_t keys[KEY_STORE_MAX_KEYS];
  } key_store_data_t;

  typedef enum
  {
    KEY_STORE_OK = 0,
    KEY_STORE_ERR_INVALID_ARG = -1,
    KEY_STORE_ERR_NOT_PROVISIONED = -2,
    KEY_STORE_ERR_CORRUPT = -3,
    KEY_STORE_ERR_UNSUPPORTED = -4,
    KEY_STORE_ERR_STORAGE = -5
  } key_store_status_t;

  /**
   * @brief Encode a provisioning record into a 4 KB sector image.
   *
   * The sector is filled with 0xFF (erased flash) and the 104-byte record is
   * written at offset 0. Input validation rejects empty/oversized/non-
   * printable sat_id, num_keys outside 1..2, key_id 0, duplicate key ids,
   * degenerate PSK (all bytes equal) and non-zero reserved/unused entries.
   *
   * @param data        Key store contents to encode.
   * @param sector      Output buffer.
   * @param sector_len  Buffer size (must be at least KEY_STORE_SECTOR_SIZE).
   * @return Size of the record written (104), or 0 on invalid input.
   */
  size_t key_store_record_encode(const key_store_data_t *data, uint8_t *sector, size_t sector_len);

  /**
   * @brief Decode and validate a provisioning record from flash data.
   *
   * @return KEY_STORE_OK, NOT_PROVISIONED (erased sector), UNSUPPORTED
   *         (unknown version), CORRUPT (bad magic/CRC/fields) or INVALID_ARG.
   *         On error @p out is zeroized.
   */
  key_store_status_t key_store_record_decode(const uint8_t *sector, size_t sector_len,
                                             key_store_data_t *out);

  /**
   * @brief Encode a boot_id record into a 4 KB sector image.
   * @return Size of the record written (32), or 0 on invalid arguments.
   */
  size_t key_store_boot_id_record_encode(uint32_t boot_id, uint8_t *sector, size_t sector_len);

  /**
   * @brief Decode and validate a boot_id record.
   * @return KEY_STORE_OK, NOT_PROVISIONED, CORRUPT or INVALID_ARG.
   */
  key_store_status_t key_store_boot_id_record_decode(const uint8_t *sector, size_t sector_len,
                                                     uint32_t *boot_id_out);

  /**
   * @brief Load and validate the provisioned SL1 keys from flash.
   *
   * Reads KEY_STORE_PROVISIONING_BASE and validates magic/version/CRC/fields.
   * Never logs key material. The caller owns @p out and must zeroize it with
   * key_store_zeroize().
   */
  key_store_status_t key_store_load(key_store_data_t *out);

  /**
   * @brief Read the persisted boot_id without modifying storage.
   */
  key_store_status_t key_store_boot_id_peek(uint32_t *boot_id_out);

  /**
   * @brief Increment and persist the boot_id record (fail closed).
   *
   * Reads the current record, increments by 1, erases/programs the boot_id
   * sector and verifies read-back. Fails with STORAGE if the record cannot be
   * persisted/verified; callers must then refuse to transmit or accept SL1
   * traffic. Refuses to wrap past UINT32_MAX.
   */
  key_store_status_t key_store_boot_id_increment(uint32_t *new_boot_id_out);

  /**
   * @brief Best-effort volatile wipe of sensitive buffers.
   */
  void key_store_zeroize(void *buf, size_t len);

#ifndef PICO_BUILD
  /* Host-build/test helpers (not compiled into the Pico firmware). */
  void key_store_host_reset(void);
  bool key_store_host_stage_sector(uint32_t flash_addr, const uint8_t *sector);
#endif

#ifdef __cplusplus
}
#endif

#endif /* KEY_STORE_H */
