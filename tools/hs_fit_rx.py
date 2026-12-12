#!/usr/bin/env python3
"""Fit a 4FSK receiver model to the hotspot debug-firmware IdleRX dumps (one fit per key-up).

  hs_fit_rx.py mmdvm.log csbk_wave.raw [--ref HEX] [--per-burst]
csbk_wave.raw / HEX: dmr/test/csbk_wave [csbko] output (baseband on stdout, outer level = 3.0 per 1000;
burst hex on stderr). --per-burst: offset of every burst vs time since the key-up's first burst.
Model: decision = slice(g * lp(x)(t0 + tau) + o + noise), thresholds 0, +-2 (receiver symbol units,
1 unit = 648 Hz for a nominal +-1944 Hz DMR signal). g = deviation relative to nominal, o = frequency
offset in symbol units (o * 648 Hz).
"""
import re, sys, numpy as np
from scipy.special import erf

REF = bytes.fromhex(sys.argv[sys.argv.index('--ref') + 1] if '--ref' in sys.argv
                    else '06c284de00f03b981f185d1004cd5d7f77fd757ac8c6030813c83ca018016c223c')
rb = [(REF[i >> 3] >> (7 - (i & 7))) & 1 for i in range(264)]
LV = {(0, 1): 3, (0, 0): 1, (1, 0): -1, (1, 1): -3}
rs = np.array([LV[(rb[2 * s], rb[2 * s + 1])] for s in range(132)])


def bursts(log):
    out, cur, meta = [], {}, None
    for line in open(log, errors='replace'):
        m = re.search(r'(\d\d):(\d\d):(\d\d\.\d+) Debug: IdleRX sync errs', line)
        if m:
            cur, meta = {}, int(m.group(1)) * 3600 + int(m.group(2)) * 60 + float(m.group(3))
            continue
        m = re.search(r'IdleRX F (\d+) (-?\d+) (-?\d+) (-?\d+)', line)
        if m and meta is not None:
            o = int(m.group(1)); v = [int(m.group(k)) & 0xFFFF for k in (2, 3, 4)]
            cur[o] = bytes([v[0] >> 8, v[0] & 255, v[1] >> 8, v[1] & 255, v[2] >> 8, v[2] & 255])
            if o == 30 and len(cur) == 6:
                out.append((meta, b''.join(cur[x] for x in range(0, 36, 6))[:33]))
                meta = None
    return out


def sym(b):
    bit = lambda i: (b[i >> 3] >> (7 - (i & 7))) & 1
    return np.array([LV[(bit(2 * s), bit(2 * s + 1))] for s in range(132)])


def main():
    bs = bursts(sys.argv[1])
    w = np.fromfile(sys.argv[2], np.int16).astype(float) / 1000.0
    off0 = max(range(0, 2000), key=lambda off: np.dot(w[off + 10 * np.arange(132)], rs))
    Phi = lambda z: 0.5 * (1 + erf(z / np.sqrt(2)))
    groups, last = [], None
    for t, b in bs:
        if last is None or t - last > 2: groups.append([])
        groups[-1].append(b); last = t
    if '--per-burst' in sys.argv:
        sd = np.sqrt(np.log(2)) / (2 * np.pi * 2500) * 48000
        k = np.arange(-int(4 * sd) - 1, int(4 * sd) + 2); h = np.exp(-k ** 2 / (2 * sd ** 2)); h /= h.sum()
        ys = np.convolve(w, h, 'same')[off0 + 1 + 10 * np.arange(132)]
        t0 = None; last = None; gi = 0
        for t, b in bs:
            if last is None or t - last > 2:
                t0 = t; gi += 1; print(f'key-up {gi}')
            last = t
            X = sym(b); best = None
            for gg in np.arange(0.7, 2.01, 0.05):
                for o in np.arange(-2.0, 2.01, 0.05):
                    y = gg * ys + o; sig = 0.4
                    p = {3: 1 - Phi((2 - y) / sig), 1: Phi((2 - y) / sig) - Phi(-y / sig),
                         -1: Phi(-y / sig) - Phi((-2 - y) / sig), -3: Phi((-2 - y) / sig)}
                    ll = sum(np.log(p[d][X == d] + 1e-4).sum() for d in p)
                    if best is None or ll > best[0]: best = (ll, gg, o)
            print(f'  +{t - t0:6.3f} s  SER {(X != rs).mean():.3f}  dev x{best[1]:.2f}  offset {best[2]:+.2f} ({best[2] * 648:+.0f} Hz)')
        return
    for gi, g in enumerate(groups):
        X = np.array([sym(b) for b in g])
        cnt = {d: (X == d).sum(0) for d in (3, 1, -1, -3)}
        ser = (X != rs).mean()
        best = None
        for fc in (2500, 3000):
            sd = np.sqrt(np.log(2)) / (2 * np.pi * fc) * 48000
            k = np.arange(-int(4 * sd) - 1, int(4 * sd) + 2); h = np.exp(-k ** 2 / (2 * sd ** 2)); h /= h.sum()
            y0 = np.convolve(w, h, 'same')
            for tau in (0, 1, 2):
                ys = y0[off0 + tau + 10 * np.arange(132)]
                for gg in np.arange(0.5, 2.01, 0.05):
                    for o in np.arange(-2.0, 2.01, 0.05):
                        for sig in (0.2, 0.35, 0.5):
                            y = gg * ys + o
                            p = {3: 1 - Phi((2 - y) / sig), 1: Phi((2 - y) / sig) - Phi(-y / sig),
                                 -1: Phi(-y / sig) - Phi((-2 - y) / sig), -3: Phi((-2 - y) / sig)}
                            ll = sum((cnt[d] * np.log(p[d] + 1e-4)).sum() for d in p)
                            if best is None or ll > best[0]: best = (ll, fc, tau, gg, o, sig)
        ll, fc, tau, gg, o, sig = best
        print(f'key-up {gi + 1}: {len(g)} bursts, symbol error rate {ser:.3f} -> deviation x{gg:.2f} of nominal, '
              f'offset {o:+.2f} units ({o * 648:+.0f} Hz), noise {sig}, lp {fc} Hz, tau {tau}')


if __name__ == '__main__':
    main()
