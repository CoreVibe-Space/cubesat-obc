/**
 * @file test_secure_link.c
 * @brief Unit tests for Secure Link v1 (issue #95).
 *
 * Compiled with secure_link.c + key_store.c + key_store_backend_host.c +
 * sl1_crypto.c + crc32.c. Validates RFC 8439/5869 vectors and the shared
 * docs/protocol/test-vectors/secure_link_v1.json vectors.
 */

#include "internal_flash_layout.h"
#include "key_store.h"
#include "secure_link.h"
#include "sl1_crypto.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int g_failures = 0;

#define CHECK(cond, msg)                                       \
  do                                                           \
  {                                                            \
    if (!(cond))                                               \
    {                                                          \
      printf("  FAIL [%s:%d] %s\n", __func__, __LINE__, msg);  \
      g_failures++;                                            \
    }                                                          \
  } while (0)

static uint8_t hex_nibble(char c)
{
  if ((c >= '0') && (c <= '9'))
  {
    return (uint8_t)(c - '0');
  }
  if ((c >= 'a') && (c <= 'f'))
  {
    return (uint8_t)(c - 'a' + 10);
  }
  return (uint8_t)(c - 'A' + 10);
}

static void hex_to_bytes(const char *hex, uint8_t *out, size_t out_len)
{
  for (size_t i = 0; i < out_len; i++)
  {
    out[i] = (uint8_t)((hex_nibble(hex[i * 2]) << 4) | hex_nibble(hex[i * 2 + 1]));
  }
}

static const char *k_key_up_hex =
    "8862076d55fcc6eaaf525e32bee48a2485ac22fcbb5ae4e600bb31fc74859aaf";
static const char *k_key_down_hex =
    "a35e6ef59c243447d1ff2cef89723cbeb35bad2bcb6ac1dcfb4779581d087deb";
static const char *k_telemetry_env_hex =
    "01010100000000010000000000000001"
    "957b361ee230b2feeafd01003d670e99d754e48535c6ad79b90124d6ef2be207975bb817ff89ae6258"
    "47c220272c346f5bb9314db47a84ff06fdb9f24e87d09085bc7876a1df02fadd32db8596a12c44";
static const char *k_command_env_hex =
    "01020100000000010000000000000001"
    "872f431d27516655e80be5a34aa8e3cdcbdb";
static const char *k_response_env_hex =
    "01030100000000010000000000000002"
    "6086d3a1f6be6d92b1d4e35473473fa841e3";

/* Stage the shared test-vector PSK (key_id 1) and boot_id=0, then init. */
static secure_link_status_t setup_vector_device(uint32_t psk_start)
{
  key_store_host_reset();
  secure_link_host_reset();

  key_store_data_t ks;
  memset(&ks, 0, sizeof(ks));
  strcpy(ks.sat_id, "obc-01");
  ks.num_keys = 1;
  ks.keys[0].key_id = 1;
  for (size_t i = 0; i < KEY_STORE_PSK_SIZE; i++)
  {
    ks.keys[0].psk[i] = (uint8_t)(psk_start + i);
  }

  uint8_t sector[KEY_STORE_SECTOR_SIZE];
  if (key_store_record_encode(&ks, sector, sizeof(sector)) == 0u)
  {
    return SECURE_LINK_ERR_INVALID_ARG;
  }
  (void)key_store_host_stage_sector(KEY_STORE_PROVISIONING_BASE, sector);
  if (key_store_boot_id_record_encode(0u, sector, sizeof(sector)) == 0u)
  {
    return SECURE_LINK_ERR_INVALID_ARG;
  }
  (void)key_store_host_stage_sector(KEY_STORE_BOOT_ID_BASE, sector);
  return secure_link_init();
}

