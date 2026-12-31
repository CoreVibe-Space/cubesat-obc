/**
 * @file boot_meta.c
 * @brief Persistent boot metadata write access from FSW.
 *
 * The bootloader owns boot_meta_t in flash.  The FSW only writes the
 * fsw_confirmed flag after a successful boot — the bootloader reads
 * it on the next reset and resets failure counters.
 */

#include "boot_meta.h"

#include "crc32.h"

#include <stdbool.h>
#include <string.h>

#ifdef PICO_BUILD
  #include "hardware/flash.h"
  #include "hardware/sync.h"
#endif

/* ------------------------------------------------------------------ */
/* fsw_confirmed write                                                  */
/* ------------------------------------------------------------------ */

#ifdef PICO_BUILD
static bool boot_meta_read_raw(boot_meta_t *meta)
{
  memcpy(meta, (const void *)BOOT_META_BASE, sizeof(*meta));
  if (meta->magic != BOOT_META_MAGIC)
  {
    return false;
  }
  const uint32_t stored_crc = meta->crc32;
  meta->crc32 = 0;
  const uint32_t computed = crc32_compute(meta, sizeof(*meta) - 4);
  meta->crc32 = stored_crc;
  return computed == stored_crc;
}

static void boot_meta_write_raw(boot_meta_t *meta)
{
  meta->crc32 = 0;
  meta->crc32 = crc32_compute(meta, sizeof(*meta) - 4);

  const uint32_t flash_off = BOOT_META_BASE - 0x10000000u;
  const uint32_t ints = save_and_disable_interrupts();
  flash_range_erase(flash_off, FLASH_SECTOR_SIZE);
  flash_range_program(flash_off, (const uint8_t *)meta, FLASH_PAGE_SIZE);
  restore_interrupts(ints);
}
#else
static uint16_t s_host_min_rollback;

void boot_meta_host_reset(void)
{
  s_host_min_rollback = 0u;
}

void boot_meta_host_set_min_rollback(uint16_t version)
{
  s_host_min_rollback = version;
}
#endif

void boot_meta_set_fsw_confirmed(void)
{
#ifdef PICO_BUILD
  /* Read current metadata from flash */
  boot_meta_t meta;
  if (!boot_meta_read_raw(&meta))
  {
    return;
  }

  /* Already confirmed?  Skip the expensive flash write (~55 ms). */
  if (meta.fsw_confirmed == 1)
  {
    return;
  }

  /* Update the flag */
  meta.fsw_confirmed = 1;
  boot_meta_write_raw(&meta);
#else
  /* Host build: no-op */
  return;
#endif
}

uint16_t boot_meta_get_min_rollback(void)
{
#ifdef PICO_BUILD
  boot_meta_t meta;
  if (!boot_meta_read_raw(&meta))
  {
    return 0u;
  }
  return meta.min_rollback_version;
#else
  return s_host_min_rollback;
#endif
}

void boot_meta_set_min_rollback(uint16_t version)
{
#ifdef PICO_BUILD
  boot_meta_t meta;
  if (!boot_meta_read_raw(&meta))
  {
    memset(&meta, 0, sizeof(meta));
    meta.magic = BOOT_META_MAGIC;
  }
  if (version <= meta.min_rollback_version)
  {
    return;
  }
  meta.min_rollback_version = version;
  boot_meta_write_raw(&meta);
#else
  if (version > s_host_min_rollback)
  {
    s_host_min_rollback = version;
  }
#endif
}
