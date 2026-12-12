#!/usr/bin/env python3
"""Tiny straight-line C6x emulator over binutils objdump text.

  c6k_trace.py <objdump.txt> <start_hex> <end_hex> [reg=val ...]

Supports mvk/mvkh/mvkl/add/sub/set/clr/shl/shr/or/mv/zero/stw/sth/stb and
execute-packet parallel semantics (all reads before writes). Unknown ops
make their destination unknown. Prints every store with resolved address,
and annotates McASP0 / EDMA register names.
"""
import re
import sys

MCASP = {0x10: 'PFUNC', 0x14: 'PDIR', 0x18: 'PDOUT', 0x44: 'GBLCTL', 0x48: 'AMUTE',
         0x4C: 'DLBCTL', 0x50: 'DITCTL', 0x60: 'RGBLCTL', 0x64: 'RMASK', 0x68: 'RFMT',
         0x6C: 'AFSRCTL', 0x70: 'ACLKRCTL', 0x74: 'AHCLKRCTL', 0x78: 'RTDM', 0x7C: 'RINTCTL',
         0x80: 'RSTAT', 0x84: 'RSLOT', 0x88: 'RCLKCHK', 0x8C: 'REVTCTL',
         0xA0: 'XGBLCTL', 0xA4: 'XMASK', 0xA8: 'XFMT', 0xAC: 'AFSXCTL', 0xB0: 'ACLKXCTL',
         0xB4: 'AHCLKXCTL', 0xB8: 'XTDM', 0xBC: 'XINTCTL', 0xC0: 'XSTAT', 0xC4: 'XSLOT',
         0xC8: 'XCLKCHK', 0xCC: 'XEVTCTL'}
for n in range(16):
    MCASP[0x180 + 4 * n] = f'SRCTL{n}'


def name(addr):
    if 0x01D00000 <= addr < 0x01D01000:
        return 'McASP0.' + MCASP.get(addr - 0x01D00000, hex(addr - 0x01D00000))
    if 0x01C04000 <= addr < 0x01C08000:
        o = addr - 0x01C04000
        return f'PaRAM{o // 32}+{o % 32:#x}'
    if 0x01C00000 <= addr < 0x01C04000:
        return f'EDMA_CC+{addr - 0x01C00000:#x}'
    return ''


LINE = re.compile(r'^([0-9a-f]+):\s+[0-9a-f]+\s+(\|\|)?\s*(.*)$')


def val(regs, tok):
    tok = tok.strip()
    if re.fullmatch(r'-?\d+', tok):
        return int(tok) & 0xFFFFFFFF
    return regs.get(tok)


def main():
    lines = open(sys.argv[1]).read().splitlines()
    start, end = int(sys.argv[2], 16), int(sys.argv[3], 16)
    regs = {}
    for kv in sys.argv[4:]:
        k, v = kv.split('=')
        regs[k] = int(v, 0)
    packets, cur = [], []
    for ln in lines:
        m = LINE.match(ln.strip())
        if not m:
            continue
        a = int(m[1], 16)
        if a < start or a >= end or m[3].startswith('<fetch'):
            continue
        if not m[2] and cur:
            packets.append(cur)
            cur = []
        cur.append((a, m[3]))
    if cur:
        packets.append(cur)

    for pk in packets:
        writes = []
        for a, ins in pk:
            cond = re.match(r'\[(!?)([ab]\d+)\]\s*', ins)
            if cond:
                ins = ins[cond.end():]
                c = regs.get(cond[2])
                note = f'(cond {cond[0].strip()}={c})'
            else:
                note = ''
            parts = ins.split(None, 2)
            op = parts[0]
            args = parts[2] if len(parts) > 2 else ''
            ops = [x.strip() for x in re.split(r',(?![^(]*\))', args)] if args else []
            def W(r, v):
                writes.append((r, v))
            try:
                if op in ('mvk', 'mvkl'):
                    W(ops[1], int(ops[0]) & 0xFFFFFFFF)
                elif op == 'mvkh':
                    old = regs.get(ops[1])
                    W(ops[1], None if old is None else (old & 0xFFFF) | (int(ops[0]) & 0xFFFF0000))
                elif op in ('add', 'sub', 'or', 'and', 'shl', 'shr', 'shru'):
                    x, y = val(regs, ops[0]), val(regs, ops[1])
                    r = None
                    if x is not None and y is not None:
                        r = {'add': x + y, 'sub': x - y if not ops[0].lstrip('-').isdigit() else x - y,
                             'or': x | y, 'and': x & y, 'shl': x << y, 'shr': x >> y,
                             'shru': x >> y}[op] & 0xFFFFFFFF
                    W(ops[2], r)
                elif op in ('set', 'clr'):
                    x = val(regs, ops[0])
                    lo, hi = int(ops[1]), int(ops[2])
                    mask = ((1 << (hi - lo + 1)) - 1) << lo
                    W(ops[3], None if x is None else (x | mask if op == 'set' else x & ~mask))
                elif op == 'mv':
                    W(ops[1], regs.get(ops[0]))
                elif op == 'zero':
                    W(ops[0], 0)
                elif op in ('stw', 'sth', 'stb', 'stnw'):
                    src = ops[0]
                    mm = re.match(r'\*([+-]{0,2})([ab]\d+)(?:\[(\w+)\]|\((\-?\d+)\))?([+-]{0,2})', ops[1])
                    base = regs.get(mm[2])
                    sc = {'stw': 4, 'stnw': 4, 'sth': 2, 'stb': 1}[op]
                    off = 0
                    if mm[4] is not None:
                        off = int(mm[4])
                    elif mm[3] is not None:
                        off = int(mm[3]) * sc if mm[3].isdigit() else None
                    addr = None if base is None or off is None else (base + off) & 0xFFFFFFFF
                    v = regs.get(src)
                    print(f'{a:08x}  {op:4} {src:4}={("?" if v is None else hex(v)):>12} -> '
                          f'{("?" if addr is None else hex(addr)):>12} {name(addr) if addr else ""} {note}')
                    if mm[5] and base is not None:   # post-increment
                        W(mm[2], (base + (off or sc) * (1 if '+' in mm[5] else -1)) & 0xFFFFFFFF)
                elif op in ('nop', 'bnop', 'b', 'callp', 'spkernel', 'sploop', 'mvc'):
                    if op in ('b', 'bnop', 'callp'):
                        print(f'{a:08x}  {op} {args}')
                else:
                    for o in ops[-1:]:
                        if re.fullmatch(r'[ab]\d+(:[ab]\d+)?', o):
                            W(o, None)
            except Exception as e:
                print(f'{a:08x}  ?? {ins}  ({e})')
        for r, v in writes:
            regs[r] = v


if __name__ == '__main__':
    main()