/* Build an uplink command envelope with explicit header fields (test helper). */
static size_t make_command_env(uint32_t boot_id, uint64_t seq, uint8_t key_id, uint8_t msg_type,
                               uint8_t src, uint8_t dst, uint8_t sport, uint8_t dport,
                               const uint8_t *plain, size_t plain_len, uint8_t *env,
                               const uint8_t key[32])
{
  env[0] = SECURE_LINK_VERSION;
  env[1] = msg_type;
  env[2] = key_id;
  env[3] = 0u;
  env[4] = (uint8_t)(boot_id >> 24);
  env[5] = (uint8_t)(boot_id >> 16);
  env[6] = (uint8_t)(boot_id >> 8);
  env[7] = (uint8_t)boot_id;
  for (uint32_t i = 0; i < 8u; i++)
  {
    env[8u + i] = (uint8_t)(seq >> (56u - 8u * i));
  }
  uint8_t nonce[12];
  memcpy(&nonce[0], &env[4], 4u);
  memcpy(&nonce[4], &env[8], 8u);
  uint8_t aad[20];
  memcpy(&aad[0], env, 16u);
  aad[16] = src;
  aad[17] = dst;
  aad[18] = sport;
  aad[19] = dport;
  if (!sl1_chacha20_poly1305_encrypt(key, nonce, aad, sizeof(aad), plain, plain_len,
                                     &env[16], &env[16 + plain_len]))
  {
    return 0u;
  }
  return 16u + plain_len + 16u;
}

static void test_crypto_vectors(void)
{
  /* SHA-256("abc") */
  uint8_t digest[32];
  const uint8_t abc[3] = {'a', 'b', 'c'};
  sl1_sha256(abc, sizeof(abc), digest);
  static const char *sha_abc =
      "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
  uint8_t expected[32];
  hex_to_bytes(sha_abc, expected, sizeof(expected));
  CHECK(memcmp(digest, expected, sizeof(digest)) == 0, "SHA-256 abc");

  /* RFC 8439 §2.8.2 AEAD vector */
  uint8_t key[32];
  uint8_t nonce[12];
  uint8_t aad[12];
  hex_to_bytes("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f", key, 32);
  hex_to_bytes("070000004041424344454647", nonce, 12);
  hex_to_bytes("50515253c0c1c2c3c4c5c6c7", aad, 12);
  const char *plain =
      "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the "
      "future, sunscreen would be it.";
  const size_t plain_len = strlen(plain);
  uint8_t cipher[128];
  uint8_t tag[16];
  CHECK(sl1_chacha20_poly1305_encrypt(key, nonce, aad, sizeof(aad), (const uint8_t *)plain,
                                      plain_len, cipher, tag),
        "RFC AEAD encrypt ok");
  static const char *rfc_cipher =
      "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d63dbea45e8ca96712"
      "82fafb69da92728b1a71de0a9e060b2905d6a5b67ecd3b3692ddbd7f2d778b8c9803aee328091b58"
      "fab324e4fad675945585808b4831d7bc3ff4def08e4b7a9de576d26586cec64b6116";
  uint8_t rfc_cipher_expected[114];
  hex_to_bytes(rfc_cipher, rfc_cipher_expected, sizeof(rfc_cipher_expected));
  CHECK(plain_len == sizeof(rfc_cipher_expected), "RFC plaintext length matches");
  CHECK(memcmp(cipher, rfc_cipher_expected, sizeof(rfc_cipher_expected)) == 0,
        "RFC ciphertext match");
  uint8_t rfc_tag[16];
  hex_to_bytes("1ae10b594f09e26a7e902ecbd0600691", rfc_tag, 16);
  CHECK(memcmp(tag, rfc_tag, 16) == 0, "RFC tag match");

  uint8_t decrypted[128];
  CHECK(sl1_chacha20_poly1305_decrypt(key, nonce, aad, sizeof(aad), cipher, plain_len, tag,
                                      decrypted),
        "RFC AEAD decrypt ok");
  CHECK(memcmp(decrypted, plain, plain_len) == 0, "RFC decrypted plaintext match");
  tag[0] ^= 1u;
  CHECK(!sl1_chacha20_poly1305_decrypt(key, nonce, aad, sizeof(aad), cipher, plain_len, tag,
                                       decrypted),
        "tampered tag rejected");
}

