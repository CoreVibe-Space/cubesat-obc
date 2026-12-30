/**
 * @file secure_link.c
 * @brief Secure Link v1 (SL1) implementation for the OBC.
 *
 * See include/secure_link.h and docs/protocol/SECURE_LINK_V1.md.
 * No key material is logged; plaintext is zeroized on authentication or
 * persistence failures.
 */

#include "secure_link.h"

#include "crc32.h"
#include "internal_flash_layout.h"
#include "key_store.h"
#include "sl1_crypto.h"

#include <stddef.h>
#include <string.h>

#ifdef PICO_BUILD
  #include "FreeRTOS.h"
  #include "hardware/flash.h"
  #include "hardware/sync.h"
  #include "semphr.h"
#endif

#define SL1_HKDF_SALT "cubesat-secure-link-v1"
#define SL1_HKDF_INFO_UP "secure-link-v1/uplink"
#define SL1_HKDF_INFO_DOWN "secure-link-v1/downlink"

#define SL1_STATE_MAGIC "SL1STAT1"
#define SL1_STATE_VERSION 1u
#define SL1_STATE_ENTRIES KEY_STORE_MAX_KEYS

typedef struct __attribute__((packed))
{
  uint8_t key_id;
  uint8_t reserved[3];
  uint32_t last_boot_id;
  uint64_t last_seq;
} sl_state_entry_t;

typedef struct __attribute__((packed))
{
  uint8_t magic[8];
  uint8_t version;
  uint8_t reserved[3];
  sl_state_entry_t entries[SL1_STATE_ENTRIES];
  uint32_t crc32;
} sl_state_record_t;

_Static_assert(sizeof(sl_state_entry_t) == 16u, "SL1 state entry size mismatch");
_Static_assert(sizeof(sl_state_record_t) == 48u, "SL1 state record size mismatch");

typedef struct
{
  bool ready;
  uint8_t num_keys;
  uint8_t key_ids[KEY_STORE_MAX_KEYS];
  uint8_t key_up[KEY_STORE_MAX_KEYS][SL1_AEAD_KEY_SIZE];   /* GS -> OBC */
  uint8_t key_down[KEY_STORE_MAX_KEYS][SL1_AEAD_KEY_SIZE]; /* OBC -> GS */
  uint8_t primary_idx;
  uint32_t boot_id;
  uint64_t tx_seq;
  sl_state_record_t state;
  bool state_valid;
} secure_link_ctx_t;

static secure_link_ctx_t s_ctx;

#ifdef PICO_BUILD
static SemaphoreHandle_t s_tx_lock = NULL;
#endif

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

static void store32_be(uint8_t *p, uint32_t v)
{
  p[0] = (uint8_t)(v >> 24);
  p[1] = (uint8_t)(v >> 16);
  p[2] = (uint8_t)(v >> 8);
  p[3] = (uint8_t)v;
}

