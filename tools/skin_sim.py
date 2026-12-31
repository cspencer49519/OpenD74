#!/usr/bin/env python3
"""RGB565 framebuffer dumps (240x180, little-endian) -> PNG; several files -> a 2-column sheet.
  skin_sim.py OUT.png IN.raw [IN.raw ...] [--scale N]"""
import struct
import sys
from PIL import Image

W, H = 240, 180


def load(p):
    d = open(p, 'rb').read()
    im = Image.new('RGB', (W, H))
    px = im.load()
    for i, (v,) in enumerate(struct.iter_unpack('<H', d[:W * H * 2])):
        r, g, b = (v >> 11) & 31, (v >> 5) & 63, v & 31
        px[i % W, i // W] = (r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2)
    return im


def main():
    a = sys.argv[1:]
    s = 2
    if '--scale' in a:
        i = a.index('--scale'); s = int(a[i + 1]); del a[i:i + 2]
    out, ins = a[0], a[1:]
    ims = [load(p).resize((W * s, H * s), Image.NEAREST) for p in ins]
    cols = min(2, len(ims)); rows = (len(ims) + cols - 1) // cols
    sheet = Image.new('RGB', (cols * (W * s + 10) + 10, rows * (H * s + 10) + 10), (60, 60, 60))
    for k, im in enumerate(ims):
        sheet.paste(im, (10 + (k % cols) * (W * s + 10), 10 + (k // cols) * (H * s + 10)))
    sheet.save(out)
    print(out)


if __name__ == '__main__':
    main()
