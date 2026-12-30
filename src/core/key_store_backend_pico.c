/**
 * @file key_store_backend_pico.c
 * @brief Pico (RP2350) internal-flash backend for key_store.
 *
 * Compiled only for PICO_BUILD. The provisioning sector is read-only from
 * firmware (written out-of-band via provisioning UF2); only the boot_id
 * sector is erased/programmed at runtime.
 */

#ifdef PICO_BUILD

  #include "hardware/flash.h"
  #include "hardware/sync.h"
  #include "internal_flash_layout.h"
  #include "key_store.h"

  #include <string.h>

bool key_store_backend_read(uint32_t flash_addr, void *buf, size_t len)
{
  if ((buf == NULL) || (len == 0u) || (len > KEY_STORE_SECTOR_SIZE))
  {
    return false;
  }
  if ((flash_addr != KEY_STORE_PROVISIONING_BASE) && (flash_addr != KEY_STORE_BOOT_ID_BASE))
  {
    return false;
  }
  (void)memcpy(buf, (const void *)(uintptr_t)flash_addr, len);
  return true;
}

bool key_store_backend_write_sector(uint32_t flash_addr, const uint8_t *sector)
{
  if ((sector == NULL) || (flash_addr != KEY_STORE_BOOT_ID_BASE))
  {
    return false;
  }

  const uint32_t flash_off = flash_addr - INTERNAL_FLASH_BASE;
  uint8_t page[FLASH_PAGE_SIZE];
  (void)memset(page, 0xFF, sizeof(page));
  (void)memcpy(page, sector, sizeof(key_store_boot_id_record_t));

  const uint32_t ints = save_and_disable_interrupts();
  flash_range_erase(flash_off, FLASH_SECTOR_SIZE);
  flash_range_program(flash_off, page, sizeof(page));
  restore_interrupts(ints);

  return memcmp((const void *)(uintptr_t)flash_addr, sector, sizeof(key_store_boot_id_record_t)) ==
         0;
}

#endif /* PICO_BUILD */

/* Avoid -Wpedantic empty translation unit on the inactive target. */
typedef char key_store_backend_dummy_t;
