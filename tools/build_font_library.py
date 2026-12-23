"""Build fonts/library: the families offered by "Get fonts" on the device.

Input: a folder with one sub-folder per Google Fonts family (its .ttf files and OFL.txt), for example a checkout
of github.com/google/fonts/tree/main/ofl. Needs fontTools. Usage: build_font_library.py <input folder>

Rules: open licence (SIL OFL) only, the licence goes next to the files; every file must hold all Vietnamese
letters; a family whose licence reserves its name is only taken unchanged (static files), never instanced.
Static files in the four styles, because the reader picks a style by file name and shows a variable font at its
default weight only.
"""
from pathlib import Path
import hashlib
import shutil
import sys

from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

OUT = Path(__file__).resolve().parents[1] / "fonts/library"
STYLES = (("Regular", 400, False), ("Italic", 400, True), ("Bold", 700, False), ("BoldItalic", 700, True))
VIETNAMESE = "ăâđêôơưĂÂĐÊÔƠƯàáảãạằắẳẵặầấẩẫậèéẻẽẹềếểễệìíỉĩịòóỏõọồốổỗộờớởỡợùúủũụừứửữựỳýỷỹỵ"
# folder, name shown, file prefix, note (short: one line with the size), fixed axes besides wght
FAMILIES = (
    ("literata", "Literata", "Literata", "E-book serif", {"opsz": 14}),
    ("sourceserif4", "Source Serif 4", "Source_Serif_4", "Clear serif", {"opsz": 14}),
    ("notoserif", "Noto Serif", "Noto_Serif", "Sturdy serif", {"wdth": 100}),
    ("gentiumbookplus", "Gentium Book Plus", "Gentium_Book_Plus", "Heavier serif", {}),
    ("ebgaramond", "EB Garamond", "EB_Garamond", "Classic serif", {}),
    ("crimsonpro", "Crimson Pro", "Crimson_Pro", "Light serif", {}),
    ("vollkorn", "Vollkorn", "Vollkorn", "Dark serif", {}),
    ("alegreya", "Alegreya", "Alegreya", "Lively serif", {}),
    ("newsreader", "Newsreader", "Newsreader", "News serif", {"opsz": 14}),
    ("spectral", "Spectral", "Spectral", "Elegant serif", {}),
    ("ibmplexserif", "IBM Plex Serif", "IBM_Plex_Serif", "Modern serif", {}),
    ("andadapro", "Andada Pro", "Andada_Pro", "Soft slab serif", {}),
    ("notosans", "Noto Sans", "Noto_Sans", "Plain sans", {"wdth": 100}),
    ("bevietnampro", "Be Vietnam Pro", "BeVietnamPro", "Vietnamese sans", {}),
)


def rename(font, family: str, style: str):
    label = {"BoldItalic": "Bold Italic"}.get(style, style)
    names = font["name"]
    for wanted in (16, 17, 21, 22, 25):
        names.removeNames(nameID=wanted)
    for wanted, text in ((1, family), (2, label), (4, f"{family} {label}"), (6, f"{family.replace(' ', '')}-{style}")):
        names.removeNames(nameID=wanted)
        names.setName(text, wanted, 3, 1, 0x409)
    font["OS/2"].usWeightClass = 700 if "Bold" in style else 400
    bold, italic = "Bold" in style, "Italic" in style
    font["head"].macStyle = (font["head"].macStyle & ~3) | (1 if bold else 0) | (2 if italic else 0)
    flags = font["OS/2"].fsSelection & ~0x61
    font["OS/2"].fsSelection = flags | (0x20 if bold else 0) | (0x01 if italic else 0) | (0 if bold or italic else 0x40)


def build(source: Path):
    OUT.mkdir(parents=True, exist_ok=True)
    for old in [*OUT.glob("*.ttf"), *OUT.glob("*-OFL.txt")]:
        old.unlink()
    lines = ["monoleaf-fonts 1"]
    for folder, name, prefix, note, axes in FAMILIES:
        home = source / folder
        licence = (home / "OFL.txt").read_text(encoding="utf-8")
        assert "SIL OPEN FONT LICENSE Version 1.1" in licence, folder
        reserved = "with Reserved Font Name" in licence
        shutil.copyfile(home / "OFL.txt", OUT / f"{prefix}-OFL.txt")
        lines.append(f"family|{name}|{note}")
        for style, weight, italic in STYLES:
            target = OUT / f"{prefix}-{style}.ttf"
            static = [p for p in home.glob("*.ttf") if p.stem.endswith("-" + style)]
            if static:
                shutil.copyfile(static[0], target)
            else:
                assert not reserved, f"{folder}: reserved name, only unchanged files may be shared"
                found = [p for p in home.glob("*[[]*.ttf") if ("-Italic[" in p.name) == italic]
                assert len(found) == 1, (folder, found)
                font = TTFont(found[0], recalcTimestamp=False)
                instancer.instantiateVariableFont(font, {"wght": weight, **axes}, inplace=True)
                rename(font, name, style)
                font.save(target)
            font = TTFont(target)
            cmap = font.getBestCmap()
            assert "fvar" not in font and all(ord(c) in cmap for c in VIETNAMESE), target.name
            data = target.read_bytes()
            lines.append(f"file|{target.name}|{len(data)}|{hashlib.sha256(data).hexdigest()}")
    (OUT / "catalog.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")


if __name__ == "__main__":
    build(Path(sys.argv[1]))
