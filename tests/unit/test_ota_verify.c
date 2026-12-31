/**
 * @file test_ota_verify.c
 * @brief Host tests for picotool-compatible OTA image verification.
 *
 * Covers SHA-256 vectors, valid sealed images, unsigned/tampered/wrong-key/
 * missing-rollback rejection, reader-based streaming and malformed blocks.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ota_sha256.h"
#include "ota_verify.h"

#define OTA_FIXTURES OTA_FIXTURE_DIR

static int g_failures = 0;

#define CHECK(cond, msg)                                          \
  do {                                                            \
    if (!(cond)) {                                                \
      printf("  FAIL [%s:%d] %s\n", __func__, __LINE__, msg);     \
      g_failures++;                                               \
    }                                                             \
  } while (0)

static const uint8_t KEY1_FP[OTA_VERIFY_FINGERPRINT_SIZE] = {
    0x3a, 0x46, 0xf3, 0x15, 0x69, 0xfa, 0x52, 0xd5, 0x33, 0x8b, 0xc7,
    0x70, 0xb5, 0x63, 0x14, 0x44, 0xba, 0xe7, 0x1b, 0xd1, 0x74, 0x4d,
    0xfa, 0xa8, 0x0e, 0xa5, 0x97, 0x0d, 0x04, 0x14, 0xaf, 0xe7};

static const uint8_t KEY2_FP[OTA_VERIFY_FINGERPRINT_SIZE] = {
    0xf8, 0x1c, 0xc9, 0xfe, 0x3f, 0x74, 0x6a, 0x92, 0x52, 0x11, 0x35,
    0x6e, 0x82, 0x7b, 0x24, 0x2a, 0xbe, 0x65, 0xe9, 0xa2, 0x5d, 0x15,
    0x57, 0xcd, 0xce, 0xd9, 0x4e, 0x74, 0xd2, 0x4c, 0x76, 0x66};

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

static void test_sha256_vectors(void)
{
  uint8_t digest[OTA_SHA256_DIGEST_SIZE];
  static const uint8_t expected_empty[32] = {
      0xe3, 0xb0, 0xc4, 0x42, 0x98, 0xfc, 0x1c, 0x14, 0x9a, 0xfb, 0xf4,
      0xc8, 0x99, 0x6f, 0xb9, 0x24, 0x27, 0xae, 0x41, 0xe4, 0x64, 0x9b,
      0x93, 0x4c, 0xa4, 0x95, 0x99, 0x1b, 0x78, 0x52, 0xb8, 0x55};
  static const uint8_t expected_abc[32] = {
      0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40,
      0xde, 0x5d, 0xae, 0x22, 0x23, 0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17,
      0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad};
  static const uint8_t expected_long[32] = {
      0x24, 0x8d, 0x6a, 0x61, 0xd2, 0x06, 0x38, 0xb8, 0xe5, 0xc0, 0x26,
      0x93, 0x0c, 0x3e, 0x60, 0x39, 0xa3, 0x3c, 0xe4, 0x59, 0x64, 0xff,
      0x21, 0x67, 0xf6, 0xec, 0xed, 0xd4, 0x19, 0xdb, 0x06, 0xc1};

  ota_sha256_ctx_t ctx;
  ota_sha256_init(&ctx);
  ota_sha256_update(&ctx, (const uint8_t *)"", 0);
  ota_sha256_final(&ctx, digest);
  CHECK(memcmp(digest, expected_empty, 32) == 0, "SHA-256 empty string");

  ota_sha256_init(&ctx);
  ota_sha256_update(&ctx, (const uint8_t *)"a", 1);
  ota_sha256_update(&ctx, (const uint8_t *)"bc", 2);
  ota_sha256_final(&ctx, digest);
  CHECK(memcmp(digest, expected_abc, 32) == 0, "SHA-256 abc (split update)");

  const char *long_msg = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
  ota_sha256_init(&ctx);
  ota_sha256_update(&ctx, (const uint8_t *)long_msg, (uint32_t)strlen(long_msg));
  ota_sha256_final(&ctx, digest);
  CHECK(memcmp(digest, expected_long, 32) == 0, "SHA-256 56-byte NIST vector");

  printf("[%s]\n", __func__);
}

static void test_valid_r7(void)
{
  printf("[%s]\n", __func__);
  uint32_t size = 0;
  uint8_t *img = load_fixture("valid_r7.bin", &size);
  if (img == NULL)
    return;

  ota_image_info_t info;
  memset(&info, 0, sizeof(info));
  const ota_verify_status_t st = ota_verify_image(img, size, KEY1_FP, &info);
  CHECK(st == OTA_VERIFY_OK, "valid image accepted");
  CHECK(info.major == 2u && info.minor == 3u, "version 2.3");
  CHECK(info.rollback == 7u, "rollback version 7");
  CHECK(info.payload_size == 1024u, "payload size 1024");
  CHECK(info.block_size == 248u, "signature block 248 bytes");
  CHECK(memcmp(info.key_fingerprint, KEY1_FP, OTA_VERIFY_FINGERPRINT_SIZE) == 0,
        "fingerprint reported");
  free(img);
}

static void test_valid_r9(void)
{
  printf("[%s]\n", __func__);
  uint32_t size = 0;
  uint8_t *img = load_fixture("valid_r9.bin", &size);
  if (img == NULL)
    return;

  ota_image_info_t info;
  memset(&info, 0, sizeof(info));
  const ota_verify_status_t st = ota_verify_image(img, size, KEY1_FP, &info);
  CHECK(st == OTA_VERIFY_OK, "valid rollback 9 image accepted");
  CHECK(info.minor == 4u && info.rollback == 9u, "version 2.4 rollback 9");
  free(img);
}

static void test_unsigned_rejected(void)
{
  printf("[%s]\n", __func__);
  uint32_t size = 0;
  uint8_t *img = load_fixture("payload.bin", &size);
  if (img == NULL)
    return;

  ota_image_info_t info;
  const ota_verify_status_t st = ota_verify_image(img, size, KEY1_FP, &info);
  CHECK(st == OTA_VERIFY_ERR_BLOCK_FORMAT, "unsigned payload rejected");
  free(img);
}

static void test_wrong_key_rejected(void)
{
  printf("[%s]\n", __func__);
  uint32_t size = 0;
  uint8_t *img = load_fixture("wrongkey_r7.bin", &size);
  if (img == NULL)
    return;

  ota_image_info_t info;
  const ota_verify_status_t st = ota_verify_image(img, size, KEY1_FP, &info);
  CHECK(st == OTA_VERIFY_ERR_FINGERPRINT, "image signed by another key rejected");

  /* Same image is accepted with its own key fingerprint. */
  CHECK(ota_verify_image(img, size, KEY2_FP, &info) == OTA_VERIFY_OK,
        "same image accepted with matching key2 fingerprint");
  free(img);
}

