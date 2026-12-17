"""TH-D74 settings memory (320 KB, RAM mirror 0xC0C00000 on the radio) -> memory channels and OpenD74 settings.

Format checked against the radio's own ME command on 473 channels, and the tone fields with FO on a VFO (2026-12-17).
The mode rules are the firmware's (dmr/arm/ui.c parse_ur, name_word, rx_mode); editor/test_codeplug.py compares the two.
"""
import re
import struct

IMAGE_SIZE = 0x50000
CHANNELS = 1000                 # ordinary memories; above them: scan limits, priority, WX, call channels
FLAGS, RECORDS, NAMES, GROUP_NAMES = 0x2000, 0x4000, 0x10000, 0x10000 + 1152 * 16
GROUPS = 30

STEPS = ['5', '6.25', '8.33', '9', '10', '12.5', '15', '20', '25', '30', '50', '100']
MODES = ['FM', 'DV', 'AM', 'LSB', 'USB', 'CW', 'NFM', 'DR']
DIGITAL = ('DMR', 'YSF', 'NXDN', 'M17', 'P25')
TONES = [67.0, 69.3, 71.9, 74.4, 77.0, 79.7, 82.5, 85.4, 88.5, 91.5, 94.8, 97.4, 100.0, 103.5, 107.2, 110.9, 114.8,
         118.8, 123.0, 127.3, 131.8, 136.5, 141.3, 146.2, 151.4, 156.7, 162.2, 167.9, 173.8, 179.9, 186.2, 192.8,
         203.5, 206.5, 210.7, 218.1, 225.7, 229.1, 233.6, 241.8, 250.3, 254.1]
DCS = [int(c) for c in '''023 025 026 031 032 036 043 047 051 053 054 065 071 072 073 074 114 115 116 122 125 131 132
    134 143 145 152 155 156 162 165 172 174 205 212 223 225 226 243 244 245 246 251 252 255 261 263 265 266 271 274 306
    311 315 325 331 332 343 346 351 356 364 365 371 411 412 413 423 431 432 445 446 452 454 455 462 464 465 466 503 506
    516 523 526 532 546 565 606 612 624 627 631 632 654 662 664 703 712 723 731 732 734 743 754'''.split()]
CROSS = ['DCS/Off', 'Tone/DCS', 'DCS/CTCSS', 'Tone/CTCSS']


def text(b):
    """a fixed-length radio string: up to NUL or erased flash"""
    return re.split(rb'[\x00\xff]', b, maxsplit=1)[0].decode('latin1').rstrip()


def name_word(name, key, top):
    """the number of a word like CC7 / TS1 in a memory name; None = none (firmware: name_word)"""
    m = re.search(rf'(?<![0-9A-Za-z])(?i:{key})([0-9]{{1,3}})(?![0-9A-Za-z])', name)
    while m:
        if int(m[1]) <= top:
            return int(m[1])
        m = re.compile(rf'(?<![0-9A-Za-z])(?i:{key})([0-9]{{1,3}})(?![0-9A-Za-z])').search(name, m.end())
    return None


