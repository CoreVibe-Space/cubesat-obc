/**
 * @file key_store.c
 * @brief SL1 provisioning record and boot_id store (portable logic).
 *
 * Pure encode/decode/validation plus load/boot_id API. The flash backend is
 * provided by key_store_backend_pico.c (PICO_BUILD) or
 * key_store_backend_stub.c (host). No key material is printed or logged.
 *
 * See include/key_store.h and docs/security/PROVISIONING_V1.md.
 */

#include "key_store.h"

#include "crc32.h"
#include "internal_flash_layout.h"

#include <stddef.h>
#include <string.h>

/* Backend contract (implemented in the Pico/host backend files). */
bool key_store_backend_read(uint32_t flash_addr, void *buf, size_t len);
bool key_store_backend_write_sector(uint32_t flash_addr, const uint8_t *sector);

static bool all_ff(const uint8_t *buf, size_t len)
{
  for (size_t i = 0; i < len; i++)
  {
    if (buf[i] != 0xFFu)
    {
      return false;
    }
  }
  return true;
}

static bool all_zero(const uint8_t *buf, size_t len)
{
  for (size_t i = 0; i < len; i++)
  {
    if (buf[i] != 0u)
    {
      return false;
    }
  }
  return true;
}

static bool psk_is_degenerate(const uint8_t *psk)
{
  /* Reject constant keys (all 0x00, all 0xFF, repeated single byte). */
  for (size_t i = 1; i < KEY_STORE_PSK_SIZE; i++)
  {
    if (psk[i] != psk[0])
    {
      return false;
    }
  }
  return true;
}

static bool sat_id_is_valid(const char *field)
{
  size_t len = 0;
  while ((len < KEY_STORE_SAT_ID_FIELD_SIZE) && (field[len] != '\0'))
  {
    const char c = field[len];
    if ((c < 0x20) || (c > 0x7E))
    {
      return false;
    }
    len++;
  }
  if ((len == 0u) || (len >= KEY_STORE_SAT_ID_FIELD_SIZE))
  {
    return false;
  }
  for (size_t i = len; i < KEY_STORE_SAT_ID_FIELD_SIZE; i++)
  {
    if (field[i] != '\0')
    {
      return false;
    }
  }
  return true;
}

static bool key_data_is_valid(const key_store_data_t *data)
{
  if (data == NULL)
  {
    return false;
  }
  if ((data->num_keys < 1u) || (data->num_keys > KEY_STORE_MAX_KEYS))
  {
    return false;
  }
  if (!sat_id_is_valid(data->sat_id))
  {
    return false;
  }
  for (uint8_t i = 0; i < KEY_STORE_MAX_KEYS; i++)
  {
    const key_store_key_entry_t *k = &data->keys[i];
    if (i < data->num_keys)
    {
      if ((k->key_id < KEY_STORE_KEY_ID_MIN) || !all_zero(k->reserved, sizeof(k->reserved)))
      {
        return false;
      }
      if (psk_is_degenerate(k->psk))
      {
        return false;
      }
      for (uint8_t j = 0; j < i; j++)
      {
        if (data->keys[j].key_id == k->key_id)
        {
          return false;
        }
      }
    }
    else if (!all_zero((const uint8_t *)k, sizeof(*k)))
    {
      return false;
    }
  }
  return true;
}

static bool boot_id_record_is_valid(const key_store_boot_id_record_t *rec)
{
  if (!all_zero(rec->reserved, sizeof(rec->reserved)))
  {
    return false;
  }
  return true;
}

size_t key_store_record_encode(const key_store_data_t *data, uint8_t *sector, size_t sector_len)
{
  if ((data == NULL) || (sector == NULL) || (sector_len < KEY_STORE_SECTOR_SIZE) ||
      !key_data_is_valid(data))
  {
    return 0u;
  }

  memset(sector, 0xFF, sector_len);

  key_store_record_t rec;
  memset(&rec, 0, sizeof(rec));
  memcpy(rec.magic, KEY_STORE_RECORD_MAGIC, sizeof(rec.magic));
  rec.version = KEY_STORE_RECORD_VERSION;
  rec.num_keys = data->num_keys;
  memcpy(rec.sat_id, data->sat_id, KEY_STORE_SAT_ID_FIELD_SIZE);
  memcpy(rec.keys, data->keys, sizeof(rec.keys));
  rec.crc32 = crc32_compute(&rec, offsetof(key_store_record_t, crc32));

  memcpy(sector, &rec, sizeof(rec));
  return sizeof(rec);
}

key_store_status_t key_store_record_decode(const uint8_t *sector, size_t sector_len,
                                           key_store_data_t *out)
{
  if ((sector == NULL) || (out == NULL) || (sector_len < sizeof(key_store_record_t)))
  {
    if (out != NULL)
    {
      key_store_zeroize(out, sizeof(*out));
    }
    return KEY_STORE_ERR_INVALID_ARG;
  }

  memset(out, 0, sizeof(*out));

  if (all_ff(sector, sizeof(key_store_record_t)))
  {
    return KEY_STORE_ERR_NOT_PROVISIONED;
  }

  key_store_record_t rec;
  memcpy(&rec, sector, sizeof(rec));

  if (memcmp(rec.magic, KEY_STORE_RECORD_MAGIC, sizeof(rec.magic)) != 0)
  {
    return KEY_STORE_ERR_CORRUPT;
  }
  const uint32_t crc = crc32_compute(&rec, offsetof(key_store_record_t, crc32));
  if (crc != rec.crc32)
  {
    return KEY_STORE_ERR_CORRUPT;
  }
  if (rec.version != KEY_STORE_RECORD_VERSION)
  {
    return KEY_STORE_ERR_UNSUPPORTED;
  }
  if (!all_zero(rec.reserved, sizeof(rec.reserved)))
  {
    return KEY_STORE_ERR_CORRUPT;
  }

  key_store_data_t tmp;
  memset(&tmp, 0, sizeof(tmp));
  memcpy(tmp.sat_id, rec.sat_id, sizeof(tmp.sat_id));
  tmp.num_keys = rec.num_keys;
  memcpy(tmp.keys, rec.keys, sizeof(tmp.keys));
  if (!key_data_is_valid(&tmp))
  {
    key_store_zeroize(&tmp, sizeof(tmp));
    return KEY_STORE_ERR_CORRUPT;
  }

  memcpy(out, &tmp, sizeof(*out));
  key_store_zeroize(&tmp, sizeof(tmp));
  return KEY_STORE_OK;
}

