#!/usr/bin/env python3
"""Compare hotspot debug-firmware IdleRX burst dumps (MMDVM log 'IdleRX F' lines)
with the reference burst we transmit.
  hs_idle_diff.py mmdvm.log REFHEX"""
import sys, re, collections
ref = bytes.fromhex(sys.argv[2])
rb = [(ref[i >> 3] >> (7 - (i & 7))) & 1 for i in range(264)]
frames, cur, meta = [], {}, None
for line in open(sys.argv[1], errors='replace'):
    m = re.search(r'(\d\d:\d\d:\d\d\.\d+) Debug: IdleRX sync errs/cc/dt (-?\d+) (-?\d+) (-?\d+)', line)
    if m:
        cur = {}; meta = (m.group(1), int(m.group(2)), int(m.group(3)), int(m.group(4)))
        continue
    m = re.search(r'Debug: IdleRX F (\d+) (-?\d+) (-?\d+) (-?\d+)', line)
    if m and meta:
        off = int(m.group(1)); v = [int(m.group(k)) & 0xFFFF for k in (2, 3, 4)]
        cur[off] = bytes([v[0] >> 8, v[0] & 255, v[1] >> 8, v[1] & 255, v[2] >> 8, v[2] & 255])
        if off == 30:
            if len(cur) == 6:
                b = b''.join(cur[o] for o in range(0, 36, 6))[:33]
                frames.append((meta, b))
            meta = None
print(f'{len(frames)} complete bursts')
pos_err = collections.Counter()
errs_hist = collections.Counter()
for (t, se, cc, dt), b in frames:
    bb = [(b[i >> 3] >> (7 - (i & 7))) & 1 for i in range(264)]
    e = [i for i in range(264) if bb[i] != rb[i]]
    info = [i for i in e if i < 98 or i >= 166]
    errs_hist[len(info)] += 1
    for i in e: pos_err[i] += 1
print('info-bit errors per burst (196 bits):', sorted(errs_hist.items()))
print('positions by error count (top 40): ', sorted(pos_err.items(), key=lambda x: -x[1])[:40])
# per-dibit / symbol view
sym = collections.Counter()
for i, n in pos_err.items(): sym[i // 2] += n
print('error rate by burst third: ', [sum(n for i, n in pos_err.items() if lo <= i < hi) for lo, hi in ((0, 98), (98, 166), (166, 264))])
for (t, se, cc, dt), b in frames[:6]:
    bb = [(b[i >> 3] >> (7 - (i & 7))) & 1 for i in range(264)]
    print(t, se, cc, dt, ''.join('.' if bb[i] == rb[i] else 'X' for i in range(264)))

# symbol confusion (dibit 01=+3 00=+1 10=-1 11=-3), grouped by key-up (gap > 2 s)
LV = {(0, 1): 3, (0, 0): 1, (1, 0): -1, (1, 1): -3}
def tsec(t):
    h, m, s = t.split(':'); return int(h) * 3600 + int(m) * 60 + float(s)
groups, last = [], None
for (t, se, cc, dt), b in frames:
    if last is None or tsec(t) - last > 2: groups.append([])
    groups[-1].append((t, b)); last = tsec(t)
for g in groups:
    conf = collections.Counter()
    for t, b in g:
        bb = [(b[i >> 3] >> (7 - (i & 7))) & 1 for i in range(264)]
        for s in list(range(49)) + list(range(83, 132)):
            r = LV[(rb[2 * s], rb[2 * s + 1])]; x = LV[(bb[2 * s], bb[2 * s + 1])]
            conf[(r, x)] += 1
    tot = {r: sum(conf[(r, x)] for x in (3, 1, -1, -3)) for r in (3, 1, -1, -3)}
    print(f'key-up @{g[0][0]} ({len(g)} bursts): sent -> received %')
    for r in (3, 1, -1, -3):
        print(f'   {r:+d}: ' + '  '.join(f'{x:+d}:{100 * conf[(r, x)] / max(tot[r], 1):5.1f}' for x in (3, 1, -1, -3)))