def parse_ur(ur, name=''):
    """what a DV / DR channel with this UR call is (firmware: parse_ur). mode 'D-STAR' = no target of ours"""
    dstar = {'mode': 'D-STAR'}
    if len(ur) > 3 and ur.startswith('M17'):
        return {'mode': 'M17', 'target': ur[3:8]}
    if len(ur) >= 2 and ur[0] == 'U':
        if re.fullmatch('[0-9]+', ur[1:]) and 1 <= int(ur[1:]) <= 16777215:
            return {'mode': 'P25', 'private': True, 'target': str(int(ur[1:]))}
        return dstar
    if len(ur) > 3 and ur.startswith('P25'):
        if re.fullmatch('[0-9]+', ur[3:]) and int(ur[3:]) <= 65535:
            return {'mode': 'P25', 'private': False, 'target': str(int(ur[3:]))}
        return dstar
    if ur.startswith('YSF'):
        if re.fullmatch('[0-9]*', ur[3:]) and int(ur[3:] or 0) < 100:
            return {'mode': 'YSF', 'dgid': int(ur[3:] or 0)}
        return dstar
    if len(ur) >= 3 and ur.startswith('NX'):
        m = re.fullmatch('NX(PC)?([0-9]+)(?:/([0-9]+))?', ur)
        if m and 1 <= int(m[2]) <= 65535 and int(m[3] or 1) <= 63:
            return {'mode': 'NXDN', 'private': bool(m[1]), 'target': str(int(m[2])), 'ran': int(m[3] or 1)}
        return dstar
    m = re.fullmatch('(TG?|PC?)([0-9]+)(?:/([12]))?', ur)
    if m and 1 <= int(m[2]) <= 16777215:
        slot = int(m[3]) if m[3] else 1 if name_word(name, 'TS', 2) == 1 else 2
        return {'mode': 'DMR', 'private': ur[0] == 'P', 'target': str(int(m[2])), 'slot': slot,
                'cc': name_word(name, 'CC', 15)}
    return dstar


def channel(img, n):
    f = img[FLAGS + 4 * n:FLAGS + 4 * n + 4]
    if f[0] == 0xFF:
        return None
    o = RECORDS + n // 6 * 256 + n % 6 * 40
    r = img[o:o + 40]
    freq, offs = struct.unpack('<II', r[:8])
    name, ur = text(img[NAMES + 16 * n:NAMES + 16 * n + 16]), text(r[15:23])
    stock = MODES[r[9] >> 4 & 7]
    t, shift = r[10], r[10] & 3
    split = bool(t & 4)
    c = {'n': n, 'name': name, 'freq': freq, 'stock': stock, 'step': STEPS[r[8] >> 4] if r[8] >> 4 < 12 else '?',
         'shift': 'split' if split else ('', '+', '-', '?')[shift], 'offset': offs if split or shift else 0,
         'tx': offs if split else freq + offs if shift == 1 else freq - offs if shift == 2 else freq,
         'ur': '', 'group': f[2] if f[2] < GROUPS else None, 'skip': bool(f[1] & 1), 'tone': '', 'warn': []}
    if t & 0x80 and r[11] < len(TONES):
        c['tone'] = f'Tone {TONES[r[11]]}'
    elif t & 0x40 and r[12] < len(TONES):
        c['tone'] = f'CTCSS {TONES[r[12]]}'
    elif t & 0x20 and r[13] < len(DCS):
        c['tone'] = f'DCS {DCS[r[13]]:03d}'
    elif t & 0x10:
        c['tone'] = f'Cross {CROSS[r[14] >> 4 & 3]}'
    if stock in ('DV', 'DR'):
        c.update(parse_ur(ur, name), ur=ur, rpt1=text(r[23:31]), rpt2=text(r[31:39]), rxonly=False)
    else:
        own = next((d for d in DIGITAL if name.upper().startswith(d)), None)    # receive only, by the memory's name
        c.update(mode=own or stock, rxonly=bool(own))
        if own == 'DMR':
            c['cc'] = name_word(name, 'CC', 15)
    c['warn'] = warnings(c)
    return c


def warnings(c):
    w = []
    if c['mode'] == 'DMR':
        bad = re.search(r'(?<![0-9A-Za-z])CC([0-9]+)(?![0-9A-Za-z])', c['name'], re.I)
        if bad and c.get('cc') is None:
            w.append(f'Color code {bad[1]} in the name is not 0 to 15, so the radio ignores it.')
    if c['stock'] in ('DV', 'DR') and c['mode'] == 'D-STAR':
        own = next((d for d in DIGITAL if c['name'].upper().startswith(d)), None)
        if own:
            w.append(f'Named {own}, but its UR call is not a {own} target: this channel is D-STAR.')
        elif re.match(r'(TG?[0-9]|PC?[0-9]|P25[0-9]|NX(PC)?[0-9]|YSF[0-9])', c['ur']):
            w.append(f'UR call {c["ur"]} looks like one of our modes but is not valid: this channel is D-STAR.')
    if c['mode'] == 'D-STAR' and c['stock'] == 'DV' and c['shift']:
        w.append('Direct call with a transmit shift: repeaters and duplex hotspots ignore it. '
                 'Set it to go through a repeater or hotspot.')
    if c['rxonly']:
        w.append(f'Receive only: to transmit {c["mode"]}, set the channel to DV with a {c["mode"]} UR call.')
    return w