static void test_hkdf_shared_vector(void)
{
  uint8_t psk[32];
  for (size_t i = 0; i < sizeof(psk); i++)
  {
    psk[i] = (uint8_t)i;
  }
  uint8_t key_up[32];
  uint8_t key_down[32];
  sl1_hkdf_sha256(psk, sizeof(psk), (const uint8_t *)"cubesat-secure-link-v1", 22u,
                  (const uint8_t *)"secure-link-v1/uplink", 21u, key_up, sizeof(key_up));
  sl1_hkdf_sha256(psk, sizeof(psk), (const uint8_t *)"cubesat-secure-link-v1", 22u,
                  (const uint8_t *)"secure-link-v1/downlink", 23u, key_down, sizeof(key_down));
  uint8_t exp_up[32];
  uint8_t exp_down[32];
  hex_to_bytes(k_key_up_hex, exp_up, 32);
  hex_to_bytes(k_key_down_hex, exp_down, 32);
  CHECK(memcmp(key_up, exp_up, 32) == 0, "HKDF key_up matches shared vector");
  CHECK(memcmp(key_down, exp_down, 32) == 0, "HKDF key_down matches shared vector");
}

static void test_init_and_boot_id(void)
{
  CHECK(setup_vector_device(0u) == SECURE_LINK_OK, "init with provisioned vectors");
  CHECK(secure_link_is_ready(), "ready after init");
  uint32_t boot_id = 0;
  CHECK(key_store_boot_id_peek(&boot_id) == KEY_STORE_OK && boot_id == 1u,
        "boot_id incremented to 1");
  CHECK(secure_link_init() == SECURE_LINK_OK, "re-init ok");
  CHECK(key_store_boot_id_peek(&boot_id) == KEY_STORE_OK && boot_id == 2u,
        "second init increments boot_id to 2");
}

static void test_shared_envelopes(void)
{
  CHECK(setup_vector_device(0u) == SECURE_LINK_OK, "init for vectors");

  uint8_t plain_tlm[64];
  for (size_t i = 0; i < sizeof(plain_tlm); i++)
  {
    plain_tlm[i] = (uint8_t)i;
  }
  uint8_t env[SECURE_LINK_MAX_ENVELOPE];
  size_t env_len = 0;
  CHECK(secure_link_build_telemetry_envelope(plain_tlm, sizeof(plain_tlm), env, sizeof(env),
                                             &env_len) == SECURE_LINK_OK,
        "telemetry envelope built");
  uint8_t expected_env[96];
  hex_to_bytes(k_telemetry_env_hex, expected_env, sizeof(expected_env));
  CHECK(env_len == sizeof(expected_env), "telemetry envelope length");
  CHECK(memcmp(env, expected_env, sizeof(expected_env)) == 0,
        "telemetry envelope matches shared vector");

  const uint8_t resp_plain[2] = {0x03, 0x00};
  uint8_t resp_env[SECURE_LINK_MAX_ENVELOPE];
  size_t resp_len = 0;
  CHECK(secure_link_build_response_envelope(resp_plain, sizeof(resp_plain), resp_env,
                                            sizeof(resp_env), &resp_len) == SECURE_LINK_OK,
        "response envelope built");
  uint8_t expected_resp[34];
  hex_to_bytes(k_response_env_hex, expected_resp, sizeof(expected_resp));
  CHECK(resp_len == sizeof(expected_resp), "response envelope length");
  CHECK(memcmp(resp_env, expected_resp, sizeof(expected_resp)) == 0,
        "response envelope matches shared vector (seq 2)");
}

