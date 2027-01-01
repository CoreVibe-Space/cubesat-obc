# Command Trust Model and Input Validation (S1)

**Status:** Implemented in firmware (S1 of Security MVP v1, issue #27); signed
OTA verification added in S3 (#31)
**Related:** [SECURITY_MVP_V1.md](SECURITY_MVP_V1.md),
[SIGNED_OTA_V1.md](SIGNED_OTA_V1.md),
[SECURE_LINK_V1.md](../protocol/SECURE_LINK_V1.md), issue #30 (SL1), issue #31
(signed OTA).

## Command sources

| Source | Transport | Trust level | Status |
| --- | --- | --- | --- |
| CSP command port 20 | CSP/KISS over UART1/HC-12 | **Untrusted** until Secure Link v1 (SL1) verifies the envelope | SL1 envelope required (#30): HMAC/AEAD, key_id, replay state; plaintext CSP commands rejected when SL1 ready |
| UART1 ASCII text commands | HC-12 | **Legacy bench/dev**, unauthenticated | Active only while SL1 is not provisioned; firmware ignores text commands once `secure_link_is_ready()` (#30) |

The legacy text command path exists only for bench bring-up and is not an
authenticated interface. Firmware ignores UART1 text commands once SL1 is
ready (provisioned keys), and rejects any plaintext CSP command; only the
SL1-protected CSP command path is accepted on a provisioned (flight) unit.

## CSP command access classes

Every CSP command is declared in the command registry in
`src/tasks/command_task.c` with a name, exact/range payload length and access
class.

- **PUBLIC** — informational/read-only; accepted without authentication:
  `ECHO`, `GPS_STATUS`, `STATUS`, `FAULT_LIST`, `TELEMETRY_REQ`, `FW_BOOT_INFO`.
- **AUTHENTICATED** — requires an SL1-authenticated session
  (`process_command_packet_authorized(..., authenticated=true)` after SL1
  envelope verification): `REBOOT`, `SET_MODE`, `PAYLOAD_CAPTURE`, `LOG_DUMP`,
  `SENSOR_RESET`, `GPS_RESET_STATS`, `TELEMETRY_DUMP`, `DEPLOY`, and all
  `FW_UPLOAD_*` commands (`START`, `CHUNK`, `VERIFY`, `COMMIT`, `ABORT`).

`process_command_packet()` (the unauthenticated entry point) accepts PUBLIC
commands only; AUTHENTICATED commands are dropped. The SL1 integration (#30)
must call `process_command_packet_authorized()` with the verified
authentication state.

## Length validation (packet->length includes the 1-byte cmd_id)

| Command | Accepted length | Additional checks |
| --- | --- | --- |
| ECHO | 1–255 | — |
| REBOOT, PAYLOAD_CAPTURE, GPS_STATUS, STATUS, FAULT_LIST, TELEMETRY_REQ, GPS_RESET_STATS, DEPLOY, FW_UPLOAD_VERIFY, FW_UPLOAD_COMMIT, FW_UPLOAD_ABORT, FW_BOOT_INFO | 1 | — |
| SET_MODE | 2 | mode byte must be `< FM_COUNT` |
| LOG_DUMP, SENSOR_RESET | 2 | — |
| TELEMETRY_DUMP | 1 or 5 | 5 = cmd_id + 4-byte `start_seq`; truncated 2–4 reject |
| FW_UPLOAD_START | 10 | payload `target_slot(1) + total_size(4) + expected_crc(4)`; `target_slot` must be `BOOT_SLOT_A` or `BOOT_SLOT_B` (`fw_upload_start()` returns -3 otherwise) |
| FW_UPLOAD_CHUNK | 6–261 | payload `seq(4) + data(1..256)`; staging is packed sequentially in receive order, so any chunk size 1..256 is valid (over SL1 + CSP v2 KISS framing the reliable data limit is ~210 bytes per chunk; the bench uploader uses 200); length validated before computing data length (no unsigned underflow) and chunks may not exceed the declared total_size |

Unknown ids, out-of-range lengths, invalid mode/slot values and unauthorized
requests are dropped without executing side effects, logged, and the packet
buffer is freed. `CMD_TELEMETRY_REQ` now targets the actual task name
`"Telemetry"` (was `"TelemetryTask"`).

## OTA integrity and authentication decision

CRC32 in the upload state machine detects accidental corruption only; it is
not a security control. Firmware images are signed with ECDSA secp256k1 /
SHA-256 in the picotool-compatible format and verified against the
provisioned key fingerprint and persisted anti-rollback counter (S3 #31,
[SIGNED_OTA_V1.md](SIGNED_OTA_V1.md)):

- `fw_upload_verify()` checks CRC32, length, signature, metadata and rollback
  version before `FW_UPLOAD_COMMIT`; unsigned, tampered, wrong-key and
  rollback images are rejected and leave the active slot untouched.
- The bootloader performs the same verification before accepting or booting a
  slot (including fresh images and golden restore) and exposes the result via
  boot status flags.
- Upload commands remain `CMD_ACCESS_AUTHENTICATED`; SL1 (#30) must be
  provisioned and active before any `CMD_FW_UPLOAD_*` is dispatched.

## Out of scope for this step (follow-up status)

- SL1 envelope verification and authentication state propagation — done in
  #30.
- Signed OTA verification and anti-rollback enforcement — done in #31.
- Rate limiting (10 commands/s) is implemented with SL1 (#30); lockout/audit
  logging beyond drop counters remains future work.
- Text command authorization: the legacy bench path is documented as
  unauthenticated and disabled for flight once SL1 is provisioned (#30).
