/**
 * @file test_key_store.c
 * @brief Unit tests for SL1 provisioning record and boot_id store (S1b #94).
 *
 * Compiled with key_store.c + key_store_backend_host.c + crc32.c on host.
 */

#include "key_store.h"

#include "crc32.h"
#include "internal_flash_layout.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int g_failures = 0;

#define CHECK(cond, msg)                                            \
  do                                                              \
  {                                                               \
    if (!(cond))                                                  \
    {                                                             \
      printf("  FAIL [%s:%d] %s\n", __func__, __LINE__, msg);     \
      g_failures++;                                               \
    }                                                             \
  } while (0)

static const char *k_expected_prov_record_hex =
    "4f425350524f5631010100006f62632d30310000000000000000000001000000"
    "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "00000000e6cf93b2";
static const char *k_expected_boot_record_hex =
    "4f424253494430310000000000000000000000000000000000000000aae7a98e";

static void make_sample(key_store_data_t *d)
{
  memset(d, 0, sizeof(*d));
  strcpy(d->sat_id, "obc-01");
  d->num_keys = 1;
  d->keys[0].key_id = 1;
  for (size_t i = 0; i < KEY_STORE_PSK_SIZE; i++)
  {
    d->keys[0].psk[i] = (uint8_t)i;
  }
}

static uint8_t hex_nibble(char c)
{
  if ((c >= '0') && (c <= '9'))
  {
    return (uint8_t)(c - '0');
  }
  if ((c >= 'a') && (c <= 'f'))
  {
    return (uint8_t)(c - 'a' + 10);
  }
  return (uint8_t)(c - 'A' + 10);
}

static void hex_to_bytes(const char *hex, uint8_t *out, size_t out_len)
{
  for (size_t i = 0; i < out_len; i++)
  {
    out[i] = (uint8_t)((hex_nibble(hex[i * 2]) << 4) | hex_nibble(hex[i * 2 + 1]));
  }
}

static void fix_record_crc(key_store_record_t *rec)
{
  rec->crc32 = crc32_compute(rec, offsetof(key_store_record_t, crc32));
}

static void test_record_matches_shared_vector(void)
{
  key_store_data_t data;
  make_sample(&data);
  uint8_t sector[KEY_STORE_SECTOR_SIZE];
  size_t n = key_store_record_encode(&data, sector, sizeof(sector));
  CHECK(n == sizeof(key_store_record_t), "encoded size is 104");

  uint8_t expected[KEY_STORE_SECTOR_SIZE];
  memset(expected, 0xFF, sizeof(expected));
  hex_to_bytes(k_expected_prov_record_hex, expected, sizeof(key_store_record_t));
  CHECK(memcmp(sector, expected, sizeof(sector)) == 0,
        "provisioning record matches docs/protocol/test-vectors/provisioning_v1.json");

  uint8_t boot_sector[KEY_STORE_SECTOR_SIZE];
  size_t bn = key_store_boot_id_record_encode(0, boot_sector, sizeof(boot_sector));
  CHECK(bn == sizeof(key_store_boot_id_record_t), "boot_id record size is 32");
  memset(expected, 0xFF, sizeof(expected));
  hex_to_bytes(k_expected_boot_record_hex, expected, sizeof(key_store_boot_id_record_t));
  CHECK(memcmp(boot_sector, expected, sizeof(boot_sector)) == 0,
        "boot_id record matches shared test vector");
}

