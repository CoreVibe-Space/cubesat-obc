/**
 * @file ota_sha256.c
 * @brief Portable SHA-256 implementation (FIPS 180-4).
 */

#include "ota_sha256.h"

#include <string.h>

#ifdef BOOTLOADER_TRACE
extern void bootloader_trace_hook(uint32_t tag, uint32_t value);
  #define OTA_SHA_TRACE(tag, value) bootloader_trace_hook((tag), (value))
#else
  #define OTA_SHA_TRACE(tag, value) ((void)0)
#endif

static const uint32_t s_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u,
    0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu,
    0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu,
    0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
    0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u,
    0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u,
    0xc67178f2u};

static uint32_t rotr32(uint32_t x, uint32_t n)
{
  return (x >> n) | (x << (32u - n));
}

static void sha256_transform(ota_sha256_ctx_t *ctx, const uint8_t block[OTA_SHA256_BLOCK_SIZE])
{
#ifdef BOOTLOADER_TRACE
  static int s_trace_once = 0;
  if (!s_trace_once)
  {
    s_trace_once = 1;
    OTA_SHA_TRACE(100u, 0u);
  }
#endif
  uint32_t w[64];
  for (uint32_t i = 0; i < 16u; i++)
  {
    const uint8_t *p = block + ((size_t)i * 4u);
    w[i] = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
  }
  for (uint32_t i = 16u; i < 64u; i++)
  {
    const uint32_t s0 = rotr32(w[i - 15u], 7u) ^ rotr32(w[i - 15u], 18u) ^ (w[i - 15u] >> 3u);
    const uint32_t s1 = rotr32(w[i - 2u], 17u) ^ rotr32(w[i - 2u], 19u) ^ (w[i - 2u] >> 10u);
    w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
  }

  uint32_t a = ctx->state[0];
  uint32_t b = ctx->state[1];
  uint32_t c = ctx->state[2];
  uint32_t d = ctx->state[3];
  uint32_t e = ctx->state[4];
  uint32_t f = ctx->state[5];
  uint32_t g = ctx->state[6];
  uint32_t h = ctx->state[7];

  for (uint32_t i = 0; i < 64u; i++)
  {
    const uint32_t s1 = rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u);
    const uint32_t ch = (e & f) ^ ((~e) & g);
    const uint32_t temp1 = h + s1 + ch + s_k[i] + w[i];
    const uint32_t s0 = rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u);
    const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
    const uint32_t temp2 = s0 + maj;
    h = g;
    g = f;
    f = e;
    e = d + temp1;
    d = c;
    c = b;
    b = a;
    a = temp1 + temp2;
  }

  ctx->state[0] += a;
  ctx->state[1] += b;
  ctx->state[2] += c;
  ctx->state[3] += d;
  ctx->state[4] += e;
  ctx->state[5] += f;
  ctx->state[6] += g;
  ctx->state[7] += h;
#ifdef BOOTLOADER_TRACE
  if (s_trace_once == 1)
  {
    s_trace_once = 2;
    OTA_SHA_TRACE(101u, 0u);
  }
#endif
}

void ota_sha256_init(ota_sha256_ctx_t *ctx)
{
  if (ctx == NULL)
  {
    return;
  }
  ctx->state[0] = 0x6a09e667u;
  ctx->state[1] = 0xbb67ae85u;
  ctx->state[2] = 0x3c6ef372u;
  ctx->state[3] = 0xa54ff53au;
  ctx->state[4] = 0x510e527fu;
  ctx->state[5] = 0x9b05688cu;
  ctx->state[6] = 0x1f83d9abu;
  ctx->state[7] = 0x5be0cd19u;
  ctx->bit_count = 0u;
  ctx->buffer_len = 0u;
}

void ota_sha256_update(ota_sha256_ctx_t *ctx, const uint8_t *data, uint32_t len)
{
  if ((ctx == NULL) || (data == NULL) || (len == 0u))
  {
    return;
  }
  ctx->bit_count += (uint64_t)len * 8u;

  uint32_t offset = 0u;
  if (ctx->buffer_len > 0u)
  {
    uint32_t need = OTA_SHA256_BLOCK_SIZE - ctx->buffer_len;
    uint32_t take = (len < need) ? len : need;
    memcpy(ctx->buffer + ctx->buffer_len, data, take);
    ctx->buffer_len += take;
    offset += take;
    if (ctx->buffer_len == OTA_SHA256_BLOCK_SIZE)
    {
      sha256_transform(ctx, ctx->buffer);
      ctx->buffer_len = 0u;
    }
  }
  while ((len - offset) >= OTA_SHA256_BLOCK_SIZE)
  {
    sha256_transform(ctx, data + offset);
    offset += OTA_SHA256_BLOCK_SIZE;
  }
  if (offset < len)
  {
    ctx->buffer_len = len - offset;
    memcpy(ctx->buffer, data + offset, ctx->buffer_len);
  }
}

void ota_sha256_final(ota_sha256_ctx_t *ctx, uint8_t out[OTA_SHA256_DIGEST_SIZE])
{
  if ((ctx == NULL) || (out == NULL))
  {
    return;
  }

  const uint64_t bits = ctx->bit_count;
  const uint8_t pad_byte = 0x80u;
  uint8_t zero = 0u;
  ota_sha256_update(ctx, &pad_byte, 1u);
  while (ctx->buffer_len != 56u)
  {
    ota_sha256_update(ctx, &zero, 1u);
  }
  uint8_t length_be[8];
  for (uint32_t i = 0u; i < 8u; i++)
  {
    length_be[i] = (uint8_t)(bits >> (56u - (8u * i)));
  }
  ota_sha256_update(ctx, length_be, 8u);

  for (uint32_t i = 0u; i < 8u; i++)
  {
    const size_t off = (size_t)i * 4u;
    out[off] = (uint8_t)(ctx->state[i] >> 24);
    out[off + 1u] = (uint8_t)(ctx->state[i] >> 16);
    out[off + 2u] = (uint8_t)(ctx->state[i] >> 8);
    out[off + 3u] = (uint8_t)ctx->state[i];
  }
  memset(ctx, 0, sizeof(*ctx));
}

void ota_sha256(const uint8_t *data, uint32_t len, uint8_t out[OTA_SHA256_DIGEST_SIZE])
{
  ota_sha256_ctx_t ctx;
  ota_sha256_init(&ctx);
  ota_sha256_update(&ctx, data, len);
  ota_sha256_final(&ctx, out);
}
