/**
 * @file ota_verify.c
 * @brief RP2350 picotool-compatible signed firmware image verification.
 *
 * See include/ota_verify.h for the exact acceptance rules.
 */

#include "ota_verify.h"

#include "ota_sha256.h"
#include "uECC.h"

#include <string.h>

#ifdef BOOTLOADER_TRACE
extern void bootloader_trace_hook(uint32_t tag, uint32_t value);
  #define OTA_VERIFY_TRACE(tag, value) bootloader_trace_hook((tag), (value))
#else
  #define OTA_VERIFY_TRACE(tag, value) ((void)0)
#endif

/* PICOBIN format constants (see pico-sdk boot/picobin.h). */
#define PICOBIN_MARKER_START 0xffffded3u
#define PICOBIN_MARKER_END 0xab123579u

#define PICOBIN_ITEM_IMAGE_TYPE 0x42u
#define PICOBIN_ITEM_VECTOR_TABLE 0x03u
#define PICOBIN_ITEM_ENTRY_POINT 0x44u
#define PICOBIN_ITEM_ROLLING_WINDOW_DELTA 0x05u
#define PICOBIN_ITEM_LOAD_MAP 0x06u
#define PICOBIN_ITEM_HASH_DEF 0x47u
#define PICOBIN_ITEM_VERSION 0x48u
#define PICOBIN_ITEM_SIGNATURE 0x09u
#define PICOBIN_ITEM_HASH_VALUE 0x4bu
#define PICOBIN_ITEM_LAST 0xffu

#define PICOBIN_HASH_SHA256 1u
#define PICOBIN_SIGNATURE_SECP256K1 1u

#define PICOBIN_IMAGE_TYPE_EXE 1u
#define PICOBIN_IMAGE_TYPE_CHIP_RP2350 1u

/* Hash chunk size for streaming payload reads. */
#define OTA_VERIFY_CHUNK_BYTES 256u

typedef struct
{
  uint32_t storage_raw; /**< Raw first word: 0 = clear/pin entry, else data */
  uint32_t runtime;
  uint32_t size;
} load_map_entry_t;

