"""1.7.6: what a change of font has to do between the tap and the text: letters asked once, no files for the preview, the
chapter not laid out twice, and the next choices ready before the tap (test_font_pool.py runs those)."""
import re
import subprocess
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
ROOT = REPO / "overlay/main"
READER = ROOT / "business/reader"
nav = (ROOT / "ui/apps/book/book_nav.cc").read_text()
fonts = (ROOT / "ui/apps/book/book_font_runtime.cc").read_text()
session = (READER / "book_session.cc").read_text()
session_nav = (READER / "book_session_nav.cc").read_text()


def body(text, start):
    return text.split(start, 1)[1].split("\n}\n", 1)[0]


# Closing the Fonts sheet: the page of the new font is drawn next to the layout of its chapter, which is not stopped.
request = body(nav, "bool RequestReaderNavigation(BookNavKind kind, int value) {")
assert "from_preview = kind == BookNavKind::kRefresh && st.reader.session->HasCurrentPagePreview()" in request
assert request.index("!waits_for_structure && !from_preview") < request.index("AbortChapterLayout")
poll = body(nav, "void PollReaderPageWork() {")
assert "if (waits_for_structure || waits_for_pages) {" in poll  # 1.7.7: test_page_first.py
assert "st.reader.layout_busy.load() && !from_preview" in poll
publish = body(nav, "static void PublishReaderPage(")
assert re.search(r"if \(!result->from_preview\) \{\s+//.*\s+picture_first::Coming\(picture_first::kDrawMs\);\s+st\.reader\.session->SaveProgress\(\);", publish)
assert "result->from_preview || st.reader.session->CommitNavigation(*retired)" in publish
done = body((ROOT / "ui/apps/book/reader/book_layout_worker.cc").read_text(), "static void OnLayoutDone(")
assert done.index("DropReaderPreviewPage()") < done.index("CommitLiveRelayout(")
# A page that is kept until the sheet is closed neither stops the layout nor the fonts that are made ready.
assert "(!ready || ready->from_preview)" in poll and "(!ready || st.reader.text_outdated)" in poll

# The spare fonts: the choice wins over them, their memory goes back, and no file of the card stays open behind them.
load = body(fonts, "static void LoadFont(void* data) {")
assert load.index("TakeSpareFont(job.file, job.size)") < load.index("TtfRuntimeOpen(job.path") < load.index("TtfRuntimePrewarm(job.ttf")
assert "&job.cancelled" in load and "s_reload->cancelled.store(true)" in body(fonts, "bool PrepareBookFont(")
close = body(fonts, "static void CloseFonts(void (*close)(TtfRuntime*)) {")
assert close.index("s_spare_fonts.Drop(close);") < close.index("CloseRetiredFont(close);") < close.index("close(s_ttf_font);")
# Leaving a book does not wait for its font to be closed; deleting a font, standby and opening a book do.
assert "CloseFonts(TtfRuntimeClose);" in body(fonts, "void ReleaseBookFont(bool cancel_prepared) {")
assert "CloseFonts(CloseFontLater);" in body(fonts, "void ReleaseBookFontForLeave() {")
later = body(fonts, "static void CloseFontLater(TtfRuntime* font) {")
assert later.index("std::make_shared<SdAccessDeferredTransaction>()") < later.index("TaskExecutor::Schedule(")
assert later.index("SdAccessTransaction transaction(*access);") < later.index("TtfRuntimeClose(font);") < later.index("TaskDomain::Cleanup")
assert later.rstrip().endswith("TtfRuntimeClose(font);"), "closed right away when it cannot be left to another task"
assert nav.count("ReleaseBookFontForLeave();") == 1
assert "ReleaseBookFontForLeave();" in body(nav, "void FinishDeferredCleanup() {")
# The rest of the chapter and the spare fonts wait until the new text is on its way to the panel.
assert "!TextPictureUnderWay() &&" in poll[poll.index("PollSpareBookFonts("):][:200]
assert poll.index("s_reader_paint.done.load() && !TextPictureUnderWay() &&") < poll.index("StartLayoutWorker();")
work = body(fonts, "struct SpareFontWork {")
assert work.index("kSpareFontFreeBytes") < work.index("SdAccessTransaction transaction;") < work.index("TtfRuntimeOpen(")
assert "for_book ? TtfRuntimeUse::Reader : TtfRuntimeUse::ReaderSpare" in work and "TtfRuntimePark(font);" in work
standby = (ROOT / "ui/apps/book/book_vk.cc").read_text()
assert "ReleaseSpareBookFonts();" in body(standby, "void BookScreen::OnEnterStandby() {")
assert "SpareBookFontsBusy()" in body(standby, "void BookScreen::PollStandbyWork() {").split("return;", 1)[0]
delete = body((ROOT / "ui/apps/book/settings/book_font_multi.cc").read_text(), "static void DeleteSelectedFonts() {")
assert delete.index("ReleaseSpareBookFonts();") < delete.index("DeleteReadFontFile(file, err)")
assert "ReleaseSpareBookFonts();" in body(nav, "void OpenReadingFontStore() {")

