#!/usr/bin/env python3
"""Build a compact, single-size UI glyph bank from OFL Noto Sans Thai / CJK JP.
The committed bank is an EFNT fragment (not an installable image). This keeps
the CI build offline and glyph rendering independent of SD or reader fonts.
Regenerate with the Noto Sans CJK JP face (TTC index 0) and Noto Sans Thai TTF.
"""
import argparse
from pathlib import Path
from build_font_data import load_pack, render, write_pack

UI_FALLBACK_SIZE = 30
UI_FALLBACK_KEY = 0x4000 | UI_FALLBACK_SIZE

def cjk(cp):
    return (0x2E80 <= cp <= 0x2FFF or 0x3000 <= cp <= 0x30FF or
            0x31F0 <= cp <= 0x31FF or 0x3400 <= cp <= 0x9FFF or
            0xF900 <= cp <= 0xFAFF or 0xFF00 <= cp <= 0xFFEF)

def jis():
    chars=set()
    for a in range(0xA1,0xFF):
        for b in range(0xA1,0xFF):
            try:
                s=bytes((a,b)).decode("euc_jp")
            except UnicodeDecodeError:
                continue
            if len(s)==1: chars.add(ord(s))
    return chars

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--base",type=Path,required=True)
    p.add_argument("--jp",type=Path,required=True)
    p.add_argument("--thai",type=Path,required=True)
    p.add_argument("--output",type=Path,required=True)
    a=p.parse_args()
    old=load_pack(a.base)
    cps=jis() | {k>>32 for k in old if cjk(k>>32)}
    cps |= set(range(0x3000,0x3100)) | set(range(0x31f0,0x3200)) | set(range(0xff00,0xfff0))
    cps={cp for cp in cps if cjk(cp)}
    items=render(a.jp,UI_FALLBACK_SIZE,2,sorted(cps),UI_FALLBACK_KEY,preserve_zero=True)
    items.update(render(a.thai,UI_FALLBACK_SIZE,2,range(0x0e00,0x0e80),UI_FALLBACK_KEY,preserve_zero=True))
    a.output.write_bytes(write_pack(items))
    print(f"Noto UI: {len(items)} glyphs, {a.output.stat().st_size} bytes")
if __name__=="__main__": main()