static void test_decrypt_shared_command_and_replay(void)
{
  CHECK(setup_vector_device(0u) == SECURE_LINK_OK, "init for command vector");

  uint8_t env[64];
  hex_to_bytes(k_command_env_hex, env, 34u);
  uint8_t plain[32];
  size_t plain_len = 0;
  CHECK(secure_link_decrypt_command(env, 34u, SECURE_LINK_GS_ADDRESS, SECURE_LINK_OBC_ADDRESS,
                                    SECURE_LINK_COMMAND_PORT, SECURE_LINK_COMMAND_PORT, plain,
                                    sizeof(plain), &plain_len) == SECURE_LINK_OK,
        "shared command decrypts");
  CHECK(plain_len == 2u && plain[0] == 0x03 && plain[1] == 0x03, "command plaintext 0303");

  CHECK(secure_link_decrypt_command(env, 34u, SECURE_LINK_GS_ADDRESS, SECURE_LINK_OBC_ADDRESS,
                                    SECURE_LINK_COMMAND_PORT, SECURE_LINK_COMMAND_PORT, plain,
                                    sizeof(plain), &plain_len) == SECURE_LINK_ERR_REPLAY,
        "replay rejected");
  CHECK(plain_len == 0u, "replay leaves plain_len 0");

  /* Fresh device: tampered tag must fail authentication before replay state. */
  CHECK(setup_vector_device(0u) == SECURE_LINK_OK, "re-init for tamper");
  env[33] ^= 0x01u;
  memset(plain, 0xAA, sizeof(plain));
  CHECK(secure_link_decrypt_command(env, 34u, SECURE_LINK_GS_ADDRESS, SECURE_LINK_OBC_ADDRESS,
                                    SECURE_LINK_COMMAND_PORT, SECURE_LINK_COMMAND_PORT, plain,
                                    sizeof(plain), &plain_len) == SECURE_LINK_ERR_AUTH,
        "tampered tag rejected");
  CHECK(plain_len == 0u, "tamper leaves plain_len 0");
  bool zeros = true;
  for (size_t i = 0; i < 2u; i++)
  {
    if (plain[i] != 0u)
    {
      zeros = false;
    }
  }
  CHECK(zeros, "tampered plaintext zeroized");
}

static void test_validation_cases(void)
{
  CHECK(setup_vector_device(0u) == SECURE_LINK_OK, "init");
  uint8_t key_up[32];
  hex_to_bytes(k_key_up_hex, key_up, 32);
  const uint8_t plain[2] = {0x03, 0x03};
  uint8_t env[64];
  uint8_t out[32];
  size_t out_len = 0;

  /* Wrong version / type / flags / key_id / ports */
  size_t len = make_command_env(1u, 1u, 1u, SECURE_LINK_MSG_COMMAND, 1u, 10u, 20u, 20u, plain,
                                sizeof(plain), env, key_up);
  CHECK(len == 34u, "test helper envelope len");
  uint8_t copy[64];
  memcpy(copy, env, len);
  copy[0] = 2u;
  CHECK(secure_link_decrypt_command(copy, len, 1u, 10u, 20u, 20u, out, sizeof(out), &out_len) ==
            SECURE_LINK_ERR_UNSUPPORTED,
        "bad version");
  memcpy(copy, env, len);
  copy[1] = SECURE_LINK_MSG_TELEMETRY;
  CHECK(secure_link_decrypt_command(copy, len, 1u, 10u, 20u, 20u, out, sizeof(out), &out_len) ==
            SECURE_LINK_ERR_MALFORMED,
        "bad msg type");
  memcpy(copy, env, len);
  copy[3] = 1u;
  CHECK(secure_link_decrypt_command(copy, len, 1u, 10u, 20u, 20u, out, sizeof(out), &out_len) ==
            SECURE_LINK_ERR_MALFORMED,
        "non-zero flags");
  memcpy(copy, env, len);
  copy[2] = 9u;
  CHECK(secure_link_decrypt_command(copy, len, 1u, 10u, 20u, 20u, out, sizeof(out), &out_len) ==
            SECURE_LINK_ERR_UNKNOWN_KEY,
        "unknown key id");
  CHECK(secure_link_decrypt_command(env, len, 1u, 10u, 10u, 20u, out, sizeof(out), &out_len) ==
            SECURE_LINK_ERR_MALFORMED,
        "wrong sport");
  CHECK(secure_link_decrypt_command(env, len, 1u, 10u, 20u, 20u, out, 1u, &out_len) ==
            SECURE_LINK_ERR_BUFFER,
        "short plaintext buffer");

  /* Short envelope / arguments */
  CHECK(secure_link_decrypt_command(env, 31u, 1u, 10u, 20u, 20u, out, sizeof(out), &out_len) ==
            SECURE_LINK_ERR_INVALID_ARG,
        "short envelope");
  CHECK(secure_link_decrypt_command(NULL, len, 1u, 10u, 20u, 20u, out, sizeof(out), &out_len) ==
            SECURE_LINK_ERR_INVALID_ARG,
        "NULL envelope");

  /* Build limits */
  uint8_t big[SECURE_LINK_MAX_PLAINTEXT + 1u];
  memset(big, 0x5A, sizeof(big));
  uint8_t big_env[SECURE_LINK_MAX_ENVELOPE + 1u];
  size_t big_len = 0;
  CHECK(secure_link_build_telemetry_envelope(big, sizeof(big), big_env, sizeof(big_env),
                                             &big_len) == SECURE_LINK_ERR_INVALID_ARG,
        "oversized plaintext rejected");
  CHECK(secure_link_build_telemetry_envelope(big, SECURE_LINK_MAX_PLAINTEXT, big_env,
                                             SECURE_LINK_MAX_PLAINTEXT + 1u, &big_len) ==
            SECURE_LINK_ERR_BUFFER,
        "short output buffer rejected");
  CHECK(secure_link_build_telemetry_envelope(big, SECURE_LINK_MAX_PLAINTEXT, big_env,
                                             sizeof(big_env), &big_len) == SECURE_LINK_OK,
        "max plaintext accepted");
}

