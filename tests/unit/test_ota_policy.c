/**
 * @file test_ota_policy.c
 * @brief Host tests for the bootloader/shared signed-image acceptance policy.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ota_key.h"
#include "ota_policy.h"

#define OTA_FIXTURES OTA_FIXTURE_DIR

static int g_failures = 0;

#define CHECK(cond, msg)                                          \
  do {                                                            \
    if (!(cond)) {                                                \
      printf("  FAIL [%s:%d] %s\n", __func__, __LINE__, msg);     \
      g_failures++;                                               \
    }                                                             \
  } while (0)

static const uint8_t KEY1_FP[OTA_KEY_FINGERPRINT_SIZE] = {
    0x3a, 0x46, 0xf3, 0x15, 0x69, 0xfa, 0x52, 0xd5, 0x33, 0x8b, 0xc7,
    0x70, 0xb5, 0x63, 0x14, 0x44, 0xba, 0xe7, 0x1b, 0xd1, 0x74, 0x4d,
    0xfa, 0xa8, 0x0e, 0xa5, 0x97, 0x0d, 0x04, 0x14, 0xaf, 0xe7};
static const uint8_t KEY2_FP[OTA_KEY_FINGERPRINT_SIZE] = {
    0xf8, 0x1c, 0xc9, 0xfe, 0x3f, 0x74, 0x6a, 0x92, 0x52, 0x11, 0x35,
    0x6e, 0x82, 0x7b, 0x24, 0x2a, 0xbe, 0x65, 0xe9, 0xa2, 0x5d, 0x15,
    0x57, 0xcd, 0xce, 0xd9, 0x4e, 0x74, 0xd2, 0x4c, 0x76, 0x66};

#define MAX_SLOT_IMAGE 0x00080000u

static uint8_t *load_fixture(const char *name, uint32_t *size_out)
{
  char path[512];
  snprintf(path, sizeof(path), "%s/%s", OTA_FIXTURES, name);
  FILE *f = fopen(path, "rb");
  if (f == NULL)
  {
    printf("  cannot open fixture %s\n", path);
    g_failures++;
    return NULL;
  }
  fseek(f, 0, SEEK_END);
  long len = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (len <= 0)
  {
    fclose(f);
    g_failures++;
    return NULL;
  }
  uint8_t *buf = (uint8_t *)malloc((size_t)len);
  if (buf == NULL || fread(buf, 1, (size_t)len, f) != (size_t)len)
  {
    free(buf);
    fclose(f);
    g_failures++;
    return NULL;
  }
  fclose(f);
  *size_out = (uint32_t)len;
  return buf;
}

static void stage_key(const uint8_t fp[OTA_KEY_FINGERPRINT_SIZE])
{
  uint8_t sector[OTA_KEY_SECTOR_SIZE];
  CHECK(ota_key_record_encode(fp, sector, sizeof(sector)) == sizeof(ota_key_record_t),
        "encode key record");
  CHECK(ota_key_host_stage_sector(sector), "stage key record");
}

static void test_accepts_valid_image(void)
{
  printf("[%s]\n", __func__);
  ota_key_host_reset();
  stage_key(KEY1_FP);
  uint32_t size = 0;
  uint8_t *img = load_fixture("valid_r7.bin", &size);
  if (img == NULL)
    return;

  ota_image_info_t info;
  memset(&info, 0, sizeof(info));
  CHECK(ota_policy_check_image(img, size, MAX_SLOT_IMAGE, 0u, &info) == OTA_POLICY_OK,
        "valid signed image accepted");
  CHECK(info.rollback == 7u && info.major == 2u && info.minor == 3u, "metadata returned");
  CHECK(ota_policy_check_image(img, size, MAX_SLOT_IMAGE, 7u, &info) == OTA_POLICY_OK,
        "equal rollback version accepted");
  free(img);
}

static void test_rejects_unsigned_and_tampered(void)
{
  printf("[%s]\n", __func__);
  ota_key_host_reset();
  stage_key(KEY1_FP);
  ota_image_info_t info;

  uint32_t size = 0;
  uint8_t *unsigned_img = load_fixture("payload.bin", &size);
  if (unsigned_img == NULL)
    return;
  CHECK(ota_policy_check_image(unsigned_img, size, MAX_SLOT_IMAGE, 0u, &info) ==
            OTA_POLICY_ERR_VERIFY,
        "unsigned image rejected");
  free(unsigned_img);

  uint8_t *tampered = load_fixture("valid_r7.bin", &size);
  if (tampered == NULL)
    return;
  tampered[64] ^= 0x80u;
  CHECK(ota_policy_check_image(tampered, size, MAX_SLOT_IMAGE, 0u, &info) ==
            OTA_POLICY_ERR_VERIFY,
        "tampered image rejected");
  free(tampered);

  uint8_t *no_rb = load_fixture("no_rollback.bin", &size);
  if (no_rb == NULL)
    return;
  CHECK(ota_policy_check_image(no_rb, size, MAX_SLOT_IMAGE, 0u, &info) == OTA_POLICY_ERR_VERIFY,
        "image without rollback version rejected");
  free(no_rb);
}

static void test_rejects_wrong_or_missing_key(void)
{
  printf("[%s]\n", __func__);
  ota_image_info_t info;
  uint32_t size = 0;
  uint8_t *img = load_fixture("valid_r7.bin", &size);
  if (img == NULL)
    return;

  ota_key_host_reset();
  stage_key(KEY2_FP);
  CHECK(ota_policy_check_image(img, size, MAX_SLOT_IMAGE, 0u, &info) == OTA_POLICY_ERR_VERIFY,
        "image rejected when provisioned fingerprint does not match");

  ota_key_host_reset();
  CHECK(ota_policy_check_image(img, size, MAX_SLOT_IMAGE, 0u, &info) ==
            OTA_POLICY_ERR_KEY_UNAVAILABLE,
        "fail closed when no OTA key is provisioned");
  free(img);
}

static void test_rejects_rollback_and_advances_counter(void)
{
  printf("[%s]\n", __func__);
  ota_key_host_reset();
  stage_key(KEY1_FP);
  ota_image_info_t info;

  uint32_t size7 = 0;
  uint8_t *img7 = load_fixture("valid_r7.bin", &size7);
  if (img7 == NULL)
    return;
  CHECK(ota_policy_check_image(img7, size7, MAX_SLOT_IMAGE, 8u, &info) ==
            OTA_POLICY_ERR_ROLLBACK,
        "rollback 7 rejected with counter 8");
  CHECK(ota_policy_check_image(img7, size7, MAX_SLOT_IMAGE, 6u, &info) == OTA_POLICY_OK,
        "rollback 7 accepted with counter 6");
  free(img7);

  uint32_t size9 = 0;
  uint8_t *img9 = load_fixture("valid_r9.bin", &size9);
  if (img9 == NULL)
    return;
  CHECK(ota_policy_check_image(img9, size9, MAX_SLOT_IMAGE, 9u, &info) == OTA_POLICY_OK,
        "rollback 9 accepted with counter 9");
  free(img9);

  CHECK(ota_policy_next_min_rollback(7u, 9u) == 9u, "counter advances upward");
  CHECK(ota_policy_next_min_rollback(9u, 7u) == 9u, "counter never decreases");
  CHECK(ota_policy_next_min_rollback(0u, 0u) == 0u, "zero stays zero");
}

static void test_size_bounds(void)
{
  printf("[%s]\n", __func__);
  ota_key_host_reset();
  stage_key(KEY1_FP);
  ota_image_info_t info;

  uint32_t size = 0;
  uint8_t *img = load_fixture("valid_r7.bin", &size);
  if (img == NULL)
    return;

  CHECK(ota_policy_check_image(NULL, size, MAX_SLOT_IMAGE, 0u, &info) ==
            OTA_POLICY_ERR_INVALID_SIZE,
        "null image rejected");
  CHECK(ota_policy_check_image(img, 0u, MAX_SLOT_IMAGE, 0u, &info) ==
            OTA_POLICY_ERR_INVALID_SIZE,
        "zero size rejected");
  CHECK(ota_policy_check_image(img, MAX_SLOT_IMAGE + 1u, MAX_SLOT_IMAGE, 0u, &info) ==
            OTA_POLICY_ERR_INVALID_SIZE,
        "oversized image rejected");
  CHECK(ota_policy_check_image(img, size, size - 1u, 0u, &info) ==
            OTA_POLICY_ERR_INVALID_SIZE,
        "image larger than slot limit rejected");
  CHECK(ota_policy_check_image(img, size, MAX_SLOT_IMAGE, 0u, NULL) ==
            OTA_POLICY_ERR_INVALID_SIZE,
        "null info rejected");
  free(img);
}

int main(void)
{
  printf("=== OTA policy tests ===\n\n");
  test_accepts_valid_image();
  test_rejects_unsigned_and_tampered();
  test_rejects_wrong_or_missing_key();
  test_rejects_rollback_and_advances_counter();
  test_size_bounds();

  printf("\n=== Results: %d failures ===\n", g_failures);
  return g_failures > 0 ? 1 : 0;
}