def pair(img, addr):
    """a setting stored as {value, ~value}; None = never set"""
    v, n = struct.unpack('<II', img[addr:addr + 8])
    return v if v == n ^ 0xFFFFFFFF else None


def settings(img):
    ric, ids, nx = pair(img, 0x10E4) or 0, pair(img, 0x10F0) or 0, pair(img, 0x10F8) or 0
    sel, nsel, learned = struct.unpack('<BBh', img[0x10EC:0x10F0])
    if sel ^ nsel != 0xFF or sel & 63 >= 42:
        sel, learned = 0, 0x7FFF
    trim = sel & 63
    nac = nx >> 16
    my = img[0x2B0] if img[0x2B0] < 6 else 0
    return {
        'my_call': text(img[0x2B1 + 12 * my:0x2B9 + 12 * my]),
        'dmr_id': ids if 1 <= ids <= 16777215 else 0,
        'dmr_cc': (ric >> 24 & 15) ^ 1,
        'nxdn_id': nx & 0xFFFF,
        'p25_nac': f'{nac & 0xFFF:03X}' if nac & 0x8000 else 'Auto' + (f' (heard {nac & 0xFFF:03X})' if nac & 0xFFF else ''),
        'pager_ric': ric & 0x1FFFFF,
        'tx_trim': f'{-1000 + (trim - 1) * 50:+d} Hz' if trim else
                   'Auto' + (f' (learned {learned:+d} Hz)' if abs(learned) <= 2000 else ''),
        'hotspot': ['DMR Duplex', 'MMDVM Terminal', 'DMR Simplex', 'MMDVM Hotspot'][sel >> 6],
    }


def decode(img):
    if len(img) != IMAGE_SIZE:
        raise ValueError(f'This file is {len(img):,} bytes. An OpenD74 codeplug is {IMAGE_SIZE:,} bytes.')
    ch = [c for c in (channel(img, n) for n in range(CHANNELS)) if c]
    if sum(not 100_000 <= c['freq'] <= 524_000_000 or c['freq'] % 10 > 0 for c in ch) > len(ch) / 20:
        raise ValueError('This file does not look like a TH-D74 codeplug.')
    s = settings(img)
    for c in ch:
        if c['mode'] == 'DMR':
            c['cc_from'] = 'menu 992' if c['cc'] is None else 'name'
            c['cc'] = s['dmr_cc'] if c['cc'] is None else c['cc']
    return {'channels': ch, 'settings': s,
            'groups': [text(img[GROUP_NAMES + 16 * g:GROUP_NAMES + 16 * g + 16]) or f'Group {g}' for g in range(GROUPS)]}


# ---------------------------------------------------------------- editing

WORD = r'(?<![0-9A-Za-z])(?i:%s)[0-9]{1,3}(?![0-9A-Za-z])'


def set_word(name, key, value):
    """the memory name with its CC / TS word set to value (None: removed); keeps its place in the name"""
    new = '' if value is None else f'{key}{value}'
    if new and re.search(WORD % key, name):
        first = re.sub(WORD % key, '\0', name, count=1)
        out = re.sub(WORD % key, '', first).replace('\0', new)
    else:
        out = re.sub(WORD % key, '', name) + (' ' + new if new else '')
    return re.sub(' {2,}', ' ', out).strip()


def number(v, what, low, high):
    try:
        n = int(str(v).strip())
    except ValueError:
        raise ValueError(f'{what} must be a number from {low} to {high}.') from None
    if not low <= n <= high:
        raise ValueError(f'{what} must be from {low} to {high}.')
    return n


