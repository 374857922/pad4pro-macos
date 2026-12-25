# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Unit tests for tools/sign-installer-ota."""

from __future__ import annotations

import hashlib
import json
import pathlib
import subprocess
import sys
import tempfile
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from cryptography.hazmat.primitives.serialization import (
    Encoding,
    NoEncryption,
    PrivateFormat,
    PublicFormat,
)

from tools.installer import ota_auth

SIGN_SCRIPT = REPO_ROOT / "tools" / "sign-installer-ota"
REPO_VERSION = (REPO_ROOT / "VERSION").read_text(encoding="utf-8").strip()


class SignInstallerOtaTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = pathlib.Path(self._tmp.name)
        self.dist = self.tmp / "dist"
        self.dist.mkdir()

        self.priv = Ed25519PrivateKey.generate()
        self.pub = self.priv.public_key().public_bytes(Encoding.Raw, PublicFormat.Raw)
        self.pub_hex = self.pub.hex()

        self.key_path = self.tmp / "test_ed25519.pem"
        self.key_path.write_bytes(
            self.priv.private_bytes(Encoding.PEM, PrivateFormat.PKCS8, NoEncryption())
        )

        self.image_bytes = b"fake-opd2409-installer-image"
        self.image_path = self.dist / "installer.img"
        self.image_path.write_bytes(self.image_bytes)
        self.image_sha256 = hashlib.sha256(self.image_bytes).hexdigest()

        self.sums_path = self.dist / "PREBUILT-SHA256SUMS"
        self.sums_path.write_text(
            f"{self.image_sha256}  installer.img\n", encoding="utf-8"
        )

        self.build_path = self.tmp / "build.json"
        self._write_build(REPO_VERSION, self.pub_hex, self.image_sha256)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def _write_build(self, version: str, pub_hex: str, digest: str) -> None:
        self.build_path.write_text(
            json.dumps(
                {
                    "version": version,
                    "ota_public_key": pub_hex,
                    "image_sha256": digest,
                }
            ),
            encoding="utf-8",
        )

    def _run(self, key_path: pathlib.Path | None = None) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [
                sys.executable,
                str(SIGN_SCRIPT),
                "--key",
                str(key_path or self.key_path),
                "--build",
                str(self.build_path),
                "--dist",
                str(self.dist),
            ],
            capture_output=True,
            text=True,
            check=False,
        )

    def test_sign_success(self) -> None:
        proc = self._run()
        self.assertEqual(proc.returncode, 0, msg=proc.stderr)
        sig_path = self.dist / "installer.img.sig"
        self.assertTrue(sig_path.is_file())
        sig = sig_path.read_bytes()
        self.assertEqual(len(sig), 64)
        ota_auth.verify(self.pub, sig, REPO_VERSION, self.image_sha256)

    def test_wrong_key_fails(self) -> None:
        other_priv = Ed25519PrivateKey.generate()
        other_key_path = self.tmp / "other_ed25519.pem"
        other_key_path.write_bytes(
            other_priv.private_bytes(Encoding.PEM, PrivateFormat.PKCS8, NoEncryption())
        )
        proc = self._run(key_path=other_key_path)
        self.assertNotEqual(proc.returncode, 0)
        self.assertFalse((self.dist / "installer.img.sig").exists())

    def test_image_digest_mismatch_fails(self) -> None:
        self.image_path.write_bytes(b"tampered-installer-image")
        proc = self._run()
        self.assertNotEqual(proc.returncode, 0)
        self.assertFalse((self.dist / "installer.img.sig").exists())

    def test_sums_mismatch_missing_or_duplicate_fails(self) -> None:
        self.sums_path.write_text(f"{'0' * 64}  installer.img\n", encoding="utf-8")
        self.assertNotEqual(self._run().returncode, 0)
        self.assertFalse((self.dist / "installer.img.sig").exists())

        self.sums_path.write_text(
            f"{self.image_sha256}  installer.img\n{self.image_sha256}  installer.img\n",
            encoding="utf-8",
        )
        self.assertNotEqual(self._run().returncode, 0)
        self.assertFalse((self.dist / "installer.img.sig").exists())

        self.sums_path.write_text(
            f"malformed-line\n{self.image_sha256}  installer.img\n",
            encoding="utf-8",
        )
        self.assertNotEqual(self._run().returncode, 0)
        self.assertFalse((self.dist / "installer.img.sig").exists())

        self.sums_path.unlink()
        self.assertNotEqual(self._run().returncode, 0)
        self.assertFalse((self.dist / "installer.img.sig").exists())

    def test_stale_version_fails(self) -> None:
        stale = "0.0.1" if REPO_VERSION != "0.0.1" else "0.0.2"
        self._write_build(stale, self.pub_hex, self.image_sha256)
        proc = self._run()
        self.assertNotEqual(proc.returncode, 0)
        self.assertFalse((self.dist / "installer.img.sig").exists())

    def test_existing_sig_not_overwritten(self) -> None:
        sig_path = self.dist / "installer.img.sig"
        sentinel = b"existing-signature"
        sig_path.write_bytes(sentinel)
        proc = self._run()
        self.assertNotEqual(proc.returncode, 0)
        self.assertEqual(sig_path.read_bytes(), sentinel)


if __name__ == "__main__":
    unittest.main()
