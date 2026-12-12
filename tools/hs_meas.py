#!/usr/bin/env python3
"""Analyse a TX_MEASURE run (hook.c: tagged preamble CSBKs + DC staircase) from the hotspot
debug-firmware IdleRX log.

  hs_meas.py mmdvm.log [--stair]      (--stair: meas2 build with the DC staircase)

Each wake CSBK carries tag 0xA0|setting in byte 2 and the wake burst index (mod 256) in byte 3; the
transmitted burst is identified by nearest Hamming distance against all candidates
(dmr/test/csbk_wave 0x3D tag all). Burst index n -> time n*60 ms after DMR start; DC step (n/4)%6
of STEPS (symbol units, 1 = 648 Hz nominal). Per burst: ML fit of deviation g and offset o (as
hs_fit_rx.py --per-burst) and the implied carrier error e = o - g*dc (valid if DC reaches the air).
"""
import subprocess, sys, os, numpy as np
from scipy.special import erf
sys.path.insert(0, os.path.dirname(__file__))
from hs_fit_rx import bursts, sym, rs

# meas4+: byte 3 = balance (0..127, fixed per key-up), no burst index: time from the hotspot log
NB = 256 if '--stair' in sys.argv else 128
STEPS = [0.0, 0.3, 0.6, 0.9, 1.2, -0.3]
WAVE = os.path.join(os.path.dirname(__file__), '..', 'dmr', 'test', 'csbk_wave')
Phi = lambda z: 0.5 * (1 + erf(z / np.sqrt(2)))


def bits(b):
    return np.unpackbits(np.frombuffer(b, np.uint8))


def wave(tag, n):
    r = subprocess.run([WAVE, '0x3D', str(tag), str(n)], capture_output=True)
    return np.frombuffer(r.stdout, np.int16).astype(float) / 1000.0


def main():
    bs = bursts(sys.argv[1])
    cands = []
    for s in range(8):
        tag = 0xA0 | s
        out = subprocess.run([WAVE, '0x3D', str(tag), 'all'], capture_output=True, text=True).stdout.splitlines()
        for n, line in enumerate(out[:NB]):
            cands.append((tag, n, bits(bytes.fromhex(line.split()[0]))))
    C = np.array([c[2] for c in cands])
    w0 = wave(0xA0, 0)
    off0 = max(range(0, 2000), key=lambda off: np.dot(w0[off + 10 * np.arange(132)], rs))
    sd = np.sqrt(np.log(2)) / (2 * np.pi * 2500) * 48000
    k = np.arange(-int(4 * sd) - 1, int(4 * sd) + 2); h = np.exp(-k ** 2 / (2 * sd ** 2)); h /= h.sum()
    last_tag = None
    rows = []
    for t, b in bs:
        d = (C != bits(b)).sum(1)
        i = int(np.argmin(d))
        if d[i] > int(os.environ.get('MAXD', 30)): continue                     # not one of ours (or too damaged to identify)
        tag, n, ref = cands[i]
        refb = np.packbits(ref).tobytes()
        R = sym(refb); X = sym(b)
        ys = np.convolve(wave(tag, n), h, 'same')[off0 + 1 + 10 * np.arange(132)]
        best = None
        for gg in np.arange(0.7, 2.01, 0.05):
            for o in np.arange(-2.5, 2.51, 0.05):
                y = gg * ys + o; sig = 0.4
                p = {3: 1 - Phi((2 - y) / sig), 1: Phi((2 - y) / sig) - Phi(-y / sig),
                     -1: Phi(-y / sig) - Phi((-2 - y) / sig), -3: Phi((-2 - y) / sig)}
                ll = sum(np.log(p[v][X == v] + 1e-4).sum() for v in p)
                if best is None or ll > best[0]: best = (ll, gg, o)
        dc = STEPS[(n // 4) % 6] if '--stair' in sys.argv else 0.0
        if tag != last_tag:
            print(f'setting {tag & 15}   hotspot time {t:.3f}')
            last_tag = tag; t_first = t
        if '--stair' not in sys.argv:
            n_disp = t - t_first
        else:
            n_disp = n * 0.06
        e = best[2] - best[1] * dc
        print(f'  {"bal" if "--stair" not in sys.argv else "burst"} {n:3d} (+{n_disp:5.2f} s)  dc {dc:+.1f}  bit dist {d[i]:2d}  SER {(X != R).mean():.3f}'
              f'  dev x{best[1]:.2f}  offset {best[2]:+.2f}  -> carrier err {e:+.2f} ({e * 648:+.0f} Hz)')
        rows.append((tag & 15, n if '--stair' in sys.argv else round(n_disp / 0.06), dc, best[1], best[2], e, (X != R).mean()))
    print('summary: setting, unique bursts decoded, last burst index (60 ms units), mean offset, mean SER')
    for st in sorted(set(r[0] for r in rows)):
        rr = [r for r in rows if r[0] == st]
        print(f'  {st}: {len(set(r[1] for r in rr)):4d}  {max(r[1] for r in rr):4d}  {np.mean([r[4] for r in rr]):+.2f}  {np.mean([r[6] for r in rr]):.3f}')
    np.save(os.path.splitext(sys.argv[1])[0] + '_meas.npy', np.array(rows))


if __name__ == '__main__':
    main()
