/**
 * @file key_store_backend_host.c
 * @brief Host-build flash backend for key_store (in-memory 2-sector window).
 *
 * Compiled only when PICO_BUILD is not defined. The Pico implementation is
 * key_store_backend_pico.c. Host helpers let unit tests stage sectors and
 * exercise load/boot_id behaviour without hardware.
 */

#ifndef PICO_BUILD

  #include "internal_flash_layout.h"
  #include "key_store.h"

  #include <string.h>

  #define KEY_STORE_WINDOW_BYTES ((size_t)2u * KEY_STORE_SECTOR_SIZE)

static uint8_t s_flash[KEY_STORE_WINDOW_BYTES];

static uint32_t addr_to_offset(uint32_t flash_addr)
{
  return flash_addr - KEY_STORE_PROVISIONING_BASE;
}

void key_store_host_reset(void)
{
  (void)memset(s_flash, 0xFF, sizeof(s_flash));
}

static void key_store_host_init_once(void)
{
  static bool initialised = false;
  if (!initialised)
  {
    key_store_host_reset();
    initialised = true;
  }
}

bool key_store_backend_read(uint32_t flash_addr, void *buf, size_t len)
{
  if ((buf == NULL) || (len == 0u))
  {
    return false;
  }
  key_store_host_init_once();
  if ((flash_addr < KEY_STORE_PROVISIONING_BASE) ||
      (flash_addr >= (KEY_STORE_PROVISIONING_BASE + KEY_STORE_WINDOW_BYTES)))
  {
    return false;
  }
  const uint32_t offset = addr_to_offset(flash_addr);
  if (((size_t)offset + len) > KEY_STORE_WINDOW_BYTES)
  {
    return false;
  }
  (void)memcpy(buf, &s_flash[offset], len);
  return true;
}

bool key_store_backend_write_sector(uint32_t flash_addr, const uint8_t *sector)
{
  if ((sector == NULL) || (flash_addr != KEY_STORE_BOOT_ID_BASE))
  {
    return false;
  }
  key_store_host_init_once();
  (void)memcpy(&s_flash[addr_to_offset(flash_addr)], sector, KEY_STORE_SECTOR_SIZE);
  return true;
}

bool key_store_host_stage_sector(uint32_t flash_addr, const uint8_t *sector)
{
  if (sector == NULL)
  {
    return false;
  }
  if ((flash_addr != KEY_STORE_PROVISIONING_BASE) && (flash_addr != KEY_STORE_BOOT_ID_BASE))
  {
    return false;
  }
  key_store_host_init_once();
  (void)memcpy(&s_flash[addr_to_offset(flash_addr)], sector, KEY_STORE_SECTOR_SIZE);
  return true;
}

#endif /* PICO_BUILD */

/* Avoid -Wpedantic empty translation unit on the inactive target. */
typedef char key_store_backend_dummy_t;
