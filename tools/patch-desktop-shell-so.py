#!/usr/bin/env python3
"""Patch Weston 13 desktop-shell.so to reserve a 64 px top strip.

Tested against Ubuntu 24.04 weston 13.0.0-4build3 arm64:
  original md5 ed6dc41ecb20f23924a33cc5fd571e16
  patched  md5 62cbdeab252288b8bbf49c6b9b5ecd14
"""
import argparse
import hashlib
from pathlib import Path

ORIGINAL_MD5 = "ed6dc41ecb20f23924a33cc5fd571e16"
PATCHED_MD5 = "62cbdeab252288b8bbf49c6b9b5ecd14"

# file offset -> little-endian ARM64 instruction bytes.
# Unused NOP slots in .plt (0x4924, 0x5354) are used as tiny trampolines.
PATCHES = {
    0x6AF4: "00088052",  # mov w0, #0x40          ; panel offset y = 64
    0x6AF8: "8bf7ff17",  # b 0x4924
    0x4924: "0100621e",  # scvtf d1, w0
    0x4928: "46080014",  # b 0x6a40
    0xA2A0: "2decff17",  # b 0x5354
    0x5354: "218c40b9",  # ldr w1, [x1, #0x8c]
    0x5358: "21000111",  # add w1, w1, #0x40      ; work area y += 64
    0x535C: "d2130014",  # b 0xa2a4
}


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("input", type=Path, help="original desktop-shell.so")
    ap.add_argument("output", type=Path, help="patched output path")
    args = ap.parse_args()

    data = bytearray(args.input.read_bytes())
    src_md5 = hashlib.md5(data).hexdigest()
    if src_md5 == PATCHED_MD5:
        print("input is already the patched g62 binary")
        args.output.write_bytes(data)
        return
    if src_md5 != ORIGINAL_MD5:
        raise SystemExit(f"unexpected input md5 {src_md5}; expected {ORIGINAL_MD5}")

    for off, hexbytes in PATCHES.items():
        data[off:off + 4] = bytes.fromhex(hexbytes)

    out_md5 = hashlib.md5(data).hexdigest()
    if out_md5 != PATCHED_MD5:
        raise SystemExit(f"patched md5 mismatch: {out_md5}")
    args.output.write_bytes(data)
    print(f"wrote {args.output} ({len(data)} bytes, md5 {out_md5})")


if __name__ == "__main__":
    main()
