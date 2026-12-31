#!/usr/bin/env python3
"""Bitmap fonts and icons for the OpenD74 main screen (dmr/arm/skin.c).

  mkfont.py FONTDIR OUT.c

FONTDIR holds the Inter OTF files (fonts/inter: Inter-*.otf, InterDisplay-*.otf, SIL Open Font License 1.1).
Each glyph of printable ASCII (0x20..0x7E, plus the middle dot 0xB7) is rendered with FreeType (Pillow) at its pixel size and stored as 4-bit
coverage, two pixels per byte (high nibble first), rows packed without padding. Digits use the tabular figures
(feature tnum) so that numbers do not jump when they change. Icons are drawn at 4x and reduced to 4-bit coverage.

Output (C, no Kenwood data): sk_glyph_t tables, sk_font_t descriptors font_<name>, icon_<name>.
"""
import sys
from PIL import Image, ImageDraw, ImageFont

FONTS = [  # name, file, pixel size
    ('big',  'InterDisplay-SemiBold', 38),
    ('call', 'InterDisplay-SemiBold', 28),
    ('mid',  'InterDisplay-SemiBold', 17),
    ('m13',  'Inter-Medium', 13),
    ('s13',  'Inter-SemiBold', 13),
    ('m12',  'Inter-Medium', 12),
    ('s11',  'Inter-SemiBold', 11),
    ('m11',  'Inter-Medium', 11),
    ('s10',  'Inter-SemiBold', 10),
]
FIRST, LAST = 0x20, 0xB7
EXTRA = {0xB0, 0xB1, 0xB7}  # degree, plus-minus (stock texts are Latin-1), middle dot


def q4(v):
    return (v * 15 + 127) // 255


def pack(px):
    out = bytearray()
    for i in range(0, len(px), 2):
        a = px[i]
        b = px[i + 1] if i + 1 < len(px) else 0
        out.append((a << 4) | b)
    return bytes(out)


def glyph(font, ch):
    adv = font.getlength(ch, features=['tnum'])
    asc, desc = font.getmetrics()
    W = int(adv) + 3 * font.size
    img = Image.new('L', (W, 3 * font.size), 0)
    d = ImageDraw.Draw(img)
    ox, base = font.size, 2 * font.size
    d.text((ox, base), ch, font=font, fill=255, anchor='ls', features=['tnum'])
    bb = img.getbbox()
    if not bb:
        return dict(w=0, h=0, x=0, y=0, adv=round(adv), bits=b'')
    x0, y0, x1, y1 = bb
    px = [q4(img.getpixel((x, y))) for y in range(y0, y1) for x in range(x0, x1)]
    return dict(w=x1 - x0, h=y1 - y0, x=x0 - ox, y=y0 - base, adv=round(adv), bits=pack(px))


def icon(draw_fn, w, h):
    S = 4
    img = Image.new('L', (w * S, h * S), 0)
    draw_fn(ImageDraw.Draw(img), S)
    img = img.resize((w, h), Image.LANCZOS)
    px = [q4(v) for v in img.tobytes()]
    return dict(w=w, h=h, bits=pack(px))


def gps(d, S):
    d.ellipse((0.5 * S, 0.5 * S, 11.5 * S, 11.5 * S), fill=255)
    d.polygon([(1.6 * S, 8.5 * S), (10.4 * S, 8.5 * S), (6 * S, 14 * S)], fill=255)
    d.ellipse((3.8 * S, 3.3 * S, 8.2 * S, 7.7 * S), fill=0)


def bt(d, S):
    pts = [(1.5, 4.5), (7.5, 9.5), (4.5, 12.5), (4.5, 0.5), (7.5, 3.5), (1.5, 8.5)]
    d.line([(x * S, y * S) for x, y in pts], fill=255, width=int(1.7 * S), joint='curve')


def sd(d, S):
    d.polygon([(3 * S, 0), (12 * S, 0), (12 * S, 13 * S), (0, 13 * S), (0, 3 * S)], fill=255)
    for k in range(3):
        x = (4.5 + 2.5 * k) * S
        d.rectangle((x, 1.2 * S, x + 1.1 * S, 4 * S), fill=0)