static void test_replay_ordering_and_boot_ids(void)
{
  CHECK(setup_vector_device(0u) == SECURE_LINK_OK, "init");
  uint8_t key_up[32];
  hex_to_bytes(k_key_up_hex, key_up, 32);
  const uint8_t plain[2] = {0x03, 0x03};
  uint8_t env[64];
  uint8_t out[32];
  size_t out_len = 0;

  size_t len = make_command_env(1u, 1u, 1u, 2u, 1u, 10u, 20u, 20u, plain, sizeof(plain), env,
                                key_up);
  CHECK(secure_link_decrypt_command(env, len, 1u, 10u, 20u, 20u, out, sizeof(out), &out_len) ==
            SECURE_LINK_OK,
        "boot1 seq1 accepted");

  len = make_command_env(1u, 0u, 1u, 2u, 1u, 10u, 20u, 20u, plain, sizeof(plain), env, key_up);
  CHECK(secure_link_decrypt_command(env, len, 1u, 10u, 20u, 20u, out, sizeof(out), &out_len) ==
            SECURE_LINK_ERR_MALFORMED,
        "seq 0 rejected");

  len = make_command_env(1u, 2u, 1u, 2u, 1u, 10u, 20u, 20u, plain, sizeof(plain), env, key_up);
  CHECK(secure_link_decrypt_command(env, len, 1u, 10u, 20u, 20u, out, sizeof(out), &out_len) ==
            SECURE_LINK_OK,
        "boot1 seq2 accepted");

  len = make_command_env(2u, 1u, 1u, 2u, 1u, 10u, 20u, 20u, plain, sizeof(plain), env, key_up);
  CHECK(secure_link_decrypt_command(env, len, 1u, 10u, 20u, 20u, out, sizeof(out), &out_len) ==
            SECURE_LINK_OK,
        "new boot_id resets seq (boot2 seq1 accepted)");

  len = make_command_env(1u, 5u, 1u, 2u, 1u, 10u, 20u, 20u, plain, sizeof(plain), env, key_up);
  CHECK(secure_link_decrypt_command(env, len, 1u, 10u, 20u, 20u, out, sizeof(out), &out_len) ==
            SECURE_LINK_ERR_REPLAY,
        "older boot_id rejected");

  len = make_command_env(2u, 1u, 1u, 2u, 1u, 10u, 20u, 20u, plain, sizeof(plain), env, key_up);
  CHECK(secure_link_decrypt_command(env, len, 1u, 10u, 20u, 20u, out, sizeof(out), &out_len) ==
            SECURE_LINK_ERR_REPLAY,
        "duplicate boot2 seq1 rejected");

  len = make_command_env(2u, 5u, 1u, 2u, 1u, 10u, 20u, 20u, plain, sizeof(plain), env, key_up);
  CHECK(secure_link_decrypt_command(env, len, 1u, 10u, 20u, 20u, out, sizeof(out), &out_len) ==
            SECURE_LINK_OK,
        "gap seq5 accepted");
}