def make_ur(s, name):
    """(UR call, memory name) for one of our modes"""
    mode, private = s['mode'], bool(s.get('private'))
    if mode == 'DMR':
        dst = number(s.get('target'), 'DMR ID' if private else 'Talkgroup', 1, 16777215)
        slot = number(s.get('slot', 2), 'Timeslot', 1, 2)
        cc = s.get('cc')
        name = set_word(name, 'CC', None if cc in (None, '') else number(cc, 'Color code', 0, 15))
        tail = '/1' if slot == 1 else ''
        forms = [p + str(dst) for p in (('PC', 'P') if private else ('TG', 'T'))]
        want = {'mode': 'DMR', 'private': private, 'target': str(dst), 'slot': slot}
        tries = [(f + tail, set_word(name, 'TS', None)) for f in forms]
        if slot == 1:                             # no room in the UR call: the timeslot goes into the name
            tries += [(f, set_word(name, 'TS', 1)) for f in forms]
        for ur, nm in tries:
            if len(ur) <= 8 and all(parse_ur(ur, nm).get(k) == v for k, v in want.items()):
                return ur, nm
        raise ValueError(f'{"Private call to" if private else "Talkgroup"} {dst} does not fit in the radio\'s 8-character UR call.')
    if mode == 'P25':
        dst = number(s.get('target'), 'Unit ID' if private else 'Talkgroup', 1 if private else 0, 16777215 if private else 65535)
        return ('U' if private else 'P25') + str(dst), name
    if mode == 'NXDN':
        dst = number(s.get('target'), 'Unit ID' if private else 'Talkgroup', 1, 65535)
        ran = number(s.get('ran', 1), 'RAN', 0, 63)
        return ('NXPC' if private else 'NX') + str(dst) + (f'/{ran}' if ran != 1 else ''), name
    if mode == 'YSF':
        return 'YSF' + (str(number(s['dgid'], 'DG-ID', 0, 99)) if s.get('dgid') not in (None, '', 0, '0') else ''), name
    if mode == 'M17':
        t = str(s.get('target') or '').strip().upper()
        if not re.fullmatch('[A-Z0-9]{1,5}', t):
            raise ValueError('An M17 destination is 1 to 5 letters and digits, such as ECHO, ALL or 672E.')
        return 'M17' + t, name
    raise ValueError(f'Unknown mode {mode}.')


def rpt_call(v, what):
    """a repeater callsign with its module letter as the 8th character"""
    m = re.fullmatch(r'([A-Z0-9/]{3,6}) +([A-Z])|([A-Z0-9/]{7})([A-Z])', str(v).upper().strip())
    call, module = (m[1] or m[3], m[2] or m[4]) if m else ('', '')
    if not re.search('[0-9]', call):
        raise ValueError(f'{what} must be a callsign and a module letter, such as N0CALL B.')
    return call.ljust(7) + module


def band_flag(freq):
    """'in use' byte of the channel flags: the radio's band number (firmware table 0xC0027E54)"""
    for top, v in ((1_710_000, 3), (29_700_000, 4), (76_000_000, 5), (108_000_000, 6), (136_000_000, 7), (174_000_000, 0),
                   (216_000_000, 9), (410_000_000, 1), (470_000_000, 2)):
        if freq < top:
            return v
    return 12


def mhz(v, what):
    m = re.fullmatch(r'\s*([0-9]{1,3})(?:\.([0-9]{1,6}))?\s*', str(v))
    if not m:
        raise ValueError(f'{what} must be in MHz, such as 438.725.')
    return int(m[1]) * 1_000_000 + int((m[2] or '').ljust(6, '0'))


