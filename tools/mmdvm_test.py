#!/usr/bin/env python3
"""Host-side test of OpenD74's MMDVM modem (dmr/arm/mmdvm.c) over the radio's USB serial port.

  mmdvm_test.py [--port P]

Plays the host: the handshake MMDVMHost / BlueDV use (GET_VERSION, SET_MODE, SET_FREQ, SET_CONFIG, GET_STATUS),
a CAT command interleaved with MMDVM frames (CAT and MMDVM share the port), the NAK paths, and the phase-0
D-STAR loopback (header + voice frames + EOT come back as received frames).
"""
import argparse, glob, sys, time
import serial

def sym(name, elf=None):
    """address (hex string) of a symbol in the ARM patch build"""
    import subprocess, os
    elf = elf or os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'dmr', 'arm', 'callerid.elf')
    for line in subprocess.run(['arm-none-eabi-nm', elf], capture_output=True, text=True).stdout.splitlines():
        f = line.split()
        if len(f) == 3 and f[2] == name:
            return f[0]
    raise SystemExit(f'symbol {name} not found in {elf}')

def frame(cmd, payload=b''):
    return bytes([0xE0, len(payload) + 3, cmd]) + payload

class Reader:
    """splits the input stream into MMDVM frames and CAT lines"""
    def __init__(self, s):
        self.s, self.buf = s, b''
    def poll(self, t):
        end = time.time() + t
        out = []
        while time.time() < end:
            self.buf += self.s.read(4096)
            while self.buf:
                if self.buf[0] == 0xE0:
                    if len(self.buf) < 2 or len(self.buf) < self.buf[1]:
                        break
                    n = self.buf[1]
                    out.append(('mmdvm', self.buf[2], self.buf[3:n])); self.buf = self.buf[n:]
                else:
                    i = self.buf.find(b'\r')
                    j = self.buf.find(b'\xe0')
                    if j >= 0 and (i < 0 or j < i):
                        out.append(('junk', self.buf[:j])); self.buf = self.buf[j:]; continue
                    if i < 0:
                        break
                    out.append(('cat', self.buf[:i].decode(errors='replace'))); self.buf = self.buf[i + 1:]
        return out

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--port')
    ap.add_argument('--term', action='store_true', help='terminal-mode transport test (DSP ring), needs --term-addr')
    ap.add_argument('--term-addr', help='ARM address of mmdvm_term (default: from dmr/arm/callerid.elf)')
    ap.add_argument('--dsp-stat', help='ARM address of mmdvm_dsp_stat (default: from dmr/arm/callerid.elf)')
    ap.add_argument('--play', help='terminal mode: play a file of 9-byte D-STAR AMBE frames (stock TX-ring byte '
                    'order, as captured from the DV generator; bit-reversed to MMDVM order) on band A')
    ap.add_argument('--mmdvm-order', action='store_true', help='--play file is already in MMDVM byte order')
    ap.add_argument('--my', default='OPEND74', help='MY callsign in the played header')
    ap.add_argument('--listen', type=float, help='terminal mode: for N seconds, act as a host polling status and '
                    'record the D-STAR frames the radio sends (your PTT), to --save')
    ap.add_argument('--save', default='mic_frames.bin', help='--listen output: 9-byte AMBE frames, MMDVM order')
    a = ap.parse_args()
    a.term_addr = a.term_addr or sym('mmdvm_term')
    a.force_addr = sym('mmdvm_term_force')      # menu 997 drives mmdvm_term; the force flag keeps it on for tests
    a.dsp_stat = a.dsp_stat or sym('mmdvm_dsp_stat')
    port = a.port or sorted(glob.glob('/dev/cu.usbmodem*'))[0]
    s = serial.Serial(port, 115200, timeout=0.05)
    s.reset_input_buffer()
    r = Reader(s)
    ok = True

    def xfer(data, t=0.4):
        s.write(data)
        return r.poll(t)

    def mm(g):
        return [(e[1], e[2]) for e in g if e[0] == 'mmdvm']

    def expect(name, got, pred):
        nonlocal ok
        good = pred(got)
        ok &= good
        print(f'{"OK " if good else "BAD"} {name}: {got}')

    if a.listen:
        sys.exit(listen(s, r, a))
    if a.play:
        sys.exit(play(s, r, a))
    if a.term:
        sys.exit(term_test(s, r, a))
    v = xfer(frame(0x00))
    expect('GET_VERSION', v, lambda g: any(c == 0x00 and p[:1] == b'\x01' for c, p in mm(g)))
    expect('SET_MODE 0', xfer(frame(0x03, b'\x00')), lambda g: ('mmdvm', 0x70, b'\x03') in g)
    expect('SET_FREQ', xfer(frame(0x04, bytes(9))), lambda g: ('mmdvm', 0x70, b'\x04') in g)
    cfg = bytes.fromhex('8201 0a00 8080 0100 807e 7e7e 7e80 8080 0480'.replace(' ', ''))   # BlueDV's 18 bytes
    expect('SET_CONFIG (BlueDV, D-Star)', xfer(frame(0x02, cfg)), lambda g: ('mmdvm', 0x70, b'\x02') in g)
    expect('SET_CONFIG with DMR enabled -> ACK (only SET_MODE refuses)', xfer(frame(0x02, b'\x80\x03' + bytes(16))),
           lambda g: ('mmdvm', 0x70, b'\x02') in g)
    expect('SET_MODE 1', xfer(frame(0x03, b'\x01')), lambda g: ('mmdvm', 0x70, b'\x03') in g)
    expect('SET_MODE 2 -> NAK', xfer(frame(0x03, b'\x02')), lambda g: ('mmdvm', 0x7F, b'\x03\x04') in g)
    st = xfer(frame(0x01))
    expect('GET_STATUS', st, lambda g: any(c == 0x01 and len(p) >= 4 and p[0] == 1 and p[1] == 1 for c, p in mm(g)))
    expect('unknown cmd 0x18 -> NAK', xfer(frame(0x18, bytes(34))), lambda g: ('mmdvm', 0x7F, b'\x18\x01') in g)
    # CAT and MMDVM interleaved in one write
    g = xfer(b'FV 0\r' + frame(0x01) + b'ID\r')
    expect('CAT + MMDVM interleaved', g, lambda g: any(e[0] == 'cat' for e in g) and len(mm(g)) > 0)

    # loopback: header + 50 frames + EOT (only with terminal mode off: menu 997 Terminal plays host frames instead)
    tv = [e for e in xfer(f'ZR {a.term_addr.upper()},1\r'.encode()) if e[0] == 'cat']
    if tv and tv[0][1].startswith('ZR ') and tv[0][1][3:5] == '01':
        print('SKIP loopback: terminal mode is on (menu 997 = MMDVM Terminal)')
        print('PASS' if ok else 'FAIL')
        sys.exit(0 if ok else 1)
    hdr = bytes([0, 0, 0]) + b'DIRECT  DIRECT  CQCQCQ  N0CALL  TEST' + b'\x00\x00'
    frames = [bytes([(i * 7 + j) & 0xFF for j in range(12)]) for i in range(50)]
    s.write(frame(0x10, hdr))
    for f in frames:
        s.write(frame(0x11, f)); time.sleep(0.002)
    g = xfer(frame(0x13), 1.5)
    got = [p for c, p in mm(g) if c == 0x11]
    hdr_back = [p for c, p in mm(g) if c == 0x10]
    eot = any(c == 0x13 for c, p in mm(g))
    good = hdr_back == [hdr] and got == frames and eot
    ok &= good
    print(f'{"OK " if good else "BAD"} loopback: header {len(hdr_back)}, frames {len(got)}/50 identical={got == frames}, EOT {eot}')
    print('PASS' if ok else 'FAIL')
    sys.exit(0 if ok else 1)

