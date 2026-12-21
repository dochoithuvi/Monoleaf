"""1.5.2 automatic fallback fonts for Thai and Japanese (and Latin/Vietnamese for a Thai-only reading font)."""
import hashlib
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
ROOT = REPO / "overlay/main"
sys.path.insert(0, str(REPO / "tools"))
import build_fallback_font  # noqa: E402

runtime = (ROOT / "ui/common/drawing/font/ttf_runtime.cc").read_text()
header = (ROOT / "ui/common/drawing/font/ttf_runtime.h").read_text()
face = (ROOT / "ui/common/drawing/font/ttf_face.cc").read_text()
book_font = (ROOT / "ui/apps/book/book_font_runtime.cc").read_text()
fallback = (ROOT / "ui/home/monoleaf_font_fallback.cc").read_text()
session = (ROOT / "business/reader/book_session.cc").read_text()
raster = (ROOT / "business/reader/page_text_raster.cc").read_text()

# The built-in Thai font is compiled from the committed TTF, into the application (not font_data, so OTA works).
font = build_fallback_font.FONT.read_bytes()
assert len(font) < 32 * 1024, len(font)
generated = (ROOT / "ui/home/monoleaf_thai_font.cc").read_text()
assert generated == build_fallback_font.render_source(font), "run: python3 tools/build_fallback_font.py source"
assert hashlib.sha256(font).hexdigest() in generated
assert (REPO / "fonts/fallback/NotoSerifThai-OFL.txt").read_text().startswith("Copyright 2022 The Noto Project")
assert "NotoSans-UI-30.ef" in (REPO / "tools/build_atelier_fonts.py").read_text()  # independent UI bitmap bank

# The runtime searches the main face first, then each fallback; the face travels in the cached glyph value.
assert "kMaxFallbacks = 3" in runtime and "kFaceShift = 24" in runtime
assert re.search(r"FT_Get_Char_Index\(font\.face, codepoint\)", runtime)
assert runtime.count("FT_Get_Char_Index(") == 2  # FindGlyph only: main face, then fallbacks
assert "FindGlyph(font, codepoint)" in runtime.split("static TtfRuntimeMetric* LoadMetric", 1)[1].split("static bool LoadAdvance", 1)[0]
assert "metric.glyph = FindGlyph(font, codepoint);" in runtime
assert "font.face->glyph" not in runtime  # every glyph slot is read from the glyph's own face
assert "FT_New_Memory_Face(font.library, request.data" in runtime
# Flash-backed fallback data keeps the caller's pointer for the face lifetime.
send = runtime.split("static bool Send(", 1)[1].split("static bool GetMetrics", 1)[0]
assert re.search(r"request\.operation != TtfRuntimeOperation::kAddFallback", send)
assert "FT_Set_Pixel_Sizes(face, 0, font.size_px)" in runtime
assert "FT_Done_Face(font.fallbacks[i])" in runtime.split("TtfRuntimeOperation::kClose", 1)[1]
assert "TtfRuntimeAddFallback(TtfRuntime* font, const char* path)" in header
# Missing characters cached before a fallback was added are looked up again.
add = runtime.split("TtfRuntimeOperation::kAddFallback) {", 1)[1].split("const bool glyph_request", 1)[0]
assert "std::fill_n(font.metrics, kMetricCount, TtfRuntimeMetric{})" in add and "font.advances" in add

# The face reader keeps the reading font and its fallbacks open together.
assert "reader_sources[kReaderSources]" in face and "last_reader_source" not in face

# Every place that opens the reading TTF attaches the fallbacks before the font is used.
# Initial loading uses the background reload worker; the open worker waits for its result.
assert book_font.count("TtfRuntimeOpen(") == 2
assert book_font.count("MlAttachReaderFallbacks(") == 2
assert "MlAttachReaderFallbacks(job.ttf, job.path)" in book_font
assert "MlAttachReaderFallbacks(prepared, path)" in book_font
ensure = book_font.split("void EnsureBookFont()", 1)[1].split("bool PrepareBookFont", 1)[0]
assert "StartBookFontReload();" in ensure
assert "TtfRuntimeOpen(" not in ensure and "epdfont_open(" not in ensure

# Selection: card fonts in fonts_ttf (macOS "._" files skipped), Thai built in, Japanese only from the card.
assert "opendir(SD_PATH_FONT_SRC)" in fallback and "name[0] == '.'" in fallback
assert "TtfRuntimeAddFallbackMemory(font, kMlThaiFallbackFont, kMlThaiFallbackFontSize)" in fallback
assert fallback.index('add_file(best[0], "latin")') < fallback.index('"thai")') < fallback.index('add_file(best[2], "japanese")')
assert '"Readerly_R-Regular.ttf"' in fallback

# Cached page layouts are redone when the fallback fonts change the width of Thai, Japanese or Vietnamese text.
for cp in ("0x0E01u", "0x0E33u", "0x3042u", "0x30A2u", "0x1EC7u"):
    assert cp in session.split("FontFingerprint() const", 1)[1].split("};", 1)[0], cp

# Drawing goes through lv_font_get_glyph_dsc, which returns the fallback glyph with the main font's baseline.
assert "lv_font_get_glyph_dsc(font, &gdsc, glyph_cp, 0)" in raster
# Without OpenType shaping, a tone mark after an upper vowel (ที่ กี่ ดิ์) is stacked above it instead of hidden in it.
assert "if (mark && ReaderThaiAboveMark(cp))" in raster
assert raster.count("above_top = INT32_MAX;") == 3  # start of line, missing letter, every drawn letter
vertical = (ROOT / "business/reader/vertical_text.h").read_text()
assert "cp == 0x0E31 || (cp >= 0x0E34 && cp <= 0x0E37) || (cp >= 0x0E47 && cp <= 0x0E4E)" in vertical

# The cmap reader itself (format 4, format 12, collections, bounds) under AddressSanitizer.
with tempfile.TemporaryDirectory() as tmp:
    binary = os.path.join(tmp, "test_font_fallback")
    subprocess.run(["c++", "-std=c++17", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-I", str(ROOT),
                    str(REPO / "tools/test_font_fallback.cc"), "-o", binary], check=True)
    subprocess.run([binary, str(REPO)], check=True)

print("PASS 1.5.2 automatic Thai and Japanese fallback fonts")
