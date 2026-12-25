#!/usr/bin/env python3
"""Draws the start screen (the leaf) and the three small Home pictures of the first-start page, and writes them as
compressed C data into the overlay. Run by hand after a change of a picture; needs Pillow and numpy:

    python3 tools/make_start_pictures.py [folder for PNG previews]

The book covers in the small pictures are drawn here and the titles are made up, so nothing in them belongs to anyone.
Positions follow ui/home/home_minimal.cc and ui/home/monoleaf_one_book.h (684 x 1216).
"""
import math
import sys
import zlib
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
FONTS = ROOT / "fonts/atelier"
W, H = 684, 1216
SMALL_W, SMALL_H = 160, 284


def serif(size, bold=False):
    return ImageFont.truetype(str(FONTS / f"Readerly_R-{'Bold' if bold else 'Regular'}.ttf"), size)


def sans(size, bold=False):
    font = ImageFont.truetype(str(FONTS / "Manrope-variable.ttf"), size)
    font.set_variation_by_axes([700 if bold else 400])
    return font


def levels(image):
    """8 bit grey -> 16 panel levels."""
    return np.round(np.asarray(image, float) / 17).astype("uint8")


def leaf():
    k = 4
    im = Image.new("L", (W * k, H * k), 255)
    d = ImageDraw.Draw(im)
    ang = math.radians(-58)
    cx, cy, length = W / 2, 520, 330

    def p(u, v):
        x = (u - .5) * length
        y = v + 26 * math.sin(math.pi * u)
        return (cx + x * math.cos(ang) - y * math.sin(ang)) * k, (cy + x * math.sin(ang) + y * math.cos(ang)) * k

    def half(u):
        return 78 * math.sin(math.pi * min(1, max(0, u)) ** .82)

    us = np.linspace(0, 1, 160)
    for s in (1, -1):
        d.line([p(u, s * half(u)) for u in us], fill=0, width=3 * k, joint="curve")
    d.line([p(u, 0) for u in np.linspace(-.24, .97, 120)], fill=0, width=3 * k, joint="curve")
    for u in np.linspace(.13, .82, 9):
        for s in (1, -1):
            d.line([p(u + .13 * t ** 1.2, s * half(min(1, u + .13 * t ** 1.2)) * .9 * t) for t in np.linspace(0, 1, 24)],
                   fill=0, width=int(1.6 * k), joint="curve")
    im = im.resize((W, H), Image.LANCZOS)
    d = ImageDraw.Draw(im)

    def spaced(y, text, font, gap):
        x = W / 2 - (sum(font.getlength(c) + gap for c in text) - gap) / 2
        for c in text:
            d.text((x, y), c, font=font, fill=0, anchor="ls")
            x += font.getlength(c) + gap

    spaced(858, "monoleaf.", serif(68), 3)
    spaced(902, "A quieter way to read.", sans(20), 2.5)
    for a in (-40, 14):
        d.line([(W / 2 + a, 938), (W / 2 + a + 26, 938)], fill=136, width=2)
    d.ellipse([W / 2 - 3, 935, W / 2 + 3, 941], fill=0)
    return im


# --- sample covers -------------------------------------------------------------------------------------------------
def cover(kind, w, h):
    im = Image.new("L", (w * 2, h * 2), 255)
    d = ImageDraw.Draw(im)
    W2, H2 = w * 2, h * 2
    if kind == 0:  # hills under a moon
        d.rectangle([0, 0, W2, H2], fill=68)
        d.ellipse([W2 * .52, H2 * .10, W2 * .80, H2 * .10 + W2 * .28], fill=238)
        for i, tone in enumerate((119, 85, 34)):
            top = H2 * (.56 + .13 * i)
            pts = [(x, top + H2 * .06 * math.sin(x / W2 * 5 + i * 2.1)) for x in range(0, W2 + 8, 8)]
            d.polygon(pts + [(W2, H2), (0, H2)], fill=tone)
        ink, words, y = 255, ("The Quiet", "Hour"), .36
    elif kind == 1:  # rings
        d.rectangle([0, 0, W2, H2], fill=221)
        for i in range(6):
            r = W2 * (.42 - .065 * i)
            d.ellipse([W2 / 2 - r, H2 * .66 - r, W2 / 2 + r, H2 * .66 + r], fill=(51, 221)[i % 2])
        ink, words, y = 17, ("Still", "Water"), .08
    elif kind == 2:  # stripes
        d.rectangle([0, 0, W2, H2], fill=34)
        for i in range(7):
            d.rectangle([0, H2 * (.45 + .08 * i), W2, H2 * (.45 + .08 * i) + H2 * .012 * (i + 1)], fill=204)
        ink, words, y = 255, ("North", "Light"), .10
    else:  # window
        d.rectangle([0, 0, W2, H2], fill=170)
        d.rectangle([W2 * .2, H2 * .40, W2 * .8, H2 * .88], fill=255)
        d.rectangle([W2 * .48, H2 * .40, W2 * .52, H2 * .88], fill=51)
        d.rectangle([W2 * .2, H2 * .62, W2 * .8, H2 * .645], fill=51)
        ink, words, y = 17, ("A Slow", "Winter"), .08
    font = serif(int(W2 * .17), True)
    for i, word in enumerate(words):
        d.text((W2 * .10, H2 * y + i * W2 * .18), word, font=font, fill=ink)
    d.rectangle([0, 0, W2 - 1, H2 - 1], outline=0, width=3)
    return im.resize((w, h), Image.LANCZOS)


