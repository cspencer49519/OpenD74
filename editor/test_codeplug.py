#!/usr/bin/env python3
"""Tests for editor/codeplug.py. No radio and no personal data: codeplugs are made here.
The mode rules are compared with the firmware's own C code (dmr/arm/ui.c), compiled for this computer."""
import json
import os
import random
import re
import struct
import subprocess
import tempfile
import threading
import urllib.error
import urllib.request

import codeplug as cp
import editor

HERE = os.path.dirname(os.path.abspath(__file__))


def blank():
    return bytearray(b'\xff' * cp.IMAGE_SIZE)


def put(img, n, name, freq, b9=0, b10=0, ur='CQCQCQ', offs=0, b11=8, b12=8, b13=0, b14=0, group=0, skip=0):
    img[cp.FLAGS + 4 * n:cp.FLAGS + 4 * n + 4] = bytes([2, skip, group, 0xFF])
    o = cp.RECORDS + n // 6 * 256 + n % 6 * 40
    img[o:o + 40] = struct.pack('<II', freq, offs) + bytes([0x50, b9, b10, b11, b12, b13, b14]) + \
        ur.encode().ljust(8, b'\0') + b'DIRECT\0\0' * 2 + b'\0'
    img[cp.NAMES + 16 * n:cp.NAMES + 16 * n + 16] = name.encode().ljust(16, b'\0')


def test_channels():
    img = blank()
    put(img, 0, 'CITY RPT CC7', 438725000, 0x10, 2, 'TG91', 5000000, group=3)
    put(img, 7, 'DMR CC16', 433000000, 0, 0)
    put(img, 999, 'TONES', 146520000, 0x68, 0x80, b11=0x14)
    put(img, 13, 'DCS', 146520000, 0, 0x20, b13=103)
    put(img, 14, 'ODD', 146520000, 0, 4, offs=147000000, skip=1)
    d = cp.decode(bytes(img)); c = {x['n']: x for x in d['channels']}
    assert sorted(c) == [0, 7, 13, 14, 999]
    assert (c[0]['mode'], c[0]['target'], c[0]['slot'], c[0]['cc'], c[0]['tx'], c[0]['group']) == ('DMR', '91', 2, 7, 433725000, 3)
    assert c[7]['mode'] == 'DMR' and c[7]['rxonly'] and c[7]['cc'] == 1 and len(c[7]['warn']) == 2
    assert c[999]['stock'] == 'NFM' and c[999]['tone'] == 'Tone 131.8'
    assert c[13]['tone'] == 'DCS 754' and c[14]['tx'] == 147000000 and c[14]['shift'] == 'split' and c[14]['skip']
    assert len(cp.TONES) == 42 and len(cp.DCS) == 104


def test_settings():
    img = blank(); s = cp.settings(img)
    assert (s['dmr_id'], s['dmr_cc'], s['nxdn_id'], s['p25_nac'], s['pager_ric'], s['hotspot']) == (0, 1, 0, 'Auto', 0, 'DMR Duplex')
    def w(a, v): img[a:a + 8] = struct.pack('<II', v, v ^ 0xFFFFFFFF)
    w(0x10E4, (7 ^ 1) << 24 | 1234); w(0x10F0, 1234567); w(0x10F8, 0x8293 << 16 | 4242)
    img[0x10EC:0x10F0] = struct.pack('<BBh', 0x80 | 25, 0xFF ^ (0x80 | 25), 327)
    s = cp.settings(img)
    assert (s['dmr_cc'], s['pager_ric'], s['dmr_id'], s['nxdn_id'], s['p25_nac']) == (7, 1234, 1234567, 4242, '293')
    assert (s['tx_trim'], s['hotspot']) == ('+200 Hz', 'DMR Simplex')


def test_bad_files():
    for b in (b'', b'\xff' * 100, bytes([1]) * cp.IMAGE_SIZE, os.urandom(cp.IMAGE_SIZE)):
        try:
            cp.decode(b)
        except ValueError:
            continue
        raise AssertionError('accepted a bad file')


