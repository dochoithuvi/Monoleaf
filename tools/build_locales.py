#!/usr/bin/env python3
"""Packs overlay/main/assets/locales/*.inc into overlay/main/assets/locales/packed_locales.h.

The .inc files are what a translator edits. As plain text in the application one language takes about 16 KB, packed about a
quarter of it, and the application has a fixed space. Run this after every change of a .inc file; test_languages.py compares
the texts in the header with the files.
"""
from pathlib import Path
import re
import zlib

REPO = Path(__file__).resolve().parents[1]
LOCALES = REPO / "overlay/main/assets/locales"
HEADER = LOCALES / "packed_locales.h"
ENTRY = re.compile(r'\{\s*LangStringId::([A-Z0-9_]+)\s*,\s*(?:nullptr|"((?:[^"\\]|\\.)*)")\s*\}')
ESCAPES = {"n": "\n", '"': '"', "\\": "\\", "t": "\t"}


def plain(text):
    """What the compiler makes of a C string; a KeyError names an escape that is not expected here."""
    return re.sub(r"\\(.)", lambda m: ESCAPES[m.group(1)], text)


def load():
    """{code: {id: text}}; a missing, empty or nullptr text is left out: the screen shows English there."""
    result = {}
    for path in sorted(LOCALES.glob("*.inc")):
        source = path.read_text(encoding="utf-8")
        entries = ENTRY.findall(source)
        assert len(entries) == source.count("LangStringId::"), f"{path.name}: a line that cannot be read"
        assert len({key for key, _ in entries}) == len(entries), f"{path.name}: an ID twice"
        result[path.stem] = {key: plain(text) for key, text in entries if text}
    return result


def order(locales):
    """The IDs of all languages, in the order of the first file that has them."""
    return list(dict.fromkeys(key for texts in locales.values() for key in texts))


def blob(texts, ids):
    """Every text in the order of the IDs, each ended by a zero byte."""
    assert all("\0" not in text for text in texts.values())
    return b"".join(texts.get(key, "").encode("utf-8") + b"\0" for key in ids)


def symbol(code):
    return "k" + code.replace("-", "").capitalize()


def header(locales):
    ids = order(locales)
    out = ["// Made by tools/build_locales.py from the .inc files beside it. Do not edit.", "#pragma once", "",
           "#define LANG_PACKED_IDS(X) \\"]
    out += [f"    X({key}) \\" for key in ids[:-1]] + [f"    X({ids[-1]})", "", "namespace packed_locales {"]
    for code, texts in locales.items():
        raw = blob(texts, ids)
        packed = zlib.compress(raw, 9)
        out.append(f"inline constexpr unsigned {symbol(code)}Size = {len(raw)};")
        out.append(f"inline constexpr unsigned char {symbol(code)}[] = {{")
        out += [",".join(map(str, packed[i:i + 32])) + "," for i in range(0, len(packed), 32)]
        out.append("};")
    return "\n".join(out + ["}  // namespace packed_locales", ""])


if __name__ == "__main__":
    texts = header(load())
    HEADER.write_text(texts, encoding="utf-8")
    print(HEADER.relative_to(REPO), len(texts))