def channel_bytes(img, n, s):
    """(flags, record, name) for channel n from the form s. Fields the form does not change keep their bytes."""
    old = channel(img, n)
    o = RECORDS + n // 6 * 256 + n % 6 * 40
    mode = s.get('mode')
    stock = 'DV' if mode in DIGITAL or mode == 'D-STAR' else mode
    if stock not in MODES:
        raise ValueError('Choose a mode.')
    name = str(s.get('name') or '').strip()
    if not re.fullmatch('[ -~]*', name):
        raise ValueError('The name can use only plain letters, digits and punctuation.')
    if not name and not (old and not old['name']):
        raise ValueError('Give the channel a name.')
    if old:
        f, r = bytearray(img[FLAGS + 4 * n:FLAGS + 4 * n + 4]), bytearray(img[o:o + 40])
    else:
        f, r = bytearray([0, 0, 0, 0xFF]), bytearray(struct.pack('<II', 0, 0) + bytes([0, 0x01, 0, 8, 8, 0, 0x0C]) +
                                                     b'CQCQCQ\0\0DIRECT\0\0DIRECT\0\0\0')
    rpts = None
    # mode, UR call
    if mode in DIGITAL:
        ur, name = make_ur(s, name)
    elif mode == 'D-STAR':
        ur = str(s.get('ur') or 'CQCQCQ').upper().rstrip()   # leading spaces count: '       U' = unlink
        if not re.fullmatch('[A-Z0-9/ ]{1,8}', ur) or not ur.strip():
            raise ValueError('A UR call is 1 to 8 letters, digits, spaces or /.')
        if parse_ur(ur, name)['mode'] != 'D-STAR':
            raise ValueError(f'UR call {ur} would make this a {parse_ur(ur, name)["mode"]} channel. Choose that mode instead.')
        # through a repeater or (duplex) hotspot the channel must be DR with RPT1 / RPT2: only then does the radio set the
        # header's repeater flag, and they ignore a call without it. DV is direct, radio to radio.
        path = s.get('path') or ('repeater' if old and old['stock'] == 'DR' else 'direct')
        if path == 'repeater':
            stock = 'DR'
            rpts = [rpt_call(s.get(k) or (old or {}).get(k) or '', w) for k, w in (('rpt1', 'RPT1'), ('rpt2', 'RPT2'))]
        elif path != 'direct':
            raise ValueError('Choose how the call goes out.')
    else:
        ur = None
    if ur is not None and len(ur) > 8:
        raise ValueError(f'This call needs the UR call {ur}, which is longer than the radio\'s 8 characters.')
    if len(name) > 16:
        raise ValueError(f'The name becomes "{name}", which is {len(name)} characters. Shorten it to fit 16.')
    if ur is not None and (not old or ur != old['ur']):
        r[15:23] = ur.encode().ljust(8, b'\0')
    for k, a in (('rpt1', 23), ('rpt2', 31)) if rpts else ():
        v = rpts[k == 'rpt2']
        if not old or v != old.get(k):
            r[a:a + 8] = v.encode()
    if not old or stock != old['stock']:
        digital = stock in ('DV', 'DR')
        r[9] = r[9] & 0x07 | MODES.index(stock) << 4 | (0x08 if stock == 'NFM' else 0)
        if not old or digital != (old['stock'] in ('DV', 'DR')):
            r[14] = r[14] & 0xF0 | (0x08 if digital else 0x0C)
            if digital:
                r[10] &= 0x0F                     # no tones on a digital channel
    # frequency, step, shift
    freq = mhz(s.get('freq'), 'The receive frequency')
    if not 100_000 <= freq < 524_000_000:
        raise ValueError('The receive frequency must be from 0.1 to 524 MHz.')
    if not old or freq != old['freq']:
        if freq % 5000 and freq % 6250:
            raise ValueError('The receive frequency must be on a 5 or 6.25 kHz step.')
        step = STEPS[r[8] >> 4] if r[8] >> 4 < 12 else '?'
        if not old or step in ('?', '8.33', '9') or freq % int(float(step) * 1000):
            r[8] = r[8] & 0x0F | (0x00 if freq % 5000 == 0 else 0x10)
        r[0:4] = struct.pack('<I', freq)
        f[0] = band_flag(freq)
    shift = s.get('shift') or ''
    if shift not in ('', '+', '-', 'split') or shift == 'split' and not (old and old['shift'] == 'split'):
        raise ValueError('Choose a shift.')
    if shift != 'split':
        offs = mhz(s.get('offset') or 0, 'The offset') if shift else 0
        if shift and not 0 < offs < 30_000_000:
            raise ValueError('The offset must be above 0 and below 30 MHz.')
        if not old or (shift, offs) != (old['shift'], old['offset']):
            r[10] = r[10] & 0xF8 | ('', '+', '-').index(shift)
            r[4:8] = struct.pack('<I', offs)
    # tone
    tone = s.get('tone') or ''
    if stock in ('DV', 'DR'):
        tone = ''
    if tone != (old['tone'] if old else ''):
        kind, _, val = tone.partition(' ')
        r[10] &= 0x0F
        try:
            if kind == 'Tone':
                r[10] |= 0x80; r[11] = TONES.index(float(val))
            elif kind == 'CTCSS':
                r[10] |= 0x40; r[12] = TONES.index(float(val))
            elif kind == 'DCS':
                r[10] |= 0x20; r[13] = DCS.index(int(val))
            elif kind:
                raise ValueError
        except ValueError:
            raise ValueError(f'{tone} is not a tone this radio has.') from None
    # group, scan skip
    g = s.get('group')
    if g not in (None, ''):
        f[2] = number(g, 'Group', 0, GROUPS - 1)
    f[1] = f[1] & 0xFE | bool(s.get('skip'))
    return bytes(f), bytes(r), name.encode().ljust(16, b'\0')


