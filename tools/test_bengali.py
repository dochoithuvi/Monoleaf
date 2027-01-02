"""1.9.3: Bengali. Clusters are cut, put together, laid out and drawn as they should be.

testdata/bengali/shaped.tsv holds what HarfBuzz makes of each word with the font next to it: glyphs and their places in font
units. The firmware has its own small shaper, and must come to the same. The font is Noto Sans Bengali (OFL).
"""
import shutil
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
ROOT = REPO / "overlay/main"
READER = ROOT / "business/reader"
FONT = ROOT / "ui/common/drawing/font"
DATA = REPO / "tools/testdata/bengali"
FREETYPE = Path("/usr/include/freetype2")
CHECK = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
MORE_LVGL = """
inline void lv_draw_buf_init(lv_draw_buf_t* b, uint32_t w, uint32_t h, int cf, uint32_t stride, void* data, uint32_t size) {
    *b = {{uint32_t(cf), w, h, stride}, size, static_cast<uint8_t*>(data)};
}
inline bool lv_font_get_glyph_dsc(const lv_font_t* f, lv_font_glyph_dsc_t* d, uint32_t cp, uint32_t next) {
    *d = {};
    const bool ok = f->get_glyph_dsc(f, d, cp, next);
    d->resolved_font = f;
    return ok;
}
inline uint16_t lv_font_get_glyph_width(const lv_font_t* f, uint32_t cp, uint32_t next) {
    lv_font_glyph_dsc_t d{};
    return lv_font_get_glyph_dsc(f, &d, cp, next) ? d.adv_w : 0;
}
inline const void* lv_font_get_glyph_bitmap(lv_font_glyph_dsc_t* d, lv_draw_buf_t* b) {
    return d->resolved_font->get_glyph_bitmap(d, b);
}
"""


def build(folder, name, sources, flags):
    binary = str(folder / name)
    subprocess.run(["c++", "-std=c++20", "-O1", "-g", "-Wall", "-Wextra", "-Wno-unused-parameter",
                    "-Wno-missing-field-initializers", *flags, "-pthread", "-I", str(folder), "-I", str(REPO / "tools/stubs_ttf"),
                    "-I", str(ROOT), "-I", str(FREETYPE), *map(str, sources), "-o", binary,
                    *(["-lfreetype"] if "-DFONTS" in flags else [])], check=True)
    return binary


def run(*command):
    result = subprocess.run([str(part) for part in command], capture_output=True, text=True, timeout=110)
    assert result.returncode == 0, result.stdout[-2000:] + result.stderr[-4000:]
    return result.stdout


def compare(binary, folder):
    expected = [line.split("\t") for line in (DATA / "shaped.tsv").read_text(encoding="utf-8").splitlines()]
    (folder / "words.txt").write_text("".join(word + "\n" for word, _, _ in expected), encoding="utf-8")
    shaped = run(binary, "shape", DATA / "NotoSansBengali-Regular.ttf", folder / "words.txt").splitlines()
    assert len(shaped) == len(expected) > 300
    for (word, glyphs, width), line in zip(expected, shaped):
        pen, mine = 0, []
        for cluster in line.split("|"):
            parts, advance = cluster.split(";")
            for part in parts.split():
                glyph, x, y = map(int, part.split(","))
                mine.append(f"{glyph},{pen + x},{y}")
            pen += int(advance)
        assert " ".join(mine) == glyphs and pen == int(width), (word, glyphs, " ".join(mine), width, pen)
    return f"bengali shaping: {len(expected)} words as HarfBuzz"


# The build's dependency check knows only these three names of FreeType for a header.
for line in (FONT / "ttf_runtime.cc").read_text(encoding="utf-8").splitlines():
    assert not line.startswith("#include FT_") or line.split()[1] in ("FT_FREETYPE_H", "FT_ADVANCES_H", "FT_MODULE_H"), line

scope = {"__file__": __file__}
exec((REPO / "tools/test_text_styles.py").read_text().split('program = r"""')[0], scope)
with tempfile.TemporaryDirectory() as temp, ThreadPoolExecutor() as pool:
    folder = Path(temp)
    for name, text in scope["stubs"].items():
        if name in ("esp_heap_caps.h", "esp_log.h", "infra/diagnostics/firmware_memory.h"):
            continue  # tools/stubs_ttf has them
        (folder / name).parent.mkdir(parents=True, exist_ok=True)
        (folder / name).write_text(text)
    (folder / "lvgl.h").write_text((REPO / "tools/stubs_ttf/lvgl.h").read_text() + MORE_LVGL)
    (folder / "page_text_raster.h").write_text((READER / "page_text_raster.h").read_text())
    for name in ("reader_types.h", "monoleaf_word_hints.h", "monoleaf_text_styles.h", "vertical_text.h", "text_spacing.h",
                 "reader_letters.h", "bengali_letters.h", "page_text_raster.cc"):
        shutil.copy(READER / name, folder / name)
    (folder / "infra").mkdir(exist_ok=True)
    shutil.copy(ROOT / "infra/mono_ink.h", folder / "infra/mono_ink.h")
    test = REPO / "tools/test_bengali.cc"
    letters = pool.submit(build, folder, "letters", [test], CHECK)
    if (FREETYPE / "ft2build.h").exists():
        fonts = build(folder, "fonts", [test, folder / "page_text_raster.cc", FONT / "monoleaf_shaper.cc", FONT / "ttf_runtime.cc", FONT / "monoleaf_letter_file.cc",
                                        FONT / "ttf_face.cc"], ["-DFONTS", *CHECK])
        noto, latin = DATA / "NotoSansBengali-Regular.ttf", REPO / "fonts/library/Alegreya-Regular.ttf"
        jobs = [pool.submit(compare, fonts, folder), pool.submit(run, fonts, "break", noto), pool.submit(run, fonts, "page", noto, latin)]
        for job in jobs:
            print(job.result().strip())
    else:
        print("no FreeType headers here: the part with real fonts was not run")
    print(run(letters.result(), "letters").strip())
