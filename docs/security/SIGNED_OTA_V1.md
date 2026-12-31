# Signed OTA v1 (S3) — Bootloader Verification, Anti-Rollback and Signing Runbook

**Status:** Implemented (Security MVP v1, S3 of epic #28, issue #31).
**Related:** [SECURITY_MVP_V1.md](SECURITY_MVP_V1.md) §3.5/§4/§6,
[PROVISIONING_V1.md](PROVISIONING_V1.md), [COMMAND_TRUST_MODEL.md](COMMAND_TRUST_MODEL.md),
`include/ota_verify.h`, `include/ota_policy.h`, `include/ota_key.h`,
`scripts/sign_firmware.py`.

## 1. Scope and decisions

- Images are signed with **ECDSA secp256k1 / SHA-256** in the RP2350
  `picotool seal`-compatible format (PICOBIN `IMAGE_DEF` block appended to the
  raw firmware image). The signing format stays `picotool`-compatible so the
  bootrom secure-boot / OTP hardening deferred in `SECURITY_MVP_V1.md` §6 can
  be enabled later without re-signing images.
- The bootloader verifies signature, metadata (version/rollback) and CRC
  before accepting/keeping a slot, before booting, and on first boot of a
  fresh image; the upload path verifies the staged image before commit.
- **Anti-rollback**: every signed image carries a monotonic 16-bit rollback
  version (picotool `--rollback`). The highest accepted version is persisted
  in `boot_meta_t.min_rollback_version`; images with a lower value are
  rejected on upload verify and on boot.
- **Trusted key**: the bootloader trusts a SHA-256 fingerprint of the
  64-byte raw `X||Y` secp256k1 public key provisioned out-of-band in a
  dedicated internal-flash sector (`0x10315000`, see
  [PROVISIONING_V1.md](PROVISIONING_V1.md)). Missing/corrupt provisioning
  fails closed: no signed image is accepted. OTP `BOOTKEY` enrollment remains
  part of the deferred hardening (§6 of `SECURITY_MVP_V1.md`).
- **Deferred (unchanged):** SRAM-packaged signed images / TOCTOU mitigation,
  irreversible OTP production hardening (`DEBUG_DISABLE`,
  `SECURE_DEBUG_DISABLE`, glitch detectors, disabling BOOTSEL/USB/UART boot,
  bootrom secure-boot enforcement flags).

## 2. Signed image format and verification rules

A signed image is the raw `.bin` with the PICOBIN `IMAGE_DEF` block appended
by `picotool seal --hash --sign --major M --minor m --rollback R`:

| Item | Requirement |
| --- | --- |
| Block location | At the end of the image; block end marker `0xAB123579` last word, `LAST` item delimits block length (≤ `0x280` bytes) |
| `LOAD_MAP` | Data entries must be contiguous and cover the **entire** payload before the block (no gaps/overlaps, ≤ 16 entries); clear/pin entries hash their 4-byte size |
| `HASH_DEF` | SHA-256 only; `block_words_to_hash` must end exactly after the `HASH_DEF` item |
| `VERSION` | Must exist and carry a rollback version (`--rollback` required) |
| `SIGNATURE` | secp256k1 item (64-byte raw pubkey + 64-byte raw `r\|\|s` signature), outside the hashed block region |
| `HASH_VALUE` | If present, must match the computed digest |

Digest = `SHA-256(LOAD_MAP data || block words up to HASH_DEF)`. Accept only
when the embedded public key fingerprint (`SHA-256(raw pubkey)`) equals the
provisioned fingerprint, the ECDSA signature verifies, and the rollback
version is `>=` the persisted counter. Implementation:
`src/core/ota_verify.c` (parser + SHA-256 + vendored micro-ecc secp256k1),
`src/core/ota_policy.c` (key lookup + rollback policy), `src/core/ota_key.c`
(provisioned fingerprint record).

## 3. Provisioning the trusted OTA key

The provisioning UF2 (`scripts/provision.py image`) can add the OTA key
fingerprint record at `0x10315000` (`--ota-fingerprint <64 hex>`). Use the
fingerprint printed by the signing tool (or its `--fingerprint-file` output):

```bash
# Initial provisioning (same UF2 as the SL1 records)
python3 scripts/provision.py image ~/secure/obc-01.bundle.json \
    --ota-fingerprint "$(cat artifacts/cubesat_obc_pico.ota_fingerprint.txt)" \
    --out ~/secure/provisioning.uf2

# Add/rotate only the OTA fingerprint (does not touch SL1 keys, boot_id or
# replay state; use this on an already-provisioned bench/OBC)
python3 scripts/provision.py ota-key \
    --fingerprint "$(cat artifacts/cubesat_obc_pico.ota_fingerprint.txt)" \
    --out ~/secure/ota_key.uf2
```

The fingerprint is the SHA-256 of the 64-byte raw public key (the same value
`picotool seal` writes to `bootkey0` in its OTP JSON). The private key is
never stored in the repository or in the provisioning bundle.

## 4. Signing pipeline and key handling

### 4.1 Key generation (offline / maintainer workstation)

```bash
openssl ecparam -name secp256k1 -genkey -noout -out ~/secure/obc-ota-key.pem
chmod 600 ~/secure/obc-ota-key.pem
```

Use a **disposable test key** for bench/dev and a separate flight key stored
only as an offline or CI secret. Never commit private keys or OTP JSON files.
`picotool seal` needs a `picotool` binary (v2.3.1 used for the test vectors and
fixtures).

### 4.2 Signing a build

```bash
CMAKE_BUILD=build_pico/src/cubesat_obc_pico.bin
python3 scripts/sign_firmware.py \
    --in "$CMAKE_BUILD" \
    --key ~/secure/obc-ota-key.pem \
    --out artifacts/cubesat_obc_pico.signed.bin \
    --uf2-out artifacts/cubesat_obc_pico.signed.uf2 \
    --major 2 --minor 5 --rollback 7 \
    --fingerprint-file artifacts/cubesat_obc_pico.ota_fingerprint.txt
```

Outputs:

- `cubesat_obc_pico.signed.bin` — artifact for the authenticated SL1 upload
  (`FW_UPLOAD_START total_size` = exact signed size, `expected_crc` = CRC32 of
  the signed image).
- `cubesat_obc_pico.signed.uf2` — BOOTSEL UF2 for bench flashing / combining
  (`combine_uf2.py bootloader.uf2 cubesat_obc_pico.signed.uf2 combined.uf2`).
- `cubesat_obc_pico.ota_fingerprint.txt` — 64-hex fingerprint to provision.

`scripts/pico_ci.sh pico-build` performs the same signing automatically when
`OTA_SIGNING_KEY` (PEM path) and `OTA_ROLLBACK` are set (`OTA_MAJOR`/`OTA_MINOR`
default `1`/`0`), and `bootloader-build` prefers the signed UF2 for the
combined image when present.

### 4.3 Release version bump procedure

1. Choose the new `--major`/`--minor` product version (informational, shown
   in boot logs/boot info).
2. Choose a rollback version **strictly greater** than any previously
   provisioned/booted image (`--rollback N`, 0–65535). Never reuse or lower a
   rollback value for a release; the persisted counter only moves upward.
3. Sign the release image, record its fingerprint, and provision/update the
   OTA fingerprint record on the OBC when rotating the signing key (replacing
   the provisioning UF2).
4. Upload the signed BIN over the authenticated SL1 channel (`CMD_FW_UPLOAD_*`)
   and verify/commit. The counter advances on commit and again on first boot.

The first release MUST use a rollback version ≥ 1; test and flight keys
should be distinct (provision the matching fingerprint for each unit).

## 5. Bootloader flow and boot status

- **Slot validation** (`bootloader/bootloader.c:validate_slot`): slot metadata
  valid → `image_size` in range → CRC32 matches → `ota_policy_check_image()`
  (provisioned key fingerprint + signature + rollback ≥ persisted counter).
  Any failure counts toward the per-slot failure counter; slot A is tried
  before slot B.
- **First flash / trust-on-first-boot**: a freshly flashed slot with no FMM
  metadata is accepted only after the same signature + rollback verification;
  the bootloader then creates slot metadata (version = signed rollback) and
  updates the counter. Unsigned or tampered fresh images are rejected.
- **Golden restore** (W25Q64 external golden source) is validated with the
  same policy; the golden image source must be signed and its rollback version
  ≥ counter. An unsigned golden source fails closed (halt).
- **Persisted counter**: stored in `boot_meta_t.min_rollback_version`
  (32-byte record at `0x10221000`); updates are monotonic and written before
  jumping to the accepted image.
- **Boot status** (`boot_status_t` in SRAM, `include/boot_info.h`):
  - `BOOT_STATUS_FLAG_SIG_OK` — the booted image passed signature verification.
  - `BOOT_STATUS_FLAG_SIG_FAIL` — signature/key verification failed.
  - `BOOT_STATUS_FLAG_ROLLBACK_REJECTED` — signature ok but rollback version
    below the persisted counter.
  - `boot_reason` codes 7–12 report slot A/B signature/rollback failures and
    golden signature/rollback failures (`bootloader/bootloader.c`).
  - The `reset_cause` field is now written to the SRAM status as well.

## 6. Authenticated upload flow

`CMD_FW_UPLOAD_*` remain `CMD_ACCESS_AUTHENTICATED` (SL1-verified envelope
required; see [COMMAND_TRUST_MODEL.md](COMMAND_TRUST_MODEL.md)).

- `FW_UPLOAD_START` → `FW_UPLOAD_CHUNK`×N → `FW_UPLOAD_VERIFY` →
  `FW_UPLOAD_COMMIT` (or `FW_UPLOAD_ABORT`).
- SL1 command plaintext is limited to 224 bytes, but CSP v2 KISS framing
  (6-byte header + 4-byte CRC + 32-byte SL1 overhead) caps reliable
  `FW_UPLOAD_CHUNK` data at about 210 bytes per command in practice. Staging
  is packed sequentially in receive order (any chunk size 1..256 is accepted;
  the sum must equal `total_size`), so the uploader may use e.g. 200-byte
  chunks over SL1 and the last chunk may be shorter. Over 9600-baud HC-12 a
  full ~477 KB image takes roughly 15–20 minutes; negative verify cases can be
  exercised with small signed fixtures.
- `fw_upload_verify()` checks the staged CRC32, loads the provisioned OTA key
  fingerprint, verifies the signed image (signature + metadata + complete
  payload coverage) and rejects rollback versions below the persisted counter.
  Return codes: `0` ok, `-1` CRC mismatch, `-2` wrong state, `-3`
  signature/metadata rejected, `-4` rollback rejected, `-5` OTA key not
  provisioned/corrupt, `-6` staging read failure. Failures move the upload to
  `FW_STATE_FAILED`; commit is impossible.
- `fw_upload_commit()` requires `FW_STATE_VERIFIED`, re-checks the staged
  CRC before programming the inactive slot, writes
  `slot_metadata_t.version = signed rollback version`, advances
  `boot_meta_t.min_rollback_version`, and never touches the active slot.
- `FW_UPLOAD_ABORT` clears the upload state; active/inactive slots and the
  counter are unchanged.

## 7. Bench / HIL procedure (S4 scenario 7)

Hardware setup: Pico 2W with signed combined UF2 + provisioning UF2 carrying
the matching OTA fingerprint, HC-12 link and ground station running SL1
(`CoreVibe-Space/cubesat-project` #33/#34).

1. Provision the OBC: flash `provisioning.uf2` (SL1 records + OTA fingerprint)
   and the signed combined UF2 (`bootloader.uf2` + `cubesat_obc_pico.signed.uf2`).
2. Boot and confirm `STATUS`/`FW_BOOT_INFO` report the signed image and the
   boot status carries `BOOT_STATUS_FLAG_SIG_OK`.
3. From the GS over SL1, upload the signed BIN (wrong CRC, tampered payload,
   unsigned image, rollback below counter, wrong key) → expect verify
   rejection (`-1`..`-5`) and active slot untouched.
4. Upload a valid higher-rollback signed image → verify/commit → reboot →
   confirm new version boots and the rollback counter advanced.
5. Attempt to re-upload the older signed image → rejected with rollback error.
6. Record evidence (build hashes, key fingerprint, commands, logs) in
   `cubesat-project` issue #34.

**Bench results (Pico 2W + HC-12 + Arduino GS BRIDGE, 2026-12-31):**

- Signed Slot A boot: bootloader verifies the sealed image (v2.0 rollback 1)
  and the app boots with SL1 ready; `FW_BOOT_INFO` reports slot=1,
  golden_valid=1.
- Negative uploads over SL1 (200-byte chunks): unsigned fixture → VERIFY -3;
  tampered image with valid CRC → -3; validly signed with an unprovisioned key
  → -3; valid bench-key image (rollback 2) → VERIFY 0 then ABORT (no commit).
- Full signed upload of a 477 KB image (v2.1 rollback 2, 2389 chunks with
  per-chunk retry under ~10% radio frame loss) → VERIFY 0, COMMIT 0, Slot B
  programmed; reboot boots Slot B (`current_slot=2`) and the bootloader
  rejects Slot A (rollback 1 < counter 2).
- Downgrade attempt: rollback-1 image → VERIFY -4 (`ROLLBACK REJECTED`).
- Production build (BOOTLOADER_USB_DEBUG=OFF, BOOTLOADER_TRACE=OFF) with the
  same test key boots Slot A with SL1 ready.

Bench findings fixed in the same change set: bootloader FPU enable on custom
reset, UART RX demux/KISS resync after a lost FEND, W25Q64 whole-operation
mutex (staging corruption during concurrent telemetry writes), and slot
metadata CRC-32 variant (ISO-HDLC, matching the bootloader).

## 8. Recovery notes

- If the device halts after S3 because the flashed image or golden source is
  unsigned: flash the signed combined UF2 and the provisioning UF2 with the
  matching OTA fingerprint in BOOTSEL mode.
- If the OTA key record is corrupted or erased, boot refuses every image
  (fail closed); re-flash the provisioning UF2. The SL1 bundle records remain
  intact unless the provisioning UF2 is rewritten.
- Rolling back the bootloader/firmware software on the bench requires a fresh
  signed image with a rollback version ≥ the persisted counter (or clearing
  `boot_meta_t` via a full-chip erase).

## 9. Memory / size notes (reference build, 2026-12-31)

- Bootloader (production): `.bin=45,228` B — fits the 64 KiB bootloader
  region (includes portable micro-ecc + SHA-256). Trace bench build is
  45,900 B; a `BOOTLOADER_USB_DEBUG=ON` build pulls in tinyusb (~61.5 KB)
  and did not boot reliably — keep USB debug off for real runs.
- Firmware (unsigned `.bin`): 477,564 B; sealed image: 477,812 B (+248 B
  block) — fits the 512 KiB `MAX_IMAGE_SIZE` slot validation limit.
- Vendored third-party: micro-ecc v1.2 (BSD-2-Clause) in
  `third_party/micro-ecc/` (see its `VENDORED.md`).
