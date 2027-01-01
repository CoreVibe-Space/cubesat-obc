/**
 * @file ota_policy.h
 * @brief Shared signed-image acceptance policy for bootloader and tests.
 *
 * Combines the provisioned OTA key fingerprint (ota_key), picotool-compatible
 * image verification (ota_verify) and the monotonic anti-rollback rule used
 * before accepting a flash slot or booting an image.
 */

#ifndef OTA_POLICY_H
#define OTA_POLICY_H

#include "ota_key.h"
#include "ota_verify.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

  typedef enum
  {
    OTA_POLICY_OK = 0,
    OTA_POLICY_ERR_INVALID_SIZE = -1,
    OTA_POLICY_ERR_KEY_UNAVAILABLE = -2,
    OTA_POLICY_ERR_VERIFY = -3,
    OTA_POLICY_ERR_ROLLBACK = -4
  } ota_policy_status_t;

  /**
   * @brief Check a contiguous signed image against key and rollback policy.
   *
   * @param image          Image pointer (flash slot or memory buffer).
   * @param image_size     Exact image size (payload + signature block).
   * @param max_image_size Maximum accepted image size for this slot.
   * @param min_rollback   Persisted anti-rollback counter; images with a
   *                       lower signed rollback version are rejected.
   * @param info           Output image metadata on success.
   * @return OTA_POLICY_OK when signature, metadata and rollback pass.
   */
  ota_policy_status_t ota_policy_check_image(const uint8_t *image, uint32_t image_size,
                                             uint32_t max_image_size, uint16_t min_rollback,
                                             ota_image_info_t *info);

  /**
   * @brief Monotonic anti-rollback update: returns max(current, image_rollback).
   */
  static inline uint16_t ota_policy_next_min_rollback(uint16_t current, uint16_t image_rollback)
  {
    return (image_rollback > current) ? image_rollback : current;
  }

#ifdef __cplusplus
}
#endif

#endif /* OTA_POLICY_H */