def edit(img, n, s):
    """a copy of the codeplug with channel n set from the form s, or deleted (s None)"""
    n = number(n, 'Channel', 0, CHANNELS - 1)
    out, o = bytearray(img), RECORDS + n // 6 * 256 + n % 6 * 40
    if s is None:
        out[FLAGS + 4 * n:FLAGS + 4 * n + 2] = b'\xff\0'
        out[o:o + 40] = b'\xff' * 40
        out[NAMES + 16 * n:NAMES + 16 * n + 16] = bytes(16)
        return bytes(out)
    f, r, name = channel_bytes(img, n, s)
    out[FLAGS + 4 * n:FLAGS + 4 * n + 4], out[o:o + 40], out[NAMES + 16 * n:NAMES + 16 * n + 16] = f, r, name
    c = channel(out, n)                           # what the radio will make of it
    # (an FM channel named DMR..., YSF... receives that mode: c['mode'] is then that one)
    if (c['stock'] if c['rxonly'] else c['mode']) != s['mode'] or c['freq'] != mhz(s['freq'], 'The receive frequency'):
        raise ValueError(f'The radio would treat this as {c["mode"]}, not {s["mode"]}.')
    if s['mode'] == 'DMR' and c['cc'] != (None if s.get('cc') in (None, '') else int(s['cc'])):
        raise ValueError('The name has another word that looks like a color code. Remove it from the name.')
    return bytes(out)


def parts(n):
    """(address, length) of channel n's flags, record and name"""
    return (FLAGS + 4 * n, 4), (RECORDS + n // 6 * 256 + n % 6 * 40, 40), (NAMES + 16 * n, 16)


def changed(a, b):
    """channels that differ between two codeplugs"""
    return [n for n in range(CHANNELS) if any(a[p:p + k] != b[p:p + k] for p, k in parts(n))]


def copy_channels(src, dst, numbers):
    """dst with those channels taken from src"""
    out = bytearray(dst)
    for n in numbers:
        for p, k in parts(n):
            out[p:p + k] = src[p:p + k]
    return bytes(out)


def blocks(a, b):
    """256-byte blocks to write, in a safe order: names and records first, the in-use flags last"""
    allowed = [range(NAMES, NAMES + 16 * CHANNELS), range(RECORDS, RECORDS + (CHANNELS + 5) // 6 * 256),
               range(FLAGS, FLAGS + 4 * CHANNELS)]
    out = [p for r in allowed for p in range(r.start, r.stop, 256) if a[p:p + 256] != b[p:p + 256]]
    rest = [p for p in range(0, IMAGE_SIZE, 256) if a[p:p + 256] != b[p:p + 256] and p not in out]
    if rest or changed(a, b) == [] and out:
        raise ValueError('This codeplug has changes outside the memory channels, which the editor does not write.')
    return out
