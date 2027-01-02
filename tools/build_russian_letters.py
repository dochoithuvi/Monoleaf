#!/usr/bin/env python3
"""Write overlay/main/ui/common/drawing/font/monoleaf_russian_letters.h.

Russian, Ukrainian and Belarusian letters of Manrope (OFL 1.1, fonts/atelier) for the screens. They are part of the program and
not of the font pack, because an update of the program does not replace the font pack. Two bits per pixel, like the pack.
"""
import struct
import sys
import tempfile
from pathlib import Path

repo = Path(__file__).resolve().parents[1]
TARGET = repo / "overlay/main/ui/common/drawing/font/monoleaf_russian_letters.h"
LETTERS = sorted({*range(0x410, 0x450), *map(ord, "ЁёЄєІіЇїЎўҐґ")})
# Weight and size in pixels. Body and description texts have their own size, the others are scaled from the next larger one.
FACES = [(500, 25), (500, 30), (700, 30), (700, 42)]


def build():
    from fontTools.ttLib import TTFont
    from fontTools.varLib.instancer import instantiateVariableFont
    sys.path.insert(0, str(repo / "tools"))
    from build_font_data import render
    glyphs, bits = [], bytearray()
    with tempfile.TemporaryDirectory() as tmp:
        for weight, size in FACES:
            font = instantiateVariableFont(TTFont(repo / "fonts/atelier/Manrope-variable.ttf"), {"wght": weight}, inplace=True)
            path = Path(tmp) / f"{weight}-{size}.ttf"
            font.save(path)
            drawn = render(path, size, 2, LETTERS, size)
            assert len(drawn) == len(LETTERS), "letters missing in Manrope"
            for letter in LETTERS:
                data = drawn[(letter << 32) | (size << 16) | 2]
                glyphs.append((*struct.unpack("<HHhhH", data[:10]), len(bits)))
                bits += data[10:]
    assert len(bits) < 65536
    out = ["// Written by tools/build_russian_letters.py from Manrope (OFL 1.1, fonts/atelier/Manrope-OFL.txt).", "#pragma once",
           "#include <cstdint>", "", "namespace russian_letters {",
           "struct Letter {\n    uint8_t width, height;\n    int8_t x, y;\n    uint8_t advance;\n    uint16_t bits;\n};",
           "inline constexpr uint16_t kLetters[] = {" + ", ".join(map(hex, LETTERS)) + "};",
           "inline constexpr unsigned kLetterCount = sizeof(kLetters) / sizeof(kLetters[0]);",
           "// Size in pixels of each face; the bold ones come last.",
           "inline constexpr uint8_t kFaceSize[] = {" + ", ".join(str(size) for _, size in FACES) + "};",
           "inline constexpr unsigned kFirstBold = " + str(sum(weight == 500 for weight, _ in FACES)) + ";",
           "inline constexpr Letter kGlyphs[][kLetterCount] = {"]
    for face in range(len(FACES)):
        part = glyphs[face * len(LETTERS):(face + 1) * len(LETTERS)]
        out.append("    {")
        for i in range(0, len(part), 5):
            out.append("        " + " ".join("{%d, %d, %d, %d, %d, %d}," % glyph for glyph in part[i:i + 5]))
        out.append("    },")
    out.append("};")
    out.append("inline constexpr uint8_t kBits[] = {")
    for i in range(0, len(bits), 32):
        out.append("    " + ",".join(map(str, bits[i:i + 32])) + ",")
    out += ["};", "}  // namespace russian_letters", ""]
    return "\n".join(out), len(bits)


if __name__ == "__main__":
    text, size = build()
    TARGET.write_text(text, encoding="utf-8")
    print(f"{len(LETTERS)} letters, {len(FACES)} faces, {size} bytes of pixels")