static void test_record_roundtrip_and_load(void)
{
  key_store_data_t data;
  make_sample(&data);
  data.num_keys = 2;
  data.keys[1].key_id = 200;
  for (size_t i = 0; i < KEY_STORE_PSK_SIZE; i++)
  {
    data.keys[1].psk[i] = (uint8_t)(0xF0u - (uint8_t)i);
  }

  uint8_t sector[KEY_STORE_SECTOR_SIZE];
  size_t n = key_store_record_encode(&data, sector, sizeof(sector));
  CHECK(n == sizeof(key_store_record_t), "2-key encode ok");
  CHECK(sector[sizeof(key_store_record_t)] == 0xFFu, "sector padded with 0xFF");

  key_store_data_t decoded;
  key_store_status_t st = key_store_record_decode(sector, sizeof(sector), &decoded);
  CHECK(st == KEY_STORE_OK, "decode ok");
  CHECK(strcmp(decoded.sat_id, "obc-01") == 0, "sat_id roundtrip");
  CHECK(decoded.num_keys == 2, "num_keys roundtrip");
  CHECK(decoded.keys[0].key_id == 1 && decoded.keys[1].key_id == 200, "key ids roundtrip");
  CHECK(memcmp(decoded.keys[0].psk, data.keys[0].psk, KEY_STORE_PSK_SIZE) == 0, "psk[0]");
  CHECK(memcmp(decoded.keys[1].psk, data.keys[1].psk, KEY_STORE_PSK_SIZE) == 0, "psk[1]");

  key_store_host_reset();
  key_store_data_t loaded;
  CHECK(key_store_load(&loaded) == KEY_STORE_ERR_NOT_PROVISIONED, "blank flash not provisioned");

  CHECK(key_store_host_stage_sector(KEY_STORE_PROVISIONING_BASE, sector), "stage sector");
  st = key_store_load(&loaded);
  CHECK(st == KEY_STORE_OK, "load ok after staging");
  CHECK(strcmp(loaded.sat_id, "obc-01") == 0, "loaded sat_id");
  CHECK(loaded.num_keys == 2 && loaded.keys[1].key_id == 200, "loaded keys");
  CHECK(memcmp(loaded.keys[0].psk, data.keys[0].psk, KEY_STORE_PSK_SIZE) == 0, "loaded psk");

  key_store_zeroize(&loaded, sizeof(loaded));
  const uint8_t *p = (const uint8_t *)&loaded;
  bool all_zero = true;
  for (size_t i = 0; i < sizeof(loaded); i++)
  {
    if (p[i] != 0u)
    {
      all_zero = false;
      break;
    }
  }
  CHECK(all_zero, "key_store_zeroize clears buffer");
}

static void test_encode_rejects_invalid_input(void)
{
  key_store_data_t good;
  make_sample(&good);
  uint8_t sector[KEY_STORE_SECTOR_SIZE];

  CHECK(key_store_record_encode(NULL, sector, sizeof(sector)) == 0, "NULL data rejected");
  CHECK(key_store_record_encode(&good, NULL, sizeof(sector)) == 0, "NULL buffer rejected");
  CHECK(key_store_record_encode(&good, sector, 64) == 0, "short buffer rejected");

  key_store_data_t d = good;
  d.num_keys = 0;
  CHECK(key_store_record_encode(&d, sector, sizeof(sector)) == 0, "num_keys 0 rejected");
  d = good;
  d.num_keys = 3;
  CHECK(key_store_record_encode(&d, sector, sizeof(sector)) == 0, "num_keys 3 rejected");

  d = good;
  d.sat_id[0] = '\0';
  CHECK(key_store_record_encode(&d, sector, sizeof(sector)) == 0, "empty sat_id rejected");
  d = good;
  memset(d.sat_id, 'A', KEY_STORE_SAT_ID_FIELD_SIZE);
  CHECK(key_store_record_encode(&d, sector, sizeof(sector)) == 0, "unterminated sat_id rejected");
  d = good;
  d.sat_id[0] = 0x01;
  CHECK(key_store_record_encode(&d, sector, sizeof(sector)) == 0, "non-printable sat_id rejected");

  d = good;
  d.keys[0].key_id = 0;
  CHECK(key_store_record_encode(&d, sector, sizeof(sector)) == 0, "key_id 0 rejected");

  d = good;
  d.num_keys = 2;
  d.keys[1] = d.keys[0];
  CHECK(key_store_record_encode(&d, sector, sizeof(sector)) == 0, "duplicate key_id rejected");

  d = good;
  memset(d.keys[0].psk, 0x00, KEY_STORE_PSK_SIZE);
  CHECK(key_store_record_encode(&d, sector, sizeof(sector)) == 0, "all-zero psk rejected");
  d = good;
  memset(d.keys[0].psk, 0xFF, KEY_STORE_PSK_SIZE);
  CHECK(key_store_record_encode(&d, sector, sizeof(sector)) == 0, "all-FF psk rejected");
  d = good;
  memset(d.keys[0].psk, 0xAA, KEY_STORE_PSK_SIZE);
  CHECK(key_store_record_encode(&d, sector, sizeof(sector)) == 0, "constant psk rejected");

  d = good;
  d.keys[0].reserved[0] = 1;
  CHECK(key_store_record_encode(&d, sector, sizeof(sector)) == 0, "entry reserved rejected");
  d = good;
  d.keys[1].key_id = 2; /* unused slot must be zero */
  CHECK(key_store_record_encode(&d, sector, sizeof(sector)) == 0, "unused key slot rejected");
}