def test_rules_match_firmware():
    src = open(os.path.join(HERE, '../dmr/arm/ui.c')).read()
    def cut(a, b): i = src.index(a); return src[i:src.index(b, i)]
    c = '''#include <stdio.h>
#include <string.h>
#include <stdint.h>
static char nm[17], urc[9];
#define UR_CALL(b) ((const volatile uint8_t *)urc)
static const volatile uint8_t *band_name(uint32_t b) { (void)b; return (const volatile uint8_t *)nm; }
''' + cut('static int name_has(', 'static const volatile uint8_t *band_name') + cut('static int name_word(', 'uint32_t cc_get(void);') + \
        'typedef struct { int kind, flco, slot; uint32_t dst, dst2; } urmode_t;\n' + cut('static void parse_ur(', 'static char *put_dec(') + '''
int main(void) { char l[64]; urmode_t m;
  while (fgets(l, sizeof l, stdin)) { l[strcspn(l, "\\n")] = 0; char *t = strchr(l, '|'); *t++ = 0;
    memset(urc, 0, 9); memset(nm, 0, 17); strncpy(urc, l, 8); strncpy(nm, t, 16); parse_ur(0, &m);
    printf("%d %d %d %u %d\\n", m.kind, m.flco, m.slot, m.dst, name_word(0, "CC", 15)); } return 0; }'''
    rnd = random.Random(74)
    cases = [(u, n) for u in ('CQCQCQ', '', 'T', 'P', 'U', 'TG', 'TG0', 'TG91', 'T91/1', 'TG91/3', 'PC9990', 'P2510', 'P2570000',
                              'PC2510', 'P25', 'U123', 'UA1', 'YSF', 'YSF99', 'YSF100', 'YSFX', 'NX', 'NX202', 'NX202/5', 'NX202/64',
                              'NXPC412', 'NX70000', 'NX5/', 'M17', 'M17ECHO', 'M17672E', '/91', 'TG91/', 'T9999999', 'PC', 'NX1/007')
             for n in ('', 'CC7', 'RPT CC12 TS1', 'ts1 cc0', 'CC16 CC3', 'CC7B', 'XCC7', 'A-CC03-TS01', 'CC1234', 'ABCDEFGHIJKLCC99',
                       'TS1', 'TS2', 'CC', 'CC CC5', 'ABCDEFGHIJKL CC9', 'ABCDEFGHIJKLM CC'[:16], 'TS001', 'CC015')]
    al = 'TGPCUNXYSFM17 290/5A'
    for _ in range(60000):
        cases.append((''.join(rnd.choice(al) for _ in range(rnd.randint(0, 8))).rstrip(),
                      ''.join(rnd.choice('CTSct 0123-A') for _ in range(rnd.randint(0, 16))).rstrip()))
    with tempfile.TemporaryDirectory() as t:
        open(t + '/r.c', 'w').write(c)
        subprocess.run(['cc', '-w', '-o', t + '/r', t + '/r.c'], check=True)
        out = subprocess.run([t + '/r'], input=''.join(f'{u}|{n}\n' for u, n in cases), capture_output=True, text=True, check=True).stdout
    kinds = ['D-STAR', 'DMR', 'YSF', 'NXDN', 'M17', 'P25']
    for (u, n), line in zip(cases, out.splitlines(), strict=True):
        kind, flco, slot, dst, cc = map(int, line.split()); p = cp.parse_ur(u, n); ctx = (u, n, line, p)
        assert p['mode'] == kinds[kind], ctx
        assert (cp.name_word(n, 'CC', 15) if cp.name_word(n, 'CC', 15) is not None else -1) == cc, ctx
        if kind in (1, 3, 5): assert int(p['target']) == dst and p['private'] == bool(flco), ctx
        if kind == 1: assert p['slot'] == slot and p['cc'] == (None if cc < 0 else cc), ctx
        if kind == 2: assert p['dgid'] == dst, ctx
        if kind == 3: assert p['ran'] == slot, ctx
    print(f'  {len(cases)} UR call / name pairs agree with the firmware')


