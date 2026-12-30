"""Line breaks of the reader: an opening quote or bracket stays with its word.

Compiles the real EPUB and TXT line loops, cut out of book_session.cc, and runs them over many widths. No text may be
lost or repeated, and every line must still know where it starts in the book (progress, bookmarks, styles).
"""
from pathlib import Path
import math
import struct
import subprocess
import sys
import tempfile

reader = Path(__file__).resolve().parents[1] / "overlay/main/business/reader"
session = (Path(sys.argv[1]) if len(sys.argv) > 1 else reader / "book_session.cc").read_text()


def cut(start, end, after=0):
    begin = session.index(start, after)
    return session[begin:session.index(end, begin)]


epub_at = session.index("bool BookSession::PaginateSourceChapter(")
txt_at = session.index("bool BookSession::FillTxtLivePreview(")
parts = {
    "@STREAM@": cut("struct BookSessionTxtByteStream {", "// 在现有回填缓冲内有界探测逻辑行"),
    "@STRIP@": cut("static void StripLeadingParaWs(", "static bool FlushLineToPage("),
    "@EPUB_LINES@": cut("    // Monoleaf: every character needs its letter several times.", "    bool first = true, inserted = false", epub_at),
    "@EPUB_LOOP@": cut("            const auto* data = reinterpret_cast<const uint8_t*>(block.text.data());",
                        "            if (illustration_placeholder && page_images_mode_", epub_at),
    "@TXT_LOOP@": cut("    int row = 0;\n    lv_coord_t y = 0;\n    std::string line;",
                       "    if (live_preview_page_.items.empty()) {", txt_at),
}

