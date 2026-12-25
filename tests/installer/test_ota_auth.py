# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Unit tests for tools.installer.ota_auth."""

from __future__ import annotations

import pathlib
import sys
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat

from tools.installer import ota_auth

VALID_VERSION = "0.16.0"
OTHER_VERSION = "0.16.1"
VALID_DIGEST = "a" * 64
OTHER_DIGEST = "b" * 64


class OtaAuthTests(unittest.TestCase):
    def setUp(self) -> None:
        self.priv = Ed25519PrivateKey.generate()
        self.pub = self.priv.public_key().public_bytes(Encoding.Raw, PublicFormat.Raw)
        self.sig = self.priv.sign(ota_auth.message(VALID_VERSION, VALID_DIGEST))

    def test_fixed_message_bytes(self) -> None:
        expected = (
            b"374857922/pad4pro-macos\n"
            b"OPD2409\n"
            b"0.16.0\n"
            b"installer.img\n"
            + (b"a" * 64)
            + b"\n"
        )
        self.assertEqual(ota_auth.message(VALID_VERSION, VALID_DIGEST), expected)
        self.assertEqual(
            ota_auth.message("0.0.0", "0123456789abcdef" * 4),
            b"374857922/pad4pro-macos\nOPD2409\n0.0.0\ninstaller.img\n"
            + (b"0123456789abcdef" * 4)
            + b"\n",
        )

    def test_valid_signature_passes(self) -> None:
        self.assertIsNone(ota_auth.verify(self.pub, self.sig, VALID_VERSION, VALID_DIGEST))

    def test_version_substitution_fails(self) -> None:
        with self.assertRaises(ValueError):
            ota_auth.verify(self.pub, self.sig, OTHER_VERSION, VALID_DIGEST)

    def test_digest_substitution_fails(self) -> None:
        with self.assertRaises(ValueError):
            ota_auth.verify(self.pub, self.sig, VALID_VERSION, OTHER_DIGEST)

    def test_key_substitution_fails(self) -> None:
        other_pub = Ed25519PrivateKey.generate().public_key().public_bytes(
            Encoding.Raw, PublicFormat.Raw
        )
        with self.assertRaises(ValueError):
            ota_auth.verify(other_pub, self.sig, VALID_VERSION, VALID_DIGEST)

    def test_truncated_and_oversized_key_or_signature(self) -> None:
        for bad_pub in (b"", self.pub[:31], self.pub + b"\x00"):
            with self.subTest(bad_pub_len=len(bad_pub)):
                with self.assertRaises(ValueError):
                    ota_auth.verify(bad_pub, self.sig, VALID_VERSION, VALID_DIGEST)

        for bad_sig in (b"", self.sig[:63], self.sig + b"\x00"):
            with self.subTest(bad_sig_len=len(bad_sig)):
                with self.assertRaises(ValueError):
                    ota_auth.verify(self.pub, bad_sig, VALID_VERSION, VALID_DIGEST)

        flipped = bytes([self.sig[0] ^ 0x01]) + self.sig[1:]
        with self.assertRaises(ValueError):
            ota_auth.verify(self.pub, flipped, VALID_VERSION, VALID_DIGEST)

    def test_bad_version_formats(self) -> None:
        bad_versions = (
            "",
            "v0.16.0",
            "0.16",
            "0.16.0.1",
            "01.16.0",
            "0.01.0",
            "0.16.00",
            "0.16.0\n",
            "\n0.16.0",
            " 0.16.0",
            "0.16.0-rc1",
            "0.１６.0",
        )
        for version in bad_versions:
            with self.subTest(version=version):
                with self.assertRaises(ValueError):
                    ota_auth.message(version, VALID_DIGEST)
                with self.assertRaises(ValueError):
                    ota_auth.verify(self.pub, self.sig, version, VALID_DIGEST)

    def test_bad_digest_formats(self) -> None:
        bad_digests = (
            "",
            "a" * 63,
            "a" * 65,
            "A" * 64,
            "g" * 64,
            ("a" * 64) + "\n",
            "\n" + ("a" * 64),
            " " + ("a" * 63),
        )
        for digest in bad_digests:
            with self.subTest(digest=digest):
                with self.assertRaises(ValueError):
                    ota_auth.message(VALID_VERSION, digest)
                with self.assertRaises(ValueError):
                    ota_auth.verify(self.pub, self.sig, VALID_VERSION, digest)

    def test_wrong_types(self) -> None:
        for bad_pub in (None, "a" * 32, bytearray(self.pub), 123):
            with self.subTest(bad_pub_type=type(bad_pub).__name__):
                with self.assertRaises(ValueError):
                    ota_auth.verify(bad_pub, self.sig, VALID_VERSION, VALID_DIGEST)  # type: ignore[arg-type]

        for bad_sig in (None, "a" * 64, bytearray(self.sig), 123):
            with self.subTest(bad_sig_type=type(bad_sig).__name__):
                with self.assertRaises(ValueError):
                    ota_auth.verify(self.pub, bad_sig, VALID_VERSION, VALID_DIGEST)  # type: ignore[arg-type]

        for bad_version in (None, b"0.16.0", 160, ["0", "16", "0"]):
            with self.subTest(bad_version_type=type(bad_version).__name__):
                with self.assertRaises(ValueError):
                    ota_auth.message(bad_version, VALID_DIGEST)  # type: ignore[arg-type]
                with self.assertRaises(ValueError):
                    ota_auth.verify(self.pub, self.sig, bad_version, VALID_DIGEST)  # type: ignore[arg-type]

        for bad_digest in (None, b"a" * 64, 123, ["a"] * 64):
            with self.subTest(bad_digest_type=type(bad_digest).__name__):
                with self.assertRaises(ValueError):
                    ota_auth.message(VALID_VERSION, bad_digest)  # type: ignore[arg-type]
                with self.assertRaises(ValueError):
                    ota_auth.verify(self.pub, self.sig, VALID_VERSION, bad_digest)  # type: ignore[arg-type]


if __name__ == "__main__":
    unittest.main()