def lock(d, S):
    d.rounded_rectangle((0.5 * S, 5.5 * S, 10.5 * S, 13 * S), radius=1.5 * S, fill=255)
    d.arc((2.4 * S, 0.6 * S, 8.6 * S, 9 * S), 180, 360, fill=255, width=int(1.6 * S))
    d.line((2.4 * S + 0.8 * S, 4.8 * S, 2.4 * S + 0.8 * S, 6 * S), fill=255, width=int(1.6 * S))
    d.line((8.6 * S - 0.8 * S, 4.8 * S, 8.6 * S - 0.8 * S, 6 * S), fill=255, width=int(1.6 * S))


def mail(d, S):
    d.rounded_rectangle((0.5 * S, 2 * S, 13.5 * S, 12 * S), radius=1.5 * S, fill=255)
    d.line([(1.5 * S, 3.2 * S), (7 * S, 7.6 * S), (12.5 * S, 3.2 * S)], fill=0, width=int(1.4 * S))


def check(d, S):
    d.line([(1.2 * S, 5.4 * S), (4.4 * S, 8.6 * S), (10.8 * S, 1.4 * S)], fill=255, width=int(1.8 * S), joint='curve')


def more(d, S):                        # chevron
    d.line([(1.2 * S, 1 * S), (5.2 * S, 5 * S), (1.2 * S, 9 * S)], fill=255, width=int(1.6 * S), joint='curve')


# menu group icons, 20x20, drawn white (the tile gives the colour)
def g_txrx(d, S):                      # antenna with waves
    d.line((10 * S, 7 * S, 10 * S, 19 * S), fill=255, width=int(2 * S))
    d.ellipse((7.6 * S, 4.6 * S, 12.4 * S, 9.4 * S), fill=255)
    for r, w in ((5, 1.7), (8.5, 1.7)):
        d.arc(((10 - r) * S, (7 - r) * S, (10 + r) * S, (7 + r) * S), 140, 220, fill=255, width=int(w * S))
        d.arc(((10 - r) * S, (7 - r) * S, (10 + r) * S, (7 + r) * S), -40, 40, fill=255, width=int(w * S))


def g_mem(d, S):                       # list
    for k in range(3):
        y = (4 + 6 * k) * S
        d.ellipse((1 * S, y - 1.4 * S, 3.8 * S, y + 1.4 * S), fill=255)
        d.rounded_rectangle((6 * S, y - 1.1 * S, 19 * S, y + 1.1 * S), radius=1.1 * S, fill=255)


def g_audio(d, S):                     # two beamed notes
    d.polygon([(6 * S, 4 * S), (18 * S, 1 * S), (18 * S, 4.4 * S), (6 * S, 7.4 * S)], fill=255)
    d.line((7 * S, 5 * S, 7 * S, 15 * S), fill=255, width=int(2 * S))
    d.line((17 * S, 2 * S, 17 * S, 12.5 * S), fill=255, width=int(2 * S))
    d.ellipse((1.6 * S, 12.6 * S, 8 * S, 17.8 * S), fill=255)
    d.ellipse((11.6 * S, 10 * S, 18 * S, 15.2 * S), fill=255)


def g_gps(d, S):                       # pin
    d.ellipse((3 * S, 0.5 * S, 17 * S, 14.5 * S), fill=255)
    d.polygon([(4.2 * S, 10.6 * S), (15.8 * S, 10.6 * S), (10 * S, 19.5 * S)], fill=255)
    d.ellipse((7 * S, 4.5 * S, 13 * S, 10.5 * S), fill=0)


def g_aprs(d, S):                      # folded map
    d.polygon([(1 * S, 4 * S), (7 * S, 2 * S), (13 * S, 4 * S), (19 * S, 2 * S), (19 * S, 16 * S), (13 * S, 18 * S),
               (7 * S, 16 * S), (1 * S, 18 * S)], fill=255)
    d.line((7 * S, 3 * S, 7 * S, 16 * S), fill=0, width=int(1.2 * S))
    d.line((13 * S, 4 * S, 13 * S, 17 * S), fill=0, width=int(1.2 * S))


def g_dig(d, S):                       # square wave
    pts = [(1, 14), (5, 14), (5, 5), (10, 5), (10, 14), (15, 14), (15, 5), (19, 5)]
    d.line([(x * S, y * S) for x, y in pts], fill=255, width=int(2.2 * S), joint='curve')