static uint32_t load32_be(const uint8_t *p)
{
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void store64_be(uint8_t *p, uint64_t v)
{
  for (uint32_t i = 0; i < 8u; i++)
  {
    p[i] = (uint8_t)(v >> (56u - 8u * i));
  }
}

static uint64_t load64_be(const uint8_t *p)
{
  uint64_t v = 0;
  for (uint32_t i = 0; i < 8u; i++)
  {
    v = (v << 8) | (uint64_t)p[i];
  }
  return v;
}

void secure_link_zeroize(void *buf, size_t len)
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

static void state_record_init(sl_state_record_t *rec)
{
  memset(rec, 0, sizeof(*rec));
  memcpy(rec->magic, SL1_STATE_MAGIC, sizeof(rec->magic));
  rec->version = SL1_STATE_VERSION;
}

static bool state_record_valid(const sl_state_record_t *rec)
{
  if (memcmp(rec->magic, SL1_STATE_MAGIC, sizeof(rec->magic)) != 0)
  {
    return false;
  }
  if ((rec->version != SL1_STATE_VERSION) || (rec->reserved[0] != 0u) || (rec->reserved[1] != 0u) ||
      (rec->reserved[2] != 0u))
  {
    return false;
  }
  for (uint32_t i = 0; i < SL1_STATE_ENTRIES; i++)
  {
    if ((rec->entries[i].reserved[0] != 0u) || (rec->entries[i].reserved[1] != 0u) ||
        (rec->entries[i].reserved[2] != 0u))
    {
      return false;
    }
  }
  const uint32_t crc = crc32_compute(rec, offsetof(sl_state_record_t, crc32));
  return crc == rec->crc32;
}

/* ------------------------------------------------------------------ */
/* Replay state persistence                                            */
/* ------------------------------------------------------------------ */

#ifndef PICO_BUILD
static uint8_t s_host_state[KEY_STORE_SECTOR_SIZE];
static bool s_host_state_init = false;
static bool s_host_fail_state_write = false;

static void host_state_ensure_init(void)
{
  if (!s_host_state_init)
  {
    memset(s_host_state, 0xFF, sizeof(s_host_state));
    s_host_state_init = true;
  }
}

void secure_link_host_reset(void)
{
  memset(s_host_state, 0xFF, sizeof(s_host_state));
  s_host_state_init = true;
  s_host_fail_state_write = false;
  secure_link_zeroize(&s_ctx, sizeof(s_ctx));
}

void secure_link_host_fail_state_writes(bool fail)
{
  s_host_fail_state_write = fail;
}

bool secure_link_host_read_state_sector(uint8_t *out, size_t len)
{
  host_state_ensure_init();
  if ((out == NULL) || (len > sizeof(s_host_state)))
  {
    return false;
  }
  memcpy(out, s_host_state, len);
  return true;
}

bool secure_link_host_write_state_sector(const uint8_t *sector, size_t len)
{
  host_state_ensure_init();
  if ((sector == NULL) || (len > sizeof(s_host_state)))
  {
    return false;
  }
  memset(s_host_state, 0xFF, sizeof(s_host_state));
  memcpy(s_host_state, sector, len);
  return true;
}
#endif

static bool state_read(sl_state_record_t *rec)
{
#ifdef PICO_BUILD
  memcpy(rec, (const void *)(uintptr_t)SECURE_LINK_STATE_BASE, sizeof(*rec));
  return true;
#else
  host_state_ensure_init();
  memcpy(rec, s_host_state, sizeof(*rec));
  return true;
#endif
}

static bool state_write(const sl_state_record_t *rec)
{
#ifdef PICO_BUILD
  uint8_t page[FLASH_PAGE_SIZE];
  memset(page, 0xFF, sizeof(page));
  memcpy(page, rec, sizeof(*rec));
  const uint32_t flash_off = SECURE_LINK_STATE_BASE - INTERNAL_FLASH_BASE;
  const uint32_t ints = save_and_disable_interrupts();
  flash_range_erase(flash_off, FLASH_SECTOR_SIZE);
  flash_range_program(flash_off, page, sizeof(page));
  restore_interrupts(ints);
  return memcmp((const void *)(uintptr_t)SECURE_LINK_STATE_BASE, rec, sizeof(*rec)) == 0;
#else
  host_state_ensure_init();
  if (s_host_fail_state_write)
  {
    return false;
  }
  memset(s_host_state, 0xFF, sizeof(s_host_state));
  memcpy(s_host_state, rec, sizeof(*rec));
  return true;
#endif
}

/* ------------------------------------------------------------------ */
/* Key lookup and envelope helpers                                     */
/* ------------------------------------------------------------------ */

static int find_key_index(uint8_t key_id)
{
  for (uint8_t i = 0; i < s_ctx.num_keys; i++)
  {
    if (s_ctx.key_ids[i] == key_id)
    {
      return (int)i;
    }
  }
  return -1;
}

static uint8_t flags_for_msg_type(uint8_t msg_type)
{
  (void)msg_type;
  return 0u;
}

static secure_link_status_t build_envelope(uint8_t msg_type, uint8_t src, uint8_t dst,
                                           uint8_t sport, uint8_t dport, const uint8_t *plain,
                                           size_t plain_len, uint8_t *env, size_t env_cap,
                                           size_t *env_len)
{
  if (!s_ctx.ready)
  {
    return SECURE_LINK_ERR_NOT_READY;
  }
  if ((plain == NULL) || (env == NULL) || (env_len == NULL) || (plain_len == 0u) ||
      (plain_len > SECURE_LINK_MAX_PLAINTEXT))
  {
    return SECURE_LINK_ERR_INVALID_ARG;
  }
  const size_t total = plain_len + SECURE_LINK_OVERHEAD;
  if (env_cap < total)
  {
    return SECURE_LINK_ERR_BUFFER;
  }
  if (s_ctx.tx_seq == UINT64_MAX)
  {
    return SECURE_LINK_ERR_STORAGE;
  }
  const uint64_t seq = s_ctx.tx_seq + 1u;

  env[0] = SECURE_LINK_VERSION;
  env[1] = msg_type;
  env[2] = s_ctx.key_ids[s_ctx.primary_idx];
  env[3] = flags_for_msg_type(msg_type);
  store32_be(&env[4], s_ctx.boot_id);
  store64_be(&env[8], seq);

  uint8_t nonce[SL1_AEAD_NONCE_SIZE];
  memcpy(&nonce[0], &env[4], 4u);
  memcpy(&nonce[4], &env[8], 8u);

  uint8_t aad[20];
  memcpy(&aad[0], env, SECURE_LINK_HEADER_SIZE);
  aad[16] = src;
  aad[17] = dst;
  aad[18] = sport;
  aad[19] = dport;

  const uint8_t *cipher = env + SECURE_LINK_HEADER_SIZE;
  uint8_t *tag = &env[SECURE_LINK_HEADER_SIZE + plain_len];
  if (!sl1_chacha20_poly1305_encrypt(s_ctx.key_down[s_ctx.primary_idx], nonce, aad, sizeof(aad),
                                     plain, plain_len, (uint8_t *)cipher, tag))
  {
    return SECURE_LINK_ERR_CRYPTO;
  }

  s_ctx.tx_seq = seq;
  *env_len = total;
  return SECURE_LINK_OK;
}

secure_link_status_t secure_link_build_telemetry_envelope(const uint8_t *plain, size_t plain_len,
                                                          uint8_t *env, size_t env_cap,
                                                          size_t *env_len)
{
  return build_envelope(SECURE_LINK_MSG_TELEMETRY, SECURE_LINK_OBC_ADDRESS, SECURE_LINK_GS_ADDRESS,
                        SECURE_LINK_TELEMETRY_PORT, SECURE_LINK_TELEMETRY_PORT, plain, plain_len,
                        env, env_cap, env_len);
}

secure_link_status_t secure_link_build_response_envelope(const uint8_t *plain, size_t plain_len,
                                                         uint8_t *env, size_t env_cap,
                                                         size_t *env_len)
{
  return build_envelope(SECURE_LINK_MSG_RESPONSE, SECURE_LINK_OBC_ADDRESS, SECURE_LINK_GS_ADDRESS,
                        SECURE_LINK_COMMAND_PORT, SECURE_LINK_COMMAND_PORT, plain, plain_len, env,
                        env_cap, env_len);
}

/* ------------------------------------------------------------------ */
/* Init / send locking                                                 */
/* ------------------------------------------------------------------ */

static secure_link_status_t map_key_store_error(key_store_status_t st)
{
  switch (st)
  {
  case KEY_STORE_ERR_NOT_PROVISIONED:
    return SECURE_LINK_ERR_NOT_PROVISIONED;
  case KEY_STORE_ERR_CORRUPT:
    return SECURE_LINK_ERR_CORRUPT;
  case KEY_STORE_ERR_UNSUPPORTED:
    return SECURE_LINK_ERR_UNSUPPORTED;
  case KEY_STORE_ERR_INVALID_ARG:
    return SECURE_LINK_ERR_INVALID_ARG;
  case KEY_STORE_ERR_STORAGE:
  default:
    return SECURE_LINK_ERR_STORAGE;
  }
}

secure_link_status_t secure_link_init(void)
{
  secure_link_zeroize(&s_ctx, sizeof(s_ctx));

  key_store_data_t ks;
  key_store_status_t ks_st = key_store_load(&ks);
  if (ks_st != KEY_STORE_OK)
  {
    secure_link_zeroize(&ks, sizeof(ks));
    return map_key_store_error(ks_st);
  }
  if ((ks.num_keys < 1u) || (ks.num_keys > KEY_STORE_MAX_KEYS))
  {
    secure_link_zeroize(&ks, sizeof(ks));
    return SECURE_LINK_ERR_CORRUPT;
  }

  for (uint8_t i = 0; i < ks.num_keys; i++)
  {
    const uint8_t *psk = ks.keys[i].psk;
    s_ctx.key_ids[i] = ks.keys[i].key_id;
    sl1_hkdf_sha256(psk, KEY_STORE_PSK_SIZE, (const uint8_t *)SL1_HKDF_SALT,
                    sizeof(SL1_HKDF_SALT) - 1u, (const uint8_t *)SL1_HKDF_INFO_UP,
                    sizeof(SL1_HKDF_INFO_UP) - 1u, s_ctx.key_up[i], SL1_AEAD_KEY_SIZE);
    sl1_hkdf_sha256(psk, KEY_STORE_PSK_SIZE, (const uint8_t *)SL1_HKDF_SALT,
                    sizeof(SL1_HKDF_SALT) - 1u, (const uint8_t *)SL1_HKDF_INFO_DOWN,
                    sizeof(SL1_HKDF_INFO_DOWN) - 1u, s_ctx.key_down[i], SL1_AEAD_KEY_SIZE);
  }
  s_ctx.num_keys = ks.num_keys;
  s_ctx.primary_idx = 0u;
  secure_link_zeroize(&ks, sizeof(ks));

  uint32_t boot_id = 0;
  ks_st = key_store_boot_id_increment(&boot_id);
  if (ks_st != KEY_STORE_OK)
  {
    secure_link_zeroize(&s_ctx, sizeof(s_ctx));
    return map_key_store_error(ks_st);
  }
  s_ctx.boot_id = boot_id;
  s_ctx.tx_seq = 0u;

  sl_state_record_t rec;
  if (!state_read(&rec))
  {
    secure_link_zeroize(&s_ctx, sizeof(s_ctx));
    return SECURE_LINK_ERR_STORAGE;
  }
  if (all_ff((const uint8_t *)&rec, sizeof(rec)))
  {
    state_record_init(&s_ctx.state);
    s_ctx.state_valid = true;
  }
  else if (state_record_valid(&rec))
  {
    memcpy(&s_ctx.state, &rec, sizeof(rec));
    s_ctx.state_valid = true;
  }
  else
  {
    /* Fail closed for command acceptance; telemetry TX may still run. */
    state_record_init(&s_ctx.state);
    s_ctx.state_valid = false;
  }

#ifdef PICO_BUILD
  if (s_tx_lock == NULL)
  {
    s_tx_lock = xSemaphoreCreateMutex();
  }
  if (s_tx_lock == NULL)
  {
    secure_link_zeroize(&s_ctx, sizeof(s_ctx));
    return SECURE_LINK_ERR_STORAGE;
  }
#endif

  s_ctx.ready = true;
  return SECURE_LINK_OK;
}

bool secure_link_is_ready(void)
{
  return s_ctx.ready;
}

void secure_link_tx_lock(void)
{
#ifdef PICO_BUILD
  if (s_tx_lock != NULL)
  {
    (void)xSemaphoreTake(s_tx_lock, portMAX_DELAY);
  }
#endif
}

void secure_link_tx_unlock(void)
{
#ifdef PICO_BUILD
  if (s_tx_lock != NULL)
  {
    (void)xSemaphoreGive(s_tx_lock);
  }
#endif
}

/* ------------------------------------------------------------------ */
/* Command receive: decrypt, verify and persist replay state           */
/* ------------------------------------------------------------------ */

static sl_state_entry_t *state_entry_for_key(sl_state_record_t *rec, uint8_t key_id, bool create)
{
  for (uint32_t i = 0; i < SL1_STATE_ENTRIES; i++)
  {
    if (rec->entries[i].key_id == key_id)
    {
      return &rec->entries[i];
    }
  }
  if (!create)
  {
    return NULL;
  }
  for (uint32_t i = 0; i < SL1_STATE_ENTRIES; i++)
  {
    if (rec->entries[i].key_id == 0u)
    {
      memset(&rec->entries[i], 0, sizeof(rec->entries[i]));
      rec->entries[i].key_id = key_id;
      return &rec->entries[i];
    }
  }
  return NULL;
}

/*
 * secure_link_decrypt_command — authenticate and decrypt one Secure Link v1
 * command envelope received over CSP.
 *
 * Envelope layout (see docs/protocol/SECURE_LINK_V1.md):
 *   [0]      version (SECURE_LINK_VERSION)
 *   [1]      message type (SECURE_LINK_MSG_COMMAND)
 *   [2]      key_id used to derive the uplink session key
 *   [3]      flags, must be 0
 *   [4..7]   boot_id, big-endian (also the first 4 nonce bytes)
 *   [8..15]  sequence number, big-endian (also nonce bytes 4..11)
 *   [16..]   ChaCha20-Poly1305 ciphertext followed by the 16-byte tag
 *
 * The AAD is the 16-byte envelope header followed by the CSP source,
 * destination, source port and destination port (20 bytes total).
 *
 * Order of checks: session ready -> envelope bounds/version/type ->
 * CSP addressing (ground station to OBC, command port) -> provisioned
 * uplink key for key_id -> replay state for (boot_id, seq) strictly
 * newer than the last accepted one -> AEAD authentication/decryption.
 *
 * The replay state is persisted (CRC-protected record) before the caller
 * receives the plaintext, so an OBC reset cannot accept the same command
 * twice. Any failure after decryption zeroizes the output buffer; on
 * success *plain_len is set to the plaintext length and SECURE_LINK_OK is
 * returned.
 */
secure_link_status_t secure_link_decrypt_command(const uint8_t *env, size_t env_len, uint8_t src,
                                                 uint8_t dst, uint8_t sport, uint8_t dport,
                                                 uint8_t *plain, size_t plain_cap,
                                                 size_t *plain_len)
{
  if (plain_len != NULL)
  {
    *plain_len = 0u;
  }

  /* 1. Session ready and envelope bounds; no key material used yet. */
  if (!s_ctx.ready)
  {
    return SECURE_LINK_ERR_NOT_READY;
  }
  if ((env == NULL) || (plain == NULL) || (plain_len == NULL) || (env_len < SECURE_LINK_OVERHEAD) ||
      (env_len > SECURE_LINK_MAX_ENVELOPE))
  {
    return SECURE_LINK_ERR_INVALID_ARG;
  }

  /* 2. Header semantics: version, command message type, reserved flag. */
  if (env[0] != SECURE_LINK_VERSION)
  {
    return SECURE_LINK_ERR_UNSUPPORTED;
  }
  if ((env[1] != SECURE_LINK_MSG_COMMAND) || (env[3] != 0u))
  {
    return SECURE_LINK_ERR_MALFORMED;
  }

  /* 3. Only ground-station -> OBC traffic on the command port is valid. */
  if ((src != SECURE_LINK_GS_ADDRESS) || (dst != SECURE_LINK_OBC_ADDRESS) ||
      (sport != SECURE_LINK_COMMAND_PORT) || (dport != SECURE_LINK_COMMAND_PORT))
  {
    return SECURE_LINK_ERR_MALFORMED;
  }

  /* 4. Resolve the provisioned uplink key; unknown ids are rejected. */
  const uint8_t key_id = env[2];
  const int key_idx = find_key_index(key_id);
  if (key_idx < 0)
  {
    return SECURE_LINK_ERR_UNKNOWN_KEY;
  }

  const uint32_t boot_id = load32_be(&env[4]);
  const uint64_t seq = load64_be(&env[8]);
  if ((boot_id == 0u) || (seq == 0u))
  {
    return SECURE_LINK_ERR_MALFORMED;
  }
  if (!s_ctx.state_valid)
  {
    return SECURE_LINK_ERR_CORRUPT;
  }

  const size_t cipher_len = env_len - SECURE_LINK_OVERHEAD;
  if (plain_cap < cipher_len)
  {
    return SECURE_LINK_ERR_BUFFER;
  }

  /* 5. Monotonic replay rule per key_id: a newer boot_id, or the same
   *    boot_id with a strictly greater sequence number. */
  const sl_state_entry_t *entry = state_entry_for_key(&s_ctx.state, key_id, false);
  if (entry != NULL)
  {
    if ((boot_id < entry->last_boot_id) ||
        ((boot_id == entry->last_boot_id) && (seq <= entry->last_seq)))
    {
      return SECURE_LINK_ERR_REPLAY;
    }
  }

  /* 6. Nonce = boot_id || seq; AAD binds the envelope header and the CSP
   *    endpoints so a packet cannot be replayed on another address/port. */
  uint8_t nonce[SL1_AEAD_NONCE_SIZE];
  memcpy(&nonce[0], &env[4], 4u);
  memcpy(&nonce[4], &env[8], 8u);

  uint8_t aad[20];
  memcpy(&aad[0], env, SECURE_LINK_HEADER_SIZE);
  aad[16] = src;
  aad[17] = dst;
  aad[18] = sport;
  aad[19] = dport;

  const uint8_t *cipher = env + SECURE_LINK_HEADER_SIZE;
  const uint8_t *tag = &env[SECURE_LINK_HEADER_SIZE + cipher_len];
  if (!sl1_chacha20_poly1305_decrypt(s_ctx.key_up[key_idx], nonce, aad, sizeof(aad), cipher,
                                     cipher_len, tag, plain))
  {
    secure_link_zeroize(plain, cipher_len);
    return SECURE_LINK_ERR_AUTH;
  }

  /* 7. Persist the updated replay state BEFORE returning the plaintext. */
  sl_state_record_t updated;
  memcpy(&updated, &s_ctx.state, sizeof(updated));
  sl_state_entry_t *new_entry = state_entry_for_key(&updated, key_id, true);
  if (new_entry == NULL)
  {
    secure_link_zeroize(plain, cipher_len);
    return SECURE_LINK_ERR_STORAGE;
  }
  new_entry->last_boot_id = boot_id;
  new_entry->last_seq = seq;
  updated.crc32 = crc32_compute(&updated, offsetof(sl_state_record_t, crc32));

  if (!state_write(&updated))
  {
    secure_link_zeroize(plain, cipher_len);
    return SECURE_LINK_ERR_STORAGE;
  }

  /* 8. Publish the new replay state and only then reveal the plaintext. */
  memcpy(&s_ctx.state, &updated, sizeof(updated));
  s_ctx.state_valid = true;
  *plain_len = cipher_len;
  return SECURE_LINK_OK;
}
