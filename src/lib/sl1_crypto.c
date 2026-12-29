/**
 * @file sl1_crypto.c
 * @brief RFC 8439 ChaCha20-Poly1305, SHA-256/HMAC/HKDF for Secure Link v1.
 *
 * Self-contained portable implementation (no dynamic allocation), validated
 * against RFC 8439 and the shared secure_link_v1.json vectors.
 */

#include "sl1_crypto.h"

#include <string.h>

/* ------------------------------------------------------------------ */
/* SHA-256                                                             */
/* ------------------------------------------------------------------ */

static const uint32_t s_sha256_k[64] = {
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

static uint32_t rotr32(uint32_t x, unsigned n)
{
  return (x >> n) | (x << (32u - n));
}

static void sha256_transform(uint32_t h[8], const uint8_t block[64])
{
  uint32_t w[64];
  for (size_t i = 0; i < 16u; i++)
  {
    w[i] = ((uint32_t)block[i * 4u] << 24) | ((uint32_t)block[i * 4u + 1u] << 16) |
           ((uint32_t)block[i * 4u + 2u] << 8) | (uint32_t)block[i * 4u + 3u];
  }
  for (uint32_t i = 16u; i < 64u; i++)
  {
    const uint32_t s0 = rotr32(w[i - 15u], 7u) ^ rotr32(w[i - 15u], 18u) ^ (w[i - 15u] >> 3);
    const uint32_t s1 = rotr32(w[i - 2u], 17u) ^ rotr32(w[i - 2u], 19u) ^ (w[i - 2u] >> 10);
    w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
  }

  uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
  for (uint32_t i = 0; i < 64u; i++)
  {
    const uint32_t s1 = rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u);
    const uint32_t ch = (e & f) ^ ((~e) & g);
    const uint32_t temp1 = hh + s1 + ch + s_sha256_k[i] + w[i];
    const uint32_t s0 = rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u);
    const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
    const uint32_t temp2 = s0 + maj;
    hh = g;
    g = f;
    f = e;
    e = d + temp1;
    d = c;
    c = b;
    b = a;
    a = temp1 + temp2;
  }
  h[0] += a;
  h[1] += b;
  h[2] += c;
  h[3] += d;
  h[4] += e;
  h[5] += f;
  h[6] += g;
  h[7] += hh;
}

