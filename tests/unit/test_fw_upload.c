/* test_fw_upload.c — Unit tests for firmware upload state machine
 *
 * Tests the upload state machine on host build.  W25Q64 hardware paths
 * are inside #ifdef PICO_BUILD so they are NOT exercised here — only
 * state flow, error handling, and parameter validation are tested.
 *
 * T-FWU-01  test_fwu_initial_state    – Initial state is IDLE
 * T-FWU-02  test_fwu_start_basic      – Start → RECEIVING
 * T-FWU-03  test_fwu_chunk_sequence    – Write chunks in correct order
 * T-FWU-04  test_fwu_auto_complete     – Final chunk triggers COMPLETE
 * T-FWU-05  test_fwu_start_busy        – Start rejected when already in progress
 * T-FWU-06  test_fwu_chunk_wrong_seq   – Wrong seq rejected
 * T-FWU-07  test_fwu_chunk_wrong_state – Chunk rejected from IDLE
 * T-FWU-08  test_fwu_chunk_too_large   – Oversized chunk rejected
 * T-FWU-09  test_fwu_verify_wrong_state– Verify rejected from RECEIVING
 * T-FWU-10  test_fwu_verify_ok         – Verify passes from COMPLETE (signed fixture)
 * T-FWU-11  test_fwu_commit_wrong_state– Commit rejected from RECEIVING
 * T-FWU-12  test_fwu_commit_ok         – Commit passes from VERIFIED
 * T-FWU-13  test_fwu_abort             – Abort returns to IDLE
 * T-FWU-14  test_fwu_is_busy           – is_busy reflects RECEIVING state
 * T-FWU-15  test_fwu_get_status        – get_status returns correct info
 * T-FWU-16  test_fwu_invalid_params    – Invalid total_size rejected
 * T-FWU-17  test_fwu_full_cycle        – Full START→CHUNKs→VERIFY→COMMIT→IDLE
 * T-FWU-18  verify rejects unsigned image
 * T-FWU-19  verify rejects tampered image (CRC mismatch and signature failure)
 * T-FWU-20  verify rejects image signed by unknown key
 * T-FWU-21  verify rejects when OTA key not provisioned
 * T-FWU-22  verify rejects rollback below persisted counter; equal allowed
 * T-FWU-23  commit advances persisted anti-rollback counter
 * T-FWU-24  abort before commit leaves state/slot/counter untouched
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* fw_upload public API — compiled as separate translation unit (fw_upload.c linked). */
#include "fw_upload.h"
#include "boot_info.h"
#include "boot_meta.h"
#include "csp/csp_crc32.h"
#include "ota_key.h"

#define OTA_FIXTURES OTA_FIXTURE_DIR

static int g_failures = 0;

#define CHECK(cond, msg)                                            \
  do {                                                              \
    if (!(cond)) {                                                  \
      printf("  FAIL [%s:%d] %s\n", __func__, __LINE__, msg);       \
      g_failures++;                                                 \
    }                                                               \
  } while (0)

static const uint8_t KEY1_FP[OTA_KEY_FINGERPRINT_SIZE] = {
    0x3a, 0x46, 0xf3, 0x15, 0x69, 0xfa, 0x52, 0xd5, 0x33, 0x8b, 0xc7,
    0x70, 0xb5, 0x63, 0x14, 0x44, 0xba, 0xe7, 0x1b, 0xd1, 0x74, 0x4d,
    0xfa, 0xa8, 0x0e, 0xa5, 0x97, 0x0d, 0x04, 0x14, 0xaf, 0xe7};
