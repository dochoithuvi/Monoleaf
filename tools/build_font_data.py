#!/usr/bin/env python3
"""Monoleaf: build the font_data partition image (font.fontpack + bundled reader fonts).

Layout of the 5 MB font_data partition:
  0x000000  EFNT v1 fontpack (Cloud Zao format, see tools/fontpack/build_fontpack.py upstream)
            - Be Vietnam Pro for Latin/Vietnamese at every UI size
            - bold Be Vietnam Pro stored with size | 0x8000 (2 bpp) for Monoleaf screens
            - 25:4 and 30:4 bold for the stock "emphasis" style
            - MiSans CJK glyphs kept from the original pack at 18/25/28/30/36 px, 2 bpp
  0x400000  "MLRS" resource table: files the firmware copies to the SD card on start-up
            (Be Vietnam Pro reading fonts as .ef and .ttf)

Usage: build_font_data.py --upstream-pack font.fontpack --bvp-dir BeVietnamPro/fonts/ttf
                          --ef-dir mlfonts -o font.fontpack
"""
from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent

FONTPACK_MAX = 0x400000
PARTITION_SIZE = 5 * 1024 * 1024
RES_MAGIC = b"MLRS"
BOLD = 0x8000

LATIN = [(0x20, 0x7E), (0xA0, 0x17F), (0x1A0, 0x1B0), (0x300, 0x323), (0x1EA0, 0x1EF9),
         (0x2010, 0x2027), (0x2030, 0x203A), (0x20AB, 0x20AC), (0x2122, 0x2122), (0x2190, 0x2199),
         (0x2212, 0x2212), (0x2026, 0x2026)]
REGULAR_SIZES = [18, 25, 28, 30, 34, 36, 42]
BOLD_SIZES = [23, 25, 30, 34, 42, 56]
EMPHASIS_SIZES = [25, 30]          # stock UI emphasis = (size, 4 bpp)
DIGIT_SIZES = [200]                # standby date
KEEP_OLD = {(18, 2), (25, 2), (28, 2), (30, 2), (36, 2)}


def load_pack(path: Path):
    d = path.read_bytes()
    magic, ver, flags, total, io, do, _ = struct.unpack_from("<4sHHIQQI", d, 0)
    assert magic == b"EFNT" and ver == 1, "not an EFNT v1 fontpack"
    items = {}
    for i in range(total):
        key, off, sz, _ = struct.unpack_from("<QIHH", d, io + 16 * i)
        items[key] = d[off:off + sz]
    return items


def render(face_path: Path, size: int, bpp: int, codepoints, key_size: int, preserve_zero: bool = False):
    import freetype
    face = freetype.Face(str(face_path))
    face.set_pixel_sizes(0, size)
    out = {}
    for cp in codepoints:
        if face.get_char_index(cp) == 0:
            continue
        face.load_char(cp, freetype.FT_LOAD_RENDER | freetype.FT_LOAD_TARGET_NORMAL)
        g = face.glyph
        bm = g.bitmap
        w, h = bm.width, bm.rows
        adv = (g.advance.x + 32) >> 6
        ox, oy = g.bitmap_left, g.bitmap_top - h
        bits = b""
        if w and h:
            buf = bytes(bm.buffer)
            per = 8 // bpp
            data = bytearray((w * h * bpp + 7) // 8)
            i = 0
            for y in range(h):
                row = buf[y * bm.pitch:y * bm.pitch + w]
                for v in row:
                    if bpp == 2:
                        q = 0 if v < 32 else 1 if v < 96 else 2 if v < 160 else 3
                    else:
                        q = min(v >> 4, 15)
                    data[i // per] |= q << ((per - 1 - i % per) * bpp)
                    i += 1
            bits = bytes(data)
        else:
            w = h = ox = oy = 0
        meta = struct.pack("<HHhhH", w, h, ox, oy, max(adv, 0 if preserve_zero else 1))
        out[(cp << 32) | (key_size << 16) | bpp] = meta + bits
    return out


def write_pack(items: dict) -> bytes:
    keys = sorted(items)
    header_size, entry = 32, 16
    index_offset = header_size
    data_offset = index_offset + entry * len(keys)
    index = bytearray()
    data = bytearray()
    for k in keys:
        blob = items[k]
        assert len(blob) <= 0xFFFF, hex(k)
        index += struct.pack("<QIHH", k, data_offset + len(data), len(blob), 0)
        data += blob
    head = struct.pack("<4sHHIQQI", b"EFNT", 1, 0, len(keys), index_offset, data_offset, 0)
    return bytes(head) + bytes(index) + bytes(data)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--upstream-pack", type=Path, required=True)
    ap.add_argument("--bvp-dir", type=Path, required=True)
    ap.add_argument("--ef-dir", type=Path, required=True)
    ap.add_argument("-o", "--output", type=Path, required=True)
    a = ap.parse_args()

    cps = sorted({c for lo, hi in LATIN for c in range(lo, hi + 1)})
    medium = a.bvp_dir / "BeVietnamPro-Medium.ttf"
    bold = a.bvp_dir / "BeVietnamPro-Bold.ttf"

    old = load_pack(a.upstream_pack)
    items = {}
    for key, blob in old.items():
        size, bpp = (key >> 16) & 0xFFFF, key & 0xFFFF
        if (size, bpp) in KEEP_OLD:
            items[key] = blob
    new = {}
    for s in REGULAR_SIZES:
        new.update(render(medium, s, 2, cps, s))
    for s in BOLD_SIZES:
        new.update(render(bold, s, 2, cps, s | BOLD))
    for s in EMPHASIS_SIZES:
        new.update(render(bold, s, 4, cps, s))
    for s in DIGIT_SIZES:
        new.update(render(bold, s, 2, [ord(c) for c in "0123456789 "], s | BOLD))
    items.update(new)  # Be Vietnam Pro wins over MiSans for every code point it has
    pack = write_pack(items)
    print(f"fontpack: {len(items)} glyphs, {len(pack)} bytes (limit {FONTPACK_MAX})")
    if len(pack) > FONTPACK_MAX:
        raise SystemExit("fontpack too large")

    files = []
    for p in sorted(a.ef_dir.glob("*.ef")):
        files.append((f"fonts/{p.name}", p.read_bytes()))
    for name in ("BeVietnamPro-Regular.ttf", "BeVietnamPro-Bold.ttf"):
        files.append((f"fonts_ttf/{name}", (a.bvp_dir / name).read_bytes()))
    # MLRS: magic, version, count, then {name[56], offset u32 (from table start), size u32}
    table = bytearray(RES_MAGIC + struct.pack("<HH", 1, len(files)))
    body = bytearray()
    entries_size = len(files) * 64
    for name, data in files:
        nb = name.encode()
        assert len(nb) < 56
        table += nb.ljust(56, b"\0") + struct.pack("<II", 8 + entries_size + len(body), len(data))
        body += data
    res = bytes(table) + bytes(body)
    image = pack.ljust(FONTPACK_MAX, b"\xff") + res
    print(f"resources: {len(files)} files, {len(res)} bytes; image {len(image)} bytes")
    if len(image) > PARTITION_SIZE:
        raise SystemExit("font_data image too large")
    a.output.write_bytes(image)


if __name__ == "__main__":
    main()
