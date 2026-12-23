#!/usr/bin/env python3
"""Sign the release Module.dll with the Forma ECDSA P-256 release key.

The private key is read from --key-file or the FORMA_SIGNING_KEY environment
variable (PEM text). The matching public key is embedded in
src/core/trust/forma_pubkey.hpp; never commit the private key.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import sys
from pathlib import Path

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec


def read_text(path: Path) -> str:
    return path.read_text(encoding="utf-8", errors="replace") if path.is_file() else ""


def parse_version(root: Path) -> str:
    match = re.search(r'#define\s+FORMA_VERSION\s+"([^"]+)"', read_text(root / "src" / "core" / "module_info.hpp"))
    return match.group(1) if match else "0.0.0"


def parse_watermark(root: Path) -> tuple[str, str, str]:
    header = read_text(root / "src" / "core" / "build_watermark.generated.hpp")
    build = re.search(r'BuildId\[\]\s*=\s*"([^"]+)"', header)
    commit = re.search(r'Commit\[\]\s*=\s*"([^"]+)"', header)
    brand = re.search(r'BrandId\[\]\s*=\s*"([^"]+)"', header)
    return (
        build.group(1) if build else "",
        commit.group(1) if commit else "",
        brand.group(1) if brand else "",
    )


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", default=str(Path(__file__).resolve().parent.parent))
    parser.add_argument("--dll", default="")
    parser.add_argument("--out", default="")
    parser.add_argument("--key-file", default="")
    args = parser.parse_args()

    root = Path(args.root).resolve()
    dll = Path(args.dll).resolve() if args.dll else root / "build" / "bin" / "x64" / "Release" / "Module.dll"
    out = Path(args.out).resolve() if args.out else dll.with_suffix(dll.suffix + ".sig")
    require = os.environ.get("FORMA_REQUIRE_SIGNING", "").strip().lower() == "true"

    if not dll.is_file():
        print(f"missing module binary: {dll}", file=sys.stderr)
        return 1

    pem = b""
    if args.key_file:
        pem = Path(args.key_file).read_bytes()
    else:
        env = os.environ.get("FORMA_SIGNING_KEY", "").strip()
        if env:
            pem = env.encode("utf-8")

    if not pem:
        if require:
            print("FORMA_SIGNING_KEY is required to sign a release", file=sys.stderr)
            return 1
        print("signing key not configured; skipping signature")
        return 0

    key = serialization.load_pem_private_key(pem, password=None)
    if not isinstance(key, ec.EllipticCurvePrivateKey) or not isinstance(key.curve, ec.SECP256R1):
        print("signing key must be an ECDSA P-256 private key", file=sys.stderr)
        return 1

    data = dll.read_bytes()
    sha256 = hashlib.sha256(data).hexdigest()
    signature = key.sign(data, ec.ECDSA(hashes.SHA256()))
    build_id, commit, brand_id = parse_watermark(root)
    doc = {
        "schema": "forma-signature-v1",
        "algorithm": "ecdsa-p256-sha256",
        "version": parse_version(root),
        "build_id": build_id,
        "commit": commit,
        "brand_id": brand_id,
        "sha256": sha256,
        "signature": signature.hex(),
    }
    out.write_text(json.dumps(doc, indent=2) + "\n", encoding="utf-8")
    print(f"wrote {out} (build={build_id} sha256={sha256})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
