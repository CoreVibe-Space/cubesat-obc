#!/usr/bin/env python3
"""Tests for scripts/sign_firmware.py (S3 signing pipeline tool)."""

from __future__ import annotations

import importlib.util
import io
import shutil
import struct
import subprocess
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location(
    "sign_firmware", ROOT / "scripts" / "sign_firmware.py"
)
sign_firmware = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
SPEC.loader.exec_module(sign_firmware)

FIXTURE_PAYLOAD = ROOT / "tests" / "fixtures" / "ota" / "payload.bin"


def _make_key(path: Path) -> bool:
    if shutil.which("openssl") is None:
        return False
    proc = subprocess.run(
        ["openssl", "ecparam", "-name", "secp256k1", "-genkey", "-noout", "-out", str(path)],
        capture_output=True,
        text=True,
    )
    return proc.returncode == 0


@unittest.skipUnless(shutil.which("picotool"), "picotool not installed")
class SignFirmwareToolTest(unittest.TestCase):
    def setUp(self) -> None:
        self._td = tempfile.TemporaryDirectory()
        self.tmp = Path(self._td.name)
        self.key = self.tmp / "key.pem"
        if not _make_key(self.key):
            self.skipTest("openssl not available to generate a test key")

    def tearDown(self) -> None:
        self._td.cleanup()

    def _run(self, argv: list[str]) -> tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            rc = sign_firmware.main(argv)
        return rc, out.getvalue(), err.getvalue()

    def test_signs_image_and_reports_fingerprint(self) -> None:
        out_file = self.tmp / "signed.bin"
        uf2_file = self.tmp / "signed.uf2"
        fp_file = self.tmp / "fp.txt"
        rc, stdout, err = self._run([
            "--in", str(FIXTURE_PAYLOAD),
            "--key", str(self.key),
            "--out", str(out_file),
            "--major", "2", "--minor", "5", "--rollback", "7",
            "--fingerprint-file", str(fp_file),
            "--uf2-out", str(uf2_file),
        ])
        self.assertEqual(rc, 0, err)
        self.assertTrue(out_file.is_file())
        data = out_file.read_bytes()
        self.assertGreater(len(data), FIXTURE_PAYLOAD.stat().st_size)
        fp, rollback = sign_firmware.extract_sealed_metadata(data)
        self.assertEqual(rollback, 7)
        self.assertEqual(len(fp), 64)
        self.assertEqual(fp_file.read_text().strip(), fp)
        self.assertIn(fp, stdout)
        self.assertNotIn("PRIVATE KEY", stdout + err)
        self.assertEqual(self.key.read_text().strip() != "", True)
        self.assertNotIn(self.key.read_text().strip().splitlines()[1], stdout + err)

        # UF2 output: metadata block + data blocks at 0x10010000, no spurious padding
        uf2 = uf2_file.read_bytes()
        self.assertEqual(len(uf2) % 512, 0)
        blocks = [uf2[i : i + 512] for i in range(0, len(uf2), 512)]
        meta = struct.unpack_from("<IIIIIIII", blocks[0], 0)
        self.assertEqual(meta[0], sign_firmware.UF2_MAGIC_START0)
        self.assertEqual(meta[3], sign_firmware.UF2_META_ADDR)
        self.assertEqual(meta[7], sign_firmware.UF2_META_FAMILY_ID)
        data_blocks = blocks[1:]
        expected_blocks = (len(data) + 255) // 256
        self.assertEqual(len(data_blocks), expected_blocks)
        image = b""
        for i, blk in enumerate(data_blocks):
            hdr = struct.unpack_from("<IIIIIIII", blk, 0)
            self.assertEqual(hdr[2], sign_firmware.UF2_FLAG_FAMILY_ID)
            self.assertEqual(hdr[3], 0x10010000 + i * 256)
            self.assertEqual(hdr[4], 256)
            self.assertEqual(hdr[5], i)
            self.assertEqual(hdr[6], expected_blocks)
            self.assertEqual(hdr[7], sign_firmware.UF2_FAMILY_ID)
            image += blk[32 : 32 + 256]
        self.assertEqual(image[: len(data)], data)
        self.assertTrue(all(b == 0xFF for b in image[len(data):]))

    def test_rejects_bad_requests(self) -> None:
        out_file = self.tmp / "x.bin"
        # Missing key file.
        rc, _, _ = self._run([
            "--in", str(FIXTURE_PAYLOAD), "--key", str(self.tmp / "nope.pem"),
            "--out", str(out_file), "--rollback", "1",
        ])
        self.assertEqual(rc, 1)
        # Out-of-range rollback.
        rc, _, _ = self._run([
            "--in", str(FIXTURE_PAYLOAD), "--key", str(self.key),
            "--out", str(out_file), "--rollback", "70000",
        ])
        self.assertEqual(rc, 1)
        # Missing input file.
        rc, _, _ = self._run([
            "--in", str(self.tmp / "missing.bin"), "--key", str(self.key),
            "--out", str(out_file), "--rollback", "1",
        ])
        self.assertEqual(rc, 1)
        self.assertFalse(out_file.exists())


if __name__ == "__main__":
    unittest.main(verbosity=2)
