#!/usr/bin/env python3
"""Verify an Forma release binary against its Module.dll.sig sidecar.

Checks SHA-256, ECDSA P-256 signature with the embedded public key and
optional brand_id/build_id expectations. Exit code 0 means valid.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec


def embedded_pubkey_pem(root: Path) -> bytes:
    header = root / "src" / "core" / "trust" / "forma_pubkey.hpp"
    text = header.read_text(encoding="utf-8", errors="replace")
    chunks = re.findall(r'"((?:[^"\\]|\\.)*)"', text)
    return "".join(chunks).replace("\\n", "\n").encode("utf-8")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", default=str(Path(__file__).resolve().parent.parent))
    parser.add_argument("--dll", default="build/bin/x64/Release/Module.dll")
    parser.add_argument("--sig", default="")
    parser.add_argument("--pubkey", default="")
    parser.add_argument("--expect-build", default="")
    parser.add_argument("--expect-brand", default="")
    args = parser.parse_args()

    root = Path(args.root).resolve()
    dll = Path(args.dll).resolve()
    sig_path = Path(args.sig).resolve() if args.sig else dll.with_suffix(dll.suffix + ".sig")
    if not dll.is_file():
        print(f"missing dll: {dll}", file=sys.stderr)
        return 1
    if not sig_path.is_file():
        print(f"missing sidecar: {sig_path}", file=sys.stderr)
        return 1

    doc = json.loads(sig_path.read_text(encoding="utf-8"))
    if doc.get("algorithm") != "ecdsa-p256-sha256":
        print(f"unsupported algorithm: {doc.get('algorithm')}", file=sys.stderr)
        return 1

    data = dll.read_bytes()
    actual_sha = hashlib.sha256(data).hexdigest()
    if actual_sha != doc.get("sha256"):
        print(f"sha256 mismatch: actual={actual_sha} signed={doc.get('sha256')}", file=sys.stderr)
        return 1

    pem = Path(args.pubkey).read_bytes() if args.pubkey else embedded_pubkey_pem(root)
    pubkey = serialization.load_pem_public_key(pem)
    if not isinstance(pubkey.curve, ec.SECP256R1):
        print("public key is not P-256", file=sys.stderr)
        return 1
    try:
        pubkey.verify(bytes.fromhex(doc.get("signature", "")), data, ec.ECDSA(hashes.SHA256()))
    except Exception as exc:  # noqa: BLE001
        print(f"signature invalid: {exc}", file=sys.stderr)
        return 1

    if args.expect_build and doc.get("build_id") != args.expect_build:
        print(f"build_id mismatch: {doc.get('build_id')} != {args.expect_build}", file=sys.stderr)
        return 1
    if args.expect_brand and doc.get("brand_id") != args.expect_brand:
        print(f"brand_id mismatch: {doc.get('brand_id')} != {args.expect_brand}", file=sys.stderr)
        return 1

    print(
        f"valid: version={doc.get('version')} build={doc.get('build_id')} "
        f"brand={doc.get('brand_id')} sha256={actual_sha}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