static void test_missing_rollback_rejected(void)
{
  printf("[%s]\n", __func__);
  uint32_t size = 0;
  uint8_t *img = load_fixture("no_rollback.bin", &size);
  if (img == NULL)
    return;

  ota_image_info_t info;
  const ota_verify_status_t st = ota_verify_image(img, size, KEY1_FP, &info);
  CHECK(st == OTA_VERIFY_ERR_NO_ROLLBACK, "image without rollback field rejected");
  free(img);
}

static void test_tampered_payload_rejected(void)
{
  printf("[%s]\n", __func__);
  uint32_t size = 0;
  uint8_t *img = load_fixture("valid_r7.bin", &size);
  if (img == NULL)
    return;

  ota_image_info_t info;
  img[100] ^= 0x01u;
  CHECK(ota_verify_image(img, size, KEY1_FP, &info) == OTA_VERIFY_ERR_HASH_VALUE,
        "tampered payload rejected");
  free(img);
}

static void test_tampered_signature_rejected(void)
{
  printf("[%s]\n", __func__);
  uint32_t size = 0;
  uint8_t *img = load_fixture("valid_r7.bin", &size);
  if (img == NULL)
    return;

  ota_image_info_t info;
  /* Signature item starts at block offset 17*4; pubkey 64 B then sig 64 B. */
  const uint32_t sig_off = 1024u + 17u * 4u + 4u + 64u + 8u;
  img[sig_off] ^= 0x01u;
  CHECK(ota_verify_image(img, size, KEY1_FP, &info) == OTA_VERIFY_ERR_SIGNATURE,
        "tampered signature rejected");
  free(img);
}

static void test_bad_markers_rejected(void)
{
  printf("[%s]\n", __func__);
  uint32_t size = 0;
  uint8_t *img = load_fixture("valid_r7.bin", &size);
  if (img == NULL)
    return;

  ota_image_info_t info;
  /* Corrupt the block end marker. */
  img[size - 1u] ^= 0x01u;
  CHECK(ota_verify_image(img, size, KEY1_FP, &info) == OTA_VERIFY_ERR_BLOCK_FORMAT,
        "bad end marker rejected");
  free(img);

  img = load_fixture("valid_r7.bin", &size);
  if (img == NULL)
    return;
  /* Corrupt the block start marker. */
  img[1024u] ^= 0x01u;
  CHECK(ota_verify_image(img, size, KEY1_FP, &info) == OTA_VERIFY_ERR_BLOCK_FORMAT,
        "bad start marker rejected");
  free(img);

  img = load_fixture("valid_r7.bin", &size);
  if (img == NULL)
    return;
  /* Truncated image (not word aligned / missing block tail). */
  CHECK(ota_verify_image(img, size - 8u, KEY1_FP, &info) == OTA_VERIFY_ERR_BLOCK_FORMAT,
        "truncated image rejected");
  free(img);
}

