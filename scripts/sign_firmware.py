#!/usr/bin/env python3
"""Sign an OBC firmware image for S3 signed OTA (picotool seal compatible).

Produces a sealed firmware image (raw image + PICOBIN IMAGE_DEF signature
block) and prints the SHA-256 fingerprint of the signing public key, which is
the value provisioned on the OBC via ``scripts/provision.py image
--ota-fingerprint``.

The private key is an offline/CI secret supplied via ``--key`` (PEM,
secp256k1). It is passed only to ``picotool`` and never printed or copied.
No third-party Python dependencies are required.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

PICOBIN_MARKER_START = 0xFFFFDED3
PICOBIN_MARKER_END = 0xAB123579
PICOBIN_ITEM_SIGNATURE = 0x09
PICOBIN_ITEM_VERSION = 0x48
PICOBIN_BLOCK_MAX_BYTES = 0x280


class SignError(ValueError):
    """Invalid signing request or sealed output."""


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


def _u32(data: bytes, off: int) -> int:
    return struct.unpack_from("<I", data, off)[0]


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
    data = payload.ljust(UF2_PAYLOAD_SIZE, b"\xFF")[:UF2_PAYLOAD_SIZE]
    block = header + data + b"\x00" * (508 - 32 - UF2_PAYLOAD_SIZE) + struct.pack(
        "<I", UF2_MAGIC_END
    )
    if len(block) != 512:
        raise AssertionError("bad UF2 block size")
    return block


def build_uf2_from_image(image: bytes, load_addr: int) -> bytes:
    """Build a BOOTSEL UF2 image for a contiguous image at load_addr."""
    data_blocks: list[tuple[int, bytes]] = []
    for off in range(0, len(image), UF2_PAYLOAD_SIZE):
        data_blocks.append((load_addr + off, image[off : off + UF2_PAYLOAD_SIZE]))
    total = len(data_blocks)
    out = bytearray()
    out += _uf2_block(
        UF2_META_ADDR, b"\xEF" * UF2_PAYLOAD_SIZE, 0, total,
        UF2_META_FLAGS, UF2_META_FAMILY_ID,
    )
    for i, (addr, payload) in enumerate(data_blocks):
        out += _uf2_block(addr, payload, i, total, UF2_FLAG_FAMILY_ID, UF2_FAMILY_ID)
    return bytes(out)


def extract_sealed_metadata(data: bytes) -> tuple[str, int]:
    """Return (public_key_fingerprint_hex, rollback) from a sealed image."""
    if len(data) < 32 or len(data) % 4 != 0:
        raise SignError("sealed image is not a word-aligned binary")
    if _u32(data, len(data) - 4) != PICOBIN_MARKER_END:
        raise SignError("sealed image has no IMAGE_DEF end marker")
    last_header = _u32(data, len(data) - 12)
    if (last_header & 0xFF) != 0xFF:
        raise SignError("sealed image has no LAST item")
    block_words = ((last_header >> 8) & 0xFFFF) + 4
    block_size = block_words * 4
    if block_size > PICOBIN_BLOCK_MAX_BYTES or block_size > len(data):
        raise SignError("sealed image block is out of range")
    block = data[len(data) - block_size :]
    if _u32(block, 0) != PICOBIN_MARKER_START:
        raise SignError("sealed image block start marker missing")

    fingerprint = None
    rollback = None
    idx = 1
    last_idx = block_words - 3
    while idx < last_idx:
        header = _u32(block, idx * 4)
        item_type = header & 0xFF
        if item_type & 0x80:
            size = (header >> 8) & 0xFFFF
        else:
            size = (header >> 8) & 0xFF
        if size == 0 or idx + size > last_idx:
            raise SignError("malformed sealed image block")
        if item_type == PICOBIN_ITEM_SIGNATURE:
            if ((header >> 24) & 0xFF) != 1 or size != 33:
                raise SignError("unexpected signature item format")
            pubkey = b"".join(
                struct.pack("<I", _u32(block, (idx + 1 + i) * 4)) for i in range(16)
            )
            fingerprint = hashlib.sha256(pubkey).hexdigest()
        elif item_type == PICOBIN_ITEM_VERSION:
            otp_rows = header >> 24
            if otp_rows > 0 and size >= 3:
                rollback = _u32(block, (idx + 2) * 4) & 0xFFFF
        idx += size

    if fingerprint is None:
        raise SignError("sealed image has no signature item")
    if rollback is None:
        raise SignError("sealed image has no rollback version")
    return fingerprint, rollback


def build_command(args: argparse.Namespace) -> list[str]:
    infile = Path(args.infile)
    outfile = Path(args.out)
    keyfile = Path(args.key)
    if not infile.is_file():
        raise SignError(f"input image not found: {infile}")
    if not keyfile.is_file():
        raise SignError(f"signing key not found: {keyfile}")
    if outfile.resolve() == infile.resolve():
        raise SignError("output must differ from input")

    in_type = args.type or infile.suffix.lstrip(".")
    out_type = args.type or outfile.suffix.lstrip(".")
    if in_type not in ("bin", "uf2", "elf") or out_type not in ("bin", "uf2", "elf"):
        raise SignError("image type must be bin, uf2 or elf")
    if in_type == "bin" and out_type not in ("bin", "uf2", "elf"):
        raise SignError("unsupported output type")

    otp_path = Path(args.otp_file)
    cmd = [args.picotool, "seal", "--hash", "--sign", str(infile), "-t", in_type]
    if in_type == "bin":
        cmd += ["-o", args.load_addr]
    cmd += [
        str(outfile),
        "-t",
        out_type,
        str(keyfile),
        str(otp_path),
        "--major",
        str(args.major),
        "--minor",
        str(args.minor),
        "--rollback",
        str(args.rollback),
    ]
    return cmd


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Sign OBC firmware for S3 signed OTA")
    parser.add_argument("--in", dest="infile", required=True, help="unsigned input image")
    parser.add_argument("--key", required=True, help="secp256k1 private key PEM (secret)")
    parser.add_argument("--out", required=True, help="signed output image")
    parser.add_argument("--major", type=int, default=1)
    parser.add_argument("--minor", type=int, default=0)
    parser.add_argument("--rollback", type=int, required=True, help="monotonic rollback version")
    parser.add_argument(
        "--load-addr",
        default="0x10010000",
        help="BIN load address (slot A link base, default 0x10010000)",
    )
    parser.add_argument("--type", choices=["bin", "uf2", "elf"], default=None)
    parser.add_argument("--picotool", default="picotool")
    parser.add_argument("--fingerprint-file", default=None,
                        help="optional path to write the 64-hex key fingerprint")
    parser.add_argument("--uf2-out", default=None,
                        help="optional BOOTSEL UF2 output built from the sealed BIN")
    parser.add_argument("--otp-file", default=None, help=argparse.SUPPRESS)
    args = parser.parse_args(argv)

    if not (0 <= args.major <= 0xFFFF and 0 <= args.minor <= 0xFFFF):
        print("error: major/minor must be 0..65535", file=sys.stderr)
        return 1
    if not (0 <= args.rollback <= 0xFFFF):
        print("error: rollback must be 0..65535", file=sys.stderr)
        return 1
    try:
        int(args.load_addr, 0)
    except ValueError:
        print("error: --load-addr must be an integer address", file=sys.stderr)
        return 1

    tmp_ctx = None
    try:
        if args.otp_file is None:
            tmp_ctx = tempfile.TemporaryDirectory()
            args.otp_file = str(Path(tmp_ctx.name) / "otp.json")
        cmd = build_command(args)
        proc = subprocess.run(cmd, capture_output=True, text=True)
        if proc.returncode != 0:
            sys.stderr.write(proc.stdout)
            sys.stderr.write(proc.stderr)
            print("error: picotool seal failed", file=sys.stderr)
            return 1

        out_path = Path(args.out)
        data = out_path.read_bytes()
        fingerprint, rollback = extract_sealed_metadata(data)
        if rollback != args.rollback:
            print(
                f"error: sealed rollback {rollback} != requested {args.rollback}",
                file=sys.stderr,
            )
            return 1

        otp_path = Path(args.otp_file)
        if otp_path.is_file():
            otp = json.loads(otp_path.read_text(encoding="utf-8"))
            otp_fp = bytes(otp.get("bootkey0", [])).hex()
            if otp_fp and otp_fp != fingerprint:
                print("error: picotool OTP fingerprint mismatch", file=sys.stderr)
                return 1

        if args.fingerprint_file:
            Path(args.fingerprint_file).write_text(fingerprint + "\n", encoding="utf-8")

        if args.uf2_out:
            if out_path.suffix.lower() != ".bin":
                raise SignError("--uf2-out requires a .bin --out image")
            if args.type not in (None, "bin"):
                raise SignError("--uf2-out requires BIN output type")
            uf2_bytes = build_uf2_from_image(data, int(args.load_addr, 0))
            Path(args.uf2_out).write_bytes(uf2_bytes)

        print(
            f"Signed {out_path}: size={len(data)} version={args.major}.{args.minor} "
            f"rollback={rollback} ota_fingerprint={fingerprint}"
        )
        return 0
    except (SignError, OSError, ValueError, json.JSONDecodeError, subprocess.SubprocessError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    finally:
        if tmp_ctx is not None:
            tmp_ctx.cleanup()


if __name__ == "__main__":
    sys.exit(main())
