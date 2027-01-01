#!/usr/bin/env python3
"""SL1 provisioning bundle tool (Security MVP v1 — S1b, issue #94).

Generates, validates and converts out-of-band provisioning bundles into
RP2350 BOOTSEL UF2 images containing the SL1 key record and the initial
boot_id record. Never transmits keys over the radio and never prints the PSK.

Bundle format (SECURITY_MVP_V1 §9):
    {
      "sat_id": "obc-01",
      "protocol": "sl1",
      "key_id": 1,
      "psk_hex": "<64 hex chars = 32 bytes>",
      "notes": "optional"
    }

Record layouts match include/key_store.h / docs/security/PROVISIONING_V1.md.
"""

from __future__ import annotations

import argparse
import json
import os
import secrets
import stat
import struct
import sys
import zlib
from pathlib import Path
from typing import Any

PROVISIONING_BASE = 0x10312000
BOOT_ID_BASE = 0x10313000
OTA_KEY_BASE = 0x10315000
SECTOR_SIZE = 0x1000
RECORD_SIZE = 104
BOOT_ID_RECORD_SIZE = 32
OTA_KEY_RECORD_SIZE = 48
OTA_KEY_FINGERPRINT_SIZE = 32
SAT_ID_FIELD_SIZE = 16
PSK_SIZE = 32
MAX_KEYS = 2
RECORD_MAGIC = b"OBSPROV1"
BOOT_ID_MAGIC = b"OBBSID01"
OTA_KEY_MAGIC = b"OBOTAKEY"
RECORD_VERSION = 1
OTA_KEY_RECORD_VERSION = 1

UF2_MAGIC_START0 = 0x0A324655
UF2_MAGIC_START1 = 0x9E5D5157
UF2_MAGIC_END = 0x0AB16F30
UF2_FLAG_FAMILY_ID = 0x00002000
UF2_FLAG_METADATA = 0x00001000
UF2_META_FLAGS = 0xA000
UF2_PAYLOAD_SIZE = 256
UF2_FAMILY_ID = 0xE48BFF59
UF2_META_FAMILY_ID = 0xE48BFF57
UF2_META_ADDR = 0x10FFFF00

TEST_KEY_ID_MAX = 127
ALLOWED_FIELDS = {"sat_id", "protocol", "key_id", "psk_hex", "notes"}


class BundleError(ValueError):
    """Invalid provisioning bundle or record argument."""


def normalize_bundle(raw: dict[str, Any]) -> dict[str, Any]:
    """Validate a bundle dict; return normalized copy with psk bytes."""
    if not isinstance(raw, dict):
        raise BundleError("bundle must be a JSON object")
    unknown = set(raw) - ALLOWED_FIELDS
    if unknown:
        raise BundleError(f"unknown bundle field(s): {', '.join(sorted(unknown))}")

    for field in ("sat_id", "protocol", "key_id", "psk_hex"):
        if field not in raw:
            raise BundleError(f"missing bundle field: {field}")

    sat_id = raw["sat_id"]
    if not isinstance(sat_id, str) or not (1 <= len(sat_id) <= SAT_ID_FIELD_SIZE - 1):
        raise BundleError("sat_id must be a string of 1..15 characters")
    if any(not (0x20 <= ord(ch) <= 0x7E) for ch in sat_id):
        raise BundleError("sat_id must contain printable ASCII only")

    protocol = raw["protocol"]
    if protocol != "sl1":
        raise BundleError("protocol must be 'sl1'")

    key_id = raw["key_id"]
    if isinstance(key_id, bool) or not isinstance(key_id, int) or not (1 <= key_id <= 255):
        raise BundleError("key_id must be an integer in 1..255")

    psk_hex = raw["psk_hex"]
    if not isinstance(psk_hex, str) or len(psk_hex) != PSK_SIZE * 2:
        raise BundleError("psk_hex must be 64 hex characters (32 bytes)")
    try:
        psk = bytes.fromhex(psk_hex)
    except ValueError as exc:
        raise BundleError("psk_hex is not valid hexadecimal") from exc
    if len(psk) != PSK_SIZE:
        raise BundleError("psk_hex must decode to 32 bytes")
    if len(set(psk)) == 1:
        raise BundleError("psk is degenerate (all bytes equal)")

    if "notes" in raw and not isinstance(raw["notes"], str):
        raise BundleError("notes must be a string")

    return {
        "sat_id": sat_id,
        "protocol": protocol,
        "key_id": key_id,
        "psk": psk,
        "psk_hex": psk.hex(),
        "notes": raw.get("notes", ""),
    }


