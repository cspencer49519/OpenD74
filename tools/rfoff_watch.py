#!/usr/bin/env python3
"""Terminal-mode TX (transmitter off) bench test for the TH-D74 MMDVM work (dmr/arm/mmdvm.c, research/rf_off_tx.md).

  rfoff_watch.py --port P [--taps 3] [--timeout 180] [--save frames.bin]

1. Terminal mode off: waits for one normal key-up (the RF reference) and logs its state sequence.
2. Turns terminal mode on and acts as an MMDVM host (status polls), then logs every following key-up: RX/TX flag,
   TX sub-state, slot-1 SM, the sub-MPU 'D' shadow (PA bits; 0x04 = RX), rf_inhibit / rf_blocked / term key-ups,
   and the D-STAR frames the radio sends to the host. After --taps key-ups (or --timeout) terminal mode goes off.
Pass criteria for each terminal key-up: 'D' shadow never leaves its RX value, rf_blocked stays 0, frames arrive.
Prove "no RF" independently (SDR, hotspot log, dummy load); this script only shows what the firmware did.
"""
import sys, os, time, struct, argparse
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import serial
from mmdvm_test import Reader, frame, sym

RXTX, TXSUB, SM1, DSHADOW = 0xC235D580, 0xC235D955, 0xC235CB12, 0xC235D36C


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--port', default='/dev/cu.usbmodem834401')
    ap.add_argument('--taps', type=int, default=3)
    ap.add_argument('--timeout', type=float, default=180)
    ap.add_argument('--save', default='rfoff_frames.bin')
    ap.add_argument('--no-reference', action='store_true', help='skip step 1')
    ap.add_argument('--menu', action='store_true', help='terminal mode comes from menu 997: poke nothing')
    a = ap.parse_args()
    term = int(sym('mmdvm_term'), 16)
    force = int(sym('mmdvm_term_force'), 16)   # menu 997 drives mmdvm_term; the force flag keeps it on for the test
    inh, ups_a, blk_a = (int(sym(n), 16) for n in ('rf_inhibit', 'term_txups', 'rf_blocked'))
    s = serial.Serial(a.port, 115200, timeout=0.05)
    r = Reader(s)
    frames = []
    events = []

    def cat(c):
        s.write((c + '\r').encode())
        t = time.time() + 0.6
        reply = None
        while time.time() < t and reply is None:
            for e in r.poll(0.05):                  # keep every MMDVM event of the batch, not only those before the reply
                if e[0] == 'cat' and reply is None:
                    reply = e[1]
                elif e[0] == 'mmdvm':
                    events.append((time.time(), e[1], e[2]))
        return reply

    def rd(addr, n):
        v = cat(f'ZR {addr:08X},{n:X}')
        return bytes.fromhex(v[3:]) if v and v.startswith('ZR ') else None

    def state():
        a1 = rd(RXTX, 1); a2 = rd(TXSUB, 1); a3 = rd(SM1, 2); a4 = rd(DSHADOW, 1)
        a5 = rd(inh, 1); a6 = rd(ups_a, 1); a7 = rd(blk_a, 1)
        if None in (a1, a2, a3, a4, a5, a6, a7):
            return None
        return dict(rxtx=a1[0], sub=a2[0], sm=struct.unpack('<H', a3)[0], d=a4[0],
                    inhibit=a5[0], txups=a6[0], blocked=a7[0])

    a.menu or (cat(f'ZW {force:08X},00'), cat(f'ZW {term:08X},00'))
    t0 = time.time()
    st = state()
    print(f'idle: {st}')
    d_idle = st['d']

    def watch(label, until_ups, host):
        """log state changes; returns when `until_ups` key-ups have finished"""
        nonlocal st
        ups = 0; tx = False; last = None; tpoll = 0; seen_d = set(); seen_sub = []
        while time.time() - t0 < a.timeout:
            if host and time.time() - tpoll > 0.25:
                s.write(frame(0x01)); tpoll = time.time()
            cur = state()
            if cur is None:
                continue
            key = (cur['rxtx'], cur['sub'], cur['sm'], cur['d'], cur['inhibit'], cur['blocked'])
            if key != last:
                print(f'{time.time() - t0:7.2f} {label}: rxtx {cur["rxtx"]} txsub {cur["sub"]:3d} sm1 {cur["sm"]:#06x} '
                      f"'D' {cur['d']:#04x} inhibit {cur['inhibit']} blocked {cur['blocked']} term-ups {cur['txups']}")
                last = key
            if cur['rxtx'] == 2:
                tx = True; seen_d.add(cur['d']); seen_sub.append(cur['sub'])
            elif tx:
                tx = False; ups += 1
                print(f'        key-up {ups} over: D values {sorted(hex(x) for x in seen_d)}, sub-states {sorted(set(seen_sub))}')
                seen_d = set(); seen_sub = []
                if ups >= until_ups:
                    return cur
        return None

    if not a.no_reference:
        print('\n== step 1: terminal mode OFF. Key up once normally (reference). ==')
        watch('ref ', 1, False)
    print('\n== step 2: terminal mode ON (transmitter must stay off). Tap PTT now. ==')
    a.menu or (cat(f'ZW {force:08X},01'), cat(f'ZW {term:08X},01'))
    end = watch('term', a.taps, True)
    time.sleep(0.5)
    t1 = time.time()
    while time.time() - t1 < 0.6:
        for e in r.poll(0.05):
            if e[0] == 'mmdvm':
                events.append((time.time(), e[1], e[2]))
    a.menu or (cat(f'ZW {force:08X},00'), cat(f'ZW {term:08X},00'))
    print('terminal mode off')
    # host-side summary
    calls = []; cur = None
    for t, c, p in events:
        if c == 0x10:
            cur = {'hdr': p, 'n': 0, 'frames': []}; calls.append(cur)
        elif c == 0x11 and cur is not None:
            cur['n'] += 1; cur['frames'].append(p[:9])
        elif c == 0x13 and cur is not None:
            cur['eot'] = True
    for i, c in enumerate(calls):
        h = c['hdr']
        crc = 0xFFFF
        for x in h[:39]:
            crc ^= x
            for _ in range(8):
                crc = (crc >> 1) ^ 0x8408 if crc & 1 else crc >> 1
        crc ^= 0xFFFF
        print(f'  header flags {h[0]:02x} RPT2 {h[3:11].decode(errors="replace")!r} RPT1 {h[11:19].decode(errors="replace")!r} '
              f'CRC {"ok" if h[39:41] == bytes([crc & 0xFF, crc >> 8]) else "BAD"}')
        print(f'host call {i + 1}: MY {h[27:35].decode(errors="replace")!r} UR {h[19:27].decode(errors="replace")!r} '
              f'{c["n"]} frames ({c["n"] * 0.02:.2f} s), EOT {c.get("eot", False)}')
    if calls:
        open(a.save, 'wb').write(b''.join(calls[-1]['frames']))
        print(f'saved the last call ({len(calls[-1]["frames"])} frames) to {a.save}')
    fin = state()
    print(f'final: {fin}')
    print(f'MMDVM events from the radio: {len(events)} ' + str({hex(c): sum(1 for e in events if e[1] == c) for c in set(e[1] for e in events)}))
    ok = fin and fin['blocked'] == 0 and fin['d'] in (0x00, 0x04) and calls   # 'D' RX value (0x00 until the first key-down)
    print('firmware side: ' + ('OK (now confirm no RF with the SDR / hotspot log)' if ok else 'CHECK'))


if __name__ == '__main__':
    main()