def canvas():
    im = Image.new("L", (W, H), 255)
    return im, ImageDraw.Draw(im)


def centred(d, y, text, font):
    d.text((W / 2, y), text, font=font, fill=0, anchor="ma")


def minimal():
    im, d = canvas()
    d.text((36, 20), "monoleaf.", font=serif(42, True), fill=0)
    d.line([(593, 36), (605, 48), (617, 36)], fill=0, width=4)
    d.rectangle([36, 87, 648, 89], fill=0)
    centred(d, 106, "CURRENTLY READING", sans(23, True))
    im.paste(cover(0, 368, 522), (158, 145))
    centred(d, 685, "The Quiet Hour", serif(40, True))
    centred(d, 772, "Elin Marsh", sans(25))
    d.rectangle([90, 823, 520, 830], fill=176)
    d.rectangle([90, 823, 270, 830], fill=0)
    d.text((540, 808), "42%", font=sans(25, True), fill=0)
    d.rectangle([36, 853, 648, 855], fill=0)
    d.text((36, 867), "RECENT BOOKS", font=sans(23, True), fill=0)
    d.text((648, 867), "All books  >", font=sans(25, True), fill=0, anchor="ra")
    for i, name in enumerate(("Still Water", "North Light", "A Slow Winter")):
        x = 36 + i * 210
        im.paste(cover(i + 1, 144, 204), (x + 24, 922))
        d.text((x + 96, 1136), name, font=sans(25), fill=0, anchor="ma")
    return im


def classic():
    im, d = canvas()
    # Below the status bar, 684 x 1150 in the firmware.
    top = 66

    def y(v):
        return top + v
    for yy in range(380):  # the sun
        half = math.sqrt(max(0, 190 ** 2 - (yy - 190) ** 2))
        d.line([(232 + 190 - half, y(32) + yy), (232 + 190 + half, y(32) + yy)], fill=int(85 + 136 * min(1, yy / 357)))
    for x in range(W):  # the mist at the bottom
        for r, dark, depth in ((.85 - .66 * x / W + .085 * math.sin(13 * x / W), 60, 90),
                               (1.12 - .69 * x / W + .075 * math.sin(10 * x / W + 1.5), 90, 100)):
            start = y(790) + 260 * r
            for yy in range(0, depth, 2):
                at = int(start + yy)
                if at < H:
                    tone = int(255 - dark * (1 - yy / depth))
                    d.point([(x, at), (x, at + 1)], fill=min(tone, im.getpixel((x, at))))
    d.text((36, 16), "21:45", font=sans(30, True), fill=0)
    d.rounded_rectangle([596, 22, 640, 46], 5, outline=0, width=3)
    d.rectangle([602, 28, 628, 40], fill=0)
    d.text((584, 16), "80%", font=sans(27), fill=0, anchor="ra")
    d.text((38, y(8)), "monoleaf.", font=serif(42, True), fill=0)
    im.paste(cover(0, 420, 596), (38, y(91)))
    d.rounded_rectangle([491, y(356), 498, y(661)], 3, fill=176)
    d.rounded_rectangle([491, y(356), 498, y(484)], 3, fill=0)
    d.text((514, y(382)), "READING", font=sans(25), fill=0)
    d.rectangle([514, y(421), 542, y(423)], fill=0)
    d.text((514, y(448)), "42%", font=serif(46), fill=0)
    d.text((38, y(714)), "Elin Marsh", font=sans(25), fill=0)
    d.text((38, y(763)), "The Quiet Hour", font=serif(56, True), fill=0)
    d.rectangle([38, y(845), 68, y(847)], fill=0)
    d.text((38, y(860)), "Tap the cover to continue.", font=sans(25), fill=0)
    for x, name in ((96, "Continue"), (424, "Library"), (586, "Settings")):
        d.rounded_rectangle([x - 20, y(1030), x + 20, y(1068)], 6, outline=0, width=4)
        d.text((x, y(1088)), name, font=sans(25), fill=0, anchor="ma")
    return im


