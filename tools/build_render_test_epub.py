#!/usr/bin/env python3
"""Builds the render test book: an EPUB whose pictures make image tones and image scaling easy to judge on the panel.

    python3 tools/build_render_test_epub.py [--out DIR] [--fonts DIR] [--pictures DIR]

Writes monoleaf-render-test.epub (about 3.2 MB) into --out, by default the current directory; the book is not kept in
the repository. Every picture is drawn here; nothing is taken from another work. Needs Pillow and NumPy, and the
DejaVu fonts for the lettering inside the pictures (Debian/Ubuntu: fonts-dejavu-core; --fonts names another directory
holding them). Run by hand; not part of the preflight.

Pages:
  Tones    two pictures shown 1:1 (600 px wide, so the reader does not scale them): smooth ramps, dark and mid-grey
           squares and a soft glow, then a drawn landscape. Compare them with Settings -> Display -> Smooth image
           tones on and off.
  Scaling  a detail chart three times the page size (1800 x 2700): text, line gratings, hatching, a chequerboard, a
           halftone ramp, rings and a spoke wheel. "Old" and "New" are that chart already shrunk to 600 x 900 the way
           the upstream decoder (one source pixel per output pixel) and this firmware (the average of the source
           pixels each output pixel covers) do it, so both can be seen on any firmware. "Live" holds the full-size
           chart, as PNG and as JPEG, and is shrunk by the firmware that opens the book.

The two fixed pictures are computed below. At this exact 3:1 ratio they are bit-identical to what the decoders
produce (checked against host builds of the upstream and overlay PNG stream decoders).
"""
import argparse
import hashlib
import math
import tempfile
import zipfile
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

NAME = "monoleaf-render-test.epub"
parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
parser.add_argument("--out", type=Path, default=Path.cwd(),
                    help="directory for " + NAME + " (default: current directory)")
parser.add_argument("--fonts", type=Path, default=Path("/usr/share/fonts/truetype/dejavu"),
                    help="directory holding DejaVuSans.ttf, DejaVuSerif.ttf and DejaVuSerif-Bold.ttf")
parser.add_argument("--pictures", type=Path, help="also keep the individual pictures in this directory")
args = parser.parse_args()
for face in ("DejaVuSans.ttf", "DejaVuSerif.ttf", "DejaVuSerif-Bold.ttf"):
    if not (args.fonts / face).is_file():
        parser.error(f"{args.fonts / face} not found; install the DejaVu fonts or pass --fonts")


def font(size, face="DejaVuSans.ttf"):
    return ImageFont.truetype(str(args.fonts / face), size)


def text(draw, xy, s, size, fill=0, face="DejaVuSans.ttf"):
    draw.text(xy, s, font=font(size, face), fill=fill)


# ------------------------------------------------------------------ tones chart, shown 1:1 (600 x 1000)
def tones_chart():
    w, h = 600, 1000
    a = np.full((h, w), 255, np.uint8)
    x = np.arange(w)

    def ramp(y, lo, hi, height=90):
        a[y : y + height] = np.round(lo + (hi - lo) * x / (w - 1)).astype(np.uint8)

    ramp(36, 0, 255)
    ramp(170, 0, 100)
    ramp(304, 150, 255)

    def squares(y, values, size=66, gap=9):
        total = len(values) * size + (len(values) - 1) * gap
        x0 = (w - total) // 2
        for i, v in enumerate(values):
            a[y : y + 70, x0 + i * (size + gap) : x0 + i * (size + gap) + size] = v

    squares(438, [8, 16, 24, 32, 40, 48, 56, 64])
    squares(552, [150, 157, 164, 171, 178, 185, 192, 199])
    yy, xx = np.mgrid[0:334, 0:w]
    r2 = ((xx - 300) / 300.0) ** 2 + ((yy - 167) / 220.0) ** 2
    a[666:1000] = np.round(30 + 222 * np.exp(-1.6 * r2)).astype(np.uint8)
    im = Image.fromarray(a)
    d = ImageDraw.Draw(im)
    for y, s in [
        (6, "1  Black to white"),
        (140, "2  The darkest part, stretched"),
        (274, "3  The lightest part, stretched"),
        (408, "4  Eight dark squares, each a little lighter"),
        (522, "5  Eight mid greys, in even steps"),
        (636, "6  Soft glow"),
    ]:
        text(d, (2, y), s, 21)
    return im