def test_edit():
    img = bytes(blank()); F = dict(freq='438.725', shift='-', offset='5', group=3)
    def one(n=5, base=img, **k): d = cp.edit(base, n, {**F, **k}); return d, cp.channel(d, n)
    d, c = one(mode='DMR', name='PARROT', target='9990', private=True, slot=2, cc=1)
    assert (c['name'], c['ur'], c['slot'], c['cc'], c['tx'], c['group'], c['stock']) == ('PARROT CC1', 'PC9990', 2, 1, 433725000, 3, 'DV')
    assert cp.changed(img, d) == [5] and cp.blocks(img, d) == [0x10000, 0x4000, 0x2000]
    assert one(mode='DMR', name='A', target=91, slot=1)[1]['ur'] == 'TG91/1'
    c = one(mode='DMR', name='A', target=3100123, slot=1, cc=12)[1]; assert (c['name'], c['ur'], c['slot'], c['cc']) == ('A CC12 TS1', 'T3100123', 1, 12)
    c = one(mode='DMR', name='TS1 CC3 RPT', target=91, slot=2, cc=7)[1]; assert (c['name'], c['slot'], c['cc']) == ('CC7 RPT', 2, 7)
    assert one(mode='DMR', name='RPT CC3', target=91, cc='')[1]['name'] == 'RPT'
    assert one(mode='NXDN', name='N', target=202, ran=5)[1]['ur'] == 'NX202/5' and one(mode='P25', name='P', target=10)[1]['ur'] == 'P2510'
    assert one(mode='YSF', name='Y', dgid=12)[1]['dgid'] == 12 and one(mode='M17', name='M', target='echo')[1]['target'] == 'ECHO'
    for u in ('       U', 'REF001CL', '/N0CALL', 'CQCQCQ'): assert one(mode='D-STAR', name='D', ur=u)[1]['ur'] == u
    d, c = one(mode='D-STAR', name='D', ur='CQCQCQ', path='repeater', rpt1='n0call b', rpt2='N0CALL G')
    assert (c['stock'], c['rpt1'], c['rpt2'], c['warn']) == ('DR', 'N0CALL B', 'N0CALL G', []) and d[cp.RECORDS + 5 * 40 + 23:][:16] == b'N0CALL BN0CALL G'
    c = cp.channel(cp.edit(d, 5, {**F, 'mode': 'D-STAR', 'name': 'D', 'path': 'direct'}), 5); assert c['stock'] == 'DV' and 'hotspots ignore' in c['warn'][0]
    assert one(mode='D-STAR', name='D', path='repeater', rpt1='W1AW B', rpt2='W1AW G')[1]['rpt1'] == 'W1AW   B'
    for rpt in ('', 'DIRECT', 'N0CALL', 'B'):
        try: one(mode='D-STAR', name='D', path='repeater', rpt1=rpt, rpt2='N0CALL G'); raise AssertionError(rpt)
        except ValueError: pass
    d, c = one(mode='NFM', name='F', freq='146.52', shift='', tone='CTCSS 100.0'); assert c['tone'] == 'CTCSS 100.0' and c['stock'] == 'NFM' and c['tx'] == c['freq']
    c = one(mode='FM', name='DMR CC4 X', shift='')[1]; assert c['rxonly'] and c['mode'] == 'DMR' and c['cc'] == 4
    # an edit changes only what it says; saving a channel unchanged changes nothing
    e = cp.edit(d, 5, dict(name='F', mode='NFM', freq='146.520', shift='', tone='CTCSS 100.0', group=3)); assert e == d
    e = cp.edit(d, 5, None); assert cp.channel(e, 5) is None and cp.changed(d, e) == [5]
    for bad in (dict(mode='DMR', name='A', target=91, cc=16), dict(mode='DMR', name='A', target=0), dict(mode='DMR', name='A', target='x'),
                dict(mode='DMR', name='A', target=2512345, private=True), dict(mode='DMR', name='ABCDEFGHIJKLMNOP', target=91, cc=7),
                dict(mode='D-STAR', name='A', ur='TG91'), dict(mode='FM', name=''), dict(mode='FM', name='A', freq='999'),
                dict(mode='FM', name='A', freq='146.5203'), dict(mode='FM', name='\u00e9'), dict(mode='NXDN', name='A', target=65535, private=True, ran=63),
                dict(mode='FM', name='A', tone='Tone 1.0'), dict(mode='M17', name='A', target='TOOLONG'), dict(mode='X', name='A'), dict(mode='FM', name='A', offset='0')):
        try: one(**bad)
        except ValueError: continue
        raise AssertionError(bad)
    other = bytearray(img); other[0x1100] = 0
    try: cp.blocks(img, bytes(other)); raise AssertionError('settings change accepted')
    except ValueError: pass