program = r"""
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <memory>
#include <new>
#include <random>
#include <string>
#include <vector>
#include "text_spacing.h"
#include "monoleaf_glyph_memo.h"
#include "hyphenation.h"
#define ESP_LOGE(...) ((void)0)
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_INTERNAL 4
static void* heap_caps_malloc(size_t n, int) { return malloc(n); }
static void heap_caps_free(void* p) { free(p); }
static size_t heap_caps_get_free_size(int) { return 1 << 20; }
static void vTaskDelay(int) {}
static constexpr const char* TAG = "test";
static constexpr size_t kTxtReadChunk = 1024;
static constexpr uint32_t kMaxLineSourceBytes = 512;
enum class BookReadError { kNone, kInvalidData, kFileIo, kNoMemory, kCancelled };
enum class ContentKind { kText, kImage };
enum class TxtHeadingKind { kNone, kChapter, kSubtitle };
struct TextStyleRun { uint32_t begin; uint8_t style; };
static size_t Gb18030Next(const uint8_t* p, size_t n, uint32_t* cp) {  // the two quotes of GBK are enough here
    assert(n >= 2 && p[0] == 0xA1 && (p[1] == 0xB0 || p[1] == 0xB1));
    *cp = p[1] == 0xB0 ? 0x201C : 0x201D;
    return 2;
}
static bool IsTxtParaIndentWs(uint32_t cp) { return cp == ' ' || cp == '\t' || cp == 0xA0u || cp == 0x3000u; }
@STRIP@
@STREAM@
struct PageItem {
    ContentKind kind = ContentKind::kText;
    bool para_indent = false, para_gap_before = false, chapter_title = false, justify = false, hyphenated = false;
    std::string text;
    uint32_t begin = 0, end = 0;
};
struct Page { std::vector<PageItem> items; };
struct Layout {
    int count;
    int CellHeight(int) const { return 1; }
};
struct Detector {
    void BlankLine() {}
    bool MayStart(uint32_t) { return false; }
    TxtHeadingKind Classify(const std::string&, bool, uint32_t, bool) { return TxtHeadingKind::kNone; }
};
using TxtChapterDetector = Detector;
static TxtHeadingKind KnownTxtHeading(int, uint32_t, const std::string&) { return TxtHeadingKind::kNone; }
static bool ProbeTxtParagraph(BookSessionTxtByteStream&, uint32_t, std::string&, bool&) { return false; }
static bool SplitChapterHeading(const std::string&, std::string&, std::string&) { return false; }
static std::string FormatChapterHeadingDisplay(const std::string& s) { return s; }
static int ReaderParagraphGap(int gap, bool) { return gap; }
struct Style { bool hyphenation = false; int letter_gap = 0; int word_gap = 0; bool inline_images = true; bool justify = true; };

static bool Glyph(const lv_font_t*, lv_font_glyph_dsc_t* d, uint32_t cp) {
    d->adv_w = 10;
    d->box_w = cp == ' ' ? 0 : 8;
    d->ofs_x = 1;
    return true;
}
static const lv_font_t kFont{24, 0, Glyph};
static lv_font_glyph_dsc_t Shape(const lv_font_t* font, uint32_t cp) {
    lv_font_glyph_dsc_t glyph;
    font->dsc(font, &glyph, cp);
    return glyph;
}

// The letters of real fonts, measured from their files.
struct Letter { uint32_t cp; int adv, ofs, box; };
struct RealFont { const char* name; int size; lv_font_t font; std::vector<Letter> letters; };
static bool RealGlyph(const lv_font_t* font, lv_font_glyph_dsc_t* d, uint32_t cp);
static const std::vector<RealFont> kRealFonts = {
@REAL_FONTS@
};
static bool RealGlyph(const lv_font_t* font, lv_font_glyph_dsc_t* d, uint32_t cp) {
    for (const auto& real : kRealFonts) {
        if (&real.font != font) continue;
        for (const auto& letter : real.letters) {
            if (letter.cp != cp) continue;
            d->adv_w = letter.adv, d->ofs_x = letter.ofs, d->box_w = letter.box;
            return true;
        }
    }
    *d = {};
    return false;
}

struct Reader {
    int viewport_w_ = 0, viewport_h_ = 1 << 30, para_gap_ = 0, indent = 0;
    bool vertical_writing_ = false;
    Style text_style_;
    const lv_font_t* glyph_font_ = &kFont;
    ReaderHyphPatterns hyph_patterns;
    std::atomic<bool> background_paused_{false};
    uint32_t chapter_layout_generation_ = 0;
    const Reader* navigation_source_ = nullptr;
    const std::atomic<bool>* navigation_cancelled_ = nullptr;
    mutable BookReadError error_ = BookReadError::kNone;
    Page live_preview_page_;
    uint32_t live_preview_next_off_ = 0, txt_range_end_ = 0;
    bool live_preview_next_at_para_start_ = false, live_preview_has_next_ = false;

    lv_coord_t LayoutGlyphWidth(uint32_t cp) const {
        return glyph_font_ == &kFont ? 10 : TextStep(TextGlyphAdvance(Shape(glyph_font_, cp)), cp,
                                                    {text_style_.letter_gap, text_style_.word_gap});
    }
    lv_coord_t LayoutIndentWidth() const { return indent; }
    lv_coord_t LayoutLineHeight() const { return 24; }
    int TocEntries() const { return 0; }

    struct Block { std::string text; bool continues = false, chapter_title = false; };
    std::vector<PageItem> Epub(const std::vector<Block>& blocks) {
        const ReaderHyphPatterns hyph = hyph_patterns;
        std::vector<PageItem> built, cur;
        const Layout layout{1 << 30};
        lv_coord_t y = 0, line_w = 0;
        const lv_coord_t line_h = LayoutLineHeight();
        int row = 0;
        bool previous_title = false, first_line = true, page_limit_reached = false;
        const bool illustration_placeholder = false, preview = false;
        const size_t page_limit = SIZE_MAX;
        const auto enough = [] { return false; };  // 1.7.7
        std::string line;
        VerticalBreakState breaks;
        TextSpacingState spacing;
        uint32_t block_index = 0, offset = 0, line_begin = 0, raw_chapter = 0;
        uint64_t block_content_offset = 0;
        size_t glyphs = 0;
        std::vector<TextStyleRun> styles;
        const auto* owner = this;
        const uint32_t generation = 0;
        const std::atomic<bool>* cancelled = nullptr;
        auto apply_epub_breaks = [](bool) { return true; };
        auto FlushLineToPage = [](std::string& line, std::vector<PageItem>& built, auto&, int&, const Layout&, int&,
                                  int, bool indent, bool, bool, uint32_t, uint32_t begin, uint32_t end, bool justify,
                                  bool hyphenated, bool, uint32_t, uint64_t, const std::vector<TextStyleRun>*) {
            if (!line.empty()) {
                PageItem item;
                item.text = line;
                item.para_indent = indent;
                item.justify = justify;
                item.hyphenated = hyphenated;
                item.begin = begin;
                item.end = end;
                built.push_back(item);
            }
            line.clear();
            return true;
        };
@EPUB_LINES@
        auto consume = [&](const Block& block) {
@EPUB_LOOP@
            return true;
        };
        for (const auto& block : blocks) {
            const bool ok = consume(block);
            assert(ok);
        }
        return built;
    }

    bool TxtPage(FILE* fp, bool gbk, uint32_t byte_off, bool at_para_start, int rows) {
        live_preview_page_ = {};
        live_preview_has_next_ = false;
        std::rewind(fp);
        std::fseek(fp, byte_off, SEEK_SET);
        BookSessionTxtByteStream stream;
        assert(stream.InitBuf());
        stream.fp = fp;
        stream.as_gb18030 = gbk;
        stream.file_base = byte_off;
        const lv_coord_t indent_w = LayoutIndentWidth();
        const Layout layout{rows};
        auto SessionHyphPatterns = [&](const Style&, bool, void*) { return hyph_patterns; };
@TXT_LOOP@
        return true;
    }
    std::vector<PageItem> Txt(const std::string& text, bool gbk, int rows) {
        FILE* fp = fmemopen(const_cast<char*>(text.data()), text.size(), "rb");
        assert(fp);
        txt_range_end_ = text.size();
        std::vector<PageItem> all;
        uint32_t off = 0;
        bool para = true;
        for (size_t pages = 0;; ++pages) {
            assert(pages <= text.size());
            const bool ok = TxtPage(fp, gbk, off, para, rows);
            assert(ok);
            for (auto& item : live_preview_page_.items) all.push_back(item);
            if (!live_preview_has_next_) break;
            assert(live_preview_next_off_ > off);
            off = live_preview_next_off_;
            para = live_preview_next_at_para_start_;
        }
        std::fclose(fp);
        return all;
    }
};

static bool Opening(uint32_t cp) {
    return cp == '(' || cp == '[' || cp == 0x201C || cp == 0x2018 || cp == 0xAB || cp == 0x201E;
}
static std::vector<uint32_t> Decode(const std::string& s) {
    std::vector<uint32_t> out;
    for (size_t i = 0; i < s.size();) {
        uint32_t cp = 0;
        i += Utf8Next(reinterpret_cast<const uint8_t*>(s.data()) + i, s.size() - i, &cp);
        out.push_back(cp);
    }
    return out;
}
static std::string Squeeze(const std::string& s) {
    std::string out;
    for (char c : s) if (c != ' ' && c != '\n') out += c;
    return out;
}
static size_t left_alone = 0, lines_seen = 0;
static void Check(const std::vector<PageItem>& lines, const std::string& source, int width, bool offsets) {
    std::string joined;
    for (size_t n = 0; n < lines.size(); ++n) {
        std::string text = lines[n].text;
        const auto cps = Decode(text);
        ++lines_seen;
        // Straight quotes open or close: one that follows a space opens.
        const uint32_t last = cps.back();
        const auto earlier = offsets && cps.size() == 1 ? Decode(source.substr(0, lines[n].begin)) : cps;
        const uint32_t before = offsets && cps.size() == 1 ? (earlier.empty() ? ' ' : earlier.back())
                                : cps.size() > 1           ? cps[cps.size() - 2]
                                                           : 0;
        const bool closes = ReaderEnglishLetter(before) || before == 0xBB;  // „Wort“
        if (offsets && n + 1 < lines.size() && !lines[n].hyphenated &&
            ((Opening(last) && !(last == 0x201C && closes)) || ((last == '"' || last == '\'') && before == ' '))) {
            ++left_alone;
        }
        assert(cps.front() != ' ' && cps.back() != ' ');
        if (MakeTextLineSpacing(&kFont, text, width * 10, false).width > width * 10) {  // as drawn, marks squeezed in
            std::cerr << "too wide for " << width << ": " << text << "\n" << source << "\n";
            std::abort();
        }
        if (lines[n].hyphenated) text.pop_back();
        if (offsets) assert(source.compare(lines[n].begin, text.size(), text) == 0 && lines[n].begin < lines[n].end);
        joined += text;
    }
    if (Squeeze(joined) != Squeeze(source)) {
        std::cerr << "width " << width << "\n" << source << "\n" << joined << "\n";
        std::abort();
    }
}
static size_t tightened = 0;
// The word spaces of a line, as page_text_raster.cc draws them. None may lose more than a third of its width.
static void CheckSpaces(const RealFont& real, const std::string& text, int width) {
    const auto spacing = MakeTextLineSpacing(&real.font, text, width, false);
    if (spacing.width > width) {
        std::cerr << real.name << " " << real.size << " too wide for " << width << ": " << text << "\n";
        std::abort();
    }
    if (spacing.shrink == 0) return;
    ++tightened;
    TextSpacingState state;
    int pen = 0, space_at = 0, space = 0;
    for (uint32_t cp : Decode(text)) {
        const auto glyph = Shape(&real.font, cp);
        ObserveTextGlyph(state, &real.font, cp, glyph);
        const int x = pen + spacing.Offset(state.slots, state.capacity);
        if (space != 0 && x - space_at < space - space / 3) {
            std::cerr << real.name << " " << real.size << " at " << width << ": space " << x - space_at << " of " << space
                      << " in " << text << "\n";
            std::abort();
        }
        space = cp == ' ' ? glyph.adv_w : 0;
        space_at = x;
        pen += TextGlyphAdvance(glyph);
    }
}
static std::string Replace(std::string s, const std::string& a, const std::string& b) {
    for (size_t at = 0; (at = s.find(a, at)) != std::string::npos; at += b.size()) s.replace(at, a.size(), b);
    return s;
}
static void Same(const std::vector<PageItem>& a, const std::vector<PageItem>& b) {
    bool same = a.size() == b.size();
    for (size_t i = 0; same && i < a.size(); ++i) same = a[i].text == b[i].text && a[i].justify == b[i].justify;
    if (!same) {
        for (const auto* lines : {&a, &b}) {
            std::cerr << "---\n";
            for (const auto& item : *lines) std::cerr << item.justify << " " << item.text << "\n";
        }
        std::abort();
    }
}
// Parts of a long paragraph, ended anywhere but inside a word, as the HTML reader does.
static std::vector<Reader::Block> Parts(const std::string& s, std::mt19937& rng) {
    std::vector<Reader::Block> out;
    size_t from = 0;
    for (size_t i = 1; i < s.size(); ++i) {
        const auto lead = [](char c) { return static_cast<unsigned char>(c) < 0x80; };
        if (rng() % 6 == 0 && lead(s[i]) && lead(s[i - 1]) && ReaderWordStart(s, i) == i) {
            out.push_back({s.substr(from, i - from), true});
            from = i;
        }
    }
    out.push_back({s.substr(from), false});
    return out;
}

int main() {
    const auto patterns = ReaderBuiltinHyphPatterns("en");
    assert(patterns.valid());
    std::mt19937 rng(11);
    Reader r;
    // The page from the report.
    r.viewport_w_ = 340;
    auto lines = r.Epub({{"glint of gold. My heart seizes. “No! It’s not safe for you here!”"}});
#ifndef BASELINE
    assert(lines.size() == 2 && lines[0].text == "glint of gold. My heart seizes." &&
           lines[1].text == "“No! It’s not safe for you here!”");
    // A word wider than the line is split with its quote, which never stands alone.
    r.viewport_w_ = 100;
    for (bool hyphen : {false, true}) {
        r.text_style_.hyphenation = hyphen;
        for (const auto& l : {r.Epub({{"so “Donaudampfschifffahrt"}}), r.Txt("so “Donaudampfschifffahrt", false, 99)}) {
            assert(l[0].text == "so" && l[1].text == (hyphen ? "“Donaudam-" : "“Donaudamp"));
        }
    }
    r.text_style_.hyphenation = false;
#endif
    const std::vector<std::string> texts = {
        "He said “No” and (then) left [with] \"every\" 'single' «mot» „Wort“ behind him, “‘No,’ she said,” he added.",
        "She ran — “quickly” — to the well-known (and very old) house… “Interesting,” said the extraordinary man.",
        "Anh ấy nói: “Không được đâu!” rồi (vội vàng) bước đi, “‘Thật không?’ cô hỏi” và cười.",
        "See www.example.com/some/long-path (or “https://example.org/index.html”) for details, don't wait.",
        "“Incomprehensibilities” (counterrevolutionaries) “‘uncharacteristically’”",
        "“Start of a paragraph” and “„«nested»“ marks” (“[all]”) at the end “x”"};
    for (const auto& text : texts) {
        for (int width = 5; width <= 60; ++width) {
            for (int mode = 0; mode < 4; ++mode) {
                r.viewport_w_ = width * 10;
                r.indent = mode & 2 ? 20 : 0;
                r.text_style_.hyphenation = mode & 1;
                r.hyph_patterns = mode & 1 ? patterns : ReaderHyphPatterns{};
                const auto epub = r.Epub({{text}});
                Check(epub, text, width, true);
                Same(epub, r.Epub(Parts(text, rng)));
                const auto txt = r.Txt(text, false, 1 << 20);
                Check(txt, text, width, false);
                Same(epub, txt);
                // Over several pages: the same lines, unless a page begins inside a word wider than the line.
                const auto paged = r.Txt(text, false, 3);
                Check(paged, text, width, false);
                if (width >= 30) Same(txt, paged);
            }
        }
    }
    // GBK: offsets in the file are not those of the UTF-8 text.
    r.indent = 0;
    r.text_style_.hyphenation = false;
    r.hyph_patterns = {};
    const std::string plain = "He said “No” and then “never again” to the “Donaudampfschiff” crew, “right?” Yes.";
    const std::string gbk = Replace(Replace(plain, "“", "\xA1\xB0"), "”", "\xA1\xB1");
    for (int width = 5; width <= 60; ++width) {
        r.viewport_w_ = width * 10;
        const auto txt = r.Txt(gbk, true, 2);
        Check(txt, plain, width, false);
        Same(txt, r.Epub({{plain}}));
    }
    // Random text.
    const std::vector<std::string> bits = {"a", "no", "word", "Longerword", "đường", "“", "”", "\"", "(", ")", "«", "»",
                                           "‘", "’", "'", "-", "—", "…", ".", ",", "/", " ", " ", " ", " ", "一", "「", "」"};
    for (int n = 0; n < 20000; ++n) {
        std::string text = "x";
        for (int k = 0, count = 1 + rng() % 40; k < count; ++k) text += bits[rng() % bits.size()];
        text += "z";
        r.viewport_w_ = 10 * (4 + rng() % 30);
        r.text_style_.hyphenation = rng() & 1;
        r.hyph_patterns = r.text_style_.hyphenation ? patterns : ReaderHyphPatterns{};
        const size_t kept = left_alone;
        const auto epub = r.Epub({{text}});
        Check(epub, text, r.viewport_w_ / 10, true);
        Same(epub, r.Txt(text, false, 1 << 20));
        Check(r.Txt(text, false, 4), text, r.viewport_w_ / 10, false);
        left_alone = kept;  // random marks need not belong to a word
    }
#ifndef BASELINE
    // 1.7.8: the words of a line that is tightened to keep its last mark never run together. Literata has a tall line and
    // a narrow space, so the whole space could be given up.
    r.indent = 0;
    r.text_style_ = {};
    r.hyph_patterns = {};
    const std::vector<std::string> book = {
        "I walk into the copse, and there you two always sense each other?” She asked her, “Would you give me a moment?”",
        "“You two always sense each other?” I walk into the copse, slowly; then: “No!” (He said nothing.) “Really?!”",
        "Anh ấy hỏi: “Hai người lúc nào cũng cảm nhận được nhau sao?” Tôi bước vào lùm cây, im lặng. “Vâng!”"};
    for (const auto& real : kRealFonts) {
        r.glyph_font_ = &real.font;
        for (const auto& text : book) {
            for (int width = 8 * real.size; width <= 640; width += 1) {
                r.viewport_w_ = width;
                const auto epub = r.Epub({{text}});
                std::string joined;
                for (const auto& item : epub) {
                    joined += item.text;
                    CheckSpaces(real, item.text, width);
                }
                assert(Squeeze(joined) == Squeeze(text));
                Same(epub, r.Txt(text, false, 1 << 20));
            }
        }
        // The line of the report, far too long: it ends before its last word, not with its words pushed together.
        const std::string line = "you two always sense each other?”";
        r.viewport_w_ = MakeTextLineSpacing(&real.font, line, 10000, false).width - real.size;
        const auto two = r.Epub({{line}});
        assert(two.size() == 2 && two[0].text == "you two always sense each" && two[1].text == "other?”");
    }
    // Word spacing: laid out and measured with the same steps, no line is wider than the page and no text is lost.
    // Without it every step is the one it was before the setting existed.
    size_t base_lines = 0, wide_lines = 0, close_lines = 0;
    for (const auto& real : kRealFonts) {
        r.glyph_font_ = &real.font;
        for (const auto& letter : real.letters) {
            for (int gap : {-2, 0, 5}) {
                assert(TextStep(letter.adv, letter.cp, gap) == TextAdvanceWithGap(letter.adv, gap));
                const int more = letter.cp == ' ' || letter.cp == 0xA0 ? 9 : 0;
                assert(TextStep(letter.adv, letter.cp, {gap, 9}) == std::max(1, letter.adv + gap + more));
            }
        }
        for (int word_gap : {0, -4, 3, 12, 24}) {
            r.text_style_.word_gap = word_gap;
            for (const auto& text : book) {
                for (int width = 8 * real.size; width <= 640; width += 7) {
                    r.viewport_w_ = width;
                    const auto epub = r.Epub({{text}});
                    std::string joined;
                    for (const auto& item : epub) {
                        joined += item.text;
                        for (bool justify : {false, true}) {
                            const auto spacing = MakeTextLineSpacing(&real.font, item.text, width, justify, false, {0, word_gap});
                            if (spacing.width > width) {
                                std::cerr << real.name << " " << real.size << " word gap " << word_gap << " at " << width
                                          << ": " << item.text << "\n";
                                std::abort();
                            }
                        }
                    }
                    assert(Squeeze(joined) == Squeeze(text));
                    Same(epub, r.Txt(text, false, 1 << 20));
                    (word_gap == 0 ? base_lines : word_gap == 24 ? wide_lines : word_gap < 0 ? close_lines : lines_seen) += epub.size();
                }
            }
        }
        r.text_style_.word_gap = 0;
    }
    assert(close_lines < base_lines && base_lines < wide_lines);
    assert(TextStep(9, ' ', {0, -4}) == 6 && TextStep(30, ' ', {0, -4}) == 26);  // never more than a third
    assert(TextStep(9, 0x202F, {0, 20}) == 9 && TextStep(9, 0x3000, {0, 20}) == 9 && TextStep(9, 0xA0, {0, 20}) == 29);
    std::cout << "word spacing: lines " << close_lines << " closer, " << base_lines << " as before, " << wide_lines << " wider\n";
    std::cout << "lines tightened for their last mark " << tightened << "\n";
    assert(tightened > 500);
#endif
    std::cout << "lines " << lines_seen << ", opening marks left at a line end " << left_alone << "\n";
#ifndef BASELINE
    assert(left_alone == 0);
#endif
}
"""


