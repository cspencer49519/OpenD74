#!/usr/bin/env python3
"""Symbol error statistics of voice LC headers dumped by the hotspot debug firmware (HDR1/HDR2 F lines)
against the known transmitted header.   hs_hdr_stats.py log [log...]"""
import sys, re, struct, numpy as np
REF = bytes.fromhex('05720288233007500df00d01846d5d7f77fd757e324830f83bd019c163020906cc')
LV = {0b01: 3, 0b00: 1, 0b10: -1, 0b11: -3}
L = [3, 1, -1, -3]
def syms(b):
    v = np.unpackbits(np.frombuffer(b, np.uint8)); return np.array([LV[(v[2*i] << 1) | v[2*i+1]] for i in range(132)])
R = syms(REF)
for fn in sys.argv[1:]:
    txt = open(fn, 'rb').read().decode('latin1')
    frames, cur = [], None
    for m in re.finditer(r'HDR(\d) F (\d+) (-?\d+) (-?\d+) (-?\d+)', txt):
        if m.group(2) == '0': cur = bytearray(); frames.append(cur)
        if cur is not None:
            for v in m.groups()[2:]: cur += struct.pack('>h', int(v))
    X = np.array([syms(bytes(f[:33])) for f in frames if len(f) >= 33])
    E = X != R
    print(f'== {fn}: {len(X)} headers, symbol error rate {E.mean():.3f}, per-header min/median/max errors {E.sum(1).min()}/{int(np.median(E.sum(1)))}/{E.sum(1).max()}')
    M = np.zeros((4, 4), int)
    for x in X:
        for r, xx in zip(R, x): M[L.index(r), L.index(xx)] += 1
    print('  confusion rows sent +3 +1 -1 -3 (cols rx):'); print('  ' + str(M).replace('\n', '\n  '))
    print('  mean received-minus-sent per sent level:', {l: round(float((X[:, R == l] - l).mean()), 2) for l in L})
    # error rate vs previous / next symbol (ISI)
    for name, sh in (('prev', 1), ('next', -1)):
        tab = {}
        for l in L:
            row = []
            for n in L:
                idx = np.where((R == l) & (np.roll(R, sh) == n))[0]
                idx = idx[(idx > 0) & (idx < 131)]
                row.append(f'{E[:, idx].mean():.2f}({len(idx)})' if len(idx) else '  -  ')
            tab[l] = row
        print(f'  error rate by sent (row) x {name} symbol (col +3 +1 -1 -3):')
        for l in L: print(f'   {l:+d}: ' + ' '.join(tab[l]))
    pos = E.mean(0)
    print('  error rate by 12-symbol block:', ' '.join(f'{pos[k:k+12].mean():.2f}' for k in range(0, 132, 12)))
    # mean signed error per sent symbol vs running sum (low-frequency / baseline wander)
    cs = np.convolve(R, np.ones(9), 'same')
    d = (X - R).mean(0)
    print('  corr(mean rx-sent, local 9-symbol mean of sent) = %.2f' % np.corrcoef(d, cs)[0, 1])
