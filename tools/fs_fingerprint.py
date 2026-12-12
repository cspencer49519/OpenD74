#!/usr/bin/env python3
"""Infer DSP sample rate(s) by fingerprinting frequency-dependent constants.

  fs_fingerprint.py <image.bin> [--detail FS]

For each candidate fs and each known frequency f (DTMF, AFSK, CTCSS, IF...),
compute constants a DSP would store and count matches in the image:
  - float32 / Q15 / Q31 of cos(2*pi*f/fs), 2cos(...), sin(...)
  - DDS phase increments round(f/fs * 2^32), 2^31, 2^16 (also floor)
  - float32 of 2*pi*f/fs
Q15 values are matched as aligned 16-bit halfwords; others as aligned 32-bit words.
"""
import math
import struct
import sys
from collections import Counter, defaultdict

FREQS = {
    'DTMF': [697, 770, 852, 941, 1209, 1336, 1477, 1633],
    'AFSK1200': [1200, 2200],
    'AFSK300?': [1070, 1270, 2025, 2225],
    'CTCSS': [67.0, 71.9, 77.0, 82.5, 88.5, 94.8, 100.0, 107.2, 114.8, 123.0, 131.8,
              141.3, 151.4, 162.2, 173.8, 186.2, 203.5, 218.1, 233.6, 250.3],
    'IF10.8k': [10800],
    'misc': [1000, 1750, 2000, 2400, 3000],
}
FS = [8000, 9600, 11025, 12000, 16000, 19200, 21600, 22050, 24000,
      32000, 38400, 43200, 44100, 48000, 96000]


def consts(f, fs):
    w = 2 * math.pi * f / fs
    out = {}
    for name, v in (('cos', math.cos(w)), ('2cos', 2 * math.cos(w)), ('sin', math.sin(w)), ('w', w)):
        out[f'f32_{name}'] = ('w32', struct.unpack('<I', struct.pack('<f', v))[0])
        if abs(v) < 1:
            out[f'q31_{name}'] = ('w32', int(round(v * 2**31)) & 0xFFFFFFFF)
            out[f'q15_{name}'] = ('h16', int(round(v * 2**15)) & 0xFFFF)
        if abs(v) < 2:
            out[f'q14_{name}'] = ('h16', int(round(v * 2**14)) & 0xFFFF)
    for bits in (32, 31, 16):
        r = f / fs * 2**bits
        out[f'dds{bits}'] = ('w32' if bits > 16 else 'h16', int(round(r)) & ((1 << bits) - 1 if bits < 32 else 0xFFFFFFFF))
        out[f'dds{bits}f'] = ('w32' if bits > 16 else 'h16', int(r) & ((1 << bits) - 1 if bits < 32 else 0xFFFFFFFF))
    return out


def main():
    img = open(sys.argv[1], 'rb').read()
    w32 = Counter(struct.unpack(f'<{len(img)//4}I', img[:len(img)//4*4]))
    h16 = Counter(struct.unpack(f'<{len(img)//2}H', img[:len(img)//2*2]))
    detail = None
    if '--detail' in sys.argv:
        detail = int(sys.argv[sys.argv.index('--detail') + 1])
    print(f"{'fs':>7}  " + '  '.join(f'{g:>9}' for g in FREQS) + '   total(distinct f hit)')
    for fs in FS:
        row, total, hitlog = [], 0, defaultdict(list)
        for g, fl in FREQS.items():
            n = 0
            for f in fl:
                if f >= fs / 2:
                    continue
                hit = False
                for k, (kind, v) in consts(f, fs).items():
                    # skip trivial/common values
                    if v in (0, 1, 0xFFFFFFFF, 0xFFFF, 0x7FFF, 0x8000, 0x40000000, 0x4000):
                        continue
                    c = w32[v] if kind == 'w32' else h16[v]
                    if c and (kind == 'w32' or c <= 50):
                        hit = True
                        hitlog[f].append(f'{k}={v:#x}x{c}')
                if hit:
                    n += 1
            row.append(n)
            total += n
        print(f'{fs:>7}  ' + '  '.join(f'{n:>9}' for n in row) + f'   {total}')
        if detail == fs:
            for f, l in hitlog.items():
                print(f'      {f:>8}: {", ".join(l[:6])}')


if __name__ == '__main__':
    main()
