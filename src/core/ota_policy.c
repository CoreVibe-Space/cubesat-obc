/**
 * @file ota_policy.c
 * @brief Shared signed-image acceptance policy for bootloader and tests.
 */

#include "ota_policy.h"

#include <string.h>

ota_policy_status_t ota_policy_check_image(const uint8_t *image, uint32_t image_size,
                                           uint32_t max_image_size, uint16_t min_rollback,
                                           ota_image_info_t *info)
{
  if ((image == NULL) || (info == NULL) || (image_size == 0u) || (image_size > max_image_size))
  {
    return OTA_POLICY_ERR_INVALID_SIZE;
  }

  uint8_t trusted_fp[OTA_KEY_FINGERPRINT_SIZE];
  const ota_key_status_t kst = ota_key_load(trusted_fp);
  if (kst != OTA_KEY_OK)
  {
    return OTA_POLICY_ERR_KEY_UNAVAILABLE;
  }

  ota_image_info_t parsed;
  const ota_verify_status_t vst = ota_verify_image(image, image_size, trusted_fp, &parsed);
  if (vst != OTA_VERIFY_OK)
  {
    return OTA_POLICY_ERR_VERIFY;
  }

  if (parsed.rollback < min_rollback)
  {
    return OTA_POLICY_ERR_ROLLBACK;
  }

  (void)memcpy(info, &parsed, sizeof(*info));
  return OTA_POLICY_OK;
}