def load_bundle(path: str | os.PathLike[str]) -> dict[str, Any]:
    try:
        with open(path, "r", encoding="utf-8") as fh:
            raw = json.load(fh)
    except (OSError, json.JSONDecodeError) as exc:
        raise BundleError(f"cannot read bundle {path}: {exc}") from exc
    return normalize_bundle(raw)


def key_category(key_id: int) -> str:
    return "test" if key_id <= TEST_KEY_ID_MAX else "flight"


def _encode_key_entry(key_id: int, psk: bytes) -> bytes:
    return struct.pack("<B3s32s", key_id, b"\x00" * 3, psk)


def encode_provisioning_record(bundles: list[dict[str, Any]]) -> bytes:
    """Encode a 104-byte provisioning record for 1 or 2 bundles."""
    if not (1 <= len(bundles) <= MAX_KEYS):
        raise BundleError("1 or 2 bundles required")
    first = bundles[0]
    for other in bundles[1:]:
        if other["sat_id"] != first["sat_id"]:
            raise BundleError("bundles must share the same sat_id")
        if other["protocol"] != first["protocol"]:
            raise BundleError("bundles must share the same protocol")
        if other["key_id"] == first["key_id"]:
            raise BundleError("bundles must have distinct key_id values")

    sat_field = first["sat_id"].encode("ascii").ljust(SAT_ID_FIELD_SIZE, b"\x00")
    keys_field = b""
    for i in range(MAX_KEYS):
        if i < len(bundles):
            keys_field += _encode_key_entry(bundles[i]["key_id"], bundles[i]["psk"])
        else:
            keys_field += b"\x00" * 36

    body = (
        RECORD_MAGIC
        + struct.pack("<BBH", RECORD_VERSION, len(bundles), 0)
        + sat_field
        + keys_field
    )
    crc = zlib.crc32(body) & 0xFFFFFFFF
    record = body + struct.pack("<I", crc)
    if len(record) != RECORD_SIZE:
        raise AssertionError(f"unexpected provisioning record size {len(record)}")
    return record


def encode_boot_id_record(boot_id: int = 0) -> bytes:
    if not (0 <= boot_id <= 0xFFFFFFFF):
        raise BundleError("boot_id must be uint32")
    body = BOOT_ID_MAGIC + struct.pack("<I", boot_id) + b"\x00" * 16
    crc = zlib.crc32(body) & 0xFFFFFFFF
    record = body + struct.pack("<I", crc)
    if len(record) != BOOT_ID_RECORD_SIZE:
        raise AssertionError(f"unexpected boot_id record size {len(record)}")
    return record


def validate_ota_fingerprint(raw: bytes) -> bytes:
    """Validate a 32-byte OTA signing-key fingerprint (SHA-256 of raw pubkey)."""
    if len(raw) != OTA_KEY_FINGERPRINT_SIZE:
        raise BundleError("OTA key fingerprint must be 32 bytes (64 hex characters)")
    if len(set(raw)) == 1:
        raise BundleError("OTA key fingerprint is blank (all 0x00 or all 0xFF)")
    return raw


def encode_ota_key_record(fingerprint: bytes) -> bytes:
    """Encode the 48-byte OTA signing-key fingerprint record."""
    fingerprint = validate_ota_fingerprint(fingerprint)
    body = OTA_KEY_MAGIC + struct.pack("<B3s", OTA_KEY_RECORD_VERSION, b"\x00" * 3) + fingerprint
    crc = zlib.crc32(body) & 0xFFFFFFFF
    record = body + struct.pack("<I", crc)
    if len(record) != OTA_KEY_RECORD_SIZE:
        raise AssertionError(f"unexpected OTA key record size {len(record)}")
    return record