def g_fm(d, S):                        # radio
    d.line((5 * S, 5.5 * S, 15 * S, 1 * S), fill=255, width=int(1.6 * S))
    d.rounded_rectangle((1 * S, 5 * S, 19 * S, 18 * S), radius=2.5 * S, fill=255)
    d.ellipse((3.4 * S, 8 * S, 10.4 * S, 15 * S), fill=0)
    d.ellipse((5.4 * S, 10 * S, 8.4 * S, 13 * S), fill=255)
    for k in range(3):
        d.rounded_rectangle((12.4 * S, (8.4 + 2.4 * k) * S, 17 * S, (9.6 + 2.4 * k) * S), radius=0.6 * S, fill=0)


def g_sd(d, S):
    d.polygon([(6 * S, 1 * S), (17 * S, 1 * S), (17 * S, 19 * S), (3 * S, 19 * S), (3 * S, 4 * S)], fill=255)
    for k in range(3):
        x = (7.6 + 3 * k) * S
        d.rounded_rectangle((x, 2.8 * S, x + 1.6 * S, 7 * S), radius=0.5 * S, fill=0)


def g_cfg(d, S):                       # gear
    import math
    cx = cy = 10 * S
    pts = []
    for k in range(16):
        a = math.pi * 2 * (k - 0.5) / 16
        r = (9.6 if k % 2 == 0 else 7.0) * S
        a2 = a + math.pi * 2 / 16
        pts += [(cx + r * math.cos(a), cy + r * math.sin(a)), (cx + r * math.cos(a2), cy + r * math.sin(a2))]
    d.polygon(pts, fill=255)
    d.ellipse((cx - 3.4 * S, cy - 3.4 * S, cx + 3.4 * S, cy + 3.4 * S), fill=0)


# Digital Function Menu icons, 20x20
def d_dest(d, S):                      # person
    d.ellipse((6 * S, 1 * S, 14 * S, 9 * S), fill=255)
    d.pieslice((2 * S, 10.5 * S, 18 * S, 26 * S), 180, 360, fill=255)


def d_route(d, S):                     # two waypoints and a path
    d.line([(4 * S, 16 * S), (4 * S, 10 * S), (16 * S, 10 * S), (16 * S, 4 * S)], fill=255, width=int(2 * S), joint='curve')
    d.ellipse((1 * S, 13.5 * S, 7 * S, 19.5 * S), fill=255)
    d.polygon([(12 * S, 5 * S), (16 * S, 0.5 * S), (20 * S, 5 * S)], fill=255)


def d_rpt(d, S):                       # info
    d.ellipse((1 * S, 1 * S, 19 * S, 19 * S), fill=255)
    d.ellipse((8.6 * S, 4 * S, 11.4 * S, 6.8 * S), fill=0)
    d.rounded_rectangle((8.7 * S, 8.4 * S, 11.3 * S, 15.6 * S), radius=1 * S, fill=0)


def d_cs(d, S):                        # ID card
    d.rounded_rectangle((0.5 * S, 3.5 * S, 19.5 * S, 16.5 * S), radius=2.5 * S, fill=255)
    d.ellipse((3 * S, 6.5 * S, 8 * S, 11.5 * S), fill=0)
    d.rounded_rectangle((3 * S, 12 * S, 8 * S, 14 * S), radius=1 * S, fill=0)
    for y in (7, 10.5):
        d.rounded_rectangle((10 * S, y * S, 17 * S, (y + 1.6) * S), radius=0.8 * S, fill=0)


def d_dvdr(d, S):                      # swap
    d.line((3 * S, 6 * S, 15 * S, 6 * S), fill=255, width=int(2 * S))
    d.polygon([(14 * S, 2 * S), (19 * S, 6 * S), (14 * S, 10 * S)], fill=255)
    d.line((5 * S, 14 * S, 17 * S, 14 * S), fill=255, width=int(2 * S))
    d.polygon([(6 * S, 10 * S), (1 * S, 14 * S), (6 * S, 18 * S)], fill=255)


def d_data(d, S):                      # bits
    for k, h in enumerate((7, 12, 17)):
        x = 2 + 6 * k
        d.rounded_rectangle((x * S, (19 - h) * S, (x + 4) * S, 19 * S), radius=1 * S, fill=255)


def d_hist(d, S):                      # clock
    d.ellipse((1 * S, 1 * S, 19 * S, 19 * S), fill=255)
    d.ellipse((3 * S, 3 * S, 17 * S, 17 * S), fill=0)
    d.line([(10 * S, 5 * S), (10 * S, 10 * S), (14 * S, 12.5 * S)], fill=255, width=int(2 * S), joint='curve')


