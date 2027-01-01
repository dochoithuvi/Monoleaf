#!/usr/bin/env python3
"""Rebuild the Monoleaf EFNT pack with Manrope and bundle Readerly R.
Inputs are committed with OFL notices; no network in this step.
"""
import argparse
import struct
import tempfile
from pathlib import Path
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont
from build_ui_fallback import cjk, UI_FALLBACK_KEY
from build_font_data import (load_pack, write_pack, render, LATIN, BOLD,
    REGULAR_SIZES, BOLD_SIZES, EMPHASIS_SIZES, DIGIT_SIZES,
    FONTPACK_MAX, PARTITION_SIZE, RES_MAGIC)

def resources(blob):
    table = blob[FONTPACK_MAX:]
    magic, version, count = struct.unpack_from("<4sHH", table)
    assert magic == RES_MAGIC and version == 1
    result = {}
    for i in range(count):
        name, offset, size = struct.unpack_from("<56sII", table, 8+64*i)
        assert offset+size <= len(table)
        result[name.rstrip(b"\0").decode()] = table[offset:offset+size]
    return result

def pack_resources(files):
    header = bytearray(RES_MAGIC+struct.pack("<HH", 1, len(files)))
    body = bytearray()
    for name, data in files.items():
        encoded = name.encode()
        assert len(encoded) < 56
        header += struct.pack("<56sII", encoded, 8+64*len(files)+len(body), len(data))
        body += data
    return bytes(header+body)

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--base",type=Path,required=True)
    p.add_argument("--fonts",type=Path,required=True)
    p.add_argument("--output",type=Path,required=True)
    a=p.parse_args()
    old=a.base.read_bytes()
    items=load_pack(a.base)
    # Replace duplicate old bitmap CJK banks with one scalable JP bank.
    # Keep unrelated stock symbols/Latin glyphs and any unsupported old glyphs.
    ui_bank=load_pack(a.fonts.parent/"fallback"/"NotoSans-UI-30.ef")
    supported={key>>32 for key in ui_bank}
    items={k:v for k,v in items.items() if not (
        k>>32 in supported and ((k>>16)&0xffff) != UI_FALLBACK_KEY and
        (cjk(k>>32) or 0x0e00 <= k>>32 <= 0x0e7f))}
    items.update(ui_bank)
    cps=sorted({c for lo,hi in LATIN for c in range(lo,hi+1)})
    vi=set(range(0x1EA0,0x1EFA))|{0x102,0x103,0x110,0x111,0x1a0,0x1a1,0x1af,0x1b0}
    polish={ord(c) for c in "ąćęłńóśźżĄĆĘŁŃÓŚŹŻ"}
    assert len(polish)==18 and polish<={c for lo,hi in LATIN for c in range(lo,hi+1)}
    with tempfile.TemporaryDirectory() as td:
        faces={}
        for weight in (500,700):
            font=TTFont(a.fonts/"Manrope-variable.ttf")
            font=instantiateVariableFont(font, {"wght":weight}, inplace=True)
            cmap=set(font.getBestCmap())
            missing=vi-cmap
            assert not missing, f"Manrope missing Vietnamese: {missing}"
            missing_polish=polish-cmap
            assert not missing_polish, f"Manrope missing Polish: {missing_polish}"
            path=Path(td)/f"{weight}.ttf"
            font.save(path)
            faces[weight]=path
        for size in REGULAR_SIZES: items.update(render(faces[500],size,2,cps,size))
        for size in BOLD_SIZES: items.update(render(faces[700],size,2,cps,size|BOLD))
        for size in EMPHASIS_SIZES: items.update(render(faces[700],size,4,cps,size))
        for size in DIGIT_SIZES: items.update(render(faces[700],size,2,map(ord,"0123456789 "),size|BOLD))
        # Optional four-bit headline glyphs within the existing partition budget.
        for size,bold in ((56,True),(42,True),(42,False),(34,True)):
            key=size|BOLD if bold else size
            new=render(faces[700 if bold else 500],size,4,cps,key)
            candidate={**items,**new}
            if len(write_pack(candidate))<=FONTPACK_MAX: items=candidate
    pack=write_pack(items)
    assert len(pack)<=FONTPACK_MAX, f"EFNT overflow: {len(pack)}"
    files={}
    for name in ("Regular","Italic","Bold","BoldItalic"):
        path=a.fonts/f"Readerly_R-{name}.ttf"
        with TTFont(path) as font:
            cmap=set(font.getBestCmap())
            assert vi<=cmap, f"{path} lacks Vietnamese"
            assert polish<=cmap, f"{path} lacks Polish: {sorted(polish-cmap)}"
            assert any("SIL Open Font License" in n.toUnicode() for n in font["name"].names if n.nameID==13)
        files[f"fonts_ttf/{path.name}"]=path.read_bytes()
    for license in ("Manrope-OFL.txt","Readerly-OFL.txt"):
        files["fonts_ttf/"+license]=(a.fonts/license).read_bytes()
    # Retain legacy default first, then old resources that still fit.
    # Existing files on the user's SD card are never removed by the installer.
    legacy=resources(old)
    for name in sorted(legacy,key=lambda x: (x!="fonts/bevietnampro_40_2.ef",x)):
        candidate={**files,name:legacy[name]}
        if len(pack_resources(candidate))<=PARTITION_SIZE-FONTPACK_MAX:
            files=candidate
    image=pack.ljust(FONTPACK_MAX,b"\xff")+pack_resources(files)
    assert len(image)<=PARTITION_SIZE
    assert len(files)<=32
    a.output.write_bytes(image)
    print(f"Atelier fontpack: {len(items)} glyphs; EFNT {len(pack)}; image {len(image)} bytes; resources: {', '.join(files)}")
if __name__=="__main__": main()
