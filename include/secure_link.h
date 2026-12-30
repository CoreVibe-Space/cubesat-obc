/**
 * @file secure_link.h
 * @brief Secure Link v1 (SL1) envelope, key derivation and replay state.
 *
 * Implements the OBC side of docs/protocol/SECURE_LINK_V1.md:
 *  - HKDF-SHA-256 directional keys (key_up GS->OBC, key_down OBC->GS) from
 *    the provisioned PSK in key_store.
 *  - ChaCha20-Poly1305 envelope: 16-byte header, nonce = boot_id||seq,
 *    AAD = header || csp src/dst/sport/dport, ciphertext || 16-byte tag.
 *  - Persistent boot_id (incremented at init via key_store), TX seq counter,
 *    and persistent uplink replay state per key_id.
 *
 * Status "ready" is only true after key_store load and boot_id increment
 * succeed; callers must fail closed when it is false.
 */

#ifndef SECURE_LINK_H
#define SECURE_LINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define SECURE_LINK_VERSION 1u
#define SECURE_LINK_HEADER_SIZE 16u
#define SECURE_LINK_TAG_SIZE 16u
#define SECURE_LINK_OVERHEAD (SECURE_LINK_HEADER_SIZE + SECURE_LINK_TAG_SIZE)
/* CSP_BUFFER_SIZE is 256 bytes: 256 - 32 = 224 bytes of plaintext maximum. */
#define SECURE_LINK_MAX_PLAINTEXT 224u
#define SECURE_LINK_MAX_ENVELOPE (SECURE_LINK_MAX_PLAINTEXT + SECURE_LINK_OVERHEAD)

#define SECURE_LINK_OBC_ADDRESS 10u
#define SECURE_LINK_GS_ADDRESS 1u
#define SECURE_LINK_TELEMETRY_PORT 10u
#define SECURE_LINK_COMMAND_PORT 20u

#define SECURE_LINK_MSG_TELEMETRY 1u
#define SECURE_LINK_MSG_COMMAND 2u
#define SECURE_LINK_MSG_RESPONSE 3u

  typedef enum
  {
    SECURE_LINK_OK = 0,
    SECURE_LINK_ERR_NOT_READY = -1,
    SECURE_LINK_ERR_INVALID_ARG = -2,
    SECURE_LINK_ERR_NOT_PROVISIONED = -3,
    SECURE_LINK_ERR_STORAGE = -4,
    SECURE_LINK_ERR_CORRUPT = -5,
    SECURE_LINK_ERR_MALFORMED = -6,
    SECURE_LINK_ERR_UNSUPPORTED = -7,
    SECURE_LINK_ERR_AUTH = -8,
    SECURE_LINK_ERR_REPLAY = -9,
    SECURE_LINK_ERR_UNKNOWN_KEY = -10,
    SECURE_LINK_ERR_BUFFER = -11,
    SECURE_LINK_ERR_CRYPTO = -12
  } secure_link_status_t;

  /**
   * @brief Load provisioned keys, derive SL1 keys, increment boot_id and load
   *        persisted uplink replay state.
   *
   * Fails closed: on key_store load/derive/boot_id persistence failure the
   * module stays not-ready and must not transmit or accept SL1 traffic.
   */
  secure_link_status_t secure_link_init(void);

  bool secure_link_is_ready(void);

  /**
   * @brief Build an encrypted telemetry envelope (OBC -> GS, type 1, ports 10/10).
   *        Allocates the next downlink sequence number (shared with responses).
   */
  secure_link_status_t secure_link_build_telemetry_envelope(const uint8_t *plain, size_t plain_len,
                                                            uint8_t *env, size_t env_cap,
                                                            size_t *env_len);

  /**
   * @brief Build an encrypted command response envelope (OBC -> GS, type 3,
   *        ports 20/20), sharing the downlink sequence space with telemetry.
   */
  secure_link_status_t secure_link_build_response_envelope(const uint8_t *plain, size_t plain_len,
                                                           uint8_t *env, size_t env_cap,
                                                           size_t *env_len);

  /**
   * @brief Authenticate, decrypt and replay-check an uplink command envelope.
   *
   * Validates the GS->OBC command binding (src=1, dst=10, sport=20, dport=20),
   * key_id, strict replay ordering, AEAD tag, and persists the updated
   * (key_id, boot_id, seq) state BEFORE returning the plaintext. On any error
   * no state change is returned and plaintext is zeroized.
   */
  secure_link_status_t secure_link_decrypt_command(const uint8_t *env, size_t env_len, uint8_t src,
                                                   uint8_t dst, uint8_t sport, uint8_t dport,
                                                   uint8_t *plain, size_t plain_cap,
                                                   size_t *plain_len);

  /** Serialize TX sequence allocation + build + transmit between tasks. */
  void secure_link_tx_lock(void);
  void secure_link_tx_unlock(void);

  void secure_link_zeroize(void *buf, size_t len);

#ifndef PICO_BUILD
  /* Host-build/test helpers (not compiled into the Pico firmware). */
  void secure_link_host_reset(void);
  void secure_link_host_fail_state_writes(bool fail);
  bool secure_link_host_read_state_sector(uint8_t *out, size_t len);
  bool secure_link_host_write_state_sector(const uint8_t *sector, size_t len);
#endif

#ifdef __cplusplus
}
#endif

#endif /* SECURE_LINK_H */
