#!/usr/bin/env python3
"""Edit English localization strings in the extracted TH-D74 FIRMWARE section.

Localization table: 0xC000026C in run-space == offset 0x26C in the FIRMWARE .bin,
377 entries, stride 0x28 = 20 bytes English + 20 bytes Japanese.

  patch_string.py list   <firmware.bin> [substr]        show entries (optionally filter)
  patch_string.py set    <firmware.bin> <index> <text>  overwrite English of one entry (<=19 chars, NUL-padded)
  patch_string.py setfile <firmware.bin> <edits.tsv>    batch: lines "<index>\\t<text>"

Writes the .bin in place (edit a COPY). English only; Japanese (custom codepage) untouched.
After editing, run: thd74fw.py repack <orig_updater.exe> <section_dir> <new_updater.exe>
NOTE: flashing requires the FIRMWARE-segment checksum to be recomputed (see PLAN.md).
"""
import sys
from pathlib import Path

TABLE_OFF = 0x26C
STRIDE = 0x28
EN_LEN = 20
COUNT = 377


def entry_off(i): return TABLE_OFF + i * STRIDE


def get_en(buf, i):
    raw = buf[entry_off(i):entry_off(i) + EN_LEN]
    return raw.split(b"\x00")[0].decode("latin1")


def set_en(buf, i, text):
    b = text.encode("ascii")
    if len(b) > EN_LEN - 1:
        raise SystemExit(f"entry {i}: '{text}' is {len(b)} bytes, max {EN_LEN-1}")
    buf[entry_off(i):entry_off(i) + EN_LEN] = b + b"\x00" * (EN_LEN - len(b))


def main():
    a = sys.argv[1:]
    if not a:
        print(__doc__); sys.exit(2)
    cmd, path = a[0], a[1]
    buf = bytearray(Path(path).read_bytes())

    if cmd == "list":
        filt = a[2].lower() if len(a) > 2 else None
        for i in range(COUNT):
            s = get_en(buf, i)
            if filt is None or filt in s.lower():
                print(f"{i:03d}\t0x{0xC0000000 + entry_off(i):08x}\t{s!r}")
    elif cmd == "set":
        i, text = int(a[2]), a[3]
        old = get_en(buf, i)
        set_en(buf, i, text)
        Path(path).write_bytes(buf)
        print(f"entry {i}: {old!r} -> {text!r}")
    elif cmd == "setfile":
        n = 0
        for line in Path(a[2]).read_text().splitlines():
            if not line.strip() or line.startswith("#"):
                continue
            idx, text = line.split("\t", 1)
            old = get_en(buf, int(idx))
            set_en(buf, int(idx), text)
            print(f"entry {idx}: {old!r} -> {text!r}")
            n += 1
        Path(path).write_bytes(buf)
        print(f"applied {n} edits")
    else:
        print(__doc__); sys.exit(2)


if __name__ == "__main__":
    main()