def test_edit_random():
    """what goes in comes out, for thousands of random channels"""
    rnd = random.Random(9); img = bytes(blank()); n_ok = 0
    for _ in range(4000):
        mode = rnd.choice(('DMR', 'DMR', 'P25', 'NXDN', 'YSF', 'M17')); pr = rnd.random() < .4
        s = dict(mode=mode, name=rnd.choice(('RPT', 'CITY CC3', 'A TS1', 'HILL CC5 TS2', 'LONGER NAME')), freq='438.725', private=pr,
                 target=rnd.choice('AB12') if mode == 'M17' else rnd.randint(1, 10 ** rnd.randint(1, 4 if mode in ('P25', 'NXDN') else 7)),
                 slot=rnd.randint(1, 2), cc=rnd.choice((None, 0, 1, 9, 15)), ran=rnd.randint(0, 63), dgid=rnd.randint(0, 99), n=0)
        n = rnd.randrange(1000)
        try: c = cp.channel(cp.edit(img, n, s), n)
        except ValueError: continue
        n_ok += 1
        assert c['mode'] == mode and len(c['name']) <= 16
        if mode == 'DMR': assert (c['target'], c['private'], c['slot'], c['cc']) == (str(s['target']), pr, s['slot'], s['cc']), (s, c)
        if mode in ('P25', 'NXDN'): assert (c['target'], c['private']) == (str(s['target']), pr)
        if mode == 'NXDN': assert c['ran'] == s['ran']
        if mode == 'YSF': assert c['dgid'] == s['dgid']
    assert n_ok > 3000, n_ok


def test_server():
    st = editor.State(); srv = editor.make_server(0, st); threading.Thread(target=srv.serve_forever, daemon=True).start()
    def go(path, data=None, **h):
        rq = urllib.request.Request(f'http://127.0.0.1:{srv.server_port}{path}', data=data, headers={k.replace('_', '-'): v for k, v in h.items()})
        try:
            with urllib.request.urlopen(rq) as r: return r.status, r.read()
        except urllib.error.HTTPError as e: return e.code, e.read()
    ok = {'X_OpenD74': '1'}; img = blank(); put(img, 0, 'CITY RPT CC7', 438725000, 0x10, 2, 'TG91', 5000000)
    assert go('/')[0] == 200 and go('/api/file')[0] == 409 and go('/../codeplug.py')[0] == 404
    assert go('/api/state', Host='evil.example')[0] == go('/api/open', bytes(img))[0] == 403
    assert go('/api/open', bytes(img), Origin='http://evil.example', **ok)[0] == 403
    assert go('/api/open', b'abc', **ok)[0] == go('/api/read', b'{x', **ok)[0] == 400 and st.img is None
    assert go('/api/open', bytes(img), **ok)[0] == 200 and go('/api/file')[1] == bytes(img)
    assert json.loads(go('/api/state')[1])['channels'][0]['cc'] == 7 and b'CITY RPT CC7,438.725000,433.725000' in go('/api/csv')[1]
    srv.shutdown()


