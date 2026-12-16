#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
import hashlib, pathlib, struct, sys
MAGIC = bytes([0x4D, 0x4E, 0x01, 0x00])
def verify_container(path: str, render: bool = False) -> int:
    raw = pathlib.Path(path).read_bytes()
    if len(raw) < 40 or raw[:4] != MAGIC: return 1
    (plen,) = struct.unpack(">I", raw[4:8])
    if len(raw) != 40 + plen: return 1
    pay = raw[40:]
    try: pay.decode("utf-8")
    except UnicodeDecodeError: return 1
    dig = hashlib.sha256(pay).digest()
    if dig != raw[8:40]: return 1
    if render: sys.stdout.buffer.write(pay); sys.stdout.buffer.flush()
    else: sys.stdout.write(dig.hex() + "\n")
    return 0
if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] in ("--verify", "--render"): raise SystemExit(verify_container(sys.argv[2], sys.argv[1] == "--render"))
    raise SystemExit(2)