void sl1_sha256(const uint8_t *data, size_t len, uint8_t out[32])
{
  uint32_t h[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                   0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
  size_t offset = 0;
  while ((len - offset) >= 64u)
  {
    sha256_transform(h, &data[offset]);
    offset += 64u;
  }

  uint8_t block[64];
  memset(block, 0, sizeof(block));
  const size_t rem = len - offset;
  if (rem > 0u)
  {
    memcpy(block, &data[offset], rem);
  }
  block[rem] = 0x80u;

  if (rem >= 56u)
  {
    sha256_transform(h, block);
    memset(block, 0, sizeof(block));
  }

  const uint64_t bit_len = (uint64_t)len * 8u;
  for (uint32_t i = 0; i < 8u; i++)
  {
    block[63u - i] = (uint8_t)(bit_len >> (8u * i));
  }
  sha256_transform(h, block);

  for (size_t i = 0; i < 8u; i++)
  {
    out[i * 4u] = (uint8_t)(h[i] >> 24);
    out[i * 4u + 1u] = (uint8_t)(h[i] >> 16);
    out[i * 4u + 2u] = (uint8_t)(h[i] >> 8);
    out[i * 4u + 3u] = (uint8_t)h[i];
  }
}

void sl1_hmac_sha256(const uint8_t *key, size_t key_len, const uint8_t *data, size_t len,
                     uint8_t out[32])
{
  uint8_t k[64];
  memset(k, 0, sizeof(k));
  if (key_len > sizeof(k))
  {
    sl1_sha256(key, key_len, k);
  }
  else
  {
    memcpy(k, key, key_len);
  }

  uint8_t ipad[64];
  uint8_t opad[64];
  for (size_t i = 0; i < sizeof(k); i++)
  {
    ipad[i] = (uint8_t)(k[i] ^ 0x36u);
    opad[i] = (uint8_t)(k[i] ^ 0x5cu);
  }

  /* Inner hash: H(ipad || data) */
  uint32_t ih[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
  sha256_transform(ih, ipad);
  size_t offset = 0;
  while ((len - offset) >= 64u)
  {
    sha256_transform(ih, &data[offset]);
    offset += 64u;
  }
  uint8_t block[64];
  memset(block, 0, sizeof(block));
  const size_t rem = len - offset;
  if (rem > 0u)
  {
    memcpy(block, &data[offset], rem);
  }
  block[rem] = 0x80u;
  if (rem >= 56u)
  {
    sha256_transform(ih, block);
    memset(block, 0, sizeof(block));
  }
  const uint64_t inner_bits = ((uint64_t)64u + (uint64_t)len) * 8u;
  for (uint32_t i = 0; i < 8u; i++)
  {
    block[63u - i] = (uint8_t)(inner_bits >> (8u * i));
  }
  sha256_transform(ih, block);

  uint8_t inner[32];
  for (size_t i = 0; i < 8u; i++)
  {
    inner[i * 4u] = (uint8_t)(ih[i] >> 24);
    inner[i * 4u + 1u] = (uint8_t)(ih[i] >> 16);
    inner[i * 4u + 2u] = (uint8_t)(ih[i] >> 8);
    inner[i * 4u + 3u] = (uint8_t)ih[i];
  }

  /* Outer hash: H(opad || inner) */
  uint32_t oh[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
  sha256_transform(oh, opad);
  memset(block, 0, sizeof(block));
  memcpy(block, inner, sizeof(inner));
  block[32] = 0x80u;
  const uint64_t outer_bits = ((uint64_t)64u + 32u) * 8u;
  for (uint32_t i = 0; i < 8u; i++)
  {
    block[63u - i] = (uint8_t)(outer_bits >> (8u * i));
  }
  sha256_transform(oh, block);

  for (size_t i = 0; i < 8u; i++)
  {
    out[i * 4u] = (uint8_t)(oh[i] >> 24);
    out[i * 4u + 1u] = (uint8_t)(oh[i] >> 16);
    out[i * 4u + 2u] = (uint8_t)(oh[i] >> 8);
    out[i * 4u + 3u] = (uint8_t)oh[i];
  }
}

void sl1_hkdf_sha256(const uint8_t *ikm, size_t ikm_len, const uint8_t *salt, size_t salt_len,
                     const uint8_t *info, size_t info_len, uint8_t *out, size_t out_len)
{
  uint8_t prk[32];
  const uint8_t zero_salt[32] = {0};
  if ((salt == NULL) || (salt_len == 0u))
  {
    salt = zero_salt;
    salt_len = sizeof(zero_salt);
  }
  sl1_hmac_sha256(salt, salt_len, ikm, ikm_len, prk);

  uint8_t t[32];
  size_t t_len = 0;
  size_t produced = 0;
  uint8_t counter = 1u;
  while (produced < out_len)
  {
    uint8_t input[32 + 255 + 1];
    size_t in_len = 0;
    if (t_len > 0u)
    {
      memcpy(input, t, t_len);
      in_len += t_len;
    }
    if ((info != NULL) && (info_len > 0u))
    {
      if ((in_len + info_len + 1u) > sizeof(input))
      {
        break;
      }
      memcpy(&input[in_len], info, info_len);
      in_len += info_len;
    }
    input[in_len++] = counter++;
    sl1_hmac_sha256(prk, sizeof(prk), input, in_len, t);
    t_len = sizeof(t);
    size_t take = out_len - produced;
    if (take > sizeof(t))
    {
      take = sizeof(t);
    }
    memcpy(&out[produced], t, take);
    produced += take;
  }
  memset(prk, 0, sizeof(prk));
  memset(t, 0, sizeof(t));
}

/* ------------------------------------------------------------------ */
/* ChaCha20 (RFC 8439)                                                 */
/* ------------------------------------------------------------------ */

static uint32_t rotl32(uint32_t x, unsigned n)
{
  return (x << n) | (x >> (32u - n));
}

static uint32_t load32_le(const uint8_t *p)
{
  return ((uint32_t)p[0]) | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void store32_le(uint8_t *p, uint32_t v)
{
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
  p[2] = (uint8_t)(v >> 16);
  p[3] = (uint8_t)(v >> 24);
}

#define CHACHA_QR(a, b, c, d)                                                                      \
  do                                                                                               \
  {                                                                                                \
    a += b;                                                                                        \
    d ^= a;                                                                                        \
    d = rotl32(d, 16u);                                                                            \
    c += d;                                                                                        \
    b ^= c;                                                                                        \
    b = rotl32(b, 12u);                                                                            \
    a += b;                                                                                        \
    d ^= a;                                                                                        \
    d = rotl32(d, 8u);                                                                             \
    c += d;                                                                                        \
    b ^= c;                                                                                        \
    b = rotl32(b, 7u);                                                                             \
  } while (0)

static void chacha20_block(const uint8_t key[32], const uint8_t nonce[12], uint32_t counter,
                           uint8_t out[64])
{
  uint32_t state[16];
  state[0] = 0x61707865u;
  state[1] = 0x3320646eu;
  state[2] = 0x79622d32u;
  state[3] = 0x6b206574u;
  for (size_t i = 0; i < 8u; i++)
  {
    state[4u + i] = load32_le(&key[4u * i]);
  }
  state[12] = counter;
  state[13] = load32_le(&nonce[0]);
  state[14] = load32_le(&nonce[4]);
  state[15] = load32_le(&nonce[8]);

  uint32_t x[16];
  memcpy(x, state, sizeof(x));
  for (uint32_t i = 0; i < 10u; i++)
  {
    CHACHA_QR(x[0], x[4], x[8], x[12]);
    CHACHA_QR(x[1], x[5], x[9], x[13]);
    CHACHA_QR(x[2], x[6], x[10], x[14]);
    CHACHA_QR(x[3], x[7], x[11], x[15]);
    CHACHA_QR(x[0], x[5], x[10], x[15]);
    CHACHA_QR(x[1], x[6], x[11], x[12]);
    CHACHA_QR(x[2], x[7], x[8], x[13]);
    CHACHA_QR(x[3], x[4], x[9], x[14]);
  }
  for (size_t i = 0; i < 16u; i++)
  {
    store32_le(&out[4u * i], x[i] + state[i]);
  }
}

static void chacha20_xor(const uint8_t key[32], const uint8_t nonce[12], uint32_t counter,
                         const uint8_t *in, uint8_t *out, size_t len)
{
  uint8_t keystream[64];
  while (len > 0u)
  {
    chacha20_block(key, nonce, counter++, keystream);
    const size_t n = (len > sizeof(keystream)) ? sizeof(keystream) : len;
    for (size_t i = 0; i < n; i++)
    {
      out[i] = (uint8_t)(in[i] ^ keystream[i]);
    }
    in += n;
    out += n;
    len -= n;
  }
}

/* ------------------------------------------------------------------ */
/* Poly1305 (32-bit limb implementation)                               */
/* ------------------------------------------------------------------ */

typedef struct
{
  uint32_t r[5];
  uint32_t h[5];
  uint32_t pad[4];
  uint8_t buffer[16];
  size_t leftover;
} poly1305_ctx_t;

static void poly1305_init(poly1305_ctx_t *ctx, const uint8_t key[32])
{
  const uint32_t t0 = load32_le(&key[0]);
  const uint32_t t1 = load32_le(&key[4]);
  const uint32_t t2 = load32_le(&key[8]);
  const uint32_t t3 = load32_le(&key[12]);
  ctx->r[0] = t0 & 0x3ffffffu;
  ctx->r[1] = ((t0 >> 26) | (t1 << 6)) & 0x3ffff03u;
  ctx->r[2] = ((t1 >> 20) | (t2 << 12)) & 0x3ffc0ffu;
  ctx->r[3] = ((t2 >> 14) | (t3 << 18)) & 0x3f03fffu;
  ctx->r[4] = (t3 >> 8) & 0x00fffffu;
  ctx->pad[0] = load32_le(&key[16]);
  ctx->pad[1] = load32_le(&key[20]);
  ctx->pad[2] = load32_le(&key[24]);
  ctx->pad[3] = load32_le(&key[28]);
  memset(ctx->h, 0, sizeof(ctx->h));
  ctx->leftover = 0;
}

static void poly1305_blocks(poly1305_ctx_t *ctx, const uint8_t *m, size_t len, uint32_t hibit)
{
  const uint32_t r0 = ctx->r[0];
  const uint32_t r1 = ctx->r[1];
  const uint32_t r2 = ctx->r[2];
  const uint32_t r3 = ctx->r[3];
  const uint32_t r4 = ctx->r[4];
  const uint32_t s1 = r1 * 5u;
  const uint32_t s2 = r2 * 5u;
  const uint32_t s3 = r3 * 5u;
  const uint32_t s4 = r4 * 5u;
  uint32_t h0 = ctx->h[0];
  uint32_t h1 = ctx->h[1];
  uint32_t h2 = ctx->h[2];
  uint32_t h3 = ctx->h[3];
  uint32_t h4 = ctx->h[4];

  while (len >= 16u)
  {
    const uint32_t t0 = load32_le(&m[0]);
    const uint32_t t1 = load32_le(&m[4]);
    const uint32_t t2 = load32_le(&m[8]);
    const uint32_t t3 = load32_le(&m[12]);

    h0 += t0 & 0x3ffffffu;
    h1 += ((t0 >> 26) | (t1 << 6)) & 0x3ffffffu;
    h2 += ((t1 >> 20) | (t2 << 12)) & 0x3ffffffu;
    h3 += ((t2 >> 14) | (t3 << 18)) & 0x3ffffffu;
    h4 += (t3 >> 8) | hibit;

    const uint64_t d0 = (uint64_t)h0 * r0 + (uint64_t)h1 * s4 + (uint64_t)h2 * s3 +
                        (uint64_t)h3 * s2 + (uint64_t)h4 * s1;
    const uint64_t d1 = (uint64_t)h0 * r1 + (uint64_t)h1 * r0 + (uint64_t)h2 * s4 +
                        (uint64_t)h3 * s3 + (uint64_t)h4 * s2;
    const uint64_t d2 = (uint64_t)h0 * r2 + (uint64_t)h1 * r1 + (uint64_t)h2 * r0 +
                        (uint64_t)h3 * s4 + (uint64_t)h4 * s3;
    const uint64_t d3 = (uint64_t)h0 * r3 + (uint64_t)h1 * r2 + (uint64_t)h2 * r1 +
                        (uint64_t)h3 * r0 + (uint64_t)h4 * s4;
    const uint64_t d4 = (uint64_t)h0 * r4 + (uint64_t)h1 * r3 + (uint64_t)h2 * r2 +
                        (uint64_t)h3 * r1 + (uint64_t)h4 * r0;

    uint64_t c = d0 >> 26;
    h0 = (uint32_t)(d0 & 0x3ffffffu);
    uint64_t sum = d1 + c;
    c = sum >> 26;
    h1 = (uint32_t)(sum & 0x3ffffffu);
    sum = d2 + c;
    c = sum >> 26;
    h2 = (uint32_t)(sum & 0x3ffffffu);
    sum = d3 + c;
    c = sum >> 26;
    h3 = (uint32_t)(sum & 0x3ffffffu);
    sum = d4 + c;
    c = sum >> 26;
    h4 = (uint32_t)(sum & 0x3ffffffu);
    h0 += (uint32_t)(c * 5u);
    c = h0 >> 26;
    h0 &= 0x3ffffffu;
    h1 += (uint32_t)c;

    m += 16;
    len -= 16u;
  }

  ctx->h[0] = h0;
  ctx->h[1] = h1;
  ctx->h[2] = h2;
  ctx->h[3] = h3;
  ctx->h[4] = h4;
}

static void poly1305_update(poly1305_ctx_t *ctx, const uint8_t *m, size_t bytes)
{
  if ((m == NULL) || (bytes == 0u))
  {
    return;
  }
  if ((ctx->leftover > 0u) && ((ctx->leftover + bytes) >= 16u))
  {
    const size_t fill = 16u - ctx->leftover;
    memcpy(&ctx->buffer[ctx->leftover], m, fill);
    poly1305_blocks(ctx, ctx->buffer, 16u, 1u << 24);
    m += fill;
    bytes -= fill;
    ctx->leftover = 0;
  }
  if (bytes >= 16u)
  {
    const size_t full = bytes & ~(size_t)15u;
    poly1305_blocks(ctx, m, full, 1u << 24);
    m += full;
    bytes -= full;
  }
  if (bytes > 0u)
  {
    memcpy(&ctx->buffer[ctx->leftover], m, bytes);
    ctx->leftover += bytes;
  }
}

static void poly1305_finish(poly1305_ctx_t *ctx, uint8_t mac[16])
{
  if (ctx->leftover > 0u)
  {
    ctx->buffer[ctx->leftover] = 1u;
    if (ctx->leftover + 1u < 16u)
    {
      memset(&ctx->buffer[ctx->leftover + 1u], 0, 16u - ctx->leftover - 1u);
    }
    poly1305_blocks(ctx, ctx->buffer, 16u, 0u);
  }

  uint32_t h0 = ctx->h[0];
  uint32_t h1 = ctx->h[1];
  uint32_t h2 = ctx->h[2];
  uint32_t h3 = ctx->h[3];
  uint32_t h4 = ctx->h[4];

  /* fully carry h */
  uint32_t c = h1 >> 26;
  h1 &= 0x3ffffffu;
  h2 += c;
  c = h2 >> 26;
  h2 &= 0x3ffffffu;
  h3 += c;
  c = h3 >> 26;
  h3 &= 0x3ffffffu;
  h4 += c;
  c = h4 >> 26;
  h4 &= 0x3ffffffu;
  h0 += c * 5u;
  c = h0 >> 26;
  h0 &= 0x3ffffffu;
  h1 += c;

  /* compute h + 5; if it overflows 2^130, select it (h >= p) */
  uint32_t g0 = h0 + 5u;
  c = g0 >> 26;
  g0 &= 0x3ffffffu;
  uint32_t g1 = h1 + c;
  c = g1 >> 26;
  g1 &= 0x3ffffffu;
  uint32_t g2 = h2 + c;
  c = g2 >> 26;
  g2 &= 0x3ffffffu;
  uint32_t g3 = h3 + c;
  c = g3 >> 26;
  g3 &= 0x3ffffffu;
  uint32_t g4 = h4 + c;

  const uint32_t overflow = g4 >> 26;
  g4 &= 0x3ffffffu;
  const uint32_t mask = 0u - overflow;
  h0 = (g0 & mask) | (h0 & ~mask);
  h1 = (g1 & mask) | (h1 & ~mask);
  h2 = (g2 & mask) | (h2 & ~mask);
  h3 = (g3 & mask) | (h3 & ~mask);
  h4 = (g4 & mask) | (h4 & ~mask);

  /* h = h % 2^128 */
  uint32_t hh0 = (h0 | (h1 << 26));
  uint32_t hh1 = ((h1 >> 6) | (h2 << 20));
  uint32_t hh2 = ((h2 >> 12) | (h3 << 14));
  uint32_t hh3 = ((h3 >> 18) | (h4 << 8));

  /* mac = (h + pad) % 2^128 */
  uint64_t f = (uint64_t)hh0 + ctx->pad[0];
  hh0 = (uint32_t)f;
  f = (uint64_t)hh1 + ctx->pad[1] + (f >> 32);
  hh1 = (uint32_t)f;
  f = (uint64_t)hh2 + ctx->pad[2] + (f >> 32);
  hh2 = (uint32_t)f;
  f = (uint64_t)hh3 + ctx->pad[3] + (f >> 32);
  hh3 = (uint32_t)f;

  store32_le(&mac[0], hh0);
  store32_le(&mac[4], hh1);
  store32_le(&mac[8], hh2);
  store32_le(&mac[12], hh3);
}

/* ------------------------------------------------------------------ */
/* AEAD ChaCha20-Poly1305 (RFC 8439)                                   */
/* ------------------------------------------------------------------ */

static void aead_tag(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad,
                     size_t aad_len, const uint8_t *cipher, size_t cipher_len, uint8_t tag[16])
{
  uint8_t block0[64];
  chacha20_block(key, nonce, 0u, block0);

  poly1305_ctx_t poly;
  poly1305_init(&poly, block0);
  const uint8_t zeros[16] = {0};

  poly1305_update(&poly, aad, aad_len);
  size_t pad = (16u - (aad_len % 16u)) % 16u;
  if (pad > 0u)
  {
    poly1305_update(&poly, zeros, pad);
  }
  poly1305_update(&poly, cipher, cipher_len);
  pad = (16u - (cipher_len % 16u)) % 16u;
  if (pad > 0u)
  {
    poly1305_update(&poly, zeros, pad);
  }

  uint8_t lens[16];
  for (uint32_t i = 0; i < 8u; i++)
  {
    lens[i] = (uint8_t)((uint64_t)aad_len >> (8u * i));
    lens[8u + i] = (uint8_t)((uint64_t)cipher_len >> (8u * i));
  }
  poly1305_update(&poly, lens, sizeof(lens));
  poly1305_finish(&poly, tag);
}

bool sl1_chacha20_poly1305_encrypt(const uint8_t key[SL1_AEAD_KEY_SIZE],
                                   const uint8_t nonce[SL1_AEAD_NONCE_SIZE], const uint8_t *aad,
                                   size_t aad_len, const uint8_t *plain, size_t plain_len,
                                   uint8_t *cipher, uint8_t tag[SL1_AEAD_TAG_SIZE])
{
  if ((key == NULL) || (nonce == NULL) || (tag == NULL) || ((plain == NULL) && (plain_len > 0u)) ||
      ((cipher == NULL) && (plain_len > 0u)) || ((aad == NULL) && (aad_len > 0u)))
  {
    return false;
  }
  if (plain_len > 0u)
  {
    chacha20_xor(key, nonce, 1u, plain, cipher, plain_len);
  }
  aead_tag(key, nonce, aad, aad_len, cipher, plain_len, tag);
  return true;
}

bool sl1_chacha20_poly1305_decrypt(const uint8_t key[SL1_AEAD_KEY_SIZE],
                                   const uint8_t nonce[SL1_AEAD_NONCE_SIZE], const uint8_t *aad,
                                   size_t aad_len, const uint8_t *cipher, size_t cipher_len,
                                   const uint8_t tag[SL1_AEAD_TAG_SIZE], uint8_t *plain)
{
  if ((key == NULL) || (nonce == NULL) || (tag == NULL) ||
      ((cipher == NULL) && (cipher_len > 0u)) || ((plain == NULL) && (cipher_len > 0u)) ||
      ((aad == NULL) && (aad_len > 0u)))
  {
    return false;
  }
  uint8_t expected[SL1_AEAD_TAG_SIZE];
  aead_tag(key, nonce, aad, aad_len, cipher, cipher_len, expected);
  if (!sl1_constant_time_equal(expected, tag, SL1_AEAD_TAG_SIZE))
  {
    return false;
  }
  if (cipher_len > 0u)
  {
    chacha20_xor(key, nonce, 1u, cipher, plain, cipher_len);
  }
  return true;
}

bool sl1_constant_time_equal(const uint8_t *a, const uint8_t *b, size_t len)
{
  if ((a == NULL) || (b == NULL))
  {
    return false;
  }
  uint8_t diff = 0u;
  for (size_t i = 0; i < len; i++)
  {
    diff |= (uint8_t)(a[i] ^ b[i]);
  }
  return diff == 0u;
}
