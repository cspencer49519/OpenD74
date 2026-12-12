#!/usr/bin/env python3
"""Profile C6x functions across binutils listings.

  c6k_prof.py <entry_hex>... [--depth N]

Uses re/dsp_objdump.txt (L2), re/dsp_shram_objdump.txt (0x8000xxxx),
re/dsp_ddr_objdump.txt (0xC20xxxxx). Function extent = entry .. next known
entry (all callp targets + trampoline targets). Trampolines are followed.
Prints size, callees, absolute data addresses built with mvk/mvkh, small
constants, and whether float / saturating ops are used.
"""
import re
import sys

FILES = ['re/dsp_objdump.txt', 're/dsp_shram_objdump.txt', 're/dsp_ddr_objdump.txt']
LINE = re.compile(r'^\s*([0-9a-f]{8}):\s+[0-9a-f]+\s+(.*)$')

ins = {}
for f in FILES:
    for l in open(f):
        m = LINE.match(l)
        if m and not m[2].startswith('<fetch'):
            ins[int(m[1], 16)] = m[2]
addrs = sorted(ins)
pos = {a: i for i, a in enumerate(addrs)}

entries = set()
for a, t in ins.items():
    m = re.search(r'callp \.S[12] 0x([0-9a-f]+)', t)
    if m:
        entries.add(int(m[1], 16))


def tramp(a):
    """If a is a mvk/mvkh/b trampoline, return its target."""
    i = pos.get(a)
    if i is None:
        return None
    win = [ins[x] for x in addrs[i:i + 6]]
    lo = hi = None
    for t in win:
        m = re.search(r'mvk \.S2 (-?\d+),b(10|31)', t)
        if m:
            lo = int(m[1]) & 0xFFFF
        m = re.search(r'mvkh \.S2 (\d+),b(10|31)', t)
        if m and lo is not None:
            return (int(m[1]) & 0xFFFF0000) | lo
    return None


for a in list(entries):
    t = tramp(a)
    if t:
        entries.add(t)
ent_sorted = sorted(entries)


def extent(a):
    import bisect
    j = bisect.bisect_right(ent_sorted, a)
    end = ent_sorted[j] if j < len(ent_sorted) else a + 0x400
    return [x for x in addrs[pos[a]:pos[a] + 4000] if x < end]


def profile(a):
    t = tramp(a)
    real = t if t else a
    if real not in pos:
        return f'{a:#x}: not in listings', []
    body = extent(real)
    txt = '\n'.join(ins[x] for x in body)
    calls = []
    for m in re.finditer(r'callp \.S[12] 0x([0-9a-f]+)', txt):
        c = int(m[1], 16)
        c2 = tramp(c)
        calls.append(c2 or c)
    calls = list(dict.fromkeys(calls))
    data, last = set(), {}
    for x in body:
        m = re.search(r'(mvkl?|mvkh) \.S[12] (-?\d+),([ab]\d+)', ins[x])
        if not m:
            continue
        if m[1] != 'mvkh':
            last[m[3]] = int(m[2]) & 0xFFFF
        elif m[3] in last:
            v = (int(m[2]) & 0xFFFF0000) | last[m[3]]
            if (v >> 16) in (0x1182, 0x1183, 0x8000, 0x8001, 0xC201, 0xC202, 0x01C0, 0x01D0, 0x01E2):
                data.add(v)
    ks = sorted(set(int(k) for k in re.findall(r'mvk \.[SLD][12] (-?\d+),', txt) if 2 < abs(int(k)) < 2000))
    flags = []
    if re.search(r'\b(mpysp|addsp|subsp|intsp|spint|mpydp)\b', txt):
        flags.append('float')
    if re.search(r'\b(sadd|ssub|sshl|sshvl|smpy)', txt):
        flags.append('sat-fixed')
    if re.search(r'\bsploop', txt):
        flags.append('sploop')
    s = (f'{a:#x}{" -> " + hex(real) if t else ""}: {len(body)} ins {"/".join(flags)}\n'
         f'    calls: {" ".join(hex(c) for c in calls)}\n'
         f'    data : {" ".join(hex(d) for d in sorted(data))}\n'
         f'    k    : {ks[:30]}')
    return s, calls


def main():
    args = [x for x in sys.argv[1:] if not x.startswith('--')]
    depth = int(sys.argv[sys.argv.index('--depth') + 1]) if '--depth' in sys.argv else 0
    seen = set()
    todo = [(int(x, 16), 0) for x in args]
    while todo:
        a, d = todo.pop(0)
        if a in seen:
            continue
        seen.add(a)
        s, calls = profile(a)
        print('  ' * d + s.replace('\n', '\n' + '  ' * d))
        if d < depth:
            todo[0:0] = [(c, d + 1) for c in calls]


if __name__ == '__main__':
    main()
