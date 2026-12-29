# Secure Link v1 (SL1) — OBC ↔ Ground Station over UART1 / HC-12

**Status:** Implemented in OBC firmware (S2 #95); GS implementation tracked in CoreVibe-Space/cubesat-project#32
**Applies to:** OBC (RP2350 firmware) and ground station (cubesat-project) over
UART1 / HC-12, carried inside CSP/KISS packets.
**Related:** [docs/security/SECURITY_MVP_V1.md](../security/SECURITY_MVP_V1.md),
issue #71 (CSP/KISS RX), issue #79 (command validation),
`docs/protocol/test-vectors/secure_link_v1.json`.

This document is the **normative wire contract** between the OBC and the ground
station. Changing anything in sections 2–6 requires a protocol version bump,
new test vectors and updates in both repositories.

## 1. Purpose and transport

SL1 authenticates and encrypts every application payload exchanged over the
radio link. It replaces the unauthenticated legacy paths (ASCII text commands
and raw `0xAA 0x55` telemetry frames) in flight builds.

- Physical/transport layer: HC-12 on UART1 (GPIO8/9), 9600 8N1.
- Network framing: CSP over KISS (libcsp). CSP addresses: OBC = 10, GS = 1.
- CSP ports: telemetry = 10 (OBC → GS), commands = 20 (GS → OBC requests and
  OBC → GS responses).
- The SL1 envelope is the CSP **payload**; the CSP header fields are covered
  by the AAD (section 4.3).

## 2. Cryptographic primitives

| Purpose | Algorithm | Parameters |
| --- | --- | --- |
| AEAD | ChaCha20-Poly1305 (RFC 8439) | 32-byte key, 12-byte nonce, 16-byte tag |
| Key derivation | HKDF-SHA-256 (RFC 5869) | 32-byte PSK input, 32-byte output per direction |
| Integrity of pre-shared key | out-of-band provisioning | 32 random bytes per unit |

**Decision — AEAD primitive: ChaCha20-Poly1305.** The RP2350 provides a SHA-256
accelerator but no AES accelerator; ChaCha20-Poly1305 is small, constant-time
in software and has an RFC test suite. At 1 Hz telemetry the CPU cost is
negligible. One primitive is used in both directions.

**Decision — telemetry is encrypted and authenticated.** Telemetry uses the
same AEAD envelope as commands (confidentiality + integrity, no MAC-only
path). This hides GPS coordinates, attitude, battery and mode from passive
listeners and keeps a single code path. Overhead is 32 bytes per frame
(16-byte header + 16-byte tag), which fits comfortably in the 9600 baud link.

### 2.1 Directional keys

At provisioning/init, derive two independent 32-byte keys from the pre-shared
key (PSK) with HKDF-SHA-256:

```
salt  = ASCII "cubesat-secure-link-v1"            (23 bytes)
key_up   = HKDF-SHA-256(PSK, salt, info="secure-link-v1/uplink",   L=32)  // GS -> OBC
key_down = HKDF-SHA-256(PSK, salt, info="secure-link-v1/downlink", L=32)  // OBC -> GS
```

Both sides derive the same pair. The PSK and derived keys must be zeroized
from temporary buffers, never logged and never included in telemetry.

## 3. Envelope layout

All multi-byte integer fields are **big-endian**.

### 3.1 Header (16 bytes, plaintext but authenticated)

| Offset | Size | Field | Value / notes |
| --- | --- | --- | --- |
| 0 | 1 | `version` | `0x01` (SL1) |
| 1 | 1 | `msg_type` | 1 = telemetry (downlink), 2 = command request (uplink), 3 = command response (downlink); 4–255 reserved |
| 2 | 1 | `key_id` | 1–255 identifies the PSK generation; 0 reserved/invalid |
| 3 | 1 | `flags` | Must be `0` in v1; receivers reject non-zero flags |
| 4 | 4 | `boot_id` | Sender boot/session counter, uint32 (see 4.2) |
| 8 | 8 | `seq` | Sender sequence number, uint64, starts at 1 and increments per message (see 4.2) |

### 3.2 Nonce (12 bytes, not transmitted)

```
nonce = boot_id (4 bytes BE) || seq (8 bytes BE)
```

The nonce is derived from the authenticated header; it is never transmitted
separately.

### 3.3 AAD (20 bytes)

```
AAD = header (16 bytes)
      || csp_src || csp_dst || csp_sport || csp_dport   (1 byte each, as in the CSP packet)
```

This binds the encrypted payload to the CSP routing fields and to the
header fields, so replaying a frame on another port/address or modifying a
header field fails authentication.

### 3.4 Payload

```
csp_payload = header (16) || ciphertext (N) || tag (16)
```

- `plaintext` = the application payload: telemetry struct or command payload
  as defined by the existing CSP structures; future payload changes must add
  their own version/length fields inside the plaintext.
- Maximum plaintext per message: **telemetry ≤ 96 bytes** (current packet is
  64 bytes), **command/response ≤ 224 bytes** (CSP_BUFFER_SIZE 256 minus the
  32-byte envelope overhead). Firmware upload chunks over SL1 carry at most
  219 data bytes (`seq` 4 bytes + 1-byte cmd_id), or the CSP buffer size must
  be raised in a new version.
- Encryption:

```
(ciphertext || tag) = ChaCha20-Poly1305.encrypt(key_dir, nonce, plaintext, AAD)
```

- `key_dir` is `key_up` for GS → OBC (msg_type 2) and `key_down` for OBC → GS
  (msg_type 1 and 3).

### 3.5 Port/type binding

| `msg_type` | Direction | CSP source → destination | sport → dport |
| --- | --- | --- | --- |
| 1 telemetry | OBC → GS | 10 → 1 | 10 → 10 |
| 2 command request | GS → OBC | 1 → 10 | 20 → 20 |
| 3 command response | OBC → GS | 10 → 1 | 20 → 20 |

A message whose type does not match its CSP source/destination/ports is
rejected before decryption.

## 4. Replay protection and ordering

State is tracked per `(key_id, sender)` for each direction. Each sender keeps
a single sequence space per `(key_id, boot_id)` shared by all message types.

### 4.1 Acceptance rule

A message is accepted only if:

```
boot_id > last_boot_id
   OR (boot_id == last_boot_id AND seq > last_seq)
```

Otherwise it is dropped as replay/stale (no response). Gaps in `seq` are
allowed for downlink (lost frames); telemetry does not retransmit.

### 4.2 `boot_id` and `seq` management

- `boot_id` is a sender-side persistent 32-bit counter, incremented and
  persisted **before** the first SL1 message of every sender start (OBC: a
  dedicated flash record with CRC; GS: local state file next to the PSK).
  A `boot_id` value must never be reused with the same key material.
- `seq` starts at 1 for each boot and increments by 1 for every encrypted
  message sent (telemetry, command request or command response).
- If the sender cannot persist the incremented `boot_id` (e.g. flash write
  failure, missing GS state), it **fails closed**: it must not transmit SL1
  messages (and the OBC must not accept authenticated commands) until
  provisioning/storage is fixed, and must raise/log a fault. This prevents
  nonce reuse under the same key.

### 4.3 Receiver persistence

- **OBC (uplink commands)**: persists `(key_id, last_boot_id, last_seq)` for
  the last accepted command **before** executing any side effect. Commands are
  low-rate, so one small flash record per accepted command is acceptable. On
  an ambiguous write result, the command is rejected (fail closed).
- **GS (downlink telemetry/responses)**: persists the equivalent state per
  satellite/key across restarts.
- Lost command frames are not retransmitted by the transport; the GS retries
  with a new `seq` after its response timeout. A duplicate response (old
  `seq`) is dropped by the GS replay rule.

### 4.4 Reboot behaviour

A sender that restarts increments `boot_id`; the receiver accepts the new
`boot_id` as strictly greater. Frames captured from an older `boot_id` are
rejected. If the receiver has no prior state for a key (fresh provisioning),
it initialises `last_boot_id = 0`, `last_seq = 0` and requires `seq >= 1`.

## 5. Error handling, rate limits and failure policy

- Any authentication failure, unknown `version`, unknown `key_id`,
  non-zero reserved `flags`, type/port mismatch or replay/stale frame is
  dropped **silently** (no error reply, no state change) and counted
  (`auth_fail`, `replay_drop` counters exposed in diagnostics only, no
  payload details).
- No state transition (mode, SAFE, deploy, flash write, OTA) may be triggered
  by an unauthenticated or rejected message.
- Command handling applies a rate limit (implementation-defined, e.g. max
  10 accepted commands/s) and ignores bursts beyond it; telemetry timing and
  watchdog feeding are never blocked by command processing.
- Decryption buffers are zeroized after use when they contained sensitive
  data; keys are never printed.
- On a secure-link failure the OBC remains in its current safe autonomous
  behaviour (watchdog, SAFE mode, telemetry storage continue); the link failure
  itself is not a reason to leave SAFE or to accept unauthenticated input.

## 6. Key provisioning and rotation

- Each satellite gets a unique 32-byte random PSK and `key_id` (1–255),
  provisioned out-of-band (programmer/bench tool, never over the radio).
- OBC storage: protected storage (OTP or locked flash region) — never in
  source, git, logs or telemetry. GS storage: local keystore file outside the
  repository.
- A receiver may accept up to **two** active `key_id` values during a
  rotation window, configured out-of-band; the sender uses one primary
  `key_id`. Retire the old key after cutover. Never reuse a `key_id` with new
  key material.
- Compromise response: provision a new `key_id` offline, cut over and retire
  the old one. v1 has no over-the-air rekeying.

## 7. Compatibility and legacy paths

- Flight builds accept only SL1 on the radio; the legacy ASCII text command
  path and raw `0xAA 0x55` binary telemetry are disabled (bench/debug builds
  may enable them behind an explicit build flag, never together with flight
  provisioning).
- Protocol version is `version = 0x01`. A future incompatible change bumps
  `version` and the test-vector file.

## 8. Out of scope for v1

The following are deliberately deferred (documented in `SECURITY_MVP_V1.md`):
physical-access hardening and TOCTOU mitigation (SRAM-packaged signed images),
irreversible OTP production settings (`DEBUG_DISABLE`, `SECURE_DEBUG_DISABLE`,
glitch detectors, disabling USB/UART boot), flash confidentiality, jamming/DoS
resistance, over-the-air key exchange/PKI, multi-operator roles, side-channel
and fault-injection hardening beyond constant-time software crypto.

## 9. Test vectors

`docs/protocol/test-vectors/secure_link_v1.json` contains:

- HKDF-SHA-256 derived `key_up` / `key_down` for a test PSK;
- a downlink telemetry vector (`boot_id=1`, `seq=1`, key_down);
- an uplink command vector (`boot_id=1`, `seq=1`, key_up);
- a downlink command response (`boot_id=1`, `seq=2`, key_down);
- negative cases: tampered tag, replayed command, wrong-direction key.

Both firmware host tests and ground-station tests must consume this same file
(pinning its commit/SHA) and pass before implementation is accepted.

## 10. Verification requirements (acceptance of implementation)

1. HKDF and AEAD produce the exact bytes of the shared vectors on OBC and GS.
2. Tampered tag, wrong key, wrong port/type, unknown key_id and replay are
   rejected without state changes; valid frames are accepted in order.
3. Reboot increments `boot_id`; old `boot_id` frames are rejected; sequence
   gaps in telemetry are tolerated; duplicate/old telemetry is dropped.
4. Rate-limit and fail-closed persistence behaviours are covered by host
   tests or HIL evidence.
5. HIL loopback over the real HC-12 path demonstrates command → response and
   telemetry with SL1 enabled, plus negative tests.
