#!/usr/bin/env python3
r"""
Send a Lua script to the module's local script server (127.0.0.1:6969).

Protocol (Communication.cpp):
  - connect TCP 127.0.0.1:6969
  - send the 32-byte session token from %LOCALAPPDATA%\Forma\port.token
  - send uint32 script length, network byte order (big-endian)
  - send script bytes
  - close

Usage:
  python send_script.py "print('hi')"
  python send_script.py -f path/to/script.lua
  echo "print('hi')" | python send_script.py -
"""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import socket
import struct
import sys

TOKEN_PATH = Path(os.environ.get("LOCALAPPDATA", "")) / "Forma" / "port.token"


def read_token(path: Path = TOKEN_PATH) -> bytes:
    try:
        token = path.read_bytes().strip()
    except OSError as error:
        raise SystemExit(f"cannot read port token at {path}: {error}") from error
    if len(token) != 32:
        raise SystemExit(f"port token at {path} is {len(token)} bytes, expected 32")
    return token


def send(script: str, host: str = "127.0.0.1", port: int = 6969, timeout: float = 5.0,
         token: bytes | None = None) -> None:
    data = script.encode("utf-8")
    if not data:
        raise SystemExit("script is empty")
    if len(data) > 8 * 1024 * 1024:
        raise SystemExit("script too large (>8MB)")
    if token is None:
        token = read_token()

    with socket.create_connection((host, port), timeout=timeout) as s:
        s.sendall(token)
        s.sendall(struct.pack("!I", len(data)))
        s.sendall(data)


def main() -> int:
    ap = argparse.ArgumentParser(description="Send a Lua script to 127.0.0.1:6969")
    ap.add_argument("script", nargs="?", help="Lua script text, or '-' to read stdin")
    ap.add_argument("-f", "--file", help="Read script from a file")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=6969)
    ap.add_argument("--timeout", type=float, default=5.0)
    ap.add_argument("--token", help=f"32-byte session token (default: {TOKEN_PATH})")
    args = ap.parse_args()

    if args.file:
        with open(args.file, "r", encoding="utf-8-sig") as f:
            script = f.read()
    elif args.script == "-":
        script = sys.stdin.read()
    elif args.script is not None:
        script = args.script
    else:
        ap.error("provide a script, -f FILE, or '-' for stdin")

    token = args.token.encode("ascii") if args.token else None
    if token is not None and len(token) != 32:
        ap.error("--token must be exactly 32 characters")

    try:
        send(script, host=args.host, port=args.port, timeout=args.timeout, token=token)
    except Exception as e:
        print(f"error: {e}", file=sys.stderr)
        return 1

    print(f"sent {len(script.encode('utf-8'))} bytes to {args.host}:{args.port}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
