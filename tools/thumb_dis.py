#!/usr/bin/env python3
"""Thumb-disassemble a range of the ARM firmware with literal-pool values resolved.
  thumb_dis.py <fw.bin> <base_hex> <start_hex> <end_hex>
"""
import re, struct, subprocess, sys, tempfile, os
fw = open(sys.argv[1], 'rb').read(); B = int(sys.argv[2], 16)
s, e = int(sys.argv[3], 16), int(sys.argv[4], 16)
with tempfile.NamedTemporaryFile(delete=False) as t:
    t.write(fw[s-B:e-B]); p = t.name
out = subprocess.run(['arm-none-eabi-objdump', '-D', '-b', 'binary', '-m', 'arm', '-M', 'force-thumb',
                      f'--adjust-vma={s:#x}', p], capture_output=True, text=True).stdout
os.unlink(p)
for line in out.splitlines():
    if not re.match(r'\s*[0-9a-f]+:', line): continue
    m = re.search(r'\[pc, #\d+\]\s+@ \(0x([0-9a-f]+)\)', line)
    note = ''
    if m:
        a = int(m.group(1), 16)
        if B <= a < B + len(fw) - 3:
            note = f'   ; ={struct.unpack_from("<I", fw, a-B)[0]:#010x}'
    print(line.rstrip()[:78] + note)