def letters_of(path, size, text):
    """Advance and ink of the letters of a TrueType font at a size, in whole pixels as FreeType hands them out."""
    data = path.read_bytes()
    tables = {data[at:at + 4].decode(): struct.unpack(">II", data[at + 8:at + 16])
              for at in range(12, 12 + 16 * struct.unpack(">H", data[4:6])[0], 16)}
    u16 = lambda table, at: struct.unpack_from(">H", data, tables[table][0] + at)[0]
    s16 = lambda table, at: struct.unpack_from(">h", data, tables[table][0] + at)[0]
    u32 = lambda table, at: struct.unpack_from(">I", data, tables[table][0] + at)[0]
    scale = size / u16("head", 18)
    base = next(u32("cmap", 4 + 8 * i + 4) for i in range(u16("cmap", 2))
                if u16("cmap", u32("cmap", 4 + 8 * i + 4)) == 4)
    segments = u16("cmap", base + 6) // 2

    def glyph(cp):
        for i in range(segments):
            if cp <= u16("cmap", base + 14 + 2 * i):
                start = u16("cmap", base + 16 + 2 * segments + 2 * i)
                delta = u16("cmap", base + 16 + 4 * segments + 2 * i)
                at = base + 16 + 6 * segments + 2 * i
                if cp < start:
                    return 0
                if u16("cmap", at) == 0:
                    return (cp + delta) & 0xFFFF
                found = u16("cmap", at + u16("cmap", at) + 2 * (cp - start))
                return (found + delta) & 0xFFFF if found else 0
        return 0

    out = []
    for cp in sorted({ord(c) for c in text}):
        index = glyph(cp)
        assert index, (path.name, hex(cp))
        advance = u16("hmtx", 4 * min(index, u16("hhea", 34) - 1))
        place = (u32("loca", 4 * index), u32("loca", 4 * index + 4)) if u16("head", 50) else (
            2 * u16("loca", 2 * index), 2 * u16("loca", 2 * index + 2))
        left = right = 0
        if place[0] != place[1]:
            left = math.floor(s16("glyf", place[0] + 2) * scale)
            right = math.ceil(s16("glyf", place[0] + 6) * scale)
        out.append((cp, round(advance * scale), left, right - left))
    line = round((s16("hhea", 4) - s16("hhea", 6) + s16("hhea", 8)) * scale)
    return line, out