# ------------------------------------------------------------------ a drawn evening landscape, shown 1:1 (600 x 900)
def scene():
    w, h = 600, 900
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float64)
    sky = 46 + (214 - 46) * np.clip(yy / 560.0, 0, 1) ** 1.35
    glow = 46 * np.exp(-(((xx - 410) / 230.0) ** 2 + ((yy - 250) / 230.0) ** 2))
    img = sky + glow
    moon = np.sqrt((xx - 410) ** 2 + (yy - 250) ** 2)
    img = np.where(moon < 36, 250, np.where(moon < 38, 250 - (moon - 36) / 2 * (250 - img), img))
    rng = np.random.default_rng(7)
    xs = np.arange(w)
    # Back to front: base height, roughness, tone at the crest; each ridge lightens a little toward its foot (haze).
    for base, rough, tone, haze in [(470, 60, 150, 26), (545, 70, 118, 24), (625, 80, 88, 22), (710, 85, 60, 20), (800, 70, 34, 18)]:
        crest = np.full(w, float(base))
        for k in range(1, 7):
            crest += rough / (1.7**k) * np.sin(xs * (0.006 * 1.9**k) + rng.uniform(0, 6.283))
        depth = np.clip((yy - crest[None, :]) / 160.0, 0, 1)
        ridge = tone + haze * depth
        img = np.where(yy >= crest[None, :], ridge, img)
    return Image.fromarray(np.clip(np.round(img), 0, 255).astype(np.uint8))