def decode_ota_key_record(record: bytes) -> bytes:
    """Decode/validate an OTA key record and return the 32-byte fingerprint."""
    if len(record) < OTA_KEY_RECORD_SIZE:
        raise BundleError("OTA key record too short")
    body = record[: OTA_KEY_RECORD_SIZE - 4]
    (crc_stored,) = struct.unpack("<I", record[OTA_KEY_RECORD_SIZE - 4 : OTA_KEY_RECORD_SIZE])
    if (zlib.crc32(body) & 0xFFFFFFFF) != crc_stored:
        raise BundleError("OTA key CRC mismatch")
    if record[:8] != OTA_KEY_MAGIC:
        raise BundleError("OTA key bad magic")
    version, reserved = struct.unpack("<B3s", record[8:12])
    if version != OTA_KEY_RECORD_VERSION:
        raise BundleError(f"unsupported OTA key version {version}")
    if reserved != b"\x00" * 3:
        raise BundleError("OTA key reserved bytes not zero")
    return validate_ota_fingerprint(record[12:44])


def record_to_sector(record: bytes) -> bytes:
    if len(record) > SECTOR_SIZE:
        raise BundleError("record larger than sector")
    return record + b"\xFF" * (SECTOR_SIZE - len(record))


def decode_provisioning_record(record: bytes) -> dict[str, Any]:
    """Decode/validate a provisioning record (used by tests and inspection)."""
    if len(record) < RECORD_SIZE:
        raise BundleError("record too short")
    body = record[: RECORD_SIZE - 4]
    (crc_stored,) = struct.unpack("<I", record[RECORD_SIZE - 4 : RECORD_SIZE])
    if (zlib.crc32(body) & 0xFFFFFFFF) != crc_stored:
        raise BundleError("CRC mismatch")
    if record[:8] != RECORD_MAGIC:
        raise BundleError("bad magic")
    version, num_keys, reserved = struct.unpack("<BBH", record[8:12])
    if version != RECORD_VERSION:
        raise BundleError(f"unsupported version {version}")
    if reserved != 0:
        raise BundleError("reserved bytes not zero")
    if not (1 <= num_keys <= MAX_KEYS):
        raise BundleError("invalid num_keys")
    sat_raw = record[12:28]
    sat_id = sat_raw.split(b"\x00", 1)[0].decode("ascii")
    keys = []
    for i in range(MAX_KEYS):
        entry = record[28 + i * 36 : 28 + (i + 1) * 36]
        key_id, entry_reserved, psk = struct.unpack("<B3s32s", entry)
        if i < num_keys:
            if key_id == 0 or entry_reserved != b"\x00" * 3 or len(set(psk)) == 1:
                raise BundleError("invalid key entry")
            keys.append({"key_id": key_id, "psk_hex": psk.hex()})
        elif entry != b"\x00" * 36:
            raise BundleError("unused key entry not zero")
    return {"sat_id": sat_id, "num_keys": num_keys, "keys": keys}


def decode_boot_id_record(record: bytes) -> int:
    if len(record) < BOOT_ID_RECORD_SIZE:
        raise BundleError("boot_id record too short")
    body = record[: BOOT_ID_RECORD_SIZE - 4]
    (crc_stored,) = struct.unpack("<I", record[BOOT_ID_RECORD_SIZE - 4 : BOOT_ID_RECORD_SIZE])
    if (zlib.crc32(body) & 0xFFFFFFFF) != crc_stored:
        raise BundleError("boot_id CRC mismatch")
    if record[:8] != BOOT_ID_MAGIC:
        raise BundleError("boot_id bad magic")
    (boot_id,) = struct.unpack("<I", record[8:12])
    if record[12:28] != b"\x00" * 16:
        raise BundleError("boot_id reserved bytes not zero")
    return boot_id


