#!/usr/bin/env python3
"""Find tables whose entries are proportional to a known frequency list
(e.g. CTCSS tones), independent of scale. Reports location, element type,
and the implied scale (value / freq), from which fs can be derived.

  prop_table.py <image.bin> <base_hex>
"""
import struct
import sys

CTCSS = [67.0, 69.3, 71.9, 74.4, 77.0, 79.7, 82.5, 85.4, 88.5, 91.5, 94.8, 97.4,
         100.0, 103.5, 107.2, 110.9, 114.8, 118.8, 123.0, 127.3, 131.8, 136.5, 141.3,
         146.2, 151.4, 156.7, 159.8, 162.2, 165.5, 167.9, 171.3, 173.8, 177.3, 179.9,
         183.5, 186.2, 189.9, 192.8, 196.6, 199.5, 203.5, 206.5, 210.7, 218.1, 225.7,
         229.1, 233.6, 241.8, 250.3, 254.1]
DTMF_LO = [697, 770, 852, 941]
DTMF_HI = [1209, 1336, 1477, 1633]
LISTS = {'CTCSS': CTCSS, 'DTMF_LO': DTMF_LO, 'DTMF_HI': DTMF_HI}
MIN_RUN = {'CTCSS': 6, 'DTMF_LO': 4, 'DTMF_HI': 4}
TOL = 0.004


def scan(img, base, fmt, size, label):
    n = len(img) // size
    vals = struct.unpack(f'<{n}{fmt}', img[:n * size])
    found = []
    for lname, fl in LISTS.items():
        k = MIN_RUN[lname]
        for start in range(len(fl) - k + 1):          # table may start mid-list
            sub = fl[start:start + k]
            r = [x / sub[0] for x in sub]
            for i in range(n - k):
                v0 = vals[i]
                if not isinstance(v0, float) and v0 < 8:
                    continue
                if isinstance(v0, float) and (v0 != v0 or abs(v0) < 1e-9 or abs(v0) > 1e9):
                    continue
                ok = True
                for j in range(1, k):
                    vj = vals[i + j]
                    if v0 == 0 or abs(vj / v0 - r[j]) > TOL * r[j]:
                        ok = False
                        break
                if ok:
                    # extend the run as far as it goes
                    m = k
                    while start + m < len(fl) and i + m < n and v0 and \
                            abs(vals[i + m] / v0 - fl[start + m] / sub[0]) <= TOL * fl[start + m] / sub[0]:
                        m += 1
                    found.append((lname, base + i * size, label, start, m, v0, v0 / sub[0]))
            if found and lname == 'CTCSS':
                pass
    return found


def main():
    img = open(sys.argv[1], 'rb').read()
    base = int(sys.argv[2], 16)
    seen = set()
    for fmt, size, label in (('I', 4, 'u32'), ('H', 2, 'u16'), ('f', 4, 'f32'), ('h', 2, 's16')):
        for rec in scan(img, base, fmt, size, label):
            key = (rec[0], rec[1] - (rec[3]) * size, label)
            if key in seen:
                continue
            seen.add(key)
            lname, addr, lab, start, m, v0, scale = rec
            print(f"{lname:8} @{addr:#010x} {lab}: run of {m} starting at tone #{start} "
                  f"({LISTS[lname][start]} Hz), value={v0}, value/Hz={scale:.6g}")


if __name__ == '__main__':
    main()