size_t key_store_boot_id_record_encode(uint32_t boot_id, uint8_t *sector, size_t sector_len)
{
  if ((sector == NULL) || (sector_len < KEY_STORE_SECTOR_SIZE))
  {
    return 0u;
  }

  memset(sector, 0xFF, sector_len);

  key_store_boot_id_record_t rec;
  memset(&rec, 0, sizeof(rec));
  memcpy(rec.magic, KEY_STORE_BOOT_ID_MAGIC, sizeof(rec.magic));
  rec.boot_id = boot_id;
  rec.crc32 = crc32_compute(&rec, offsetof(key_store_boot_id_record_t, crc32));

  memcpy(sector, &rec, sizeof(rec));
  return sizeof(rec);
}

key_store_status_t key_store_boot_id_record_decode(const uint8_t *sector, size_t sector_len,
                                                   uint32_t *boot_id_out)
{
  if ((sector == NULL) || (boot_id_out == NULL) ||
      (sector_len < sizeof(key_store_boot_id_record_t)))
  {
    return KEY_STORE_ERR_INVALID_ARG;
  }

  if (all_ff(sector, sizeof(key_store_boot_id_record_t)))
  {
    return KEY_STORE_ERR_NOT_PROVISIONED;
  }

  key_store_boot_id_record_t rec;
  memcpy(&rec, sector, sizeof(rec));
  if (memcmp(rec.magic, KEY_STORE_BOOT_ID_MAGIC, sizeof(rec.magic)) != 0)
  {
    return KEY_STORE_ERR_CORRUPT;
  }
  const uint32_t crc = crc32_compute(&rec, offsetof(key_store_boot_id_record_t, crc32));
  if (crc != rec.crc32)
  {
    return KEY_STORE_ERR_CORRUPT;
  }
  if (!boot_id_record_is_valid(&rec))
  {
    return KEY_STORE_ERR_CORRUPT;
  }

  *boot_id_out = rec.boot_id;
  return KEY_STORE_OK;
}

key_store_status_t key_store_load(key_store_data_t *out)
{
  if (out == NULL)
  {
    return KEY_STORE_ERR_INVALID_ARG;
  }

  key_store_record_t rec;
  if (!key_store_backend_read(KEY_STORE_PROVISIONING_BASE, &rec, sizeof(rec)))
  {
    key_store_zeroize(out, sizeof(*out));
    return KEY_STORE_ERR_STORAGE;
  }
  return key_store_record_decode((const uint8_t *)&rec, sizeof(rec), out);
}

key_store_status_t key_store_boot_id_peek(uint32_t *boot_id_out)
{
  if (boot_id_out == NULL)
  {
    return KEY_STORE_ERR_INVALID_ARG;
  }

  key_store_boot_id_record_t rec;
  if (!key_store_backend_read(KEY_STORE_BOOT_ID_BASE, &rec, sizeof(rec)))
  {
    return KEY_STORE_ERR_STORAGE;
  }
  return key_store_boot_id_record_decode((const uint8_t *)&rec, sizeof(rec), boot_id_out);
}

key_store_status_t key_store_boot_id_increment(uint32_t *new_boot_id_out)
{
  if (new_boot_id_out == NULL)
  {
    return KEY_STORE_ERR_INVALID_ARG;
  }

  uint32_t current = 0;
  const key_store_status_t st = key_store_boot_id_peek(&current);
  if (st != KEY_STORE_OK)
  {
    return st;
  }
  if (current == UINT32_MAX)
  {
    return KEY_STORE_ERR_STORAGE; /* refuse wraparound */
  }
  const uint32_t next = current + 1u;

  /* Static sector buffer (4 KB) keeps the task stack small; called once at
   * boot from single-threaded init code. */
  static uint8_t s_sector[KEY_STORE_SECTOR_SIZE];
  if (key_store_boot_id_record_encode(next, s_sector, sizeof(s_sector)) == 0u)
  {
    return KEY_STORE_ERR_INVALID_ARG;
  }
  if (!key_store_backend_write_sector(KEY_STORE_BOOT_ID_BASE, s_sector))
  {
    return KEY_STORE_ERR_STORAGE;
  }

  uint32_t verify = 0;
  if ((key_store_boot_id_peek(&verify) != KEY_STORE_OK) || (verify != next))
  {
    return KEY_STORE_ERR_STORAGE;
  }

  *new_boot_id_out = next;
  return KEY_STORE_OK;
}

void key_store_zeroize(void *buf, size_t len)
{
  if ((buf == NULL) || (len == 0u))
  {
    return;
  }
  volatile uint8_t *p = (volatile uint8_t *)buf;
  while (len-- > 0u)
  {
    *p++ = 0u;
  }
}
