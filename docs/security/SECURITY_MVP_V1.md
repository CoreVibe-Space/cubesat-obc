# Security MVP v1 — Scope, Threat Model and Cross-Project Plan

> **Implementation status (2026-12-31):** S0–S3 implemented — S1 (#27 command
> validation/trust model), S1b (#29 provisioning/keystore), S2 (#30 SL1) and
> S3 (#31 signed OTA, see [SIGNED_OTA_V1.md](SIGNED_OTA_V1.md)). S4 HIL
> scenario 7 (signed OTA over HC-12) and final docs closure remain open in
> the cross-project tracker.

**Status:** Draft S0 (scope approval pending; implementation starts in S1)
**Repositories:** `CoreVibe-Space/cubesat-obc` (OBC firmware, bootloader, protocol
contract), `CoreVibe-Space/cubesat-project` (ground station, bridge,
dashboard, HIL/sim), local `cubesat-hil` / `cubesat-sim` harnesses.

## 1. Goal

Add proportionate security to the CubeSat OBC radio link and firmware update
path with the smallest professional scope: authenticated commands, integrity
and replay protection on the link, and signed firmware updates. Everything is
driven by the normative wire contract
[`docs/protocol/SECURE_LINK_V1.md`](../protocol/SECURE_LINK_V1.md) and its
shared test vectors
([`secure_link_v1.json`](../protocol/test-vectors/secure_link_v1.json)).

## 2. Threat model (summary)

| Threat | Example | Mitigation in MVP | Residual risk |
| --- | --- | --- | --- |
| Command spoofing | Rogue transmitter sends `MODE=`/`DEPLOY` | SL1 AEAD + per-satellite key | Key compromise |
| Replay | Resend captured command/telemetry | `boot_id` + monotonic `seq`, persisted receiver state | State loss handled fail-closed |
| Tampering | Modify CSP payload/header/ports | AEAD covers payload + AAD (CSP header/ports) | — |
| Passive eavesdropping | Sniff GPS/attitude/battery over HC-12 | Telemetry is encrypted (AEAD) | Metadata (CSP addressing, timing) visible |
| OTA tampering | Push arbitrary image with valid CRC32 | ECDSA-secp256k1/SHA-256 signed images + anti-rollback | Private signing key compromise |
| Unauthorized upload / DoS | Flood commands, corrupt staging | Authenticated session, upload gating, rate limit, silent drop | Radio jamming not prevented |
| Radio jamming/DoS | Block HC-12 channel | Not preventable by crypto; autonomous SAFE/watchdog remain | Accepted |
| Physical access / flash swap / debug | Rewrite QSPI, SWD, BOOTSEL | Deferred hardening (see section 6) | Accepted for MVP |

Assets: command authority, firmware integrity/authenticity, mission telemetry
confidentiality, satellite availability.

## 3. Decisions (approved for S0)

1. **AEAD primitive: ChaCha20-Poly1305 (RFC 8439)** — 32-byte key, 12-byte
   nonce, 16-byte tag. RP2350 has a SHA-256 accelerator but no AES
   accelerator; ChaCha20-Poly1305 is small, fast in software and constant-time.
   One primitive for both directions; keys derived with HKDF-SHA-256 from a
   per-satellite 32-byte PSK (separate `key_up` / `key_down`).
2. **Telemetry is encrypted and authenticated**, same envelope as commands.
   Rationale: single code path, hides GPS/attitude/battery/state from passive
   listeners, overhead is only 16-byte header + 16-byte tag per frame (fits
   easily at 1 Hz on 9600 baud). No MAC-only mode in v1.
3. **No over-the-air key exchange** in v1: out-of-band per-satellite PSK with
   `key_id` for rotation; up to two active keys during rotation.
4. **Anti-replay**: `boot_id` (persisted sender boot counter) + monotonic
   `seq`; nonce = `boot_id || seq` (not transmitted). Sender fails closed if
   it cannot persist a new `boot_id`. Receiver persists its last accepted
   state; command state is persisted before side effects.
5. **OTA**: firmware images signed with **ECDSA secp256k1 / SHA-256** in the
   RP2350 `picotool seal` format. The public-key fingerprint is provisioned
   out-of-band: the v1 implementation stores it in a dedicated internal-flash
   provisioning record (`0x10315000`, see
   [PROVISIONING_V1.md](PROVISIONING_V1.md) and
   [SIGNED_OTA_V1.md](SIGNED_OTA_V1.md)); OTP `BOOTKEY` enrollment belongs to
   the deferred hardening in section 6. The bootloader verifies signature and
   version (anti-rollback) before accepting/committing an image. Upload
   commands require an authenticated SL1 session. Image signature verification
   is mandatory; irreversible bootrom enforcement is deferred (section 6).
6. **Command hardening (#79)**: one command registry, strict payload length
   validation, armed/privileged gating for dangerous commands (`REBOOT`,
   `MODE=`, `DEPLOY`, calibration, `FW_UPLOAD_*`), rate limit, silent drop +
   counters on auth failure. Legacy ASCII text uplink and raw `0xAA 55`
   telemetry are disabled in flight builds.

## 4. In scope (MVP v1)

- `SECURE_LINK_V1` implementation on OBC and ground station over CSP/KISS on
  UART1/HC-12 (prerequisite: the CSP/KISS RX/TX baseline from issue #71).
- Shared test vectors consumed by both repositories; host unit tests (known
  answers, tamper, replay, ordering, limits).
- Command validation/registry and dangerous-command gating (#79).
- Signed firmware verification in the bootloader, anti-rollback, signed
  release pipeline, and authenticated FW upload commands.
- Per-satellite key provisioning procedure (OBC and GS) with test vs
  production keys.
- Ground-station support: SL1 framing/AEAD, persistent counters, local
  keystore, operator-facing error/audit fields.
- HIL evidence on the bench with HC-12: valid command/response, telemetry,
  bad tag, replay, signed upload accepted, unsigned/rollback rejected.
- Documentation updates: this doc, `SECURE_LINK_V1.md`, ICD/COMMS baseline
  notes, `BASELINE_STATUS.md`, `README`, `CHANGELOG`, provisioning runbook.

## 5. Out of scope (v1)

- CCSDS SDLS full compliance, PKI/multi-operator roles, over-the-air rekeying.
- Jamming/DoS prevention.
- Flash confidentiality/read-out protection; side-channel/fault-injection
  hardening beyond constant-time software crypto.
- TrustZone partitioning.

## 6. Explicitly deferred physical/OTP hardening

Per project decision, v1 does **not** implement:

- SRAM-packaged signed images / TOCTOU mitigation (running signed code from
  XIP flash remains vulnerable to a physical attacker rewriting QSPI between
  signature check and execution);
- irreversible RP2350 OTP production settings: `CRIT1.DEBUG_DISABLE`,
  `CRIT1.SECURE_DEBUG_DISABLE`, glitch detectors, disabling BOOTSEL/USB/UART
  boot, and bootrom secure-boot enforcement flags.

These require a sacrificial board and a recovery plan and are tracked as a
separate future hardening item. The MVP signing format stays
`picotool`-compatible so they can be enabled later without re-signing.

## 7. Cross-project coordination

The wire contract lives in `cubesat-obc` as the single source of truth. A
change to `SECURE_LINK_V1.md` sections 2–6 is a protocol change: bump the
version, update the shared vectors, and update both implementations.

| Component | Repository | Owner of |
| --- | --- | --- |
| `SECURE_LINK_V1` spec + vectors | `CoreVibe-Space/cubesat-obc` | Contract, test-vector regeneration |
| CSP/KISS link + SL1 + command registry + OTA/bootloader | `CoreVibe-Space/cubesat-obc` | OBC implementation, host tests |
| Ground station framing/AEAD, keystore, dashboard fields | `CoreVibe-Space/cubesat-project` | GS implementation + pytest using the shared vectors |
| HIL bench scenarios/evidence | `cubesat-hil` (local, path referenced from umbrella issue) | HIL runs |
| Simulator framing/telemetry model | `cubesat-sim` (local) | Compatibility if protocol changes affect it |

Coordination mechanics:

- One umbrella issue in `CoreVibe-Space/cubesat-obc` (“Secure link + signed OTA
  v1”) with child issues per component and a shared milestone `secure-link-v1`.
  Each child issue links the exact spec commit and the shared vector file.
- PRs cross-reference: `Closes #N` locally and `Refs <repo>#N` for the peer.
- Shared vectors: `docs/protocol/test-vectors/secure_link_v1.json` is pinned
  by commit/SHA in the GS tests; both sides must pass the same vectors before
  integration.
- Protocol version in every header (`version=0x01`); any breaking change bumps
  it and the vectors file name/version.

## 8. Sequencing (S0–S4)

| Stage | Deliverable | Exit criteria |
| --- | --- | --- |
| **S0** (this) | Spec, threat model, vectors, issue breakdown | Review agreement on scope, primitives and wire contract |
| **S1** | #79 command validation/registry + dangerous-command gating; OBC/GS key provisioning format | Host tests green; no unauthenticated privileged commands |
| **S2** | SL1 implementation on OBC + GS (parallel, shared vectors) over CSP/KISS (#71 prerequisite) | Both sides pass shared vectors; host tests for replay/tamper/limits |
| **S3** | Signed OTA: image signing pipeline, bootloader signature + anti-rollback verification, authenticated upload in GS | Unsigned/tampered/rollback images rejected on host and HIL |
| **S4** | HIL bench with HC-12 + docs closure + release notes | Positive/negative HIL evidence recorded; issues closed |

## 9. Provisioning bundle (coordination format)

Out-of-band provisioning data shared by OBC and GS tooling (never committed):

```json
{
  "sat_id": "obc-01",
  "protocol": "sl1",
  "key_id": 1,
  "psk_hex": "<32 random bytes hex>",
  "notes": "test keys use key_id 1..127; flight keys 128..255"
}
```

The OBC provisioning tool writes the PSK to protected storage (OTP/locked
flash); the GS tool imports the same bundle into its local keystore. Key
material is never exchanged over the radio.
