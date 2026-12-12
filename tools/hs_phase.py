#!/usr/bin/env python3
"""Per key-up slot phase from the hotspot debug firmware log: X = ptr where hotspot slot 2 starts
(slot 1 window = [X-288, X)), our sync positions; rel = (sync - slot window start) mod 288.
A frame is processed iff rel < 180 (sync and burst end, sync+108, fall in the same slot)."""
import sys, re
txt = open(sys.argv[1], 'rb').read().decode('latin1')
keys = []
for line in txt.splitlines():
    t = line[15:27]
    if 'Downlink Activate' in line:
        keys.append({'t': t, 'X': [], 'sync': {}, 'missed': 0, 'hdr': 0, 'call': 0})
    elif not keys: continue
    elif m := re.search(r'SlotRX start slot/ptr 2 (\d+)', line): keys[-1]['X'].append(int(m.group(1)))
    elif m := re.search(r'SYNC corr MS \w+ found slot/pos/start/end:\s+(\d) (\d+)', line):
        k = (int(m.group(1)), int(m.group(2))); keys[-1]['sync'][k] = keys[-1]['sync'].get(k, 0) + 1
    elif 'MISSED' in line: keys[-1]['missed'] += 1
    elif 'voice header found' in line: keys[-1]['hdr'] += 1
    elif 'received RF voice header' in line: keys[-1]['call'] += 1
for k in keys:
    X = k['X'][0] if k['X'] else None
    rels = []
    for (slot, pos), n in sorted(k['sync'].items(), key=lambda a: -a[1])[:2]:
        if X is not None:
            ws = (X - 288) % 576 if slot == 1 else X % 576
            rels.append(f's{slot} pos {pos} rel {(pos - ws) % 288} (n={n})')
    print(f"{k['t']}  X {k['X'][:3]}  {'; '.join(rels) or 'no syncs'}  missed {k['missed']} hdr {k['hdr']} calls {k['call']}")
