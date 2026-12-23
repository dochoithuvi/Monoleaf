#!/usr/bin/env python3
"""Add Cyrillic glyphs to the current EFNT pack without changing other entries.
Inputs are committed with OFL notices; no network in this step.
"""
import argparse
import tempfile
from pathlib import Path
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont
from build_font_data import (load_pack, write_pack, render, BOLD,
    REGULAR_SIZES, BOLD_SIZES, EMPHASIS_SIZES,
    FONTPACK_MAX, PARTITION_SIZE)

# Manrope covers Russian and Ukrainian as well as Latin and Vietnamese.
CYRILLIC = [(0x400, 0x45F), (0x490, 0x491)]

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--base",type=Path,required=True)
    p.add_argument("--fonts",type=Path,required=True)
    p.add_argument("--output",type=Path,required=True)
    a=p.parse_args()
    old=a.base.read_bytes()
    original=load_pack(a.base)
    items=dict(original)
    # Preserve the independent NotoSans-UI-30.ef bank and every other non-Cyrillic entry,
    # along with the current resource table.
    cps=sorted({c for lo,hi in CYRILLIC for c in range(lo,hi+1)})
    vi=set(range(0x1EA0,0x1EFA))|{0x102,0x103,0x110,0x111,0x1a0,0x1a1,0x1af,0x1b0}
    with tempfile.TemporaryDirectory() as td:
        faces={}
        for weight in (500,700):
            font=TTFont(a.fonts/"Manrope-variable.ttf")
            font=instantiateVariableFont(font, {"wght":weight}, inplace=True)
            missing=vi-set(font.getBestCmap())
            assert not missing, f"Manrope missing Vietnamese: {missing}"
            path=Path(td)/f"{weight}.ttf"
            font.save(path)
            faces[weight]=path
        for size in REGULAR_SIZES: items.update(render(faces[500],size,2,cps,size))
        for size in BOLD_SIZES: items.update(render(faces[700],size,2,cps,size|BOLD))
        for size in EMPHASIS_SIZES: items.update(render(faces[700],size,4,cps,size))
        # Optional four-bit headline glyphs within the existing partition budget.
        for size,bold in ((56,True),(42,True),(42,False),(34,True)):
            key=size|BOLD if bold else size
            new=render(faces[700 if bold else 500],size,4,cps,key)
            candidate={**items,**new}
            if len(write_pack(candidate))<=FONTPACK_MAX: items=candidate
    for key, blob in original.items():
        if not (0x400 <= (key>>32) <= 0x45F or 0x490 <= (key>>32) <= 0x491):
            assert items[key] == blob
    pack=write_pack(items)
    assert len(pack)<=FONTPACK_MAX, f"EFNT overflow: {len(pack)}"
    # Keep the current resource table byte-for-byte; only the EFNT glyphs change.
    image=pack.ljust(FONTPACK_MAX,b"\xff")+old[FONTPACK_MAX:]
    assert len(image)<=PARTITION_SIZE
    a.output.write_bytes(image)
    print(f"Atelier fontpack: {len(items)} glyphs; EFNT {len(pack)}; image {len(image)} bytes; existing resources preserved")
if __name__=="__main__": main()
