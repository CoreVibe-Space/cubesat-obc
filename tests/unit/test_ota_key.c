/**
 * @file test_ota_key.c
 * @brief Host tests for the OTA signing-key fingerprint provisioning record.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "crc32.h"
#include "internal_flash_layout.h"
#include "ota_key.h"

static int g_failures = 0;

#define CHECK(cond, msg)                                          \
  do {                                                            \
    if (!(cond)) {                                                \
      printf("  FAIL [%s:%d] %s\n", __func__, __LINE__, msg);     \
      g_failures++;                                               \
    }                                                             \
  } while (0)

static void fill_fp(uint8_t fp[OTA_KEY_FINGERPRINT_SIZE], uint8_t seed)
{
  for (uint32_t i = 0; i < OTA_KEY_FINGERPRINT_SIZE; i++)
  {
    fp[i] = (uint8_t)(seed + i);
  }
}

static void test_record_roundtrip(void)
{
  uint8_t fp[OTA_KEY_FINGERPRINT_SIZE];
  fill_fp(fp, 0x10);
  uint8_t sector[OTA_KEY_SECTOR_SIZE];
  memset(sector, 0xAA, sizeof(sector));

  const size_t n = ota_key_record_encode(fp, sector, sizeof(sector));
  CHECK(n == sizeof(ota_key_record_t), "encode returns record size");
  CHECK(sector[0] == 'O' && sector[7] == 'Y', "magic written");
  CHECK(sector[sizeof(ota_key_record_t)] == 0xFF, "rest of sector is 0xFF");

  uint8_t out[OTA_KEY_FINGERPRINT_SIZE];
  memset(out, 0, sizeof(out));
  CHECK(ota_key_record_decode(sector, sizeof(sector), out) == OTA_KEY_OK, "decode OK");
  CHECK(memcmp(out, fp, sizeof(fp)) == 0, "fingerprint roundtrip");
}

static void test_encode_rejects_bad_input(void)
{
  uint8_t fp[OTA_KEY_FINGERPRINT_SIZE];
  fill_fp(fp, 0x01);
  uint8_t sector[OTA_KEY_SECTOR_SIZE];

  CHECK(ota_key_record_encode(NULL, sector, sizeof(sector)) == 0, "null fingerprint rejected");
  CHECK(ota_key_record_encode(fp, NULL, sizeof(sector)) == 0, "null sector rejected");
  CHECK(ota_key_record_encode(fp, sector, 16) == 0, "short sector rejected");

  memset(fp, 0x00, sizeof(fp));
  CHECK(ota_key_record_encode(fp, sector, sizeof(sector)) == 0, "all-zero fp rejected");
  memset(fp, 0xFF, sizeof(fp));
  CHECK(ota_key_record_encode(fp, sector, sizeof(sector)) == 0, "all-FF fp rejected");
}

static void test_decode_rejects_corrupt(void)
{
  uint8_t fp[OTA_KEY_FINGERPRINT_SIZE];
  fill_fp(fp, 0x42);
  uint8_t sector[OTA_KEY_SECTOR_SIZE];
  CHECK(ota_key_record_encode(fp, sector, sizeof(sector)) != 0, "encode ok");

  uint8_t out[OTA_KEY_FINGERPRINT_SIZE];

  /* Erased sector => NOT_PROVISIONED. */
  uint8_t erased[OTA_KEY_SECTOR_SIZE];
  memset(erased, 0xFF, sizeof(erased));
  CHECK(ota_key_record_decode(erased, sizeof(erased), out) == OTA_KEY_ERR_NOT_PROVISIONED,
        "erased sector is not provisioned");

  /* CRC tamper. */
  uint8_t bad[OTA_KEY_SECTOR_SIZE];
  memcpy(bad, sector, sizeof(bad));
  bad[sizeof(ota_key_record_t) - 1u] ^= 0x01u;
  CHECK(ota_key_record_decode(bad, sizeof(bad), out) == OTA_KEY_ERR_CORRUPT,
        "CRC mismatch rejected");

  /* Fingerprint tamper (recomputed CRC not possible here): bad magic. */
  memcpy(bad, sector, sizeof(bad));
  bad[0] = 'X';
  CHECK(ota_key_record_decode(bad, sizeof(bad), out) == OTA_KEY_ERR_CORRUPT,
        "bad magic rejected");

  /* Unsupported version with valid CRC. */
  memcpy(bad, sector, sizeof(bad));
  bad[8] = 2;
  {
    const uint32_t crc = crc32_compute(bad, sizeof(ota_key_record_t) - 4u);
    bad[sizeof(ota_key_record_t) - 4u] = (uint8_t)(crc & 0xffu);
    bad[sizeof(ota_key_record_t) - 3u] = (uint8_t)((crc >> 8) & 0xffu);
    bad[sizeof(ota_key_record_t) - 2u] = (uint8_t)((crc >> 16) & 0xffu);
    bad[sizeof(ota_key_record_t) - 1u] = (uint8_t)((crc >> 24) & 0xffu);
  }
  CHECK(ota_key_record_decode(bad, sizeof(bad), out) == OTA_KEY_ERR_UNSUPPORTED,
        "unsupported version rejected");

  /* Non-zero reserved bytes with valid CRC. */
  memcpy(bad, sector, sizeof(bad));
  bad[9] = 1;
  {
    const uint32_t crc = crc32_compute(bad, sizeof(ota_key_record_t) - 4u);
    bad[sizeof(ota_key_record_t) - 4u] = (uint8_t)(crc & 0xffu);
    bad[sizeof(ota_key_record_t) - 3u] = (uint8_t)((crc >> 8) & 0xffu);
    bad[sizeof(ota_key_record_t) - 2u] = (uint8_t)((crc >> 16) & 0xffu);
    bad[sizeof(ota_key_record_t) - 1u] = (uint8_t)((crc >> 24) & 0xffu);
  }
  CHECK(ota_key_record_decode(bad, sizeof(bad), out) == OTA_KEY_ERR_CORRUPT,
        "non-zero reserved rejected");
}

static void test_load_host(void)
{
  uint8_t fp[OTA_KEY_FINGERPRINT_SIZE];
  fill_fp(fp, 0x77);
  uint8_t out[OTA_KEY_FINGERPRINT_SIZE];

  ota_key_host_reset();
  CHECK(ota_key_load(out) == OTA_KEY_ERR_NOT_PROVISIONED, "unprovisioned load fails closed");

  uint8_t sector[OTA_KEY_SECTOR_SIZE];
  CHECK(ota_key_record_encode(fp, sector, sizeof(sector)) == sizeof(ota_key_record_t),
        "encode for staging");
  CHECK(ota_key_host_stage_sector(sector), "stage sector");

  CHECK(ota_key_load(out) == OTA_KEY_OK, "provisioned load OK");
  CHECK(memcmp(out, fp, sizeof(fp)) == 0, "loaded fingerprint matches");

  sector[10] ^= 0x01u;
  CHECK(ota_key_host_stage_sector(sector), "stage corrupt sector");
  CHECK(ota_key_load(out) == OTA_KEY_ERR_CORRUPT, "corrupt sector fails closed");
}

int main(void)
{
  printf("=== OTA key provisioning tests ===\n\n");
  test_record_roundtrip();
  test_encode_rejects_bad_input();
  test_decode_rejects_corrupt();
  test_load_host();

  printf("\n=== Results: %d failures ===\n", g_failures);
  return g_failures > 0 ? 1 : 0;
}