def dstar_header(my, sfx='TEST', ur='CQCQCQ', rpt1='DIRECT', rpt2='DIRECT'):
    """41-byte D-STAR header (flags, RPT2, RPT1, UR, MY, suffix, CRC-CCITT reflected, little-endian)"""
    f = lambda x, n: x.ljust(n)[:n].encode()
    h = bytes(3) + f(rpt2, 8) + f(rpt1, 8) + f(ur, 8) + f(my, 8) + f(sfx, 4)
    crc = 0xFFFF
    for b in h:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0x8408 if crc & 1 else crc >> 1
    crc ^= 0xFFFF
    return h + bytes([crc & 0xFF, crc >> 8])

def listen(s, r, a):
    """terminal mode, mic -> host: poll status like MMDVMHost and record what the radio sends"""
    def cat(c):
        s.write((c + '\r').encode())
        for e in r.poll(0.5):
            if e[0] == 'cat':
                return e[1]
    print('term on:', (cat(f'ZW {a.force_addr.upper()},01'), cat(f'ZW {a.term_addr.upper()},01'))[1])
    t0 = time.time(); calls = []; cur = None
    while time.time() - t0 < a.listen:
        s.write(frame(0x01))
        for e in r.poll(0.25):
            if e[0] != 'mmdvm':
                continue
            c, p = e[1], e[2]
            if c == 0x10:
                cur = {'hdr': p, 'frames': [], 't': time.time()}
                f = lambda x: x.decode(errors='replace')
                print(f'{time.time() - t0:6.2f} HEADER flags {p[:3].hex()} RPT2 {f(p[3:11])!r} RPT1 {f(p[11:19])!r} '
                      f'UR {f(p[19:27])!r} MY {f(p[27:35])!r}/{f(p[35:39])!r}')
            elif c == 0x11 and cur is not None:
                cur['frames'].append(p)
            elif c == 0x13 and cur is not None:
                n = len(cur['frames']); syncs = sum(1 for fr in cur['frames'] if fr[9:12] == b'\x55\x2d\x16')
                print(f'{time.time() - t0:6.2f} EOT: {n} frames ({n * 0.02:.2f} s in {time.time() - cur["t"]:.2f} s), '
                      f'{syncs} sync frames')
                calls.append(cur); cur = None
    print('term off:', (cat(f'ZW {a.force_addr.upper()},00'), cat(f'ZW {a.term_addr.upper()},00'))[1])
    if calls:
        open(a.save, 'wb').write(b''.join(fr[:9] for fr in calls[-1]['frames']))
        print(f'saved {len(calls[-1]["frames"])} frames of the last call to {a.save}')
    return 0 if calls else 1