def _uf2_block(addr: int, payload: bytes, block_no: int, total_blocks: int,
               flags: int, family: int) -> bytes:
    header = struct.pack(
        "<IIIIIIII",
        UF2_MAGIC_START0,
        UF2_MAGIC_START1,
        flags,
        addr,
        UF2_PAYLOAD_SIZE,
        block_no,
        total_blocks,
        family,
    )
    data = payload.ljust(UF2_PAYLOAD_SIZE, b"\x00")[:UF2_PAYLOAD_SIZE]
    block = header + data + b"\x00" * (508 - 32 - UF2_PAYLOAD_SIZE) + struct.pack("<I", UF2_MAGIC_END)
    if len(block) != 512:
        raise AssertionError("bad UF2 block size")
    return block


def build_uf2(sectors: list[tuple[int, bytes]]) -> bytes:
    """Build a BOOTSEL UF2 image for absolute flash sectors."""
    data_blocks: list[bytes] = []
    for addr, sector in sectors:
        if len(sector) != SECTOR_SIZE:
            raise BundleError("sector must be 4096 bytes")
        for off in range(0, SECTOR_SIZE, UF2_PAYLOAD_SIZE):
            data_blocks.append((addr + off, sector[off : off + UF2_PAYLOAD_SIZE]))

    total = len(data_blocks)
    out = bytearray()
    out += _uf2_block(UF2_META_ADDR, b"\xEF" * UF2_PAYLOAD_SIZE, 0, total,
                      UF2_META_FLAGS, UF2_META_FAMILY_ID)
    for i, (addr, payload) in enumerate(data_blocks):
        out += _uf2_block(addr, payload, i, total, UF2_FLAG_FAMILY_ID, UF2_FAMILY_ID)
    return bytes(out)


def build_provisioning_image(bundles: list[dict[str, Any]],
                             ota_fingerprint: bytes | None = None) -> bytes:
    prov_record = encode_provisioning_record(bundles)
    boot_record = encode_boot_id_record(0)
    sectors = [
        (PROVISIONING_BASE, record_to_sector(prov_record)),
        (BOOT_ID_BASE, record_to_sector(boot_record)),
    ]
    if ota_fingerprint is not None:
        ota_record = encode_ota_key_record(ota_fingerprint)
        sectors.append((OTA_KEY_BASE, record_to_sector(ota_record)))
    return build_uf2(sectors)