# Previews keep one page in memory; the chapter itself still goes to the card.
assert "preview.OpenFirstPage()" in session and "preview.OpenFirstPage()" in session_nav
paginate = session.split("std::unique_ptr<GlyphMemo> letters", 1)[1].split("\n}\n", 1)[0]
assert "vertical_writing_ ? nullptr" in paginate.split(";", 1)[0]
assert paginate.count("LayoutGlyphWidth(") == 1  # through the memo everywhere else

PROGRAM = r'''
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <map>
#include <random>
#include "book_disk_cache.h"
#include "monoleaf_glyph_memo.h"

std::string SdDataBookWorkPath(const char* name, uint32_t id) {
    return std::string(FOLDER) + "/" + name + std::to_string(id);
}
static std::map<uint32_t, lv_font_glyph_dsc_t> letters;
static std::map<uint32_t, int> flaky;  // answers "missing" this many times first
static int asked = 0;
bool lv_font_get_glyph_dsc(const lv_font_t*, lv_font_glyph_dsc_t* out, uint32_t cp, uint32_t) {
    ++asked;
    auto wait = flaky.find(cp);
    if (wait != flaky.end() && wait->second > 0) return --wait->second, false;
    const auto found = letters.find(cp);
    if (found == letters.end()) return false;
    *out = found->second;
    return true;
}
uint16_t lv_font_get_glyph_width(const lv_font_t* font, uint32_t cp, uint32_t) {
    lv_font_glyph_dsc_t glyph{};
    return lv_font_get_glyph_dsc(font, &glyph, cp, 0) ? glyph.adv_w : 0;
}
static Page MakePage(const char* text) {
    Page page;
    page.items.emplace_back();
    page.items.back().text = text;
    return page;
}

int main() {
    std::mt19937 random(5);
    lv_font_t font{};
    font.line_height = 40;
    std::vector<uint32_t> cps;
    for (uint32_t cp = 0x20; cp < 0x180; ++cp) cps.push_back(cp);
    for (uint32_t cp = 0x1EA0; cp < 0x1F00; ++cp) cps.push_back(cp);
    for (int i = 0; i < 900; ++i) cps.push_back(0x4E00 + random() % 5000);  // far more than the memo has room for
    for (uint32_t cp : cps) {
        if (random() % 20 == 0) continue;  // the font lacks this one
        lv_font_glyph_dsc_t glyph{};
        glyph.adv_w = 5 + random() % 40, glyph.box_w = random() % 45, glyph.box_h = random() % 45;
        glyph.ofs_x = int(random() % 9) - 4, glyph.ofs_y = int(random() % 9) - 4;
        letters[cp] = glyph;
        if (random() % 30 == 0) flaky[cp] = 1;
    }
    // The memo gives what the font gives, whatever shares its place, and never remembers a missing letter.
    const auto known = letters;
    for (int gap : {0, 2, -1}) {
        GlyphMemo memo;
        const auto width_of = [&](uint32_t cp) { return lv_coord_t(lv_font_get_glyph_width(&font, cp, 0)) + gap; };
        TextSpacingState plain, quick;
        for (int i = 0; i < 60000; ++i) {
            const uint32_t cp = cps[random() % cps.size()];
            const auto* entry = memo.Get(&font, cp, width_of);
            const auto truth = known.find(cp);
            if (truth == known.end()) { assert(!entry); continue; }
            if (!entry) continue;  // could not be read this time; the caller asks the font as before
            assert(entry->cp == cp && entry->width == truth->second.adv_w + gap);
            const auto shape = entry->glyph;
            ObserveTextGlyph(quick, &font, cp, shape, true, gap);
            ObserveTextGlyph(plain, &font, cp, gap);
            assert(plain.capacity == quick.capacity && plain.slots == quick.slots && plain.known == quick.known &&
                   plain.tail_blank == quick.tail_blank);
            if (i % 40 == 0) plain = quick = {};
        }
        assert(!memo.Get(nullptr, 'a', width_of));
    }
    {   // A page of a book: 80 different letters are asked for twice each (shape and width), not once per character.
        GlyphMemo memo;
        flaky.clear();
        for (uint32_t cp = 'a'; cp < 'a' + 80; ++cp) letters[cp].adv_w = 20;
        asked = 0;
        for (int i = 0; i < 20000; ++i) {
            assert(memo.Get(&font, 'a' + i % 80, [&](uint32_t cp) { return lv_font_get_glyph_width(&font, cp, 0); }));
        }
        assert(asked == 160);
    }
    {   // The preview: the first page is kept, the rest is counted, the card is not touched.
        BookPageStore store;
        assert(store.OpenFirstPage() && store.Good() && store.empty());
        for (const char* text : {"first", "second", "third"}) assert(store.Push(MakePage(text)));
        assert(store.Finish() && store.Good() && store.size() == 3 && store[0].items[0].text == "first" && store.Good());
        BookPageStore moved(std::move(store));
        assert(moved.size() == 3 && moved[0].items[0].text == "first" && store.empty());
        // Reused for a chapter it writes its pages again.
        assert(moved.Open("/book"));
        for (const char* text : {"one", "two", "three", "four"}) assert(moved.Push(MakePage(text)));
        assert(moved.Finish() && moved.size() == 4 && moved[3].items[0].text == "four" && moved[0].items[0].text == "one");
        BookPageStore counted;
        assert(counted.Open("/book", true) && counted.Push(MakePage("x")) && counted.Finish() && counted.size() == 1);
        // A page that is not there is an error, not an empty page.
        BookPageStore preview;
        assert(preview.OpenFirstPage() && preview.Push(MakePage("a")) && preview.Push(MakePage("b")) && preview.Finish());
        preview[1];
        assert(!preview.Good());
    }
    std::puts("PASS: a font change asks each letter once and its preview needs no file");
}
'''
with tempfile.TemporaryDirectory() as folder:
    tmp = Path(folder)
    (tmp / "infra/image").mkdir(parents=True)
    (tmp / "infra/storage").mkdir(parents=True)
    (tmp / "work").mkdir()
    (tmp / "infra/image/image_decode.h").write_text("#pragma once\n")
    (tmp / "infra/storage/sd_data_layout.h").write_text(
        "#pragma once\n#include <cstdint>\n#include <string>\nstd::string SdDataBookWorkPath(const char*, uint32_t);\n")
    (tmp / "config.h").write_text("#pragma once\n#define BOARD_READER_AA_STRENGTH_DEFAULT 1\n"
                                  "#define BOARD_READER_LINE_SPACING_PERCENT 150\n#define BOARD_READER_PARA_GAP_DEFAULT 8\n")
    (tmp / "book_read_error.h").write_text(
        "#pragma once\n#include <esp_heap_caps.h>\nenum class BookReadError { kNone, kInvalidData, kFileIo, kCacheIo, "
        "kNoMemory, kCancelled, kUnsupported };\n")
    (tmp / "text_encoding.h").write_text(
        "#pragma once\n#include <cstddef>\n#include <cstdint>\n"
        "inline size_t Utf8Next(const uint8_t* p, size_t n, uint32_t* cp) { return n ? *cp = *p, 1 : 0; }\n")
    (tmp / "lvgl.h").write_text(
        "#pragma once\n#include_next <lvgl.h>\n"
        "bool lv_font_get_glyph_dsc(const lv_font_t*, lv_font_glyph_dsc_t*, uint32_t, uint32_t);\n"
        "uint16_t lv_font_get_glyph_width(const lv_font_t*, uint32_t, uint32_t);\n")
    (tmp / "test.cc").write_text(PROGRAM)
    subprocess.run(["c++", "-std=c++20", "-O1", "-g", "-w", "-fsanitize=address,undefined",
                    "-fno-sanitize-recover=undefined", "-fno-sanitize=nonnull-attribute", f'-DFOLDER="{tmp / "work"}"', "-I", str(tmp),
                    "-I", str(REPO / "tools/stubs_ttf"), "-I", str(ROOT), "-I", str(READER), str(tmp / "test.cc"),
                    str(READER / "book_disk_cache.cc"), "-o", str(tmp / "test")], check=True)
    subprocess.run([str(tmp / "test")], check=True, timeout=100)
    assert not list((tmp / "work").iterdir()), "work files are removed"
