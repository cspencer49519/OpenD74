#!/usr/bin/env python3
"""Read the TH-D74's NOR flash (memory-mapped at 0x60000000, EMIFA CS2) over the debug CAT link (ZR, read-only).

  flash_dump.py OUT.bin [--start 0x60000000] [--size 0x2000000] [--port P] [--resume]

Needs the OpenD74 debug firmware (ZV DBG*). 100 bytes per ZR command; a 32 MB dump takes a while. Every block is
read twice and compared (catches link errors); --resume continues an interrupted dump. Writes OUT.bin plus
OUT.bin.sha256. Nothing on the radio is written.
"""
import argparse, glob, hashlib, os, sys, time
import serial

def open_port(p):
    p = p or sorted(glob.glob('/dev/cu.usbmodem*'))[0]
    return serial.Serial(p, 115200, timeout=1, write_timeout=5)

def zr(s, addr, n):
    s.write(f'ZR {addr:08X},{n:X}\r'.encode())
    line = b''
    t0 = time.time()
    while not line.endswith(b'\r'):
        c = s.read(1)
        if not c:
            if time.time() - t0 > 3: raise IOError('timeout')
            continue
        line += c
    t = line.decode('latin1').strip()
    if not t.startswith('ZR '): raise IOError(f'bad reply {t[:40]!r}')
    d = bytes.fromhex(t[3:])
    if len(d) != n: raise IOError('short reply')
    return d

def main():
    ap = argparse.ArgumentParser(); ap.add_argument('out'); ap.add_argument('--start', default='0x60000000')
    ap.add_argument('--size', default='0x2000000'); ap.add_argument('--port'); ap.add_argument('--resume', action='store_true')
    a = ap.parse_args(); start, size = int(a.start, 0), int(a.size, 0)
    s = open_port(a.port); s.reset_input_buffer()
    done = os.path.getsize(a.out) if a.resume and os.path.exists(a.out) else 0
    f = open(a.out, 'ab' if done else 'wb')
    t0 = time.time(); n0 = done; blk = 100
    while done < size:
        n = min(blk, size - done)
        for tries in range(5):
            try:
                d1 = zr(s, start + done, n); d2 = zr(s, start + done, n)
                if d1 == d2: break
            except IOError:
                s.reset_input_buffer(); time.sleep(0.2)
        else:
            sys.exit(f'read failed at {start + done:#x}')
        f.write(d1); done += n
        if done % 0x10000 < blk:
            f.flush(); rate = (done - n0) / max(time.time() - t0, 1e-3)
            print(f'\r{done / size * 100:5.1f}%  {done >> 10} / {size >> 10} KB  {rate / 1024:.1f} KB/s  ETA {(size - done) / max(rate, 1) / 60:.0f} min', end='', flush=True)
    f.close()
    h = hashlib.sha256(open(a.out, 'rb').read()).hexdigest()
    open(a.out + '.sha256', 'w').write(f'{h}  {os.path.basename(a.out)}\n')
    print(f'\ndone: {a.out} ({size} bytes) sha256 {h}')

if __name__ == '__main__':
    main()
