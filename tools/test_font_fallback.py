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
assert "kMaxFallbacks = 4" in runtime and "kFaceShift = 24" in runtime
assert re.search(r"FT_Get_Char_Index\(font\.face, codepoint\)", runtime)
assert runtime.count("FT_Get_Char_Index(") == 4  # FindGlyph (main face, then fallbacks), and the face for Bengali clusters
assert "FindGlyph(font, codepoint)" in runtime.split("static TtfRuntimeMetric* LoadMetric", 1)[1].split("static bool LoadAdvance", 1)[0]
assert "metric.glyph = FindGlyph(font, codepoint);" in runtime
assert "font.face->glyph" not in runtime  # every glyph slot is read from the glyph's own face
assert "FT_New_Memory_Face(font.library, request.data" in runtime
# Flash-backed fallback data keeps the caller's pointer for the face lifetime.
send = runtime.split("static bool Send(", 1)[1].split("static bool GetMetrics", 1)[0]
assert re.search(r"request\.operation != TtfRuntimeOperation::kAddFallback", send)
assert "kSlowFontRequestTimeoutUs" in send
assert "request.operation == TtfRuntimeOperation::kOpen ||" in send
assert "request.operation == TtfRuntimeOperation::kAddFallback;" in send
assert "esp_timer_get_time() - started_us >= timeout_us" in send
assert "FT_Set_Pixel_Sizes(face, 0, font.size_px)" in runtime
assert "FT_Done_Face(font.fallbacks[i])" in runtime.split("TtfRuntimeOperation::kClose", 1)[1]
assert "TtfRuntimeAddFallback(TtfRuntime* font, const char* path)" in header
# Missing characters cached before a fallback was added are looked up again.
add = runtime.split("TtfRuntimeOperation::kAddFallback) {", 1)[1].split("const bool glyph_request", 1)[0]
assert "std::fill_n(font.metrics, kMetricCount, TtfRuntimeMetric{})" in add and "font.advances" in add

# The face reader keeps the reading font and its fallbacks open together.
assert "reader_sources[kReaderSources]" in face and "last_reader_source" not in face

# Every place that opens the reading TTF attaches the fallbacks before the font is used.
assert book_font.count("TtfRuntimeOpen(") == 4
assert book_font.count("MlAttachReaderFallbacks(") == 4
assert book_font.count("/*spare=*/") == 1 == book_font.split("struct SpareFontWork {", 1)[1].split("\n};", 1)[0].count("/*spare=*/!for_book")
assert "MlAttachReaderFallbacks(job.ttf, job.path)" in book_font
assert "MlAttachReaderFallbacks(prepared, path)" in book_font
# The first open of a book loads the font in the background and the open worker waits for the result.
begin = book_font.split("void BeginBookFontLoad()", 1)[1].split("bool PrepareBookFont", 1)[0]
assert "StartBookFontReload();" in begin and "TtfRuntimeOpen(" not in begin and "epdfont_open(" not in begin
# Waking from standby and reopening after a settings change use the font right away. Loaded in the background there,
# the open chapter would first get a stand-in font and then be laid out again on every wake.
ensure = book_font.split("void EnsureBookFont()", 1)[1].split("void BeginBookFontLoad()", 1)[0]
assert "StartBookFontReload" not in ensure and "TtfRuntimeOpen(path" in ensure and "epdfont_open(kBookFontPath)" in ensure
reload_font = book_font.split("bool ReloadBookFont() {", 1)[1].split("bool StartBookFontReload() {", 1)[0]
assert "EnsureBookFont();" in reload_font and "BeginBookFontLoad" not in reload_font
body = (ROOT / "ui/apps/book/reader/book_reader_body.cc").read_text()
create = body.split("lv_obj_t* CreateReaderScreen(", 1)[1]
assert "BeginBookFontLoad();" in create and "EnsureBookFont();" not in create and "QueueReaderOpen();" in create
wake = (ROOT / "ui/apps/book/book_vk.cc").read_text().split("void BookScreen::PollStandbyWork() {", 1)[1]
assert wake.index("EnsureBookFont();") < wake.index("session->SetFont(BookLayoutFont(), BookFont());")
# A book whose first open was cut off by standby is opened after waking; a failed open is not repeated by itself.
assert wake.index("standby_paused = st.reader.standby_detached = false;") < wake.index("ResumeQueuedReaderOpen();")
opener = (ROOT / "ui/apps/book/reader/book_open_worker.cc").read_text()
start = opener.split("void StartOpenWorkerWhenFontReady() {", 1)[1].split("\n}", 1)[0]
assert "if (!s_open_queued ||" in start and "BookFontReloadBusy()" in start
assert start.index("s_open_queued = false;") < start.index("StartOpenWorker(st.shelf.selected);")
vector_load = book_font.split("} else if (job.size > 0) {", 1)[1].split("} else {", 1)[0]
assert "job.initial" in vector_load
assert "epdfont_open(kBookFontPath)" in vector_load
assert "epdfont_open(kBookFontPathAlt)" in vector_load