static key_store_record_t encode_valid_record(void)
{
  key_store_data_t data;
  make_sample(&data);
  uint8_t sector[KEY_STORE_SECTOR_SIZE];
  CHECK(key_store_record_encode(&data, sector, sizeof(sector)) == sizeof(key_store_record_t),
        "encode valid record");
  key_store_record_t rec;
  memcpy(&rec, sector, sizeof(rec));
  return rec;
}

static void test_decode_rejects_corruption(void)
{
  uint8_t sector[KEY_STORE_SECTOR_SIZE];
  key_store_data_t out;

  /* Erased flash */
  memset(sector, 0xFF, sizeof(sector));
  CHECK(key_store_record_decode(sector, sizeof(sector), &out) == KEY_STORE_ERR_NOT_PROVISIONED,
        "erased sector -> NOT_PROVISIONED");

  /* Bad magic */
  key_store_record_t rec = encode_valid_record();
  rec.magic[7] = 'X';
  fix_record_crc(&rec);
  memset(sector, 0xFF, sizeof(sector));
  memcpy(sector, &rec, sizeof(rec));
  CHECK(key_store_record_decode(sector, sizeof(sector), &out) == KEY_STORE_ERR_CORRUPT,
        "bad magic rejected");

  /* CRC mismatch */
  rec = encode_valid_record();
  rec.crc32 ^= 0x1u;
  memset(sector, 0xFF, sizeof(sector));
  memcpy(sector, &rec, sizeof(rec));
  CHECK(key_store_record_decode(sector, sizeof(sector), &out) == KEY_STORE_ERR_CORRUPT,
        "bad CRC rejected");

  /* Unsupported version with valid CRC */
  rec = encode_valid_record();
  rec.version = 2;
  fix_record_crc(&rec);
  memset(sector, 0xFF, sizeof(sector));
  memcpy(sector, &rec, sizeof(rec));
  CHECK(key_store_record_decode(sector, sizeof(sector), &out) == KEY_STORE_ERR_UNSUPPORTED,
        "unknown version -> UNSUPPORTED");

  /* Reserved bytes non-zero with valid CRC */
  rec = encode_valid_record();
  rec.reserved[0] = 1;
  fix_record_crc(&rec);
  memset(sector, 0xFF, sizeof(sector));
  memcpy(sector, &rec, sizeof(rec));
  CHECK(key_store_record_decode(sector, sizeof(sector), &out) == KEY_STORE_ERR_CORRUPT,
        "nonzero record reserved rejected");

  /* Degenerate PSK with valid CRC */
  rec = encode_valid_record();
  memset(rec.keys[0].psk, 0, KEY_STORE_PSK_SIZE);
  fix_record_crc(&rec);
  memset(sector, 0xFF, sizeof(sector));
  memcpy(sector, &rec, sizeof(rec));
  CHECK(key_store_record_decode(sector, sizeof(sector), &out) == KEY_STORE_ERR_CORRUPT,
        "degenerate PSK in record rejected");

  /* Unused key slot non-zero with valid CRC */
  rec = encode_valid_record();
  rec.keys[1].key_id = 7;
  fix_record_crc(&rec);
  memset(sector, 0xFF, sizeof(sector));
  memcpy(sector, &rec, sizeof(rec));
  CHECK(key_store_record_decode(sector, sizeof(sector), &out) == KEY_STORE_ERR_CORRUPT,
        "unused key slot in record rejected");

  /* API argument checks */
  CHECK(key_store_record_decode(NULL, 4096, &out) == KEY_STORE_ERR_INVALID_ARG, "null sector");
  CHECK(key_store_record_decode(sector, 4096, NULL) == KEY_STORE_ERR_INVALID_ARG, "null out");
  CHECK(key_store_record_decode(sector, 10, &out) == KEY_STORE_ERR_INVALID_ARG, "short sector");
}