static const uint8_t KEY2_FP[OTA_KEY_FINGERPRINT_SIZE] = {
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

static uint32_t crc32_of(const uint8_t *data, uint32_t size)
{
  csp_crc32_t ctx;
  csp_crc32_init(&ctx);
  csp_crc32_update(&ctx, data, size);
  return csp_crc32_final(&ctx);
}

static void stage_fingerprint(const uint8_t fp[OTA_KEY_FINGERPRINT_SIZE])
{
  uint8_t sector[OTA_KEY_SECTOR_SIZE];
  CHECK(ota_key_record_encode(fp, sector, sizeof(sector)) == sizeof(ota_key_record_t),
        "stage fingerprint encode");
  CHECK(ota_key_host_stage_sector(sector), "stage fingerprint sector");
}

static void reset_env(void)
{
  fw_upload_abort();
  boot_meta_host_reset();
  ota_key_host_reset();
  stage_fingerprint(KEY1_FP);
}

/* Start + feed a whole image in 256-byte chunks using crc_override (or the
 * image's own CRC when crc_override is 0). */
static int feed_image_crc(const uint8_t *img, uint32_t size, uint8_t slot, uint32_t crc_override)
{
  fw_upload_abort();
  const uint32_t crc = (crc_override != 0u) ? crc_override : crc32_of(img, size);
  int r = fw_upload_start(size, crc, slot);
  if (r != 0)
  {
    return r;
  }
  uint32_t seq = 0u;
  uint32_t off = 0u;
  while (off < size)
  {
    const uint32_t take = ((size - off) > FW_UPLOAD_CHUNK_SIZE) ? FW_UPLOAD_CHUNK_SIZE
                                                                 : (size - off);
    r = fw_upload_write_chunk(seq, img + off, take);
    if (r != 0)
    {
      return r;
    }
    off += take;
    seq++;
  }
  return 0;
}

static int feed_image(const uint8_t *img, uint32_t size, uint8_t slot)
{
  return feed_image_crc(img, size, slot, 0u);
}

/* Helper: check that upload status matches expected values */
static void check_status(uint32_t total, uint32_t crc, uint8_t slot,
                         uint32_t received, uint32_t chunks,
                         fw_upload_state_t state)
{
  fw_upload_status_t st;
  fw_upload_get_status(&st);
  CHECK(st.state        == state,    "State matches");
  CHECK(st.total_size   == total,    "Total size matches");
  CHECK(st.expected_crc == crc,      "Expected CRC matches");
  CHECK(st.received     == received, "Received bytes match");
  CHECK(st.chunk_count  == chunks,   "Chunk count matches");
  CHECK(st.target_slot  == slot,     "Target slot matches");
}

/* ================================================================
 * T-FWU-01: Initial state
 * ================================================================ */
void test_fwu_initial_state(void)
{
  printf("[%s]\n", __func__);
  check_status(0, 0, 0, 0, 0, FW_STATE_IDLE);
  CHECK(!fw_upload_is_busy(), "Not busy in IDLE");
}

/* ================================================================
 * T-FWU-02: Start → RECEIVING
 * ================================================================ */
void test_fwu_start_basic(void)
{
  printf("[%s]\n", __func__);
  fw_upload_abort();  /* Ensure clean state */

  int ret = fw_upload_start(1024, 0x12345678, BOOT_SLOT_A);
  CHECK(ret == 0,         "fw_upload_start returns 0");
  CHECK(fw_upload_is_busy(), "Busy after start");
  check_status(1024, 0x12345678, BOOT_SLOT_A, 0, 0, FW_STATE_RECEIVING);
}

/* ================================================================
 * T-FWU-03: Chunk sequence (correct order)
 * ================================================================ */
void test_fwu_chunk_sequence(void)
{
  printf("[%s]\n", __func__);
  fw_upload_abort();
  fw_upload_start(768, 0, BOOT_SLOT_B);

  uint8_t chunk[256];
  memset(chunk, 0xAB, sizeof(chunk));

  int ret;

  /* First chunk (seq 0) */
  ret = fw_upload_write_chunk(0, chunk, 256);
  CHECK(ret == 0, "Chunk 0 accepted");
  check_status(768, 0, BOOT_SLOT_B, 256, 1, FW_STATE_RECEIVING);

  /* Second chunk (seq 1) */
  ret = fw_upload_write_chunk(1, chunk, 256);
  CHECK(ret == 0, "Chunk 1 accepted");
  check_status(768, 0, BOOT_SLOT_B, 512, 2, FW_STATE_RECEIVING);

  /* Third chunk (seq 2) — smaller (256 B last chunk for 768 total) */
  ret = fw_upload_write_chunk(2, chunk, 256);
  CHECK(ret == 0, "Chunk 2 accepted");
  /* 768 total reached → should auto-transition to COMPLETE */
  check_status(768, 0, BOOT_SLOT_B, 768, 3, FW_STATE_COMPLETE);
}

/* ================================================================
 * T-FWU-04: Auto-complete when received >= total_size
 * ================================================================ */
void test_fwu_auto_complete(void)
{
  printf("[%s]\n", __func__);
  fw_upload_abort();
  fw_upload_start(256, 0, BOOT_SLOT_A);

  uint8_t chunk[256];
  memset(chunk, 0x42, sizeof(chunk));

  /* Single chunk fills the entire 256-byte image */
  int ret = fw_upload_write_chunk(0, chunk, 128);
  CHECK(ret == 0, "Chunk 0 accepted (partial)");
  { fw_upload_status_t st; fw_upload_get_status(&st);
    CHECK(st.state == FW_STATE_RECEIVING, "Still RECEIVING after partial"); }

  ret = fw_upload_write_chunk(1, chunk, 128);
  CHECK(ret == 0, "Chunk 1 accepted");
  { fw_upload_status_t st; fw_upload_get_status(&st);
    CHECK(st.state == FW_STATE_COMPLETE, "COMPLETE after full image"); }
}

/* ================================================================
 * T-FWU-05: Start rejected when already in progress
 * ================================================================ */
void test_fwu_start_busy(void)
{
  printf("[%s]\n", __func__);
  fw_upload_abort();
  fw_upload_start(512, 0, BOOT_SLOT_A);
  int ret = fw_upload_start(256, 0, BOOT_SLOT_B);
  CHECK(ret == -1, "Start returns -1 when busy");
}

/* ================================================================
 * T-FWU-06: Wrong chunk sequence
 * ================================================================ */
void test_fwu_chunk_wrong_seq(void)
{
  printf("[%s]\n", __func__);
  fw_upload_abort();
  fw_upload_start(1024, 0, BOOT_SLOT_A);

  uint8_t chunk[256];
  memset(chunk, 0, sizeof(chunk));

  /* Send seq 5 first (should be seq 0) */
  int ret = fw_upload_write_chunk(5, chunk, 256);
  CHECK(ret == -2, "Wrong seq returns -2");
  { fw_upload_status_t st; fw_upload_get_status(&st);
    CHECK(st.state == FW_STATE_RECEIVING, "Still RECEIVING after bad seq"); }
  check_status(1024, 0, BOOT_SLOT_A, 0, 0, FW_STATE_RECEIVING);
}

/* ================================================================
 * T-FWU-07: Chunk rejected from wrong state (IDLE)
 * ================================================================ */
void test_fwu_chunk_wrong_state(void)
{
  printf("[%s]\n", __func__);
  fw_upload_abort();
  /* No start called — state should be IDLE */

  uint8_t chunk[256];
  memset(chunk, 0, sizeof(chunk));
  int ret = fw_upload_write_chunk(0, chunk, 256);
  CHECK(ret == -1, "Chunk from IDLE returns -1");
}

/* ================================================================
 * T-FWU-08: Oversized chunk rejected
 * ================================================================ */
void test_fwu_chunk_too_large(void)
{
  printf("[%s]\n", __func__);
  fw_upload_abort();
  fw_upload_start(512, 0, BOOT_SLOT_A);

  uint8_t oversized[300];
  memset(oversized, 0, sizeof(oversized));
  int ret = fw_upload_write_chunk(0, oversized, 300);
  CHECK(ret == -2, "Oversized chunk returns -2");
  { fw_upload_status_t st; fw_upload_get_status(&st);
    CHECK(st.state == FW_STATE_RECEIVING, "Still RECEIVING after bad chunk"); }
}

/* ================================================================
 * T-FWU-09: Verify rejected from RECEIVING
 * ================================================================ */
void test_fwu_verify_wrong_state(void)
{
  printf("[%s]\n", __func__);
  fw_upload_abort();
  fw_upload_start(256, 0, BOOT_SLOT_A);
  /* Don't send any chunks — still in RECEIVING */

  int ret = fw_upload_verify();
  CHECK(ret == -2, "Verify from RECEIVING returns -2");
}

/* ================================================================
 * T-FWU-10: Verify passes from COMPLETE (signed fixture, provisioned key)
 * ================================================================ */
void test_fwu_verify_ok(void)
{
  printf("[%s]\n", __func__);
  reset_env();
  uint32_t size = 0;
  uint8_t *img = load_fixture("valid_r7.bin", &size);
  if (img == NULL)
    return;

  CHECK(feed_image(img, size, BOOT_SLOT_A) == 0, "feed signed image");
  { fw_upload_status_t st; fw_upload_get_status(&st);
    CHECK(st.state == FW_STATE_COMPLETE, "COMPLETE after full image"); }

  int ret = fw_upload_verify();
  CHECK(ret == 0, "Verify accepts valid signed image");
  { fw_upload_status_t st; fw_upload_get_status(&st);
    CHECK(st.state == FW_STATE_VERIFIED, "VERIFIED after verify");
    CHECK(st.image_rollback == 7u, "rollback version extracted"); }
  free(img);
}

/* ================================================================
 * T-FWU-11: Commit rejected from RECEIVING
 * ================================================================ */
void test_fwu_commit_wrong_state(void)
{
  printf("[%s]\n", __func__);
  fw_upload_abort();
  fw_upload_start(256, 0, BOOT_SLOT_A);

  int ret = fw_upload_commit();
  CHECK(ret == -2, "Commit from RECEIVING returns -2");
}

/* ================================================================
 * T-FWU-12: Commit passes from VERIFIED and advances rollback counter
 * ================================================================ */
void test_fwu_commit_ok(void)
{
  printf("[%s]\n", __func__);
  reset_env();
  uint32_t size = 0;
  uint8_t *img = load_fixture("valid_r7.bin", &size);
  if (img == NULL)
    return;

  CHECK(feed_image(img, size, BOOT_SLOT_A) == 0, "feed signed image");
  CHECK(fw_upload_verify() == 0, "verify signed image");

  int ret = fw_upload_commit();
  CHECK(ret == 0, "Commit returns 0");
  { fw_upload_status_t st; fw_upload_get_status(&st);
    CHECK(st.state == FW_STATE_IDLE, "IDLE after commit"); }
  CHECK(boot_meta_get_min_rollback() == 7u, "commit advances anti-rollback counter to 7");
  free(img);
}

/* ================================================================
 * T-FWU-13: Abort
 * ================================================================ */
void test_fwu_abort(void)
{
  printf("[%s]\n", __func__);
  fw_upload_abort();
  fw_upload_start(1024, 0, BOOT_SLOT_B);

  uint8_t chunk[256];
  memset(chunk, 0, sizeof(chunk));
  fw_upload_write_chunk(0, chunk, 256);
  { fw_upload_status_t st; fw_upload_get_status(&st);
    CHECK(st.state == FW_STATE_RECEIVING, "RECEIVING before abort"); }

  fw_upload_abort();
  check_status(0, 0, 0, 0, 0, FW_STATE_IDLE);
  CHECK(!fw_upload_is_busy(), "Not busy after abort");
}

/* ================================================================
 * T-FWU-14: is_busy
 * ================================================================ */
void test_fwu_is_busy(void)
{
  printf("[%s]\n", __func__);
  fw_upload_abort();
  CHECK(!fw_upload_is_busy(), "Not busy in IDLE");

  fw_upload_start(256, 0, BOOT_SLOT_A);
  CHECK(fw_upload_is_busy(), "Busy in RECEIVING");

  fw_upload_abort();
  CHECK(!fw_upload_is_busy(), "Not busy after abort");
}

/* ================================================================
 * T-FWU-15: get_status
 * ================================================================ */
void test_fwu_get_status(void)
{
  printf("[%s]\n", __func__);
  fw_upload_abort();
  fw_upload_start(2048, 0xAABBCCDD, BOOT_SLOT_A);

  /* Send two chunks */
  uint8_t chunk[256];
  memset(chunk, 0xAA, sizeof(chunk));
  fw_upload_write_chunk(0, chunk, 256);
  fw_upload_write_chunk(1, chunk, 256);

  fw_upload_status_t st;
  fw_upload_get_status(&st);

  CHECK(st.state        == FW_STATE_RECEIVING, "State RECEIVING");
  CHECK(st.total_size   == 2048,              "Total size 2048");
  CHECK(st.expected_crc == 0xAABBCCDD,        "Expected CRC");
  CHECK(st.received     == 512,               "Received 512 bytes");
  CHECK(st.chunk_count  == 2,                 "2 chunks");
  CHECK(st.target_slot  == BOOT_SLOT_A,       "Slot A");

  /* Null pointer safety */
  fw_upload_get_status(NULL);
  printf("  Null pointer test: PASS\n");
}

/* ================================================================
 * T-FWU-16: Invalid parameters
 * ================================================================ */
void test_fwu_invalid_params(void)
{
  printf("[%s]\n", __func__);
  fw_upload_abort();

  /* Zero total_size */
  int ret = fw_upload_start(0, 0, BOOT_SLOT_A);
  CHECK(ret == -2, "Zero total_size returns -2");

  /* Exceeding MAX_IMAGE_SIZE (1 MB = 0x100000) */
  ret = fw_upload_start(0x100001, 0, BOOT_SLOT_A);
  CHECK(ret == -2, "Oversized total_size returns -2");

  /* Invalid target slot */
  ret = fw_upload_start(64, 0, 0x99);
  CHECK(ret == -3, "Invalid target_slot returns -3");

  /* After invalid start, state should still be IDLE */
  check_status(0, 0, 0, 0, 0, FW_STATE_IDLE);
}

/* ================================================================
 * T-FWU-17: Full cycle
 * ================================================================ */
void test_fwu_full_cycle(void)
{
  printf("[%s]\n", __func__);
  reset_env();
  uint32_t size = 0;
  uint8_t *img = load_fixture("valid_r7.bin", &size);
  if (img == NULL)
    return;

  CHECK(feed_image(img, size, BOOT_SLOT_B) == 0, "Start + chunks");
  CHECK(fw_upload_is_busy() == false, "COMPLETE is not busy");

  int ret = fw_upload_verify();
  CHECK(ret == 0, "Verify");
  { fw_upload_status_t st; fw_upload_get_status(&st);
    CHECK(st.state == FW_STATE_VERIFIED, "VERIFIED"); }

  ret = fw_upload_commit();
  CHECK(ret == 0, "Commit");
  { fw_upload_status_t st; fw_upload_get_status(&st);
    CHECK(st.state == FW_STATE_IDLE, "IDLE after commit"); }
  CHECK(!fw_upload_is_busy(), "Not busy after commit");
  free(img);
}

/* ================================================================
 * T-FWU-18: Verify rejects unsigned image
 * ================================================================ */
void test_fwu_verify_unsigned_rejected(void)
{
  printf("[%s]\n", __func__);
  reset_env();
  uint32_t size = 0;
  uint8_t *img = load_fixture("payload.bin", &size);
  if (img == NULL)
    return;

  CHECK(feed_image(img, size, BOOT_SLOT_A) == 0, "feed unsigned payload");
  CHECK(fw_upload_verify() == -3, "unsigned image rejected by signature check");
  { fw_upload_status_t st; fw_upload_get_status(&st);
    CHECK(st.state == FW_STATE_FAILED, "state FAILED"); }
  CHECK(fw_upload_commit() == -2, "commit impossible after failed verify");
  free(img);
}

/* ================================================================
 * T-FWU-19: Verify rejects tampered image
 * ================================================================ */
void test_fwu_verify_tampered_rejected(void)
{
  printf("[%s]\n", __func__);
  reset_env();
  uint32_t size = 0;
  uint8_t *img = load_fixture("valid_r7.bin", &size);
  if (img == NULL)
    return;

  /* CRC mismatch: declare the original CRC but feed a modified byte. */
  const uint32_t original_crc = crc32_of(img, size);
  img[50] ^= 0x01u;
  CHECK(feed_image_crc(img, size, BOOT_SLOT_A, original_crc) == 0, "feed tampered image");
  CHECK(fw_upload_verify() == -1, "CRC mismatch rejected");
  { fw_upload_status_t st; fw_upload_get_status(&st);
    CHECK(st.state == FW_STATE_FAILED, "state FAILED on CRC mismatch"); }

  /* CRC matches (recomputed) but signature/hash does not. */
  reset_env();
  CHECK(feed_image(img, size, BOOT_SLOT_A) == 0, "feed tampered image with valid CRC");
  CHECK(fw_upload_verify() == -3, "signature verification rejects tampered payload");
  { fw_upload_status_t st; fw_upload_get_status(&st);
    CHECK(st.state == FW_STATE_FAILED, "state FAILED on signature failure"); }
  free(img);
}

/* ================================================================
 * T-FWU-20: Verify rejects image signed by an unknown key
 * ================================================================ */
void test_fwu_verify_wrong_key_rejected(void)
{
  printf("[%s]\n", __func__);
  reset_env();
  ota_key_host_reset();
  stage_fingerprint(KEY2_FP);
  uint32_t size = 0;
  uint8_t *img = load_fixture("valid_r7.bin", &size);
  if (img == NULL)
    return;

  CHECK(feed_image(img, size, BOOT_SLOT_A) == 0, "feed key1 image");
  CHECK(fw_upload_verify() == -3, "image signed by key1 rejected with key2 provisioned");
  free(img);
}

/* ================================================================
 * T-FWU-21: Verify fails closed when no OTA key is provisioned
 * ================================================================ */
void test_fwu_verify_unprovisioned_key_rejected(void)
{
  printf("[%s]\n", __func__);
  reset_env();
  ota_key_host_reset();
  uint32_t size = 0;
  uint8_t *img = load_fixture("valid_r7.bin", &size);
  if (img == NULL)
    return;

  CHECK(feed_image(img, size, BOOT_SLOT_A) == 0, "feed signed image");
  CHECK(fw_upload_verify() == -5, "unprovisioned OTA key fails closed");
  { fw_upload_status_t st; fw_upload_get_status(&st);
    CHECK(st.state == FW_STATE_FAILED, "state FAILED"); }
  free(img);
}

/* ================================================================
 * T-FWU-22: Anti-rollback rejects downgrade, accepts equal/higher
 * ================================================================ */
void test_fwu_verify_rollback_rejected(void)
{
  printf("[%s]\n", __func__);
  reset_env();
  boot_meta_host_set_min_rollback(9u);

  uint32_t size7 = 0;
  uint8_t *img7 = load_fixture("valid_r7.bin", &size7);
  if (img7 == NULL)
    return;
  CHECK(feed_image(img7, size7, BOOT_SLOT_A) == 0, "feed rollback 7 image");
  CHECK(fw_upload_verify() == -4, "rollback 7 rejected when counter is 9");
  { fw_upload_status_t st; fw_upload_get_status(&st);
    CHECK(st.state == FW_STATE_FAILED, "state FAILED on rollback"); }
  free(img7);

  uint32_t size9 = 0;
  uint8_t *img9 = load_fixture("valid_r9.bin", &size9);
  if (img9 == NULL)
    return;
  CHECK(feed_image(img9, size9, BOOT_SLOT_A) == 0, "feed rollback 9 image");
  CHECK(fw_upload_verify() == 0, "rollback 9 accepted when counter is 9");
  CHECK(fw_upload_commit() == 0, "commit rollback 9");
  CHECK(boot_meta_get_min_rollback() == 9u, "counter stays at 9");
  free(img9);
}

/* ================================================================
 * T-FWU-23: Commit advances the persisted anti-rollback counter
 * ================================================================ */
void test_fwu_commit_advances_rollback(void)
{
  printf("[%s]\n", __func__);
  reset_env();
  CHECK(boot_meta_get_min_rollback() == 0u, "counter starts at 0");
  uint32_t size = 0;
  uint8_t *img = load_fixture("valid_r9.bin", &size);
  if (img == NULL)
    return;

  CHECK(feed_image(img, size, BOOT_SLOT_B) == 0, "feed rollback 9 image");
  CHECK(fw_upload_verify() == 0, "verify rollback 9");
  CHECK(fw_upload_commit() == 0, "commit rollback 9");
  CHECK(boot_meta_get_min_rollback() == 9u, "counter advanced to 9");
  free(img);
}

/* ================================================================
 * T-FWU-25: SL1-sized variable chunks are packed sequentially
 * ================================================================ */
void test_fwu_variable_chunk_sizes(void)
{
  printf("[%s]\n", __func__);
  reset_env();
  uint32_t size = 0;
  uint8_t *img = load_fixture("valid_r7.bin", &size);
  if (img == NULL)
    return;

  fw_upload_abort();
  CHECK(fw_upload_start(size, crc32_of(img, size), BOOT_SLOT_A) == 0, "start upload");
  uint32_t seq = 0u;
  uint32_t off = 0u;
  while (off < size)
  {
    const uint32_t take = ((size - off) > 219u) ? 219u : (size - off);
    CHECK(fw_upload_write_chunk(seq, img + off, take) == 0, "219-byte chunk accepted");
    off += take;
    seq++;
  }
  { fw_upload_status_t st; fw_upload_get_status(&st);
    CHECK(st.state == FW_STATE_COMPLETE, "COMPLETE after 219-byte chunks");
    CHECK(st.chunk_count == seq, "chunk count matches"); }
  CHECK(fw_upload_verify() == 0, "verify accepts sequentially packed chunks");
  free(img);
}

/* ================================================================
 * T-FWU-26: Chunk exceeding the declared total_size is rejected
 * ================================================================ */
void test_fwu_chunk_exceeds_total_rejected(void)
{
  printf("[%s]\n", __func__);
  reset_env();
  fw_upload_abort();
  CHECK(fw_upload_start(100u, 0u, BOOT_SLOT_A) == 0, "start 100-byte upload");
  uint8_t buf[200];
  memset(buf, 0x11, sizeof(buf));
  CHECK(fw_upload_write_chunk(0, buf, 150u) == -2, "chunk beyond total_size rejected");
  { fw_upload_status_t st; fw_upload_get_status(&st);
    CHECK(st.state == FW_STATE_RECEIVING, "state stays RECEIVING");
    CHECK(st.received == 0u && st.chunk_count == 0u, "counters unchanged"); }
}

/* ================================================================
 * T-FWU-24: Abort before commit leaves state and counter untouched
 * ================================================================ */
void test_fwu_abort_leaves_slot_untouched(void)
{
  printf("[%s]\n", __func__);
  reset_env();
  uint32_t size = 0;
  uint8_t *img = load_fixture("valid_r7.bin", &size);
  if (img == NULL)
    return;

  fw_upload_abort();
  CHECK(fw_upload_start(size, crc32_of(img, size), BOOT_SLOT_B) == 0, "start upload");
  const uint32_t first = (size > FW_UPLOAD_CHUNK_SIZE) ? FW_UPLOAD_CHUNK_SIZE : size;
  CHECK(fw_upload_write_chunk(0, img, first) == 0, "first chunk");
  fw_upload_abort();
  { fw_upload_status_t st; fw_upload_get_status(&st);
    CHECK(st.state == FW_STATE_IDLE, "IDLE after abort"); }
  CHECK(fw_upload_commit() == -2, "commit after abort rejected");
  CHECK(fw_upload_verify() == -2, "verify after abort rejected");
  CHECK(boot_meta_get_min_rollback() == 0u, "counter unchanged after abort");
  free(img);
}

/* ================================================================
 * Main
 * ================================================================ */
int main(void)
{
  printf("=== Firmware Upload State Machine Tests ===\n\n");

  test_fwu_initial_state();        printf("\n");
  test_fwu_start_basic();          printf("\n");
  test_fwu_chunk_sequence();       printf("\n");
  test_fwu_auto_complete();        printf("\n");
  test_fwu_start_busy();           printf("\n");
  test_fwu_chunk_wrong_seq();      printf("\n");
  test_fwu_chunk_wrong_state();    printf("\n");
  test_fwu_chunk_too_large();      printf("\n");
  test_fwu_verify_wrong_state();   printf("\n");
  test_fwu_verify_ok();            printf("\n");
  test_fwu_commit_wrong_state();   printf("\n");
  test_fwu_commit_ok();            printf("\n");
  test_fwu_abort();                printf("\n");
  test_fwu_is_busy();              printf("\n");
  test_fwu_get_status();           printf("\n");
  test_fwu_invalid_params();       printf("\n");
  test_fwu_full_cycle();           printf("\n");
  test_fwu_verify_unsigned_rejected();        printf("\n");
  test_fwu_verify_tampered_rejected();        printf("\n");
  test_fwu_verify_wrong_key_rejected();       printf("\n");
  test_fwu_verify_unprovisioned_key_rejected(); printf("\n");
  test_fwu_verify_rollback_rejected();        printf("\n");
  test_fwu_commit_advances_rollback();        printf("\n");
  test_fwu_abort_leaves_slot_untouched();     printf("\n");
  test_fwu_variable_chunk_sizes();            printf("\n");
  test_fwu_chunk_exceeds_total_rejected();    printf("\n");

  printf("=== Results: %d failures ===\n", g_failures);
  return g_failures > 0 ? 1 : 0;
}