def cmd_generate(args: argparse.Namespace) -> int:
    sat_id = args.sat_id
    key_id = args.key_id
    if not (1 <= len(sat_id) <= SAT_ID_FIELD_SIZE - 1) or any(
        not (0x20 <= ord(ch) <= 0x7E) for ch in sat_id
    ):
        raise BundleError("sat_id must be 1..15 printable ASCII characters")
    if not (1 <= key_id <= 255):
        raise BundleError("key_id must be in 1..255")
    if args.flight and key_id <= TEST_KEY_ID_MAX:
        raise BundleError("--flight requires key_id 128..255")
    if not args.flight and key_id > TEST_KEY_ID_MAX:
        raise BundleError("flight key ids (128..255) require --flight")
    if args.protocol != "sl1":
        raise BundleError("protocol must be 'sl1'")

    psk = secrets.token_bytes(PSK_SIZE)
    while len(set(psk)) == 1:
        psk = secrets.token_bytes(PSK_SIZE)

    bundle = {
        "sat_id": sat_id,
        "protocol": args.protocol,
        "key_id": key_id,
        "psk_hex": psk.hex(),
    }
    if args.notes:
        bundle["notes"] = args.notes
    normalize_bundle(bundle)

    out_path = Path(args.out)
    if out_path.exists() and not args.force:
        raise BundleError(f"{out_path} exists (use --force to overwrite)")
    fd = os.open(out_path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w", encoding="utf-8") as fh:
        json.dump(bundle, fh, indent=2)
        fh.write("\n")
    os.chmod(out_path, stat.S_IRUSR | stat.S_IWUSR)
    print(
        f"Wrote {out_path} (sat_id={sat_id}, key_id={key_id}, "
        f"class={key_category(key_id)}); keep this file private"
    )
    return 0


def cmd_validate(args: argparse.Namespace) -> int:
    bundle = load_bundle(args.bundle)
    print(
        f"OK sat_id={bundle['sat_id']} protocol={bundle['protocol']} "
        f"key_id={bundle['key_id']} class={key_category(bundle['key_id'])}"
    )
    return 0


def cmd_ota_key(args: argparse.Namespace) -> int:
    try:
        raw = bytes.fromhex(args.fingerprint)
    except ValueError as exc:
        raise BundleError("--fingerprint is not valid hexadecimal") from exc
    fingerprint = validate_ota_fingerprint(raw)
    record = encode_ota_key_record(fingerprint)
    image = build_uf2([(OTA_KEY_BASE, record_to_sector(record))])
    out_path = Path(args.out)
    out_path.write_bytes(image)
    print(
        f"Wrote {out_path}: sectors=1 blocks={len(image) // 512} "
        f"(ota_key_at=0x{OTA_KEY_BASE:08X}); SL1 records and boot_id untouched"
    )
    return 0


def cmd_image(args: argparse.Namespace) -> int:
    bundles = [load_bundle(args.bundle)]
    if args.secondary:
        bundles.append(load_bundle(args.secondary))
    ota_fingerprint = None
    if args.ota_fingerprint is not None:
        try:
            raw = bytes.fromhex(args.ota_fingerprint)
        except ValueError as exc:
            raise BundleError("--ota-fingerprint is not valid hexadecimal") from exc
        ota_fingerprint = validate_ota_fingerprint(raw)
    image = build_provisioning_image(bundles, ota_fingerprint)
    out_path = Path(args.out)
    out_path.write_bytes(image)
    ids = ",".join(str(b["key_id"]) for b in bundles)
    sectors = 3 if ota_fingerprint is not None else 2
    where = (
        f"record_at=0x{PROVISIONING_BASE:08X}, boot_id_at=0x{BOOT_ID_BASE:08X}"
        + (f", ota_key_at=0x{OTA_KEY_BASE:08X}" if ota_fingerprint is not None else "")
    )
    print(
        f"Wrote {out_path}: sat_id={bundles[0]['sat_id']} key_ids={ids} "
        f"sectors={sectors} blocks={len(image) // 512} ({where})"
    )
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="SL1 provisioning bundle tool")
    sub = parser.add_subparsers(dest="command", required=True)

    p_gen = sub.add_parser("generate", help="generate a new bundle (out-of-band)")
    p_gen.add_argument("--sat-id", required=True)
    p_gen.add_argument("--key-id", required=True, type=int)
    p_gen.add_argument("--protocol", default="sl1")
    p_gen.add_argument("--notes", default="")
    p_gen.add_argument("--flight", action="store_true", help="require flight key_id range 128..255")
    p_gen.add_argument("--out", required=True)
    p_gen.add_argument("--force", action="store_true")
    p_gen.set_defaults(func=cmd_generate)

    p_val = sub.add_parser("validate", help="validate a bundle without printing secrets")
    p_val.add_argument("bundle")
    p_val.set_defaults(func=cmd_validate)

    p_img = sub.add_parser("image", help="build a BOOTSEL UF2 with provisioning records")
    p_img.add_argument("bundle")
    p_img.add_argument("--secondary", help="optional secondary bundle for key rotation")
    p_img.add_argument(
        "--ota-fingerprint",
        help="SHA-256 fingerprint (64 hex chars) of the 64-byte raw OTA signing public key",
    )
    p_img.add_argument("--out", required=True)
    p_img.set_defaults(func=cmd_image)

    p_ota = sub.add_parser(
        "ota-key", help="build a BOOTSEL UF2 with only the OTA key fingerprint record"
    )
    p_ota.add_argument(
        "--fingerprint",
        required=True,
        help="SHA-256 fingerprint (64 hex chars) of the 64-byte raw OTA signing public key",
    )
    p_ota.add_argument("--out", required=True)
    p_ota.set_defaults(func=cmd_ota_key)

    args = parser.parse_args(argv)
    try:
        return args.func(args)
    except BundleError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
