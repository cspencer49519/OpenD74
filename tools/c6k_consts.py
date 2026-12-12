#!/usr/bin/env python3
"""Recover 32-bit constants built by C6000 MVK/MVKH pairs and map them to
OMAP-L138 peripherals.

  c6k_consts.py <dsp.bin> <load_base_hex> [--all]

MVK/MVKH (.S unit) encoding:
  creg(31:29) z(28) dst(27:23) cst16(22:7) h(6) 1010(5:2) s(1) p(0)
h=0 -> MVK (sign-extended low), h=1 -> MVKH (sets high half).
We pair an MVKH with the most recent MVK to the same register/side within a
short window, giving (address_of_MVKH, value).
"""
import struct
import sys
from collections import defaultdict

PERIPH = [  # (base, size, name) — OMAP-L138 global map
    (0x01800000, 0x10000, "DSP_INTC"),
    (0x01810000, 0x10000, "DSP_PDC/L1/L2_CTRL"),
    (0x01840000, 0x10000, "DSP_CACHE_CTRL"),
    (0x01C00000, 0x08000, "EDMA3_CC0"),
    (0x01C08000, 0x00800, "EDMA3_TC0/1"),
    (0x01C10000, 0x01000, "PSC0"),
    (0x01C11000, 0x01000, "PLLC0"),
    (0x01C14000, 0x01000, "SYSCFG0"),
    (0x01C20000, 0x01000, "TIMER64P0"),
    (0x01C21000, 0x01000, "TIMER64P1"),
    (0x01C22000, 0x01000, "I2C0"),
    (0x01C23000, 0x01000, "RTC"),
    (0x01C40000, 0x01000, "MMCSD0"),
    (0x01C41000, 0x01000, "SPI0"),
    (0x01C42000, 0x01000, "UART0"),
    (0x01D00000, 0x01000, "McASP0_CFG"),
    (0x01D01000, 0x01000, "McASP0_AFIFO"),
    (0x01D02000, 0x01000, "McASP0_DATA"),
    (0x01D0C000, 0x01000, "UART1"),
    (0x01D0D000, 0x01000, "UART2"),
    (0x01D10000, 0x00800, "McBSP0"),
    (0x01D10800, 0x00800, "McBSP0_FIFO"),
    (0x01D11000, 0x00800, "McBSP1"),
    (0x01D11800, 0x00800, "McBSP1_FIFO"),
    (0x01E00000, 0x10000, "USB0"),
    (0x01E13000, 0x01000, "LCDC"),
    (0x01E16000, 0x01000, "uPP"),
    (0x01E1A000, 0x01000, "PLLC1"),
    (0x01E26000, 0x01000, "GPIO"),
    (0x01E27000, 0x01000, "PSC1"),
    (0x01E28000, 0x01000, "I2C1"),
    (0x01E2C000, 0x01000, "SYSCFG1"),
    (0x01E30000, 0x08000, "EDMA3_CC1"),
    (0x01F00000, 0x02000, "eCAP/eHRPWM"),
    (0x01F0C000, 0x01000, "TIMER64P2"),
    (0x01F0D000, 0x01000, "TIMER64P3"),
    (0x01F0E000, 0x01000, "SPI1"),
    (0x01F10000, 0x01000, "McBSP?/0x01F10000"),
    (0x11800000, 0x40000, "DSP_L2"),
    (0x11E00000, 0x08000, "DSP_L1P"),
    (0x11F00000, 0x08000, "DSP_L1D"),
    (0x60000000, 0x02000000, "EMIFA_CS2(NOR)"),
    (0x62000000, 0x02000000, "EMIFA_CS3"),
    (0x64000000, 0x02000000, "EMIFA_CS4"),
    (0x66000000, 0x02000000, "EMIFA_CS5"),
    (0x68000000, 0x00008000, "EMIFA_CFG"),
    (0x80000000, 0x00020000, "SHARED_RAM"),
    (0xB0000000, 0x00008000, "DDR2_CTRL"),
    (0xC0000000, 0x10000000, "DDR"),
]


def periph_of(v):
    for base, size, name in PERIPH:
        if base <= v < base + size:
            return name
    return None


def scan(img, base):
    words = struct.unpack(f"<{len(img)//4}I", img[:len(img)//4*4])
    last_mvk = {}            # (side, dst) -> (index, low16 signext)
    consts = []              # (addr, value, dst, side)
    for i, w in enumerate(words):
        if (w >> 2) & 0xF != 0b1010:
            continue
        cst = (w >> 7) & 0xFFFF
        h = (w >> 6) & 1
        dst = (w >> 23) & 0x1F
        side = (w >> 1) & 1
        key = (side, dst)
        if h == 0:
            last_mvk[key] = (i, cst)
        else:
            lo = last_mvk.get(key)
            if lo and i - lo[0] <= 16:
                val = (cst << 16) | lo[1]
                consts.append((base + 4 * i, val, dst, side))
    return consts


def main():
    path, base = sys.argv[1], int(sys.argv[2], 16)
    show_all = "--all" in sys.argv
    img = open(path, "rb").read()
    consts = scan(img, base)
    by = defaultdict(list)
    for addr, val, dst, side in consts:
        p = periph_of(val)
        if p:
            by[p].append((addr, val))
    print(f"{len(consts)} MVK/MVKH constant pairs recovered\n")
    print(f"{'peripheral':24} refs  distinct-addrs  sample (code@ -> value)")
    for name, lst in sorted(by.items(), key=lambda kv: -len(kv[1])):
        distinct = sorted({v for _, v in lst})
        samp = ", ".join(f"{a:08x}->{v:08x}" for a, v in lst[:3])
        print(f"{name:24} {len(lst):4}  {len(distinct):4}  {samp}")
        if show_all:
            for v in distinct:
                print(f"      {v:08x}")


if __name__ == "__main__":
    main()