class FakeSerial:
    """a TH-D74 on the other end: text commands, then programming mode as the firmware does it"""
    def __init__(self, mem, fail=None):
        self.mem, self.out, self.mode, self.wait, self.log, self.fail, self.timeout = bytearray(mem), b'', 'cat', False, [], fail, 1
    def reset_input_buffer(self): self.out = b''
    def close(self): pass
    def write(self, b):
        if self.mode == 'cat':
            assert b == b'0M PROGRAM\r', b
            self.mode = 'prog'; self.out += b'0M\r'; return
        assert self.mode == 'prog'
        if b == b'\x06': assert self.wait; self.wait = False; self.out += b'\x06'; return
        if b == b'E': self.mode = 'restarted'; self.out += b'\x06'; self.log.append('E'); return
        assert not self.wait and b[4] == 0; a = int.from_bytes(b[1:4], 'big')
        if b[0] == 0x52 and len(b) == 5: self.out += b'W' + b[1:5] + bytes(self.mem[a:a + 256]); self.wait = True; self.log.append(('R', a))
        elif b[0] == 0x57 and len(b) == 261:
            n = sum(x[0] == 'W' for x in self.log); self.log.append(('W', a))
            if self.fail == n: self.out += b'\x15'; return
            self.mem[a:a + 256] = b[5:]; self.out += b'\x06'
        else: raise AssertionError(b[:8])
    def read(self, n): r, self.out = self.out[:n], self.out[n:]; return r
    def read_until(self, e): i = self.out.index(e) + 1; return self.read(i)


def test_write():
    base = bytearray(blank()); put(base, 3, 'OLD', 146520000); base = bytes(base)
    new = cp.edit(cp.edit(base, 3, None), 500, dict(mode='DMR', name='PARROT', target=9990, private=True, cc=1, freq='438.725', shift='-', offset='5'))
    def run(mem, **k):
        r = editor.Radio.__new__(editor.Radio); r.s = FakeSerial(mem, **k); err = ''
        try: editor.write_channels(r, base, new)
        except OSError as e: err = str(e)
        return r.s, err
    f, err = run(base); w = [x[1] for x in f.log if x[0] == 'W']
    assert not err and bytes(f.mem) == new and w == cp.blocks(base, new) and max(w[:-2]) >= 0x4000 and w[-1] < 0x3000 and f.log[-1] == 'E', f.log
    other = bytearray(base); other[cp.NAMES + 16 * 500] = 65; f, err = run(other)      # someone edited the radio meanwhile
    assert 'Nothing was written' in err and bytes(f.mem) == bytes(other) and not [x for x in f.log if x[0] == 'W'] and f.log[-1] == 'E'
    # ... and the edit can be put on top of what the radio holds now
    merged = cp.copy_channels(new, bytes(other), cp.changed(base, new)); assert cp.changed(bytes(other), merged) == [3, 500]
    r = editor.Radio.__new__(editor.Radio); r.s = FakeSerial(other); editor.write_channels(r, bytes(other), merged); assert bytes(r.s.mem) == merged
    f, err = run(base, fail=1); assert 'Some changes may be on the radio' in err and f.log[-1] == 'E'
    r = editor.Radio.__new__(editor.Radio); r.s = FakeSerial(base); p = editor.Programming(r)
    for a in (0, 0x1000, 0x1F00, 0x3000, 0xF000, 0x14000, 0x4FF00, 0x200000, 0x4001):
        try: p.write(a, bytes(256)); raise AssertionError(hex(a))
        except ValueError: pass
    assert not r.s.log


def test_commands():
    """the editor sends the radio only ID, ZR (read) and 0M PROGRAM, and in programming mode only R, W, E and ACK"""
    src = open(os.path.join(HERE, 'editor.py')).read()
    assert sorted(set(re.findall(r"cmd\(f?'([0-9A-Z]{2})", src))) == ['0M', 'ID', 'ZR']
    assert sorted(re.findall(r'self\.s\.write\((.{4})', src)) == ["b'E'", "b'R'", "b'W'", 'c.en', 'self']


if __name__ == '__main__':
    for k, f in list(globals().items()):
        if k.startswith('test_'):
            f(); print('ok', k)