def d_scan(d, S):                      # sweep
    for r in (3, 6.5, 10):
        d.arc(((10 - r) * S, (18 - r) * S, (10 + r) * S, (18 + r) * S), 200, 340, fill=255, width=int(1.8 * S))
    d.ellipse((8 * S, 16 * S, 12 * S, 20 * S), fill=255)


def d_reply(d, S):                     # reply: a U-turn arrow pointing left
    w = int(2.4 * S)
    d.polygon([(1 * S, 6 * S), (7 * S, 1 * S), (7 * S, 11 * S)], fill=255)
    d.line((6 * S, 6 * S, 12 * S, 6 * S), fill=255, width=w)
    d.arc((6 * S, 6 * S - w / 2, 19 * S, 18.5 * S), 270, 360, fill=255, width=w)
    d.arc((6 * S, 6 * S - w / 2, 19 * S, 18.5 * S), 0, 90, fill=255, width=w)
    d.line((5 * S, 18.5 * S - w / 2, 12.5 * S, 18.5 * S - w / 2), fill=255, width=w)


ICONS = [('gps', gps, 12, 14), ('bt', bt, 9, 13), ('sd', sd, 12, 13), ('lock', lock, 11, 13), ('mail', mail, 14, 13),
         ('check', check, 12, 10), ('more', more, 7, 10),
         ('g_txrx', g_txrx, 20, 20), ('g_mem', g_mem, 20, 20), ('g_audio', g_audio, 20, 20), ('g_gps', g_gps, 20, 20),
         ('g_aprs', g_aprs, 20, 20), ('g_dig', g_dig, 20, 20), ('g_fm', g_fm, 20, 20), ('g_sd', g_sd, 20, 20),
         ('g_cfg', g_cfg, 20, 20),
         ('d_dest', d_dest, 20, 20), ('d_route', d_route, 20, 20), ('d_rpt', d_rpt, 20, 20), ('d_cs', d_cs, 20, 20),
         ('d_dvdr', d_dvdr, 20, 20), ('d_data', d_data, 20, 20), ('d_hist', d_hist, 20, 20), ('d_scan', d_scan, 20, 20),
         ('d_reply', d_reply, 20, 20)]


def main():
    fdir, out = sys.argv[1], sys.argv[2]
    o = ['/* generated by tools/mkfont.py from Inter (SIL Open Font License 1.1, fonts/inter/LICENSE.txt):',
         '   4-bit coverage glyphs for dmr/arm/skin.c. Do not edit. */',
         '#include "skin_font.h"', '']
    total = 0
    for name, file, size in FONTS:
        f = ImageFont.truetype(f'{fdir}/{file}.otf', size)
        asc, desc = f.getmetrics()
        gl, data = [], bytearray()
        for c in range(FIRST, LAST + 1):
            if c > 0x7E and c not in EXTRA:
                g = dict(w=0, h=0, x=0, y=0, adv=0, bits=b'')
            else:
                g = glyph(f, chr(c))
            g['off'] = len(data)
            data += g['bits']
            gl.append(g)
        total += len(data) + 8 * len(gl)
        o.append(f'static const uint8_t {name}_bits[{max(1, len(data))}] = {{')
        for i in range(0, len(data), 24):
            o.append('    ' + ','.join(str(b) for b in data[i:i + 24]) + ',')
        o.append('};')
        o.append(f'static const sk_glyph_t {name}_gl[{len(gl)}] = {{')
        for g in gl:
            o.append(f'    {{{g["off"]},{g["w"]},{g["h"]},{g["x"]},{g["y"]},{g["adv"]}}},')
        o.append('};')
        o.append(f'const sk_font_t font_{name} = {{ {name}_gl, {name}_bits, {FIRST}, {LAST}, {asc}, {desc} }};')
        o.append('')
    for name, fn, w, h in ICONS:
        g = icon(fn, w, h)
        total += len(g['bits'])
        o.append(f'static const uint8_t icon_{name}_bits[] = {{ ' + ','.join(str(b) for b in g['bits']) + ' };')
        o.append(f'const sk_icon_t icon_{name} = {{ icon_{name}_bits, {w}, {h} }};')
    o.append('')
    open(out, 'w').write('\n'.join(o))
    print(f'{out}: {len(FONTS)} fonts, {len(ICONS)} icons, {total} bytes')


if __name__ == '__main__':
    main()
