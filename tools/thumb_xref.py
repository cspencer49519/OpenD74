#!/usr/bin/env python3
"""Find Thumb BL/BLX call sites targeting given addresses (brute force).
  thumb_xref.py <fw.bin> <base_hex> <target_hex> [target_hex ...]
"""
import struct, sys
fw = open(sys.argv[1], 'rb').read(); B = int(sys.argv[2], 16)
targets = {int(t, 16) for t in sys.argv[3:]}
hw = struct.unpack(f'<{len(fw)//2}H', fw[:len(fw)//2*2])
hits = {t: [] for t in targets}
for i in range(len(hw) - 1):
    h1, h2 = hw[i], hw[i+1]
    if (h1 & 0xF800) == 0xF000 and (h2 & 0xE800) == 0xE800:   # BL (h2 0xF8..) / BLX (h2 0xE8..)
        off = ((h1 & 0x7FF) << 12) | ((h2 & 0x7FF) << 1)
        if off & 0x400000: off -= 0x800000
        pc = B + 2*i
        tgt = pc + 4 + off
        if (h2 & 0xF800) == 0xE800: tgt &= ~3          # BLX -> ARM, word aligned
        if tgt in hits: hits[tgt].append(pc)
for t, l in hits.items():
    print(f"{t:#010x}: {len(l)} call sites " + ' '.join(hex(x) for x in l[:20]))
