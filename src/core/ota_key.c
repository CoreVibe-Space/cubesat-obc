/**
 * @file ota_key.c
 * @brief Provisioned OTA signing-key fingerprint record implementation.
 */

#include "ota_key.h"

#include "crc32.h"
#include "internal_flash_layout.h"

#include <stddef.h>
#include <string.h>

#ifdef BOOTLOADER_TRACE
extern void bootloader_trace_hook(uint32_t tag, uint32_t value);
#define OTA_KEY_TRACE(tag, value) bootloader_trace_hook((tag), (value))
#else
#define OTA_KEY_TRACE(tag, value) ((void)0)
#endif

static bool fp_is_blank(const uint8_t fp[OTA_KEY_FINGERPRINT_SIZE])
{
  bool all_zero = true;
  bool all_ff = true;
  for (uint32_t i = 0u; i < OTA_KEY_FINGERPRINT_SIZE; i++)
  {
    if (fp[i] != 0u)
    {
      all_zero = false;
    }
    if (fp[i] != 0xFFu)
    {
      all_ff = false;
    }
  }
  return all_zero || all_ff;
}

size_t ota_key_record_encode(const uint8_t fp[OTA_KEY_FINGERPRINT_SIZE], uint8_t *sector,
                             size_t sector_len)
{
  if ((fp == NULL) || (sector == NULL) || (sector_len < OTA_KEY_SECTOR_SIZE) ||
      fp_is_blank(fp))
  {
    return 0u;
  }

  memset(sector, 0xFF, OTA_KEY_SECTOR_SIZE);
  ota_key_record_t rec;
  memset(&rec, 0, sizeof(rec));
  memcpy(rec.magic, OTA_KEY_MAGIC, sizeof(rec.magic));
  rec.version = OTA_KEY_RECORD_VERSION;
  memcpy(rec.fingerprint, fp, OTA_KEY_FINGERPRINT_SIZE);
  rec.crc32 = crc32_compute(&rec, offsetof(ota_key_record_t, crc32));
  memcpy(sector, &rec, sizeof(rec));
  return sizeof(rec);
}

ota_key_status_t ota_key_record_decode(const uint8_t *sector, size_t sector_len,
                                       uint8_t out[OTA_KEY_FINGERPRINT_SIZE])
{
  if ((sector == NULL) || (out == NULL) || (sector_len < sizeof(ota_key_record_t)))
  {
    if (out != NULL)
    {
      memset(out, 0, OTA_KEY_FINGERPRINT_SIZE);
    }
    return OTA_KEY_ERR_INVALID_ARG;
  }

  bool all_ff = true;
  for (uint32_t i = 0u; i < 8u; i++)
  {
    if (sector[i] != 0xFFu)
    {
      all_ff = false;
      break;
    }
  }
  if (all_ff)
  {
    memset(out, 0, OTA_KEY_FINGERPRINT_SIZE);
    return OTA_KEY_ERR_NOT_PROVISIONED;
  }

  ota_key_record_t rec;
  memcpy(&rec, sector, sizeof(rec));

  const uint32_t crc = crc32_compute(&rec, offsetof(ota_key_record_t, crc32));
  if (crc != rec.crc32)
  {
    memset(out, 0, OTA_KEY_FINGERPRINT_SIZE);
    return OTA_KEY_ERR_CORRUPT;
  }
  if (memcmp(rec.magic, OTA_KEY_MAGIC, sizeof(rec.magic)) != 0)
  {
    memset(out, 0, OTA_KEY_FINGERPRINT_SIZE);
    return OTA_KEY_ERR_CORRUPT;
  }
  if (rec.version != OTA_KEY_RECORD_VERSION)
  {
    memset(out, 0, OTA_KEY_FINGERPRINT_SIZE);
    return OTA_KEY_ERR_UNSUPPORTED;
  }
  if ((rec.reserved[0] != 0u) || (rec.reserved[1] != 0u) || (rec.reserved[2] != 0u))
  {
    memset(out, 0, OTA_KEY_FINGERPRINT_SIZE);
    return OTA_KEY_ERR_CORRUPT;
  }
  if (fp_is_blank(rec.fingerprint))
  {
    memset(out, 0, OTA_KEY_FINGERPRINT_SIZE);
    return OTA_KEY_ERR_CORRUPT;
  }

  memcpy(out, rec.fingerprint, OTA_KEY_FINGERPRINT_SIZE);
  return OTA_KEY_OK;
}

#ifdef PICO_BUILD
ota_key_status_t ota_key_load(uint8_t out[OTA_KEY_FINGERPRINT_SIZE])
{
  if (out == NULL)
  {
    return OTA_KEY_ERR_INVALID_ARG;
  }
  uint8_t sector[OTA_KEY_SECTOR_SIZE];
  OTA_KEY_TRACE(70u, 0u);
  memcpy(sector, (const void *)(uintptr_t)OTA_KEY_BASE, sizeof(sector));
  OTA_KEY_TRACE(71u, 0u);
  const ota_key_status_t st = ota_key_record_decode(sector, sizeof(sector), out);
  OTA_KEY_TRACE(72u, (uint32_t)st);
  return st;
}
#else
static uint8_t s_host_sector[OTA_KEY_SECTOR_SIZE];
static bool s_host_init = false;

static void ota_key_host_init(void)
{
  if (!s_host_init)
  {
    memset(s_host_sector, 0xFF, sizeof(s_host_sector));
    s_host_init = true;
  }
}

void ota_key_host_reset(void)
{
  memset(s_host_sector, 0xFF, sizeof(s_host_sector));
  s_host_init = true;
}

bool ota_key_host_stage_sector(const uint8_t *sector)
{
  if (sector == NULL)
  {
    return false;
  }
  ota_key_host_init();
  memcpy(s_host_sector, sector, sizeof(s_host_sector));
  return true;
}

ota_key_status_t ota_key_load(uint8_t out[OTA_KEY_FINGERPRINT_SIZE])
{
  if (out == NULL)
  {
    return OTA_KEY_ERR_INVALID_ARG;
  }
  ota_key_host_init();
  return ota_key_record_decode(s_host_sector, sizeof(s_host_sector), out);
}
#endif