# Selection: card fonts in fonts_ttf (macOS "._" files skipped), Thai built in, Japanese only from the card.
assert "opendir(SD_PATH_FONT_SRC)" in fallback and "name[0] == '.'" in fallback
assert "TtfRuntimeAddFallbackMemory(font, kMlThaiFallbackFont, kMlThaiFallbackFontSize)" in fallback
assert fallback.index('add_file(best[0], "latin")') < fallback.index('"thai")') < fallback.index('add_file(best[2], "japanese")') < fallback.index('add_file(best[3], "bengali")')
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

# 1.5.8: the choice is kept in the book cache and refreshed on the storage worker, not listed on every open.
assert 'SD_PATH_BOOK_CACHE "/ml_font_fallback.tsv"' in fallback
assert "FindPickLocked(BaseName(primary_path), info)" in fallback
assert "TaskDomain::Storage" in fallback and "ScheduleRefresh(primary_path, kRefreshDelayUs)" in fallback
refresh = fallback.split("void RefreshPick(", 1)[1].split("\nvoid QueueRefreshNow", 1)[0]
scan_at = refresh.index("ListFonts(table")
assert refresh.rindex("std::lock_guard<std::mutex> lock(s_mutex);", 0, scan_at) < refresh.rindex("listing = s_listing;", 0, scan_at)
assert "MlPrewarmReaderFallbacks(reading_path.c_str())" in (ROOT / "ui/home/home_minimal.cc").read_text()
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp) / "card"
    (root / "fonts_ttf").mkdir(parents=True)
    (root / "cache").mkdir()
    (root / "fonts_ttf/Bookerly-Regular.ttf").write_bytes(bytes([1]))   # Latin only
    (root / "fonts_ttf/MiSans-Normal.ttf").write_bytes(bytes([5]))      # Latin + Japanese
    (root / "fonts_ttf/._MiSans-Normal.ttf").write_bytes(bytes([7]))    # macOS side file, skipped
    binary = os.path.join(tmp, "test_font_fallback_cache")
    subprocess.run(["c++", "-std=c++17", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                    f'-DTEST_ROOT="{root}"', "-I", str(REPO / "tools/stubs_font_fallback"), "-I", str(ROOT),
                    str(REPO / "tools/test_font_fallback_cache.cc"), str(ROOT / "ui/home/monoleaf_font_fallback.cc"),
                    "-o", binary], check=True)
    for phase in ("first", "restart"):
        subprocess.run([binary, phase], check=True)
    (root / "cache/ml_font_fallback.tsv").unlink()
    subprocess.run([binary, "prewarm"], check=True)
    # A cache written before 1.7.8 (with names) is used as it is.
    saved = root / "cache/ml_font_fallback.tsv"
    rows = [line for line in saved.read_text().splitlines() if line.startswith("K\t")]
    assert len(rows) == 3 and saved.read_text().count("Bookerly-Regular.ttf") == 1
    names = sorted(p.name for p in (root / "fonts_ttf").iterdir() if not p.name.startswith("."))
    old = ["# old"]
    for name in names:
        info = (root / "fonts_ttf" / name).stat()
        old.append(f"C\t{name}\t{info.st_size}\t{int(info.st_mtime)}\t{(root / 'fonts_ttf' / name).read_bytes()[0]}")
    old += ["\t".join(line.split("\t")[:8]) for line in saved.read_text().splitlines() if line.startswith("P\t")]
    saved.write_text("\n".join(old) + "\n")
    subprocess.run([binary, "old_cache"], check=True)
    for phase in ("many", "many_restart"):
        subprocess.run([binary, phase], check=True)

print("PASS 1.5.2 automatic Thai and Japanese fallback fonts")