def play(s, r, a):
    """terminal mode: play recorded D-STAR voice on band A through the radio's own D-STAR receive path"""
    import struct
    def cat(c):
        s.write((c + '\r').encode())
        for e in r.poll(0.5):
            if e[0] == 'cat':
                return e[1]
    raw = open(a.play, 'rb').read()
    n = len(raw) // 9
    rev = lambda b: int(f'{b:08b}'[::-1], 2)
    frames = [raw[i * 9:i * 9 + 9] if a.mmdvm_order else bytes(rev(b) for b in raw[i * 9:i * 9 + 9]) for i in range(n)]
    print(f'{n} frames ({n * 0.02:.1f} s), MY {a.my}')
    print('term on:', (cat(f'ZW {a.force_addr.upper()},01'), cat(f'ZW {a.term_addr.upper()},01'))[1])
    s.write(frame(0x10, dstar_header(a.my)))
    t0 = time.time()
    for i, f in enumerate(frames):
        while time.time() < t0 + i * 0.02:
            time.sleep(0.002)
        sync = b'\x55\x2d\x16' if i % 21 == 0 else b'\x16\x29\xf5'
        s.write(frame(0x11, f + sync))
        r.poll(0)
    s.write(frame(0x13))
    time.sleep(1.5)
    r.poll(0.2)
    v = cat(f'ZR {a.dsp_stat.upper()},8')
    print('term off:', (cat(f'ZW {a.force_addr.upper()},00'), cat(f'ZW {a.term_addr.upper()},00'))[1])
    seq, rd, end, und, ck = struct.unpack('<BBBBI', bytes.fromhex(v[3:]))
    print(f'call seq {seq}: frames read {rd} (mod 256, sent {n % 256}), end {end}, underruns {und}')
    return 0

def term_test(s, r, a):
    """host D-STAR call paced at 20 ms -> DSP ring; the DSP's final 0x61 report (kept by the ARM in
    mmdvm_dsp_stat: seq, rd, end, underruns, checksum) must show every frame, in order"""
    import struct
    def cat(c):
        s.write((c + '\r').encode())
        for e in r.poll(0.5):
            if e[0] == 'cat':
                return e[1]
    print('term on:', (cat(f'ZW {a.force_addr.upper()},01'), cat(f'ZW {a.term_addr.upper()},01'))[1])
    n = 100
    frames = [bytes([(i * 13 + j * 7 + 1) & 0xFF for j in range(9)]) + b'\x55\x2d\x16' for i in range(n)]
    hdr = bytes(3) + b'DIRECT  DIRECT  CQCQCQ  N0CALL  TEST' + bytes(2)
    s.write(frame(0x10, hdr))
    t0 = time.time()
    for i, f in enumerate(frames):
        while time.time() < t0 + i * 0.02:
            time.sleep(0.002)
        s.write(frame(0x11, f))
        r.poll(0)
    s.write(frame(0x13))
    time.sleep(1.0)
    r.poll(0.2)
    v = cat(f'ZR {a.dsp_stat.upper()},8')
    print('term off:', (cat(f'ZW {a.force_addr.upper()},00'), cat(f'ZW {a.term_addr.upper()},00'))[1])
    seq, rd, end, und, ck_dsp = struct.unpack('<BBBBI', bytes.fromhex(v[3:]))
    ck = 0
    for f in frames:
        for b in f[:9]:
            ck = (ck * 31 + b) & 0xFFFFFFFF
    print(f'call seq {seq}: frames read {rd}/{n % 256}, end {end}, underruns {und}, '
          f'checksum {"match" if ck_dsp == ck else "MISMATCH"}')
    good = rd == n % 256 and end == 1 and ck_dsp == ck
    print('PASS' if good else 'FAIL')
    return 0 if good else 1

if __name__ == '__main__':
    main()