static uint32_t rd32le(const uint8_t *p)
{
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr32le(uint8_t *p, uint32_t v)
{
  p[0] = (uint8_t)(v & 0xffu);
  p[1] = (uint8_t)((v >> 8) & 0xffu);
  p[2] = (uint8_t)((v >> 16) & 0xffu);
  p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static bool fp_is_blank(const uint8_t fp[OTA_VERIFY_FINGERPRINT_SIZE])
{
  bool all_zero = true;
  bool all_ff = true;
  for (uint32_t i = 0u; i < OTA_VERIFY_FINGERPRINT_SIZE; i++)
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

/**
 * @brief Decode an item's word length from its header word.
 *
 * Layout matches picotool's item::decode_size(): the low byte is the item
 * type; bit 7 of that byte selects a 16-bit size field in bits 8..23.
 */
static bool decode_item_size(uint32_t header, uint32_t *size_out)
{
  const uint32_t type = header & 0xffu;
  uint32_t size;
  if ((type & 0x80u) != 0u)
  {
    size = (header >> 8) & 0xffffu;
  }
  else
  {
    size = (header >> 8) & 0xffu;
  }
  if (size == 0u)
  {
    return false;
  }
  *size_out = size;
  return true;
}

typedef struct
{
  uint32_t payload_size;
  uint32_t block_size;
  uint32_t block_words;
  uint32_t hash_words;
  uint32_t sig_index;
  uint32_t hash_value_index;
  bool has_hash_value;
  bool has_version;
  bool has_rollback;
  uint16_t major;
  uint16_t minor;
  uint16_t rollback;
  load_map_entry_t entries[OTA_VERIFY_MAX_LOAD_ENTRIES];
  uint32_t num_entries;
  uint8_t pubkey[OTA_VERIFY_PUBKEY_SIZE];
  uint8_t signature[OTA_VERIFY_SIGNATURE_SIZE];
  uint8_t hash_value[OTA_VERIFY_HASH_SIZE];
} parsed_block_t;

static ota_verify_status_t parse_block(const uint8_t *block, uint32_t block_words,
                                       uint32_t total_size, parsed_block_t *out)
{
  memset(out, 0, sizeof(*out));

  if (block_words < 8u)
  {
    return OTA_VERIFY_ERR_BLOCK_FORMAT;
  }
  if (rd32le(block) != PICOBIN_MARKER_START)
  {
    return OTA_VERIFY_ERR_BLOCK_FORMAT;
  }
  if (rd32le(block + ((size_t)(block_words - 1u) * 4u)) != PICOBIN_MARKER_END)
  {
    return OTA_VERIFY_ERR_BLOCK_FORMAT;
  }

  const uint32_t last_idx = block_words - 3u;
  const uint32_t last_header = rd32le(block + ((size_t)last_idx * 4u));
  if ((last_header & 0xffu) != PICOBIN_ITEM_LAST)
  {
    return OTA_VERIFY_ERR_BLOCK_FORMAT;
  }
  if (((last_header >> 8) & 0xffffu) != last_idx - 1u)
  {
    return OTA_VERIFY_ERR_BLOCK_FORMAT;
  }

  bool image_type_seen = false;
  bool version_seen = false;
  bool load_map_seen = false;
  bool hash_def_seen = false;
  bool sig_seen = false;
  bool hash_value_seen = false;
  uint32_t hash_def_end = 0u;

  uint32_t idx = 1u;
  while (idx < last_idx)
  {
    const uint32_t header = rd32le(block + ((size_t)idx * 4u));
    const uint32_t type = header & 0xffu;
    uint32_t size_words = 0u;
    if (!decode_item_size(header, &size_words))
    {
      return OTA_VERIFY_ERR_BLOCK_FORMAT;
    }
    if ((idx + size_words) > last_idx)
    {
      return OTA_VERIFY_ERR_BLOCK_FORMAT;
    }

    switch (type)
    {
    case PICOBIN_ITEM_IMAGE_TYPE:
    {
      if (image_type_seen || (size_words != 1u))
      {
        return OTA_VERIFY_ERR_BLOCK_FORMAT;
      }
      const uint32_t flags = header >> 16;
      if ((flags & 0x000fu) != PICOBIN_IMAGE_TYPE_EXE)
      {
        return OTA_VERIFY_ERR_UNSUPPORTED;
      }
      if (((flags >> 12) & 0x7u) != PICOBIN_IMAGE_TYPE_CHIP_RP2350)
      {
        return OTA_VERIFY_ERR_UNSUPPORTED;
      }
      image_type_seen = true;
      break;
    }
    case PICOBIN_ITEM_VECTOR_TABLE:
    {
      if (size_words != 2u)
      {
        return OTA_VERIFY_ERR_BLOCK_FORMAT;
      }
      break;
    }
    case PICOBIN_ITEM_ENTRY_POINT:
    {
      if (size_words != 3u)
      {
        return OTA_VERIFY_ERR_BLOCK_FORMAT;
      }
      break;
    }
    case PICOBIN_ITEM_ROLLING_WINDOW_DELTA:
    {
      if (size_words != 1u)
      {
        return OTA_VERIFY_ERR_BLOCK_FORMAT;
      }
      break;
    }
    case PICOBIN_ITEM_VERSION:
    {
      if (version_seen || (size_words < 2u))
      {
        return OTA_VERIFY_ERR_BLOCK_FORMAT;
      }
      const uint32_t major_minor = rd32le(block + ((size_t)(idx + 1u) * 4u));
      out->major = (uint16_t)(major_minor >> 16);
      out->minor = (uint16_t)(major_minor & 0xffffu);
      const uint32_t otp_rows = header >> 24;
      uint32_t expected_size = 2u;
      if (otp_rows > 0u)
      {
        expected_size = 2u + ((otp_rows + 2u) / 2u);
        if (size_words != expected_size)
        {
          return OTA_VERIFY_ERR_BLOCK_FORMAT;
        }
        out->rollback = (uint16_t)(rd32le(block + ((size_t)(idx + 2u) * 4u)) & 0xffffu);
        out->has_rollback = true;
      }
      else if (size_words != expected_size)
      {
        return OTA_VERIFY_ERR_BLOCK_FORMAT;
      }
      out->has_version = true;
      version_seen = true;
      break;
    }
    case PICOBIN_ITEM_LOAD_MAP:
    {
      if (load_map_seen)
      {
        return OTA_VERIFY_ERR_BLOCK_FORMAT;
      }
      const uint32_t num_entries = (header >> 24) & 0x7fu;
      if ((num_entries == 0u) || (num_entries > OTA_VERIFY_MAX_LOAD_ENTRIES))
      {
        return OTA_VERIFY_ERR_LOAD_MAP;
      }
      if (size_words != (1u + (3u * num_entries)))
      {
        return OTA_VERIFY_ERR_LOAD_MAP;
      }
      out->num_entries = num_entries;
      for (uint32_t i = 0u; i < num_entries; i++)
      {
        const size_t base = (size_t)idx + 1u + ((size_t)i * 3u);
        out->entries[i].storage_raw = rd32le(block + (base * 4u));
        out->entries[i].runtime = rd32le(block + ((base + 1u) * 4u));
        out->entries[i].size = rd32le(block + ((base + 2u) * 4u));
      }
      load_map_seen = true;
      break;
    }
    case PICOBIN_ITEM_HASH_DEF:
    {
      if (hash_def_seen || (size_words != 2u))
      {
        return OTA_VERIFY_ERR_HASH_DEF;
      }
      const uint32_t hash_type = header >> 24;
      if (hash_type != PICOBIN_HASH_SHA256)
      {
        return OTA_VERIFY_ERR_UNSUPPORTED;
      }
      const uint32_t words_to_hash = rd32le(block + ((size_t)(idx + 1u) * 4u));
      if (words_to_hash != (idx + 2u))
      {
        return OTA_VERIFY_ERR_HASH_DEF;
      }
      out->hash_words = words_to_hash;
      hash_def_end = idx + 2u;
      hash_def_seen = true;
      break;
    }
    case PICOBIN_ITEM_SIGNATURE:
    {
      if (sig_seen)
      {
        return OTA_VERIFY_ERR_BLOCK_FORMAT;
      }
      const uint32_t sig_type = header >> 24;
      if (sig_type != PICOBIN_SIGNATURE_SECP256K1)
      {
        return OTA_VERIFY_ERR_UNSUPPORTED;
      }
      if (size_words != (1u + 16u + 16u))
      {
        return OTA_VERIFY_ERR_BLOCK_FORMAT;
      }
      for (uint32_t i = 0u; i < 16u; i++)
      {
        wr32le(&out->pubkey[(size_t)i * 4u], rd32le(block + ((size_t)(idx + 1u + i) * 4u)));
        wr32le(&out->signature[(size_t)i * 4u], rd32le(block + ((size_t)(idx + 17u + i) * 4u)));
      }
      out->sig_index = idx;
      sig_seen = true;
      break;
    }
    case PICOBIN_ITEM_HASH_VALUE:
    {
      if (hash_value_seen || (size_words != (1u + 8u)))
      {
        return OTA_VERIFY_ERR_BLOCK_FORMAT;
      }
      for (uint32_t i = 0u; i < 8u; i++)
      {
        wr32le(&out->hash_value[(size_t)i * 4u], rd32le(block + ((size_t)(idx + 1u + i) * 4u)));
      }
      out->hash_value_index = idx;
      out->has_hash_value = true;
      hash_value_seen = true;
      break;
    }
    default:
      return OTA_VERIFY_ERR_BLOCK_FORMAT;
    }
    idx += size_words;
  }

  if (idx != last_idx)
  {
    return OTA_VERIFY_ERR_BLOCK_FORMAT;
  }
  if (!load_map_seen || !hash_def_seen || !sig_seen || !version_seen)
  {
    return OTA_VERIFY_ERR_MISSING_ITEM;
  }
  if (!out->has_rollback)
  {
    return OTA_VERIFY_ERR_NO_ROLLBACK;
  }
  if (out->sig_index < hash_def_end)
  {
    return OTA_VERIFY_ERR_BLOCK_FORMAT;
  }
  if (out->has_hash_value && (out->hash_value_index < hash_def_end))
  {
    return OTA_VERIFY_ERR_BLOCK_FORMAT;
  }
  if (hash_def_end > last_idx)
  {
    return OTA_VERIFY_ERR_HASH_DEF;
  }

  const uint32_t block_size = block_words * 4u;
  if ((block_size > total_size) || ((total_size - block_size) == 0u))
  {
    return OTA_VERIFY_ERR_BLOCK_FORMAT;
  }
  out->payload_size = total_size - block_size;
  out->block_size = block_size;
  out->block_words = block_words;
  return OTA_VERIFY_OK;
}

static ota_verify_status_t hash_payload(void *ctx, ota_read_fn read_fn,
                                        const parsed_block_t *parsed, const uint8_t *block,
                                        uint8_t digest[OTA_SHA256_DIGEST_SIZE])
{
  OTA_VERIFY_TRACE(90u, parsed->payload_size);
  ota_sha256_ctx_t sha;
  ota_sha256_init(&sha);

  uint32_t payload_offset = 0u;
  uint32_t hashed_payload = 0u;

  for (uint32_t i = 0u; i < parsed->num_entries; i++)
  {
    const load_map_entry_t *e = &parsed->entries[i];
    if (e->storage_raw == 0u)
    {
      /* Clear/pin entry: bootrom hashes the 32-bit size word. */
      uint8_t size_le[4];
      wr32le(size_le, e->size);
      ota_sha256_update(&sha, size_le, 4u);
      continue;
    }
    if ((e->size == 0u) || (e->size > (parsed->payload_size - hashed_payload)))
    {
      return OTA_VERIFY_ERR_LOAD_MAP;
    }
    uint32_t remaining = e->size;
    while (remaining > 0u)
    {
      uint8_t chunk[OTA_VERIFY_CHUNK_BYTES];
      const uint32_t take =
          (remaining > OTA_VERIFY_CHUNK_BYTES) ? OTA_VERIFY_CHUNK_BYTES : remaining;
      const bool first_chunk = (hashed_payload == 0u);
      if (first_chunk)
      {
        OTA_VERIFY_TRACE(96u, take);
      }
      if (read_fn(ctx, payload_offset, chunk, take) != 0)
      {
        return OTA_VERIFY_ERR_READ;
      }
      if (first_chunk)
      {
        OTA_VERIFY_TRACE(97u, 0u);
      }
      ota_sha256_update(&sha, chunk, take);
      if (first_chunk)
      {
        OTA_VERIFY_TRACE(98u, 0u);
      }
      payload_offset += take;
      hashed_payload += take;
      remaining -= take;
      if ((hashed_payload == 1024u) || (hashed_payload == 102400u) || (hashed_payload == 307200u) ||
          (hashed_payload == 460800u))
      {
        OTA_VERIFY_TRACE(92u, hashed_payload);
      }
    }
    OTA_VERIFY_TRACE(91u, hashed_payload);
  }

  if (hashed_payload != parsed->payload_size)
  {
    return OTA_VERIFY_ERR_LOAD_MAP;
  }

  OTA_VERIFY_TRACE(93u, 0u);
  ota_sha256_update(&sha, block, (size_t)parsed->hash_words * 4u);
  OTA_VERIFY_TRACE(94u, 0u);
  ota_sha256_final(&sha, digest);
  OTA_VERIFY_TRACE(95u, 0u);
  return OTA_VERIFY_OK;
}

ota_verify_status_t ota_verify_reader(void *ctx, ota_read_fn read_fn, uint32_t total_size,
                                      const uint8_t trusted_fp[OTA_VERIFY_FINGERPRINT_SIZE],
                                      ota_image_info_t *info)
{
  if ((read_fn == NULL) || (trusted_fp == NULL) || (info == NULL))
  {
    return OTA_VERIFY_ERR_INVALID_ARG;
  }
  if (fp_is_blank(trusted_fp))
  {
    return OTA_VERIFY_ERR_INVALID_ARG;
  }
  if (total_size < OTA_VERIFY_MIN_IMAGE_BYTES)
  {
    return OTA_VERIFY_ERR_TOO_SMALL;
  }
  if ((total_size % 4u) != 0u)
  {
    return OTA_VERIFY_ERR_BLOCK_FORMAT;
  }

  OTA_VERIFY_TRACE(80u, total_size);
  uint8_t tail[12];
  if (read_fn(ctx, total_size - (uint32_t)sizeof(tail), tail, (uint32_t)sizeof(tail)) != 0)
  {
    return OTA_VERIFY_ERR_READ;
  }
  OTA_VERIFY_TRACE(81u, 0u);
  const uint32_t last_header = rd32le(tail);
  const uint32_t end_marker = rd32le(tail + 8);
  if (end_marker != PICOBIN_MARKER_END)
  {
    return OTA_VERIFY_ERR_BLOCK_FORMAT;
  }
  if ((last_header & 0xffu) != PICOBIN_ITEM_LAST)
  {
    return OTA_VERIFY_ERR_BLOCK_FORMAT;
  }
  const uint32_t block_words = ((last_header >> 8) & 0xffffu) + 4u;
  const uint32_t block_size = block_words * 4u;
  if ((block_size < 32u) || (block_size > OTA_VERIFY_BLOCK_MAX_BYTES) || (block_size > total_size))
  {
    return OTA_VERIFY_ERR_BLOCK_FORMAT;
  }

  uint8_t block[OTA_VERIFY_BLOCK_MAX_BYTES];
  const uint32_t block_offset = total_size - block_size;
  if (read_fn(ctx, block_offset, block, block_size) != 0)
  {
    return OTA_VERIFY_ERR_READ;
  }
  OTA_VERIFY_TRACE(82u, block_size);
  if (rd32le(block + ((size_t)(block_words - 1u) * 4u)) != PICOBIN_MARKER_END)
  {
    return OTA_VERIFY_ERR_BLOCK_FORMAT;
  }
  if (rd32le(block + ((size_t)(block_words - 3u) * 4u)) != last_header)
  {
    return OTA_VERIFY_ERR_BLOCK_FORMAT;
  }

  parsed_block_t parsed;
  ota_verify_status_t st = parse_block(block, block_words, total_size, &parsed);
  OTA_VERIFY_TRACE(83u, (uint32_t)st);
  if (st != OTA_VERIFY_OK)
  {
    return st;
  }

  uint8_t digest[OTA_SHA256_DIGEST_SIZE];
  OTA_VERIFY_TRACE(84u, 0u);
  st = hash_payload(ctx, read_fn, &parsed, block, digest);
  OTA_VERIFY_TRACE(85u, (uint32_t)st);
  if (st != OTA_VERIFY_OK)
  {
    return st;
  }

  if (parsed.has_hash_value && (memcmp(digest, parsed.hash_value, OTA_VERIFY_HASH_SIZE) != 0))
  {
    OTA_VERIFY_TRACE(86u, 1u);
    return OTA_VERIFY_ERR_HASH_VALUE;
  }

  uint8_t pubkey_fp[OTA_VERIFY_FINGERPRINT_SIZE];
  OTA_VERIFY_TRACE(86u, 2u);
  ota_verify_fingerprint(parsed.pubkey, pubkey_fp);
  if (memcmp(pubkey_fp, trusted_fp, OTA_VERIFY_FINGERPRINT_SIZE) != 0)
  {
    OTA_VERIFY_TRACE(86u, 3u);
    return OTA_VERIFY_ERR_FINGERPRINT;
  }

  OTA_VERIFY_TRACE(87u, 0u);
  const int ecc_ok = uECC_verify(parsed.pubkey, digest, OTA_SHA256_DIGEST_SIZE, parsed.signature,
                                 uECC_secp256k1());
  OTA_VERIFY_TRACE(88u, (uint32_t)ecc_ok);
  if (ecc_ok != 1)
  {
    return OTA_VERIFY_ERR_SIGNATURE;
  }

  memset(info, 0, sizeof(*info));
  info->major = parsed.major;
  info->minor = parsed.minor;
  info->rollback = parsed.rollback;
  info->has_rollback = parsed.has_rollback;
  info->payload_size = parsed.payload_size;
  info->block_size = parsed.block_size;
  memcpy(info->key_fingerprint, pubkey_fp, OTA_VERIFY_FINGERPRINT_SIZE);
  return OTA_VERIFY_OK;
}

typedef struct
{
  const uint8_t *base;
  uint32_t size;
} mem_ctx_t;

/* cppcheck-suppress constParameterCallback -- signature is fixed by ota_read_fn */
static int mem_read(void *ctx, uint32_t offset, uint8_t *buf,
                    uint32_t len)  // NOLINT(readability-non-const-parameter)
{
  const mem_ctx_t *m = (const mem_ctx_t *)ctx;
  if ((m == NULL) || (buf == NULL))
  {
    return -1;
  }
  if ((offset > m->size) || (len > (m->size - offset)))
  {
    return -1;
  }
  memcpy(buf, m->base + offset, len);
  return 0;
}

ota_verify_status_t ota_verify_image(const uint8_t *image, uint32_t total_size,
                                     const uint8_t trusted_fp[OTA_VERIFY_FINGERPRINT_SIZE],
                                     ota_image_info_t *info)
{
  if (image == NULL)
  {
    return OTA_VERIFY_ERR_INVALID_ARG;
  }
  mem_ctx_t ctx = {.base = image, .size = total_size};
  return ota_verify_reader(&ctx, mem_read, total_size, trusted_fp, info);
}

void ota_verify_fingerprint(const uint8_t pubkey[OTA_VERIFY_PUBKEY_SIZE],
                            uint8_t out[OTA_VERIFY_FINGERPRINT_SIZE])
{
  if ((pubkey == NULL) || (out == NULL))
  {
    return;
  }
  ota_sha256(pubkey, OTA_VERIFY_PUBKEY_SIZE, out);
}

const char *ota_verify_status_name(ota_verify_status_t status)
{
  switch (status)
  {
  case OTA_VERIFY_OK:
    return "ok";
  case OTA_VERIFY_ERR_INVALID_ARG:
    return "invalid argument";
  case OTA_VERIFY_ERR_TOO_SMALL:
    return "image too small";
  case OTA_VERIFY_ERR_BLOCK_FORMAT:
    return "invalid signature block";
  case OTA_VERIFY_ERR_MISSING_ITEM:
    return "missing required metadata item";
  case OTA_VERIFY_ERR_UNSUPPORTED:
    return "unsupported algorithm or chip";
  case OTA_VERIFY_ERR_LOAD_MAP:
    return "load map does not cover payload";
  case OTA_VERIFY_ERR_HASH_DEF:
    return "invalid hash definition";
  case OTA_VERIFY_ERR_HASH_VALUE:
    return "image hash mismatch";
  case OTA_VERIFY_ERR_FINGERPRINT:
    return "unknown signing key";
  case OTA_VERIFY_ERR_SIGNATURE:
    return "invalid signature";
  case OTA_VERIFY_ERR_NO_ROLLBACK:
    return "missing rollback version";
  case OTA_VERIFY_ERR_READ:
    return "image read failure";
  default:
    return "unknown error";
  }
}