# ------------------------------------------------------------------ detail chart, three times the page (1800 x 2700)
def detail_chart():
    w, h = 1800, 2700
    a = np.full((h, w), 255, np.uint8)

    def tile(x0, y0, size, pattern):
        sub_y, sub_x = np.mgrid[0:size, 0:size]
        a[y0 : y0 + size, x0 : x0 + size] = np.where(pattern(sub_x, sub_y), 0, 255)

    # Row of line patterns: one black line in every 2, 3, 4, 5 and 7, upright then lying down.
    size, gap, x0 = 320, 40, 30
    for i, period in enumerate([2, 3, 4, 5, 7]):
        tile(x0 + i * (size + gap), 560, size, lambda sx, sy, p=period: sx % p == 0)
        tile(x0 + i * (size + gap), 920, size, lambda sx, sy, p=period: sy % p == 0)
    # Diagonal hatching, a fine chequerboard, and a halftone ramp (dots that grow from left to right).
    tile(30, 1280, 520, lambda sx, sy: (sx + sy) % 5 == 0)
    tile(590, 1280, 520, lambda sx, sy: ((sx // 2) + (sy // 2)) % 2 == 0)
    hx, hy = np.mgrid[0:520, 0:640][::-1]
    cell = 8
    cx, cy = hx % cell - (cell - 1) / 2.0, hy % cell - (cell - 1) / 2.0
    radius = 0.6 + 4.6 * (hx / 639.0)
    a[1280:1800, 1150:1790] = np.where(cx * cx + cy * cy < radius * radius, 0, 255)
    # Rings that get finer toward the edge, and a wheel of 90 spokes.
    zy, zx = np.mgrid[0:840, 0:840].astype(np.float64)
    r2 = (zx - 420) ** 2 + (zy - 420) ** 2
    a[1840:2680, 30:870] = np.round(127.5 + 127.5 * np.cos(r2 * math.pi / 1700.0)).astype(np.uint8)
    angle = np.arctan2(zy - 420, zx - 420)
    wheel = np.where(np.sin(angle * 90) > 0, 0, 255)
    wheel = np.where(r2 < 400**2, wheel, 255)
    a[1840:2680, 930:1770] = wheel
    im = Image.fromarray(a)
    d = ImageDraw.Draw(im)
    y = 20
    for px in [24, 30, 36, 45, 54, 66]:
        text(d, (30, y), "The quick brown fox jumps over the lazy dog 0123456789 — Hamburgefonstiv"[: int(1700 / (px * 0.56))],
             px, face="DejaVuSerif.ttf")
        y += int(px * 1.5)
    for px in [24, 30, 36]:
        text(d, (30, y), "Il1 O0 rn m cl d — fine print, thin strokes, tight curves"[: int(1700 / (px * 0.56))], px,
             face="DejaVuSans.ttf")
        y += int(px * 1.5)
    return im


def cover():
    w, h = 1200, 1600
    im = Image.new("L", (w, h), 255)
    d = ImageDraw.Draw(im)
    text(d, (80, 110), "Monoleaf", 150, face="DejaVuSerif-Bold.ttf")
    text(d, (84, 300), "render test", 120, face="DejaVuSerif.ttf")
    y = 520
    for px in [30, 36, 44, 54]:
        text(d, (84, y), "Tones and scaling on a sixteen-grey panel"[: int(1040 / (px * 0.56))], px, face="DejaVuSerif.ttf")
        y += int(px * 1.6)
    a = np.array(im)
    zy, zx = np.mgrid[0:760, 0:1040].astype(np.float64)
    r2 = (zx - 520) ** 2 + (zy - 380) ** 2
    a[800:1560, 80:1120] = np.round(127.5 + 127.5 * np.cos(r2 * math.pi / 2200.0)).astype(np.uint8)
    return Image.fromarray(a)


def shrink_by_picking(im, factor):
    """The upstream scaler at a whole ratio: output pixel x takes source pixel x * factor, every other one is dropped."""
    return Image.fromarray(np.asarray(im)[::factor, ::factor].copy())


def shrink_by_averaging(im, factor):
    """This firmware's scaler at a whole ratio: each output pixel is the rounded mean of the factor x factor block it covers."""
    a = np.asarray(im).astype(np.uint32)
    h, w = a.shape[0] // factor, a.shape[1] // factor
    total = a[: h * factor, : w * factor].reshape(h, factor, w, factor).sum(axis=(1, 3))
    area = factor * factor
    return Image.fromarray(((total + area // 2) // area).astype(np.uint8))


PAGES = [
    ("intro", "Monoleaf render test", None, [
        "Each of the next pages holds one picture.",
        "Tones (two pages): open Settings, Display, Smooth image tones. Switch it, come back to the same page and look again.",
        "Scaling (four pages): Old and New are fixed pictures. Live is shrunk by the firmware in this reader, so it shows which of the two this firmware does.",
    ]),
    ("tones", "Tones: chart", "tones.png", [
        "On: 1, 2, 3 and 6 are smooth; 4 and 5 show eight separate steps. Off: bands, and squares that merge.",
    ]),
    ("scene", "Tones: landscape", "scene.png", [
        "On: an even sky and softly shaded ridges. Off: bands across the sky, and each ridge turns into one flat tone.",
    ]),
    ("old", "Scaling: Old", "detail_old.png", [
        "How the previous scaler shrinks the chart: broken letters, false stripes and rings.",
    ]),
    ("new", "Scaling: New", "detail_new.png", [
        "How the new scaler shrinks it: whole letters, even greys, rings that fade out.",
    ]),
    ("live-png", "Scaling: Live (PNG)", "detail.png", [
        "Shrunk by this firmware just now. It should look like New.",
    ]),
    ("live-jpeg", "Scaling: Live (JPEG)", "detail.jpg", [
        "The same chart as a JPEG. The difference from Old is smaller here.",
    ]),
]
IMAGES = ["tones.png", "scene.png", "detail_old.png", "detail_new.png", "detail.png", "detail.jpg"]

XHTML = """<?xml version="1.0" encoding="utf-8"?>
<!DOCTYPE html>
<html xmlns="http://www.w3.org/1999/xhtml" xml:lang="en" lang="en">
<head><meta charset="utf-8"/><title>{title}</title></head>
<body>
<h1>{title}</h1>
{body}
</body>
</html>
"""


def page(title, image, lines):
    body = "\n".join(f"<p>{s}</p>" for s in lines)
    if image:
        body += f'\n<p><img src="../images/{image}" alt="{title}"/></p>'
    return XHTML.format(title=title, body=body)


manifest = "\n".join(
    f'    <item id="p-{pid}" href="text/{pid}.xhtml" media-type="application/xhtml+xml"/>' for pid, *_ in PAGES)
manifest += "\n" + "\n".join(
    f'    <item id="i-{n.replace(".", "-")}" href="images/{n}" media-type="image/{"jpeg" if n.endswith("jpg") else "png"}"/>'
    for n in IMAGES)
spine = "\n".join(f'    <itemref idref="p-{pid}"/>' for pid, *_ in PAGES)
UID = "urn:uuid:6f1f2c1e-8a41-4b7e-9d53-2b7c5a0e4d11"
OPF = f"""<?xml version="1.0" encoding="utf-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="uid" xml:lang="en">
  <metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
    <dc:identifier id="uid">{UID}</dc:identifier>
    <dc:title>Monoleaf render test</dc:title>
    <dc:creator>Render test</dc:creator>
    <dc:language>en</dc:language>
    <meta property="dcterms:modified">2026-12-20T00:00:00Z</meta>
    <meta name="cover" content="cover-image"/>
  </metadata>
  <manifest>
    <item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>
    <item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>
    <item id="cover-image" href="images/cover.jpg" media-type="image/jpeg" properties="cover-image"/>
{manifest}
  </manifest>
  <spine toc="ncx">
{spine}
  </spine>
</package>
"""
NCX = f"""<?xml version="1.0" encoding="utf-8"?>
<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1">
  <head><meta name="dtb:uid" content="{UID}"/><meta name="dtb:depth" content="1"/></head>
  <docTitle><text>Monoleaf render test</text></docTitle>
  <navMap>
""" + "\n".join(
    f'    <navPoint id="n{i}" playOrder="{i}"><navLabel><text>{title}</text></navLabel><content src="text/{pid}.xhtml"/></navPoint>'
    for i, (pid, title, *_) in enumerate(PAGES, 1)) + """
  </navMap>
</ncx>
"""
NAV = """<?xml version="1.0" encoding="utf-8"?>
<!DOCTYPE html>
<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops" xml:lang="en" lang="en">
<head><meta charset="utf-8"/><title>Contents</title></head>
<body>
<nav epub:type="toc"><h1>Contents</h1><ol>
""" + "\n".join(f'<li><a href="text/{pid}.xhtml">{title}</a></li>' for pid, title, *_ in PAGES) + """
</ol></nav>
</body>
</html>
"""
CONTAINER = """<?xml version="1.0" encoding="utf-8"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
  <rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/></rootfiles>
</container>
"""


def build(work):
    tones, landscape, detail, front = tones_chart(), scene(), detail_chart(), cover()
    tones.save(work / "tones.png", optimize=True)
    landscape.save(work / "scene.png", optimize=True)
    detail.save(work / "detail.png", optimize=True)
    detail.convert("RGB").save(work / "detail.jpg", quality=90, subsampling=2, progressive=False)
    front.convert("RGB").save(work / "cover.jpg", quality=92, subsampling=2, progressive=False)
    old, new = shrink_by_picking(detail, 3), shrink_by_averaging(detail, 3)
    assert old.size == new.size == (600, 900), (old.size, new.size)
    old.save(work / "detail_old.png", optimize=True)
    new.save(work / "detail_new.png", optimize=True)

    args.out.mkdir(parents=True, exist_ok=True)
    epub = args.out / NAME
    with zipfile.ZipFile(epub, "w") as z:
        z.writestr(zipfile.ZipInfo("mimetype"), "application/epub+zip", compress_type=zipfile.ZIP_STORED)

        # Fixed timestamps keep the archive reproducible. Pictures are stored: they are already compressed.
        def add(name, data, stored=False):
            z.writestr(zipfile.ZipInfo(name, date_time=(2026, 12, 20, 0, 0, 0)), data,
                       compress_type=zipfile.ZIP_STORED if stored else zipfile.ZIP_DEFLATED)

        add("META-INF/container.xml", CONTAINER)
        add("OEBPS/content.opf", OPF)
        add("OEBPS/toc.ncx", NCX)
        add("OEBPS/nav.xhtml", NAV)
        for pid, title, image, lines in PAGES:
            add(f"OEBPS/text/{pid}.xhtml", page(title, image, lines))
        for n in IMAGES + ["cover.jpg"]:
            add(f"OEBPS/images/{n}", (work / n).read_bytes(), stored=True)
    print(f"{epub}: {epub.stat().st_size} bytes, sha256 {hashlib.sha256(epub.read_bytes()).hexdigest()}")
    for n in IMAGES + ["cover.jpg"]:
        print(f"  {n}: {(work / n).stat().st_size} bytes, {Image.open(work / n).size}")


if args.pictures:
    args.pictures.mkdir(parents=True, exist_ok=True)
    build(args.pictures)
else:
    with tempfile.TemporaryDirectory() as tmp:
        build(Path(tmp))