static void test_boot_id_store(void)
{
  key_store_host_reset();

  uint32_t value = 0xDEADBEEFu;
  CHECK(key_store_boot_id_peek(&value) == KEY_STORE_ERR_NOT_PROVISIONED,
        "blank boot_id -> NOT_PROVISIONED");
  value = 0xDEADBEEFu;
  CHECK(key_store_boot_id_increment(&value) == KEY_STORE_ERR_NOT_PROVISIONED,
        "increment without provisioned record fails closed (NOT_PROVISIONED)");

  /* Provisioned boot_id record starts at 0 */
  uint8_t sector[KEY_STORE_SECTOR_SIZE];
  CHECK(key_store_boot_id_record_encode(0, sector, sizeof(sector)) ==
            sizeof(key_store_boot_id_record_t),
        "encode boot_id 0");
  CHECK(key_store_host_stage_sector(KEY_STORE_BOOT_ID_BASE, sector), "stage boot sector");

  value = 99;
  CHECK(key_store_boot_id_peek(&value) == KEY_STORE_OK && value == 0, "peek 0");

  uint32_t next = 0;
  CHECK(key_store_boot_id_increment(&next) == KEY_STORE_OK && next == 1, "increment to 1");
  CHECK(key_store_boot_id_peek(&value) == KEY_STORE_OK && value == 1, "peek 1 after increment");
  CHECK(key_store_boot_id_increment(&next) == KEY_STORE_OK && next == 2, "increment to 2");
  CHECK(key_store_boot_id_peek(&value) == KEY_STORE_OK && value == 2, "peek 2");

  /* Refuse wraparound at UINT32_MAX */
  CHECK(key_store_boot_id_record_encode(UINT32_MAX, sector, sizeof(sector)) != 0,
        "encode max boot_id");
  CHECK(key_store_host_stage_sector(KEY_STORE_BOOT_ID_BASE, sector), "stage max boot sector");
  CHECK(key_store_boot_id_increment(&next) == KEY_STORE_ERR_STORAGE, "max boot_id rejects increment");

  /* Corrupt record fails closed */
  CHECK(key_store_boot_id_record_encode(5, sector, sizeof(sector)) != 0, "encode 5");
  sector[8] ^= 0x01u;
  CHECK(key_store_host_stage_sector(KEY_STORE_BOOT_ID_BASE, sector), "stage corrupt boot sector");
  CHECK(key_store_boot_id_peek(&value) == KEY_STORE_ERR_CORRUPT, "corrupt boot_id rejected");
  CHECK(key_store_boot_id_increment(&next) == KEY_STORE_ERR_CORRUPT,
        "increment corrupt boot_id fails closed");

  /* Null args */
  CHECK(key_store_boot_id_peek(NULL) == KEY_STORE_ERR_INVALID_ARG, "peek NULL");
  CHECK(key_store_boot_id_increment(NULL) == KEY_STORE_ERR_INVALID_ARG, "increment NULL");
}

int main(void)
{
  printf("=== Key Store Tests ===\n");
  test_record_matches_shared_vector();
  test_record_roundtrip_and_load();
  test_encode_rejects_invalid_input();
  test_decode_rejects_corruption();
  test_boot_id_store();
  printf("=== Results: %d failures ===\n", g_failures);
  return g_failures > 0 ? 1 : 0;
}
