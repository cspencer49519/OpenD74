#!/usr/bin/env python3
"""Find C6000 call/branch targets (function-entry candidates) in a code region.

  c6k_calls.py <dsp.bin> <base_hex> <code_start_off_hex> <code_end_off_hex> <out.txt>

S-unit branch-with-displacement:
  creg(31:29) z(28) cst21(27:7) 00100(6:2) s(1) p(0)
  target = (addr & ~0x1F) + sext(cst21) << 2
CALLP (C64x+) is the same encoding with creg/z == 0b0001.
Writes one hex address per line: CALLP targets, plus fetch-packet-aligned
B targets (likely function entries/tail calls).
"""
import struct
import sys


def sext(v, bits):
    return v - (1 << bits) if v & (1 << (bits - 1)) else v


def main():
    path = sys.argv[1]
    base = int(sys.argv[2], 16)
    lo, hi = int(sys.argv[3], 16), int(sys.argv[4], 16)
    out = sys.argv[5]
    img = open(path, "rb").read()
    callp, bdisp = set(), set()
    for off in range(lo, min(hi, len(img)) - 3, 4):
        w = struct.unpack_from("<I", img, off)[0]
        if (w >> 2) & 0x1F != 0b00100:
            continue
        addr = base + off
        tgt = (addr & ~0x1F) + (sext((w >> 7) & 0x1FFFFF, 21) << 2)
        if not (base + lo <= tgt < base + hi):
            continue
        if (w >> 28) == 0b0001:
            callp.add(tgt)
        elif tgt & 0x1F == 0:
            bdisp.add(tgt)
    entries = sorted(callp | bdisp)
    with open(out, "w") as f:
        for t in entries:
            f.write(f"{t:08x}\n")
    print(f"CALLP targets: {len(callp)}, aligned B targets: {len(bdisp)}, total entries: {len(entries)}")


if __name__ == "__main__":
    main()
