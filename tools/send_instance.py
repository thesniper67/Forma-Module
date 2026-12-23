#!/usr/bin/env python3
"""Send a command to a running Forma module instance over its control port.

Reads %LOCALAPPDATA%\\Forma\\instances\\pid_<pid>_*.json (or --instance FILE) and
speaks the per-instance control protocol:

  token(32) + BE32 magic(0x50445831) + BE32 command + BE64 requestId
  + BE32 payloadLen + payload

  command 1 = execute script, command 2 = ping

Response: BE32 magic(0x50445832) + BE64 requestId + BE32 status + BE32 msgLen + msg

Usage:
  python send_instance.py --pid 1234 ping
  python send_instance.py --pid 1234 exec "print('hi')"
  python send_instance.py --instance path.json exec -f script.lua
"""
from __future__ import annotations

import argparse
import json
import os
import socket
import struct
import sys
import time
from pathlib import Path

REQUEST_MAGIC = 0x50445831
RESPONSE_MAGIC = 0x50445832
CMD_EXECUTE = 1
CMD_PING = 2
STATUS = {0: "success", 1: "failed", 2: "queued", 3: "rejected"}


def instances_dir() -> Path:
    return Path(os.environ.get("LOCALAPPDATA", "")) / "Forma" / "instances"


def find_instance(pid: int | None, path: str | None) -> dict:
    if path:
        return json.loads(Path(path).read_text(encoding="utf-8"))
    d = instances_dir()
    files = sorted(d.glob("pid_*.json"), key=lambda p: p.stat().st_mtime, reverse=True)
    for f in files:
        try:
            info = json.loads(f.read_text(encoding="utf-8"))
        except Exception:
            continue
        if pid is None or int(info.get("pid", 0)) == pid:
            return info
    raise SystemExit(f"no instance json found in {d}" + (f" for pid {pid}" if pid else ""))


def send(info: dict, command: int, payload: bytes = b"", timeout: float = 15.0) -> tuple[int, str]:
    token = str(info["token"]).encode("ascii")
    if len(token) != 32:
        raise SystemExit(f"token length {len(token)} != 32")
    port = int(info["port"])
    request_id = int(time.time() * 1000) & 0xFFFFFFFFFFFF
    header = token + struct.pack(">IIQI", REQUEST_MAGIC, command, request_id, len(payload))
    with socket.create_connection(("127.0.0.1", port), timeout=timeout) as s:
        s.sendall(header + payload)
        def recv_exact(n: int) -> bytes:
            buf = b""
            while len(buf) < n:
                chunk = s.recv(n - len(buf))
                if not chunk:
                    raise SystemExit("connection closed")
                buf += chunk
            return buf
        magic, rid, status, msg_len = struct.unpack(">IQII", recv_exact(20))
        if magic != RESPONSE_MAGIC:
            raise SystemExit(f"bad response magic 0x{magic:08X}")
        msg = recv_exact(msg_len).decode("utf-8", errors="replace") if msg_len else ""
        return status, msg


def main() -> int:
    ap = argparse.ArgumentParser(description="Forma module instance control client")
    ap.add_argument("--pid", type=int, default=None)
    ap.add_argument("--instance", default=None)
    ap.add_argument("--timeout", type=float, default=15.0)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("ping")
    ex = sub.add_parser("exec")
    ex.add_argument("script", nargs="?")
    ex.add_argument("-f", "--file")
    args = ap.parse_args()

    info = find_instance(args.pid, args.instance)
    print(f"instance: id={info.get('id')} pid={info.get('pid')} port={info.get('port')} version={info.get('version')}")
    if args.cmd == "ping":
        status, msg = send(info, CMD_PING, b"", args.timeout)
    else:
        if args.file:
            script = Path(args.file).read_text(encoding="utf-8-sig")
        elif args.script == "-":
            script = sys.stdin.read()
        else:
            script = args.script or ""
        status, msg = send(info, CMD_EXECUTE, script.encode("utf-8"), args.timeout)
    print(f"status={status} ({STATUS.get(status, '?')}) message={msg}")
    return 0 if status == 0 else 2


if __name__ == "__main__":
    raise SystemExit(main())