library = Path(__file__).resolve().parents[1] / "fonts/library"
book_text = program.split("const std::vector<std::string> book = {", 1)[1].split("};", 1)[0].replace("\n", "")
fonts = []
for name in ("Literata", "Noto_Serif", "EB_Garamond", "Alegreya", "Vollkorn", "Newsreader", "Noto_Sans"):
    for size in (20, 30, 37, 50):
        line, letters = letters_of(library / f"{name}-Regular.ttf", size, book_text)
        fonts.append('    {"%s", %d, {%d, 0, RealGlyph}, {%s}},' % (
            name, size, line, ", ".join("{%d, %d, %d, %d}" % letter for letter in letters)))
parts["@REAL_FONTS@"] = "\n".join(fonts)
for key, value in parts.items():
    program = program.replace(key, value)

stubs = {
    "lvgl.h": r"""#pragma once
#include <cstdint>
#include <cstddef>
using lv_coord_t=int32_t;
struct lv_font_glyph_dsc_t{uint16_t adv_w=0,box_w=0,box_h=0;int16_t ofs_x=0,ofs_y=0;};
struct lv_font_t{int line_height,base_line;bool(*dsc)(const lv_font_t*,lv_font_glyph_dsc_t*,uint32_t);};
inline bool lv_font_get_glyph_dsc(const lv_font_t* f,lv_font_glyph_dsc_t* d,uint32_t c,uint32_t){return f->dsc(f,d,c);}
inline uint16_t lv_font_get_glyph_width(const lv_font_t* f,uint32_t c,uint32_t){lv_font_glyph_dsc_t d;return f->dsc(f,&d,c)?d.adv_w:0;}
""",
    "text_encoding.h": r"""#pragma once
#include <cstddef>
#include <cstdint>
inline size_t Utf8Next(const uint8_t* p,size_t n,uint32_t* cp){if(!n)return 0;size_t k=*p<0x80?1:*p<0xE0?2:*p<0xF0?3:4;if(k>n)return 0;uint32_t c=k==1?*p:*p&(0x7F>>k);for(size_t i=1;i<k;++i)c=c<<6|(p[i]&63);*cp=c;return k;}
""",
}
with tempfile.TemporaryDirectory() as folder:
    tmp = Path(folder)
    for name, content in stubs.items():
        (tmp / name).write_text(content)
    for name in ("vertical_text.h", "bengali_letters.h", "reader_letters.h", "text_spacing.h", "monoleaf_glyph_memo.h", "hyphenation.h"):
        (tmp / name).write_text((reader / name).read_text())
    (tmp / "test.cc").write_text(program)
    subprocess.run(["g++", "-std=c++17", "-O1", "-g", "-w", "-fsanitize=address,undefined",
                    "-fno-sanitize-recover=undefined", *(["-DBASELINE"] if len(sys.argv) > 1 else []), f"-I{tmp}",
                    str(tmp / "test.cc"), str(reader / "hyphenation_tries.cc"), "-o", str(tmp / "test")], check=True)
    subprocess.run([str(tmp / "test")], check=True, timeout=300)
print("PASS an opening quote or bracket stays with its word (EPUB, TXT, GBK), no text lost, source offsets kept, word spaces "
      "of a tightened line keep two thirds")