static void test_persistence_failures_and_corruption(void)
{
  /* Write failure: command must fail closed and not advance state. */
  CHECK(setup_vector_device(0u) == SECURE_LINK_OK, "init for write failure");
  secure_link_host_fail_state_writes(true);
  uint8_t env[64];
  hex_to_bytes(k_command_env_hex, env, 34u);
  uint8_t out[32];
  size_t out_len = 0;
  CHECK(secure_link_decrypt_command(env, 34u, 1u, 10u, 20u, 20u, out, sizeof(out), &out_len) ==
            SECURE_LINK_ERR_STORAGE,
        "persist failure returns STORAGE");
  CHECK(out_len == 0u, "no plaintext on persist failure");
  secure_link_host_fail_state_writes(false);
  CHECK(secure_link_decrypt_command(env, 34u, 1u, 10u, 20u, 20u, out, sizeof(out), &out_len) ==
            SECURE_LINK_OK,
        "retry after storage recovered succeeds (state not advanced)");

  /* Corrupt state record: init still ready for TX but rejects commands. */
  uint8_t sector[KEY_STORE_SECTOR_SIZE];
  CHECK(secure_link_host_read_state_sector(sector, sizeof(sector)), "read state sector");
  sector[0] ^= 0xFFu;
  CHECK(secure_link_host_write_state_sector(sector, sizeof(sector)), "corrupt state sector");
  CHECK(secure_link_init() == SECURE_LINK_OK, "init with corrupt state record");
  CHECK(secure_link_is_ready(), "ready with corrupt rx state (TX still available)");
  CHECK(secure_link_decrypt_command(env, 34u, 1u, 10u, 20u, 20u, out, sizeof(out), &out_len) ==
            SECURE_LINK_ERR_CORRUPT,
        "command rejected when replay state corrupt");

  /* Missing provisioning / boot_id record => fail closed not ready. */
  key_store_host_reset();
  secure_link_host_reset();
  CHECK(secure_link_init() == SECURE_LINK_ERR_NOT_PROVISIONED, "unprovisioned init fails");
  CHECK(!secure_link_is_ready(), "not ready after unprovisioned init");
  uint8_t env_out[SECURE_LINK_MAX_ENVELOPE];
  size_t env_len = 0;
  const uint8_t tiny[1] = {0u};
  CHECK(secure_link_build_telemetry_envelope(tiny, 1u, env_out, sizeof(env_out), &env_len) ==
            SECURE_LINK_ERR_NOT_READY,
        "build fails closed when not ready");
  CHECK(secure_link_decrypt_command(env, 34u, 1u, 10u, 20u, 20u, out, sizeof(out), &out_len) ==
            SECURE_LINK_ERR_NOT_READY,
        "decrypt fails closed when not ready");

  /* Provisioning present but boot_id record erased => fail closed. */
  CHECK(setup_vector_device(0u) == SECURE_LINK_OK, "stage device");
  uint8_t erased[KEY_STORE_SECTOR_SIZE];
  memset(erased, 0xFF, sizeof(erased));
  CHECK(key_store_host_stage_sector(KEY_STORE_BOOT_ID_BASE, erased), "erase boot_id record");
  CHECK(secure_link_init() == SECURE_LINK_ERR_NOT_PROVISIONED,
        "missing boot_id record fails closed");
  CHECK(!secure_link_is_ready(), "not ready after boot_id failure");
}

static void test_wrong_key_rejected(void)
{
  /* Provision a different PSK (key_id 1) then try the shared vector env. */
  CHECK(setup_vector_device(32u) == SECURE_LINK_OK, "init with different PSK");
  uint8_t env[64];
  hex_to_bytes(k_command_env_hex, env, 34u);
  uint8_t out[32];
  size_t out_len = 0;
  CHECK(secure_link_decrypt_command(env, 34u, 1u, 10u, 20u, 20u, out, sizeof(out), &out_len) ==
            SECURE_LINK_ERR_AUTH,
        "command encrypted with wrong key rejected");
}

int main(void)
{
  printf("=== Secure Link Tests ===\n");
  test_crypto_vectors();
  test_hkdf_shared_vector();
  test_init_and_boot_id();
  test_shared_envelopes();
  test_decrypt_shared_command_and_replay();
  test_validation_cases();
  test_replay_ordering_and_boot_ids();
  test_persistence_failures_and_corruption();
  test_wrong_key_rejected();
  printf("=== Results: %d failures ===\n", g_failures);
  return g_failures > 0 ? 1 : 0;
}
