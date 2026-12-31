#!/usr/bin/env python3
"""Builds editor/menu.json, the editor's table of menu settings, from research/settings_map.json (the firmware's own
getters and setters run in an emulator, research/settings_map.md).

  .venv/bin/python editor/make_menu.py

Types in menu.json:
  choice   one byte (or the bits in mask): options [[stored, text]]; stored is the masked byte
  flags    one byte of on/off bits: options [[bit, text]]
  number   u8 / u16le: min..max (step), stored = value - off, display {value: text} when the radio shows text
  text     NUL-padded string at addr, size bytes, up to max characters from charset cs (codeplug.CS)
  od74     OpenD74's own settings (packed in checked words): handled by codeplug.py
Per-channel items (FM Narrow, Offset, DSQ type, digital code), lists the editor has its own tabs for (groups, DTMF,
phrases, MY callsigns, TX messages, status texts), actions, views and items not fully understood are left out.
"""
import json
import os
import re

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, '..', 'research', 'settings_map.json')
OUT = os.path.join(HERE, 'menu.json')

OWN_TAB = {163, 164, 201, 560, 610, 611}           # edited on their own tabs
SKIP = {103, 140, 620, 621,                        # per channel / VFO record
        203, 204, 310, 501, 516, 589, 619, 710, 931, 946, 950}   # not understood well enough to write
CALL = '0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-'


def cs_of(x):
    c = x.get('charset') or ''
    if not c or 'ASCII' in c:
        return 'text'
    if 'abcdefghijklmnopqrstuvwxyz' in c:
        return 'msg'
    chars = ''.join(sorted(set(c)))
    return {''.join(sorted(set(CALL))): 'call', ''.join(sorted(set(CALL + '*'))): 'callstar',
            ''.join(sorted(set(CALL + ','))): 'calls', ''.join(sorted(set(CALL + ',*'))): 'callsstar',
            ''.join(sorted(set(CALL[:36]))): 'upper', '0123456789': 'digits'}.get(chars, 'text')


def base(x, **k):
    d = {'id': str(x['menu']), 'menu': x['menu'], 'label': x['label'], 'group': x['group'], 'sub': x['sub'],
         'conf': x['conf']}
    d.update(k)
    return d


