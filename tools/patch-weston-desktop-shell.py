#!/usr/bin/env python3
"""Patch Weston 13 weston-desktop-shell clock font size.

Only the fmov d0,#14.0 immediate for cairo_set_font_size() at file offset
0xb138 is changed.  The panel height/width is intentionally left untouched.

Original Ubuntu 24.04 weston 13.0.0-4build3 arm64 binary:
  md5 dc288e3a4688ee3462bf7086f092490f (200048 bytes)
"""
import argparse
import hashlib
from pathlib import Path

ORIGINAL_MD5 = "dc288e3a4688ee3462bf7086f092490f"
FONT_OFFSET = 0xB138
ORIGINAL_INSN = bytes.fromhex("0090651e")  # fmov d0, #14.0

# fmov d0, #<size>.0 encodings assembled for AArch64.
FONT_INSNS = {
    16: bytes.fromhex("0010661e"),
    18: bytes.fromhex("0050661e"),
    20: bytes.fromhex("0090661e"),
    22: bytes.fromhex("00d0661e"),
    24: bytes.fromhex("0010671e"),
    26: bytes.fromhex("0050671e"),
    28: bytes.fromhex("0090671e"),
}


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("input", type=Path, help="original weston-desktop-shell")
    ap.add_argument("output", type=Path, help="patched output path")
    ap.add_argument("--size", type=int, default=20, choices=sorted(FONT_INSNS))
    args = ap.parse_args()

    data = bytearray(args.input.read_bytes())
    src_md5 = hashlib.md5(data).hexdigest()
    if src_md5 != ORIGINAL_MD5:
        raise SystemExit(f"unexpected input md5 {src_md5}; expected {ORIGINAL_MD5}")
    if data[FONT_OFFSET:FONT_OFFSET + 4] != ORIGINAL_INSN:
        raise SystemExit("unexpected bytes at font-size instruction")

    data[FONT_OFFSET:FONT_OFFSET + 4] = FONT_INSNS[args.size]
    args.output.write_bytes(data)
    print(f"wrote {args.output} ({len(data)} bytes, md5 {hashlib.md5(data).hexdigest()})")


if __name__ == "__main__":
    main()
