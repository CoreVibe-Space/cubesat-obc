#!/usr/bin/env python3
"""Tests for scripts/provision.py (SL1 provisioning tool, S1b #94)."""

from __future__ import annotations

import importlib.util
import io
import json
import os
import stat
import struct
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("provision", ROOT / "scripts" / "provision.py")
provision = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
SPEC.loader.exec_module(provision)

TEST_PSK_HEX = bytes(range(32)).hex()
UTF2_FAMILY = 0xE48BFF59


def read_uf2_blocks(path: Path) -> list[tuple[int, int, int, bytes]]:
    data = path.read_bytes()
    assert len(data) % 512 == 0
    blocks = []
    for off in range(0, len(data), 512):
        blk = data[off : off + 512]
        m0, m1, flags, addr, size, _no, _tot, family = struct.unpack("<IIIIIIII", blk[:32])
        assert m0 == provision.UF2_MAGIC_START0 and m1 == provision.UF2_MAGIC_START1
        assert struct.unpack("<I", blk[508:512])[0] == provision.UF2_MAGIC_END
        blocks.append((flags, addr, size, family, blk[32 : 32 + size]))
    return blocks


class ProvisionToolTest(unittest.TestCase):
    def setUp(self) -> None:
        self._td = tempfile.TemporaryDirectory()
        self.tmp = Path(self._td.name)

    def tearDown(self) -> None:
        self._td.cleanup()

    def _run(self, argv: list[str]) -> tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            rc = provision.main(argv)
        return rc, out.getvalue(), err.getvalue()

    def test_shared_vector_matches_encoder(self) -> None:
        vec = json.loads(
            (ROOT / "docs" / "protocol" / "test-vectors" / "provisioning_v1.json").read_text()
        )
        bundle = provision.normalize_bundle(vec["bundle"])
        rec = provision.encode_provisioning_record([bundle])
        self.assertEqual(rec.hex(), vec["provisioning_record_hex"])
        self.assertEqual(provision.encode_boot_id_record(0).hex(), vec["boot_id_record_hex"])
        ota_fp = bytes(range(0x10, 0x30))
        self.assertEqual(provision.encode_ota_key_record(ota_fp).hex(), vec["ota_key_record_hex"])
        self.assertEqual(
            provision.decode_ota_key_record(bytes.fromhex(vec["ota_key_record_hex"])), ota_fp
        )
        self.assertEqual(vec["storage"]["ota_key_base"], "0x10315000")
        decoded = provision.decode_provisioning_record(rec)
        self.assertEqual(decoded["sat_id"], "obc-01")
        self.assertEqual(decoded["num_keys"], 1)
        self.assertEqual(decoded["keys"][0]["key_id"], 1)
        self.assertEqual(decoded["keys"][0]["psk_hex"], TEST_PSK_HEX)
        self.assertEqual(provision.decode_boot_id_record(provision.encode_boot_id_record(0)), 0)

    def test_generate_and_validate_do_not_print_psk(self) -> None:
        path = self.tmp / "bundle.json"
        rc, out, err = self._run(
            ["generate", "--sat-id", "obc-01", "--key-id", "7", "--out", str(path)]
        )
        self.assertEqual(rc, 0, err)
        bundle = json.loads(path.read_text())
        psk_hex = bundle["psk_hex"]
        self.assertEqual(len(psk_hex), 64)
        self.assertNotIn(psk_hex, out)
        self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o600)

        rc, out, err = self._run(["validate", str(path)])
        self.assertEqual(rc, 0, err)
        self.assertIn("key_id=7", out)
        self.assertIn("class=test", out)
        self.assertNotIn(psk_hex, out)

        rc2, _, _ = self._run(["generate", "--sat-id", "obc-01", "--key-id", "8",
                               "--out", str(path)])
        self.assertEqual(rc2, 1, "existing bundle must not be overwritten without --force")
        rc3, _, err = self._run(["generate", "--sat-id", "obc-01", "--key-id", "8",
                                 "--out", str(path), "--force"])
        self.assertEqual(rc3, 0, err)

    def test_generate_ranges(self) -> None:
        path = self.tmp / "b.json"
        self.assertEqual(self._run(["generate", "--sat-id", "obc-01", "--key-id", "0",
                                    "--out", str(path)])[0], 1)
        self.assertEqual(self._run(["generate", "--sat-id", "obc-01", "--key-id", "256",
                                    "--out", str(path)])[0], 1)
        self.assertEqual(self._run(["generate", "--sat-id", "x" * 16, "--key-id", "1",
                                    "--out", str(path)])[0], 1)
        self.assertEqual(self._run(["generate", "--sat-id", "obc-01", "--key-id", "128",
                                    "--out", str(path)])[0], 1)
        rc, _, err = self._run(["generate", "--sat-id", "obc-01", "--key-id", "128",
                                "--flight", "--out", str(path)])
        self.assertEqual(rc, 0, err)

    def test_validate_rejects_bad_bundles(self) -> None:
        base = {
            "sat_id": "obc-01",
            "protocol": "sl1",
            "key_id": 1,
            "psk_hex": TEST_PSK_HEX,
        }
        bad_cases = [
            {**base, "protocol": "plain"},
            {**base, "key_id": 0},
            {**base, "key_id": 256},
            {**base, "sat_id": ""},
            {**base, "sat_id": "a" * 16},
            {**base, "sat_id": "bad\u0001id"},
            {**base, "psk_hex": "00" * 32},
            {**base, "psk_hex": "aa" * 32},
            {**base, "psk_hex": "zz" * 32},
            {**base, "psk_hex": TEST_PSK_HEX[:-2]},
            {**base, "extra": 1},
            {"sat_id": "obc-01", "protocol": "sl1", "key_id": 1},
        ]
        for i, case in enumerate(bad_cases):
            path = self.tmp / f"bad{i}.json"
            path.write_text(json.dumps(case))
            rc, out, err = self._run(["validate", str(path)])
            self.assertEqual(rc, 1, f"bad bundle accepted: {case}")
            self.assertNotIn(TEST_PSK_HEX, out + err)

    def test_image_builds_expected_uf2(self) -> None:
        bundle_path = self.tmp / "bundle.json"
        bundle_path.write_text(json.dumps({
            "sat_id": "obc-01", "protocol": "sl1", "key_id": 1, "psk_hex": TEST_PSK_HEX
        }))
        out = self.tmp / "provisioning.uf2"
        rc, stdout, err = self._run(["image", str(bundle_path), "--out", str(out)])
        self.assertEqual(rc, 0, err)
        self.assertNotIn(TEST_PSK_HEX, stdout)

        blocks = read_uf2_blocks(out)
        self.assertEqual(blocks[0][0], provision.UF2_META_FLAGS)
        self.assertEqual(blocks[0][1], provision.UF2_META_ADDR)
        data_blocks = blocks[1:]
        self.assertEqual(len(data_blocks), 32)
        addrs = [addr for (_f, addr, _s, _fam, _p) in data_blocks]
        self.assertEqual(addrs[0], provision.PROVISIONING_BASE)
        self.assertEqual(addrs[15], provision.PROVISIONING_BASE + 0xF00)
        self.assertEqual(addrs[16], provision.BOOT_ID_BASE)
        self.assertEqual(addrs[-1], provision.BOOT_ID_BASE + 0xF00)
        for flags, _addr, size, family, _payload in data_blocks:
            self.assertEqual(flags, provision.UF2_FLAG_FAMILY_ID)
            self.assertEqual(size, 256)
            self.assertEqual(family, UTF2_FAMILY)

        sector0 = b"".join(p for (_f, a, _s, _fam, p) in data_blocks if a < provision.BOOT_ID_BASE)
        sector1 = b"".join(p for (_f, a, _s, _fam, p) in data_blocks if a >= provision.BOOT_ID_BASE)
        self.assertEqual(len(sector0), 4096)
        self.assertEqual(len(sector1), 4096)
        decoded = provision.decode_provisioning_record(sector0)
        self.assertEqual(decoded["keys"][0]["psk_hex"], TEST_PSK_HEX)
        self.assertEqual(provision.decode_boot_id_record(sector1), 0)
        self.assertTrue(all(b == 0xFF for b in sector0[104:]))

    def test_image_rotation_pair(self) -> None:
        primary = self.tmp / "primary.json"
        secondary = self.tmp / "secondary.json"
        primary.write_text(json.dumps({
            "sat_id": "obc-01", "protocol": "sl1", "key_id": 2,
            "psk_hex": bytes(range(32, 64)).hex(),
        }))
        secondary.write_text(json.dumps({
            "sat_id": "obc-01", "protocol": "sl1", "key_id": 1, "psk_hex": TEST_PSK_HEX,
        }))
        out = self.tmp / "v2.uf2"
        rc, _, err = self._run(["image", str(primary), "--secondary", str(secondary),
                                "--out", str(out)])
        self.assertEqual(rc, 0, err)
        blocks = read_uf2_blocks(out)[1:17]
        sector = b"".join(p for (_f, _a, _s, _fam, p) in blocks)
        decoded = provision.decode_provisioning_record(sector)
        self.assertEqual(decoded["num_keys"], 2)
        self.assertEqual([k["key_id"] for k in decoded["keys"]], [2, 1])

        dup = self.tmp / "dup.json"
        dup.write_text(json.dumps({
            "sat_id": "obc-01", "protocol": "sl1", "key_id": 2, "psk_hex": TEST_PSK_HEX,
        }))
        rc, _, _ = self._run(["image", str(primary), "--secondary", str(dup),
                              "--out", str(self.tmp / "x.uf2")])
        self.assertEqual(rc, 1)
        other_sat = self.tmp / "other.json"
        other_sat.write_text(json.dumps({
            "sat_id": "obc-02", "protocol": "sl1", "key_id": 9, "psk_hex": TEST_PSK_HEX,
        }))
        rc, _, _ = self._run(["image", str(primary), "--secondary", str(other_sat),
                              "--out", str(self.tmp / "y.uf2")])
        self.assertEqual(rc, 1)

    def test_image_with_ota_fingerprint(self) -> None:
        bundle_path = self.tmp / "bundle.json"
        bundle_path.write_text(json.dumps({
            "sat_id": "obc-01", "protocol": "sl1", "key_id": 1, "psk_hex": TEST_PSK_HEX
        }))
        fp_hex = "3a46f31569fa52d5338bc770b5631444bae71bd1744dfaa80ea5970d0414afe7"
        out = self.tmp / "ota.uf2"
        rc, stdout, err = self._run([
            "image", str(bundle_path), "--ota-fingerprint", fp_hex, "--out", str(out),
        ])
        self.assertEqual(rc, 0, err)
        self.assertIn("ota_key_at=0x10315000", stdout)

        data_blocks = read_uf2_blocks(out)[1:]
        self.assertEqual(len(data_blocks), 48)
        addrs = [addr for (_f, addr, _s, _fam, _p) in data_blocks]
        self.assertEqual(addrs[32], provision.OTA_KEY_BASE)
        self.assertEqual(addrs[-1], provision.OTA_KEY_BASE + 0xF00)
        sector = b"".join(
            p for (_f, a, _s, _fam, p) in data_blocks if a >= provision.OTA_KEY_BASE
        )
        self.assertEqual(len(sector), 4096)
        self.assertEqual(
            provision.decode_ota_key_record(sector).hex(), fp_hex
        )
        self.assertTrue(all(b == 0xFF for b in sector[provision.OTA_KEY_RECORD_SIZE:]))

        # Reject malformed or blank fingerprints.
        for bad in ("zz" * 32, "00" * 32, "ff" * 32, "00" * 16):
            rc, _, _ = self._run([
                "image", str(bundle_path), "--ota-fingerprint", bad,
                "--out", str(self.tmp / "bad.uf2"),
            ])
            self.assertEqual(rc, 1, f"bad OTA fingerprint accepted: {bad}")

        rec = bytearray(provision.encode_ota_key_record(bytes.fromhex(fp_hex)))
        rec[-1] ^= 1
        with self.assertRaises(provision.BundleError):
            provision.decode_ota_key_record(bytes(rec))

    def test_ota_key_only_uf2(self) -> None:
        fp_hex = "3a46f31569fa52d5338bc770b5631444bae71bd1744dfaa80ea5970d0414afe7"
        out = self.tmp / "ota-key.uf2"
        rc, stdout, err = self._run(["ota-key", "--fingerprint", fp_hex, "--out", str(out)])
        self.assertEqual(rc, 0, err)
        self.assertIn("ota_key_at=0x10315000", stdout)
        self.assertIn("SL1 records and boot_id untouched", stdout)
        blocks = read_uf2_blocks(out)
        self.assertEqual(len(blocks), 17, "1 metadata block + 16 data blocks")
        data_blocks = blocks[1:]
        addrs = [addr for (_f, addr, _s, _fam, _p) in data_blocks]
        self.assertEqual(addrs[0], provision.OTA_KEY_BASE)
        self.assertEqual(addrs[-1], provision.OTA_KEY_BASE + 0xF00)
        sector = b"".join(p for (_f, _a, _s, _fam, p) in data_blocks)
        self.assertEqual(provision.decode_ota_key_record(sector).hex(), fp_hex)
        self.assertTrue(all(b == 0xFF for b in sector[provision.OTA_KEY_RECORD_SIZE:]))
        for bad in ("zz" * 32, "00" * 32, "ff" * 32, "00" * 16):
            rc, _, _ = self._run(
                ["ota-key", "--fingerprint", bad, "--out", str(self.tmp / "bad.uf2")]
            )
            self.assertEqual(rc, 1, f"bad OTA fingerprint accepted: {bad}")

    def test_decode_detects_tampering(self) -> None:
        bundle = provision.normalize_bundle({
            "sat_id": "obc-01", "protocol": "sl1", "key_id": 1, "psk_hex": TEST_PSK_HEX
        })
        rec = bytearray(provision.encode_provisioning_record([bundle]))
        rec[-1] ^= 1
        with self.assertRaises(provision.BundleError):
            provision.decode_provisioning_record(bytes(rec))
        boot = bytearray(provision.encode_boot_id_record(0))
        boot[-1] ^= 1
        with self.assertRaises(provision.BundleError):
            provision.decode_boot_id_record(bytes(boot))


if __name__ == "__main__":
    unittest.main(verbosity=2)
