#!/usr/bin/env python3
"""Scale-invariant search for mbelib codebook tables inside a binary.

  codebook_match.py <image.bin> <start_hex> <end_hex> <header.h>...

Parses every `float NAME[...] = {...}` / `int NAME[...] = {...}` table from the
given C headers (flattening multi-dim tables), then for each table looks for a
window of K consecutive elements in the image (as s16, s32 or f32) whose ratios
to the first non-zero element match the table (rel tol 1.5%). Reports hits.
"""
import re
import struct
import sys

K = 10
TOL = 0.015


def parse(path):
    txt = open(path).read()
    txt = re.sub(r'/\*.*?\*/', '', txt, flags=re.S)
    txt = re.sub(r'//[^\n]*', '', txt)
    out = {}
    for m in re.finditer(r'(?:const\s+)?(?:float|int|short)\s+(\w+)((?:\[\d*\])+)\s*=\s*\{(.*?)\};', txt, re.S):
        nums = [float(x) for x in re.findall(r'-?\d+\.?\d*(?:[eE]-?\d+)?', m[3])]
        if len(nums) >= K:
            out[m[1]] = nums
    return out


def search(vals, seq, nonzero_start):
    s = seq[nonzero_start:nonzero_start + K]
    if any(v == 0 for v in s) or len(s) < K:
        return []
    r = [x / s[0] for x in s]
    hits = []
    for i in range(len(vals) - K):
        v0 = vals[i]
        if v0 == 0 or v0 != v0:
            continue
        ok = True
        for j in range(1, K):
            if abs(vals[i + j] / v0 - r[j]) > TOL * max(abs(r[j]), 0.05):
                ok = False
                break
        if ok:
            hits.append((i, v0 / s[0]))
    return hits


def main():
    img = open(sys.argv[1], 'rb').read()
    a, b = int(sys.argv[2], 16), int(sys.argv[3], 16)
    blob = img[a:b]
    views = {
        's16': (struct.unpack(f'<{len(blob)//2}h', blob[:len(blob)//2*2]), 2),
        's32': (struct.unpack(f'<{len(blob)//4}i', blob[:len(blob)//4*4]), 4),
        'f32': (struct.unpack(f'<{len(blob)//4}f', blob[:len(blob)//4*4]), 4),
    }
    for h in sys.argv[4:]:
        for name, seq in parse(h).items():
            # pick a start index with K non-zero, non-identical values
            st = next((i for i in range(len(seq) - K) if all(seq[i:i + K]) and len(set(seq[i:i + K])) > 3), None)
            if st is None:
                continue
            res = []
            for vn, (vals, sz) in views.items():
                for i, sc in search(vals, seq, st)[:3]:
                    res.append(f'{vn}@file{a + i*sz - st*sz:#x}(scale {sc:.5g})')
            print(f'{h.split("/")[-1]:24} {name:22} n={len(seq):5}  ' + (', '.join(res) if res else '-'))


if __name__ == '__main__':
    main()
