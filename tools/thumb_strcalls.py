#!/usr/bin/env python3
"""Rank Thumb BL call targets by how often a string address is passed in r0-r3.

  thumb_strcalls.py <fw.bin> <base_hex> [top]
"""
import struct
import sys
from collections import Counter, defaultdict


def is_str(img, base, a):
    o = a - base
    if not (0 <= o < len(img) - 4):
        return None
    s = bytearray()
    while o < len(img) and 32 <= img[o] < 127 and len(s) < 40:
        s.append(img[o]); o += 1
    return bytes(s).decode() if len(s) >= 3 and o < len(img) and img[o] == 0 else None


def main():
    img = open(sys.argv[1], 'rb').read()
    base = int(sys.argv[2], 16)
    top = int(sys.argv[3]) if len(sys.argv) > 3 else 25
    cnt = Counter()
    ex = defaultdict(list)
    for pc in range(0, len(img) - 4, 2):
        h1, h2 = struct.unpack_from('<HH', img, pc)
        if (h1 >> 11) != 0b11110 or (h2 >> 11) != 0b11111:
            continue
        off = ((h1 & 0x7FF) << 12) | ((h2 & 0x7FF) << 1)
        if off & 0x400000:
            off -= 0x800000
        tgt = base + pc + 4 + off
        # look back up to 8 halfwords for ldr/adr into r0..r3
        for k in range(2, 18, 2):
            p = pc - k
            if p < 0:
                break
            h = struct.unpack_from('<H', img, p)[0]
            rd = (h >> 8) & 7
            addr = None
            if (h >> 11) == 0b01001 and rd <= 3:        # ldr rd,[pc,#]
                lit = ((base + p + 4) & ~3) + (h & 0xFF) * 4
                lo = lit - base
                if 0 <= lo < len(img) - 3:
                    addr = struct.unpack_from('<I', img, lo)[0]
            elif (h >> 11) == 0b10100 and rd <= 3:      # adr rd,pc,#
                addr = ((base + p + 4) & ~3) + (h & 0xFF) * 4
            if addr is not None:
                s = is_str(img, base, addr)
                if s:
                    cnt[tgt] += 1
                    if len(ex[tgt]) < 4:
                        ex[tgt].append(f'r{rd}="{s[:18]}"')
                break
    for t, n in cnt.most_common(top):
        print(f'{t:#x}  x{n:4d}  {"; ".join(ex[t])}')


if __name__ == '__main__':
    main()
