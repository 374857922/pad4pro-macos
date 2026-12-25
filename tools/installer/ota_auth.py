# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Ed25519 verification for OPD2409 installer OTA payloads."""

from __future__ import annotations

import re

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PublicKey

_VERSION_RE = re.compile(r"(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)", re.ASCII)
_DIGEST_RE = re.compile(r"[0-9a-f]{64}", re.ASCII)
_PREFIX = b"374857922/pad4pro-macos\nOPD2409\n"
_MID = b"\ninstaller.img\n"


def message(version: str, digest: str) -> bytes:
    """Build the canonical signed message bytes for an OTA installer image."""
    if not isinstance(version, str) or _VERSION_RE.fullmatch(version) is None:
        raise ValueError("version must be canonical X.Y.Z decimal without prefix or leading zeros")
    if not isinstance(digest, str) or _DIGEST_RE.fullmatch(digest) is None:
        raise ValueError("digest must be 64 lowercase hex characters")
    return _PREFIX + version.encode("ascii") + _MID + digest.encode("ascii") + b"\n"


def verify(public_key: bytes, signature: bytes, version: str, digest: str) -> None:
    """Verify a raw 64-byte Ed25519 signature over the canonical OTA message."""
    if not isinstance(public_key, bytes) or len(public_key) != 32:
        raise ValueError("public_key must be 32 raw bytes")
    if not isinstance(signature, bytes) or len(signature) != 64:
        raise ValueError("signature must be 64 raw bytes")
    payload = message(version, digest)
    try:
        key = Ed25519PublicKey.from_public_bytes(public_key)
        key.verify(signature, payload)
    except (InvalidSignature, ValueError, TypeError) as exc:
        raise ValueError("OTA signature verification failed") from exc
