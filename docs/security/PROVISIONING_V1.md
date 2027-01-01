# SL1 Provisioning v1 — Bundle, Records, Tool and Runbook

**Status:** Implemented S1b (#29) — firmware key store + host tooling; extended in S3 (#31) with the OTA signing-key fingerprint record
**Related:** [SECURITY_MVP_V1.md](SECURITY_MVP_V1.md) §9,
[SIGNED_OTA_V1.md](SIGNED_OTA_V1.md),
[SECURE_LINK_V1.md](../protocol/SECURE_LINK_V1.md) §6,
`include/key_store.h`, `include/ota_key.h`, `scripts/provision.py`,
[`test-vectors/provisioning_v1.json`](../protocol/test-vectors/provisioning_v1.json).

## 1. Bundle format (out-of-band, never committed)

```json
{
  "sat_id": "obc-01",
  "protocol": "sl1",
  "key_id": 1,
  "psk_hex": "<64 hex chars = 32 bytes>",
  "notes": "optional"
}
```

Validation rules (`scripts/provision.py`, mirrored in firmware):

- `sat_id`: 1–15 printable ASCII characters; stored NUL-padded in a 16-byte
  field.
- `protocol`: `"sl1"`.
- `key_id`: integer 1–255. Test keys use **1–127**, flight keys **128–255**.
- `psk_hex`: exactly 32 bytes; degenerate keys (all bytes equal: 00..00,
  FF..FF, repeated byte) are rejected.
- Unknown fields are rejected. `notes` is optional string metadata and is not
  stored in the flash record.

Generated bundle files are written with mode `0600`; keep them outside the
repository and never log or transmit them over the radio.

## 2. Flash storage layout

Dedicated 4 KB sectors at the start of the internal-flash reserved region
(`include/internal_flash_layout.h`):

| Region | Address | Size | Written by |
| --- | --- | --- | --- |
| SL1 provisioning record | `0x10312000` | 4 KB (`KEY_STORE_PROVISIONING_BASE`) | Provisioning UF2 (out-of-band) |
| SL1 boot_id record | `0x10313000` | 4 KB (`KEY_STORE_BOOT_ID_BASE`) | Provisioning UF2 (0), then firmware at every boot |
| SL1 replay state record | `0x10314000` | 4 KB (`SECURE_LINK_STATE_BASE`) | SL1 at runtime |
| OTA signing-key fingerprint | `0x10315000` | 4 KB (`OTA_KEY_BASE`) | Provisioning UF2 (out-of-band, S3) |

They do not overlap firmware slots, golden image, boot log, FMM metadata or
the persistent log region (`0x103FC000–0x103FFFFF`).

### 2.1 Provisioning record (`key_store_record_t`, 104 bytes, little-endian)

| Offset | Size | Field | Notes |
| --- | --- | --- | --- |
| 0 | 8 | magic | ASCII `OBSPROV1` |
| 8 | 1 | version | `1` |
| 9 | 1 | num_keys | 1 or 2; `keys[0]` primary, `keys[1]` secondary (rotation) |
| 10 | 2 | reserved | must be 0 |
| 12 | 16 | sat_id | ASCII, NUL-padded |
| 28 | 72 | keys[2] | each: `key_id(1)`, `reserved[3]=0`, `psk[32]`; unused slot all zero |
| 100 | 4 | crc32 | CRC-32/ISO-HDLC over bytes 0..99 |

Validation rejects wrong magic/version/CRC, non-zero reserved/unused fields,
invalid `sat_id`, `key_id` 0/duplicates and degenerate PSKs. Record bytes are
padded to the sector with `0xFF`.

### 2.2 boot_id record (`key_store_boot_id_record_t`, 32 bytes)

| Offset | Size | Field | Notes |
| --- | --- | --- | --- |
| 0 | 8 | magic | ASCII `OBBSID01` |
| 8 | 4 | boot_id | uint32 LE; provisioning UF2 initialises `0` |
| 12 | 16 | reserved | must be 0 |
| 28 | 4 | crc32 | CRC-32/ISO-HDLC over bytes 0..27 |

Firmware API (`key_store_boot_id_increment`) reads the record, increments it,
erases/programs the boot_id sector and verifies read-back. It fails closed
(`KEY_STORE_ERR_NOT_PROVISIONED` / `CORRUPT` / `STORAGE`) and refuses to wrap
past `UINT32_MAX`; SL1 send/accept must stop if it fails.

### 2.3 OTA signing-key fingerprint record (`ota_key_record_t`, 48 bytes)

Written by the provisioning UF2 when `--ota-fingerprint` is supplied (S3,
see [SIGNED_OTA_V1.md](SIGNED_OTA_V1.md)); read-only for firmware/bootloader.

| Offset | Size | Field | Notes |
| --- | --- | --- | --- |
| 0 | 8 | magic | ASCII `OBOTAKEY` |
| 8 | 1 | version | `1` |
| 9 | 3 | reserved | must be 0 |
| 12 | 32 | fingerprint | SHA-256 of the 64-byte raw secp256k1 public key (`X\|\|Y`) |
| 44 | 4 | crc32 | CRC-32/ISO-HDLC over bytes 0..43 |

Blank (all-00/all-FF) fingerprints are rejected by both the encoder and the
firmware decoder. If the sector is erased or corrupt, `ota_key_load()` fails
closed and no signed image is accepted.

## 3. Provisioning tool (`scripts/provision.py`)

No third-party dependencies (Python 3 stdlib + `zlib.crc32`). It never prints
the PSK.

```bash
# 1. Generate a bundle offline (test key_id 1..127, or --flight 128..255)
python3 scripts/provision.py generate --sat-id obc-01 --key-id 1 \
    --out ~/secure/obc-01.bundle.json

# 2. Validate (prints only sat_id/protocol/key_id/class)
python3 scripts/provision.py validate ~/secure/obc-01.bundle.json

# 3. Build a BOOTSEL UF2 with the provisioning record and boot_id=0 record
python3 scripts/provision.py image ~/secure/obc-01.bundle.json \
    --out ~/secure/provisioning.uf2

# With the S3 OTA signing-key fingerprint (64 hex chars, see SIGNED_OTA_V1.md)
python3 scripts/provision.py image ~/secure/obc-01.bundle.json \
    --ota-fingerprint 3a46f31569fa52d5338bc770b5631444bae71bd1744dfaa80ea5970d0414afe7 \
    --out ~/secure/provisioning.uf2

# Add/rotate only the OTA fingerprint (leaves SL1 records and boot_id intact)
python3 scripts/provision.py ota-key \
    --fingerprint 3a46f31569fa52d5338bc770b5631444bae71bd1744dfaa80ea5970d0414afe7 \
    --out ~/secure/ota_key.uf2

# Rotation: new primary + old secondary (max 2 active key_ids)
python3 scripts/provision.py image ~/secure/obc-01-new.bundle.json \
    --secondary ~/secure/obc-01-old.bundle.json --out ~/secure/provisioning.uf2
```

The UF2 writes 16 blocks at `0x10312000`, 16 blocks at `0x10313000`, and
when `--ota-fingerprint` is given 16 blocks at `0x10315000` (family
`0xE48BFF59`, same as the firmware UF2). Treat the UF2 as secret when it
contains the SL1 PSK record; fingerprints are not secret.

## 4. Runbook

1. Generate + validate the bundle offline (step above). Never commit bundles,
   UF2s or keys; use test `key_id` 1–127 for bench and flight `key_id`
   128–255 for the real satellite.
2. Put the OBC in BOOTSEL (`RP2350` volume) and flash the signed combined
   firmware UF2 (if updating) and the provisioning UF2 with the exact same
   provisioned bundle (including `--ota-fingerprint` for signed OTA). The
   provisioning sectors are independent of the firmware slots.
3. On boot, SL1 (S2, #30) calls `key_store_load()` and
   `key_store_boot_id_increment()`. On success it uses the derived
   `key_up`/`key_down` keys; on `NOT_PROVISIONED`, `CORRUPT`, `UNSUPPORTED` or
   storage failure it **fails closed** (no SL1 transmit/accept) and exposes a
   fault/diagnostic without printing key material.
4. Host-side verification (no hardware):

```bash
ctest --test-dir build_host -R "key_store|provision" --output-on-failure
python3 tests/tools/test_provision.py
```

5. **Rotation**: generate a new `key_id`; build the image with `--secondary`
   for the old `key_id`; flash; verify new traffic; then re-provision without
   the old key when the cutover is complete. Never reuse a `key_id` with new
   key material.
6. **Compromise**: generate a fresh `key_id` + PSK out-of-band, re-provision
   the OBC and ground station, then retire the old key (no over-the-air
   rekeying in v1).

## 5. Security notes and limits

- Provisioning is **out-of-band** via BOOTSEL/USB UF2 or programmer only; no
  radio provisioning path exists.
- The key store never logs key material; diagnostics report only status codes
  and `sat_id`/`key_id`.
- Internal flash read-out/debug protection is part of the deferred physical
  hardening list in `SECURITY_MVP_V1.md` §6; the logical record and fail-closed
  behaviour are implemented now.
- Changing record magic/version/layout requires a provisioning format bump
  and new shared test vectors.