static void test_bad_arguments_rejected(void)
{
  printf("[%s]\n", __func__);
  uint32_t size = 0;
  uint8_t *img = load_fixture("valid_r7.bin", &size);
  if (img == NULL)
    return;

  ota_image_info_t info;
  uint8_t zero_fp[OTA_VERIFY_FINGERPRINT_SIZE];
  memset(zero_fp, 0, sizeof(zero_fp));
  uint8_t ff_fp[OTA_VERIFY_FINGERPRINT_SIZE];
  memset(ff_fp, 0xFF, sizeof(ff_fp));

  CHECK(ota_verify_image(NULL, size, KEY1_FP, &info) == OTA_VERIFY_ERR_INVALID_ARG,
        "null image rejected");
  CHECK(ota_verify_image(img, size, NULL, &info) == OTA_VERIFY_ERR_INVALID_ARG,
        "null fingerprint rejected");
  CHECK(ota_verify_image(img, size, KEY1_FP, NULL) == OTA_VERIFY_ERR_INVALID_ARG,
        "null info rejected");
  CHECK(ota_verify_image(img, size, zero_fp, &info) == OTA_VERIFY_ERR_INVALID_ARG,
        "all-zero fingerprint rejected");
  CHECK(ota_verify_image(img, size, ff_fp, &info) == OTA_VERIFY_ERR_INVALID_ARG,
        "all-FF fingerprint rejected");
  CHECK(ota_verify_image(img, 0, KEY1_FP, &info) == OTA_VERIFY_ERR_TOO_SMALL,
        "zero size rejected");
  CHECK(ota_verify_image(img, 16u, KEY1_FP, &info) == OTA_VERIFY_ERR_TOO_SMALL,
        "short image rejected");
  free(img);
}

typedef struct
{
  const uint8_t *base;
  uint32_t size;
  uint32_t fail_at; /* 0xFFFFFFFF = never */
  bool fail_pending;
} mem_reader_ctx_t;

static int mem_reader(void *ctx, uint32_t offset, uint8_t *buf, uint32_t len)
{
  mem_reader_ctx_t *c = (mem_reader_ctx_t *)ctx;
  if (c->fail_pending)
  {
    return -1;
  }
  if ((offset > c->size) || (len > c->size - offset))
  {
    return -1;
  }
  if ((c->fail_at != 0xFFFFFFFFu) && (offset <= c->fail_at) &&
      (c->fail_at < offset + len))
  {
    c->fail_pending = true;
    return -1;
  }
  memcpy(buf, c->base + offset, len);
  return 0;
}

static void test_reader_path(void)
{
  printf("[%s]\n", __func__);
  uint32_t size = 0;
  uint8_t *img = load_fixture("valid_r7.bin", &size);
  if (img == NULL)
    return;

  ota_image_info_t info;
  mem_reader_ctx_t ctx = {.base = img, .size = size, .fail_at = 0xFFFFFFFFu};
  CHECK(ota_verify_reader(&ctx, mem_reader, size, KEY1_FP, &info) == OTA_VERIFY_OK,
        "reader path accepts valid image");
  CHECK(info.rollback == 7u, "reader path extracts rollback");

  /* A read failure while hashing the payload yields OTA_VERIFY_ERR_READ. */
  mem_reader_ctx_t fail_ctx = {.base = img, .size = size, .fail_at = 512u};
  CHECK(ota_verify_reader(&fail_ctx, mem_reader, size, KEY1_FP, &info) ==
            OTA_VERIFY_ERR_READ,
        "reader failure propagates");

  CHECK(ota_verify_reader(&ctx, NULL, size, KEY1_FP, &info) == OTA_VERIFY_ERR_INVALID_ARG,
        "null read callback rejected");
  free(img);
}

int main(void)
{
  printf("=== OTA verify tests ===\n\n");
  test_sha256_vectors();
  test_valid_r7();
  test_valid_r9();
  test_unsigned_rejected();
  test_wrong_key_rejected();
  test_missing_rollback_rejected();
  test_tampered_payload_rejected();
  test_tampered_signature_rejected();
  test_bad_markers_rejected();
  test_bad_arguments_rejected();
  test_reader_path();

  printf("\n=== Results: %d failures ===\n", g_failures);
  return g_failures > 0 ? 1 : 0;
}