def convert(x):
    m, enc, a = x['menu'], x['enc'], x.get('addr')
    addr = int(a, 16) if a else None
    if m in OWN_TAB or m in SKIP or x['conf'] == 'L' or 'not a setting' in enc or enc in ('view', 'screen', 'runtime'):
        return []
    if m >= 992 or m in (650, 651):
        return [base(x, type='od74', addr=addr, size=x['len'])]
    if m == 500:                                    # CALL-SSID, split by the radio's setter into 0x1200 + 0x1206
        return [base(x, type='aprscall', addr=0x1200, size=9, max=9, cs='call')]
    if m == 503:                                    # selector; the texts are on the APRS tab
        out = [base(x, type='choice', addr=addr, size=1, mask=255,
                    options=[[int(k), v] for k, v in x['options'].items()])]
        for i, r in enumerate((0x125A, 0x128A, 0x12BA, 0x12EA, 0x132A)):
            out.append(base(x, id=f'503r{i + 1}', label=f'Status Text {i + 1} TX Rate', type='choice', addr=r, size=1,
                            mask=255, options=[[0, 'Off']] + [[n, f'1/{n}'] for n in range(1, 9)], conf='M'))
        return out
    if m == 504:
        path = [[0, 'Off'], [1, 'On']]
        hops = [[n, str(n)] for n in range(8)]
        return [base(x, type='choice', addr=0x1375, size=1, mask=255, options=[[int(k), v] for k, v in x['options'].items()]),
                base(x, id='504a', label='New-N: WIDE1-1', type='choice', addr=0x1376, size=1, mask=255, options=path),
                base(x, id='504b', label='New-N: Total Hops', type='choice', addr=0x1377, size=1, mask=255, options=hops),
                base(x, id='504c', label='Relay: RELAY', type='choice', addr=0x1378, size=1, mask=255, options=path),
                base(x, id='504d', label='Relay: Total Hops', type='choice', addr=0x1379, size=1, mask=255, options=hops),
                base(x, id='504e', label='Region: Abbreviation', type='text', addr=0x137A, size=5, max=5, cs='upper'),
                base(x, id='504f', label='Region: Hops', type='choice', addr=0x137F, size=1, mask=255, options=hops),
                base(x, id='504g', label='Others1', type='text', addr=0x1380, size=79, max=79, cs='calls'),
                base(x, id='504h', label='Others2', type='text', addr=0x13CF, size=29, max=29, cs='calls'),
                base(x, id='504i', label='Others3', type='text', addr=0x1400, size=29, max=29, cs='calls')]
    if m == 530:
        return [base(x, id='530a', label='Low Speed', type='number', addr=0x136E, size=1, min=2, max=30, step=1, off=0),
                base(x, id='530b', label='High Speed', type='number', addr=0x136F, size=1, min=2, max=90, step=1, off=0)]
    if m == 581:
        return [base(x, type='choice', addr=0x1460, size=1, mask=255, options=[[int(k), v] for k, v in x['options'].items()]),
                base(x, id='581a', label='Altnet Address', type='text', addr=0x1461, size=6, max=6, cs='call')]
    if m in (912, 913):
        n = 4 if m == 912 else 5
        return [base(x, id=f'{m}{chr(97 + i)}', label=f'{x["label"]} {i + 1}', type='number', addr=addr + i, size=1,
                     min=0, max=x['max'], step=1, off=0, conf='M', note='9 is the factory setting') for i in range(n)]
    if m == 100:
        names = ('144 MHz', '220 MHz', '430 MHz')
        return [base(x, id=f'100{chr(97 + i)}', label=f'Programmable VFO {names[i]}', type='vfo', addr=addr + 8 * i, size=8)
                for i in range(3)]
    if m == 401:                                    # which position is sent; the positions themselves are not edited
        return [base(x, type='choice', addr=addr, size=1, mask=255, options=[[int(k), v] for k, v in x['options'].items()])]
    if m == 935:
        return [base(x, label='Bluetooth Device Name', type='text', addr=0x10D0, size=19, max=19, cs='text', conf='M')]
    if enc == 'bitmask':
        bits = [[int(k[3:]), v] for k, v in x['options'].items()]
        return [base(x, type='flags', addr=addr, size=1, options=bits)]
    if enc == 'string':
        return [base(x, type='text', addr=addr, size=x['len'], max=x.get('maxlen') or x['len'], cs=cs_of(x))]
    if x.get('options') and enc in ('u8 index', 'u8 enum', 'u8', 'bits'):
        mask = int(x['mask'], 16) if x.get('mask') else 255
        return [base(x, type='choice', addr=addr, size=1, mask=mask, options=[[int(k), v] for k, v in x['options'].items()])]
    if enc in ('u8', 'u16le') and x.get('min') is not None:
        off = int(re.search(r'value - (\d+)', x['stored'])[1]) if x.get('stored') else 0
        return [base(x, type='number', addr=addr, size=1 if enc == 'u8' else 2, min=x['min'], max=x['max'],
                     step=x.get('step') or 1, off=off, display=x.get('display') or {})]
    raise SystemExit(f'menu {m}: no rule for {enc!r}')


# character sets the map could not tell: the stock power-on message editor (descriptor 1) takes any ASCII; the
# digipeater aliases use OpenD74's editors (dmr/arm/menu.c: 18 = A-Z 0-9 - , and 19 = A-Z 0-9)
CS_FIX = {'903': 'text', '593': 'calls', '595': 'upper', '598': 'upper'}


# what the radio shows for a stored value outside the list / above the maximum (the getters' fallbacks; the byte
# itself is never rewritten): for choices the stored value it is shown as, for numbers the value
FALLBACK = {'312': 0, '590': 0, '592': 0, '594': 0, '597': 0, '596': 2, '910': 4, '591': 28, '530a': 5, '530b': 70}


def fallback(x, y):
    if y['id'] in FALLBACK:
        return FALLBACK[y['id']]
    if y['id'][:3] in ('912', '913'):
        return 9
    if y['type'] == 'choice':
        m = re.search(r'other stored values are shown as: (.+?) \(\d+ values\)', x['notes'])
        hit = [k for k, v in y['options'] if m and v == m[1]]
        return hit[0] if hit else None
    if y['type'] == 'number':
        d = x.get('editor_default')
        return d if isinstance(d, int) and y['min'] <= d <= y['max'] else None
    return None


def main():
    src = {str(x['menu']): x for x in json.load(open(SRC))}
    items = [y for x in sorted(src.values(), key=lambda x: x['menu']) for y in convert(x)]
    for y in items:
        f = fallback(src[str(y['menu'])], y)
        if f is not None:
            y['fallback'] = f
        y['note'] = y.get('note', '')
        if y['id'] in CS_FIX:
            y['cs'] = CS_FIX[y['id']]
    json.dump(items, open(OUT, 'w'), indent=0, ensure_ascii=False)
    print(f'{OUT}: {len(items)} settings')


if __name__ == '__main__':
    main()