def one_book():
    im, d = canvas()
    d.text((36, 20), "21:45", font=sans(30), fill=0)
    im.paste(cover(0, 548, 822), (36, 78))
    for i in range(7):
        x = 36 + 548 + 4 + i * 5
        d.rectangle([x, 78 + 6 + i, x + 1, 78 + 822 - 6 - i], fill=0)
    d.text((36, 924), "The Quiet Hour", font=serif(42, True), fill=0)
    d.text((648, 924), "42%", font=serif(42), fill=0, anchor="ra")
    d.text((36, 988), "Elin Marsh", font=sans(30), fill=0)
    d.text((36, 1130), "Continue", font=sans(30), fill=0)
    d.text((439, 1130), "Library", font=sans(30), fill=0, anchor="ma")
    d.text((648, 1130), "Settings", font=sans(30), fill=0, anchor="ra")
    return im


# --- output --------------------------------------------------------------------------------------------------------
def array(name, packed):
    lines = [f"inline constexpr unsigned char {name}[] = {{"]
    for i in range(0, len(packed), 28):
        lines.append("    " + "".join(f"{b}," for b in packed[i:i + 28]))
    return "\n".join(lines) + "\n};\n"


def pack(grey, w, h):
    """Rows of two pixels to a byte, the first one in the low half, as the panel's own frame buffer has them."""
    assert grey.shape == (h, w) and w % 2 == 0
    return zlib.compress((grey[:, 0::2] | (grey[:, 1::2] << 4)).astype("uint8").tobytes(), 9)


HEADER = "// Written by tools/make_start_pictures.py, do not edit. 16 greys, two pixels to a byte (first one low), zlib.\n#pragma once\n\n"


def main():
    previews = Path(sys.argv[1]) if len(sys.argv) > 1 else None
    grey = levels(leaf())
    # Turned to the panel's own landscape orientation: x = page y, y = 683 - page x.
    native = np.rot90(grey, 1)
    assert native.shape == (W, H) and native[W - 1 - 100, 200] == grey[200, 100]
    ys, xs = np.where(native < 15)
    x0, y0 = int(xs.min()) & ~1, int(ys.min())
    w, h = ((int(xs.max()) | 1) + 1) - x0, int(ys.max()) + 1 - y0
    data = pack(native[y0:y0 + h, x0:x0 + w], w, h)
    target = ROOT / "overlay/main/ui/common/drawing/adapter/epdiy/monoleaf_start_leaf_picture.h"
    target.write_text(HEADER + "// The start screen in the panel's own orientation (1216 x 684): the part that is not white, and its place.\n"
                      "namespace start_leaf {\n"
                      f"inline constexpr int kX = {x0}, kY = {y0}, kW = {w}, kH = {h};\n" + array("kData", data) +
                      "}  // namespace start_leaf\n")
    print("leaf", w, h, len(data))
    if previews:
        Image.fromarray(grey * 17).save(previews / "leaf.png")
    text = HEADER + ("// Small pictures of the three Home layouts for the first-start page, in the order of BookHomeStyle.\n"
                     "namespace home_pictures {\n"
                     f"inline constexpr int kW = {SMALL_W}, kH = {SMALL_H};\n")
    for name, draw in (("kMinimal", minimal), ("kClassic", classic), ("kOneBook", one_book)):
        full = draw()
        if previews:
            full.save(previews / f"{name}.png")
        small = levels(full.resize((SMALL_W, SMALL_H), Image.LANCZOS))
        data = pack(small, SMALL_W, SMALL_H)
        text += array(name, data)
        print(name, len(data))
        if previews:
            Image.fromarray(small * 17).save(previews / f"{name}_small.png")
    (ROOT / "overlay/main/ui/home/monoleaf_home_pictures.h").write_text(text + "}  // namespace home_pictures\n")


if __name__ == "__main__":
    main()
