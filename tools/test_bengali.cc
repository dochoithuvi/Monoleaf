// Monoleaf 1.9.3: Bengali on a page. Built by test_bengali.py.
//   letters           clusters as letters: cutting, words, line breaks, places in a book
//   shape <font> <in> glyphs and places of whole clusters for one font, one line for each; compared by the script
//   break <font>      damaged fonts and texts
//   page <font> <latin font> [text file, width, size, picture]   the real font runtime and page drawing
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include "reader_letters.h"
#include "vertical_text.h"
#ifdef FONTS
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_ADVANCES_H
#include FT_TRUETYPE_TABLES_H
#include "page_text_raster.h"
#include "text_spacing.h"
#include "ui/common/drawing/font/monoleaf_shaper.h"
#include "ui/common/drawing/font/ttf_runtime.h"
#endif

static std::vector<std::string> Letters(const std::string& text, std::vector<uint32_t>* cps = nullptr) {
    std::vector<std::string> parts;
    const auto* data = reinterpret_cast<const uint8_t*>(text.data());
    for (size_t at = 0; at < text.size();) {
        uint32_t cp = 0, again = 0;
        const size_t n = ReaderNextLetter(data, text.size(), at, &cp);
        assert(n > 0 && at + n <= text.size());
        assert(ReaderUtf8Decode(text, at, &again) == n && again == cp);
        std::string whole;
        if (bengali::Append(whole, cp)) assert(whole == text.substr(at, n));
        parts.push_back(text.substr(at, n));
        if (cps) cps->push_back(cp);
        at += n;
    }
    assert(ReaderUtf8Count(text) == parts.size());
    return parts;
}

static std::string Cut(const std::string& text) {
    std::string out;
    for (const auto& part : Letters(text)) out += (out.empty() ? "" : "|") + part;
    return out;
}

static void TestLetters() {
    // A consonant with its signs, conjuncts, reph, ya-phala, khanda ta, signs after the vowel, digits, punctuation.
    assert(Cut("কলম") == "ক|ল|ম");
    assert(Cut("বাংলা") == "বাং|লা");
    assert(Cut("আমি") == "আ|মি");
    assert(Cut("বিজ্ঞান") == "বি|জ্ঞা|ন");
    assert(Cut("কর্ম") == "ক|র্ম");
    assert(Cut("স্ত্রী") == "স্ত্রী");
    assert(Cut("র‍্যাব") == "র‍্যা|ব");
    assert(Cut("চাঁদ, ২৫৳।") == "চাঁ|দ|,| |২|৫|৳|।");
    assert(Cut("হঠাৎ") == "হ|ঠা|ৎ");
    assert(Cut("পড়া পড়া") == "প|ড়া| |প|ড়া");
    assert(Cut("বাক্‌য") == "বা|ক্‌|য");
    assert(Cut("e\u0301 กี่ 中") == "e|\u0301| |ก|\u0E35|\u0E48| |中");
    assert(Cut("ি") == "ি" && Cut("্‌্") == "্‌|্");
    // The same cluster is the same letter wherever it stands; a sign written before its consonant knows the word start.
    std::vector<uint32_t> a, b;
    Letters("কা কা", &a);
    assert(a.size() == 3 && a[0] == a[2] && bengali::IsCluster(a[0]) && ReaderEnglishLetter(a[0]) && !ReaderWideGlyph(a[0]));
    Letters("কেকে কে ২কে", &b);
    assert(b.size() == 7 && b[0] != b[1] && b[0] == b[3] && b[0] == b[6]);
    // A private character of a book does not pass for a cluster.
    std::vector<uint32_t> c;
    Letters("\U00100001", &c);
    assert(c.size() == 1 && c[0] == 0xFFFD);

    const std::string text = "\"আমার সোনার বাংলা,\" র‍্যাব don't";
    const size_t second = text.find("সোনার"), third = text.find("র‍্যাব");
    assert(ReaderWordEnd(text, second) == second + std::strlen("সোনার"));
    assert(ReaderWordEnd(text, third) == third + std::strlen("র‍্যাব"));
    for (size_t end = third + 3; end <= third + std::strlen("র‍্যাব"); end += 3) assert(ReaderWordStart(text, end) == third);
    assert(ReaderWordStart(text, text.find("বাংলা,") + std::strlen("বাংলা")) == text.find("বাংলা"));

    // A word that does not fit moves to the next line; one that is longer than a line is cut between clusters.
    const auto width = [](uint32_t cp) { return cp == '-' ? 5 : 10; };
    const std::string word = "আন্তর্জাতিকতাবাদ";
    const size_t letters = ReaderUtf8Count(word);
    assert(Cut(word) == "আ|ন্ত|র্জা|তি|ক|তা|বা|দ" && letters == 8);
    auto plan = ReaderPlanEnglishBreak(word, 80, 512, false, width);
    assert(!plan.move_word && plan.prefix == word.size());
    plan = ReaderPlanEnglishBreak(word, 79, 512, false, width);
    assert(plan.move_word);
    plan = ReaderPlanEnglishBreak(word, 25, 512, true, width);
    assert(!plan.move_word && plan.prefix == std::strlen("আন্ত"));
    VerticalBreakState breaks;
    size_t at = 0;
    std::vector<size_t> offsets;
    const std::string line = "আমি (বাংলা) পড়ি।";
    for (const auto& part : Letters(line)) {
        uint32_t cp = 0;
        ReaderUtf8Decode(line, at, &cp);
        breaks.Observe(cp, static_cast<uint32_t>(at), at, true);
        if (breaks.valid && (offsets.empty() || offsets.back() != breaks.offset)) offsets.push_back(breaks.offset);
        at += part.size();
    }
    // Only at spaces, never before a danda. (A break before a space keeps the space for the end of the line.)
    for (const size_t offset : offsets) assert(line[offset] == ' ' || line[offset - 1] == ' ');
    assert(offsets.back() == line.find("পড়ি"));

    // A place in a book, reached by a percentage, is the start of a word.
    std::string book;
    for (int i = 0; i < 60; ++i) book += "আন্তর্জাতিক";
    for (size_t wanted = 500; wanted < 560; ++wanted) {
        const size_t place = ReaderProgressOffset(book, wanted, 0);
        assert(place == 0);  // one word without a space
    }
    book.clear();
    for (int i = 0; i < 60; ++i) book += "র‍্যাব ";
    for (size_t wanted = 500; wanted < 560; ++wanted) {
        const size_t place = ReaderProgressOffset(book, wanted, 0);
        assert(place != SIZE_MAX && place >= wanted && book[place - 1] == ' ');
    }

    // Whatever the text is, all of it is read, and the parts put together are the text.
    std::mt19937 random(7);
    const std::vector<std::string> some = {"ক", "র", "য", "্", "ি", "ে", "া", "ঁ", "়", "\u200C", "\u200D", "২", "৳", " ", "a", "\xE0", "\xA6", "।"};
    for (int i = 0; i < 20000; ++i) {
        std::string mixed;
        for (int k = 0; k < 12; ++k) mixed += some[random() % some.size()];
        const auto* data = reinterpret_cast<const uint8_t*>(mixed.data());
        for (size_t pos = 0; pos < mixed.size();) {
            uint32_t cp = 0;
            const size_t n = bengali::At(data, mixed.size(), pos) ? bengali::Next(data, mixed.size(), pos, &cp) : 1;
            assert(n > 0 && pos + n <= mixed.size());
            pos += n;
        }
        ReaderWordStart(mixed, random() % (mixed.size() + 1));
        ReaderWordEnd(mixed, 0);
    }
    // Tasks that lay out and draw at the same time get the same numbers; also when there are no more of them.
    std::vector<std::vector<uint32_t>> seen(4);
    std::vector<std::string> many;
    for (uint32_t x = 0x0995; x <= 0x09A8; ++x)
        for (uint32_t y = 0x0995; y <= 0x09A8; ++y)
            for (const uint32_t z : {0x09BEu, 0x09BFu, 0x09C0u, 0x09C1u, 0x09C2u, 0x09C3u, 0x09C7u, 0x09C8u, 0x09CBu, 0x09CCu, 0x0981u, 0x0982u, 0x0983u, 0x0997u, 0x0998u, 0x09A3u, 0x09A4u}) {
                std::string part;
                for (const uint32_t cp : {x, 0x09CDu, y, z}) {
                    part += static_cast<char>(0xE0), part += static_cast<char>(0x80 | cp >> 6), part += static_cast<char>(0x80 | (cp & 0x3F));
                    part[part.size() - 2] = static_cast<char>(0x80 | (cp >> 6 & 0x3F));
                }
                many.push_back(part);
            }
    std::vector<std::thread> threads;
    for (auto& mine : seen)
        threads.emplace_back([&] {
            for (const auto& part : many) {
                uint32_t cp = 0;
                assert(ReaderNextLetter(reinterpret_cast<const uint8_t*>(part.data()), part.size(), 0, &cp) > 0);
                mine.push_back(cp);
            }
        });
    for (auto& thread : threads) thread.join();
    for (size_t i = 0; i < many.size(); ++i) {
        for (const auto& mine : seen) {
            std::string whole;
            if (bengali::Append(whole, mine[i])) {
                assert(many[i].compare(0, whole.size(), whole) == 0);
            } else {
                assert(mine[i] < bengali::kFirst);  // the characters one by one
            }
        }
        if (bengali::IsCluster(seen[0][i])) assert(seen[1][i] == seen[0][i] && seen[2][i] == seen[0][i]);
    }
    std::cout << "bengali letters: ok\n";
}

#ifdef FONTS
struct Font {
    FT_Library library = nullptr;
    FT_Face face = nullptr;
    std::vector<uint8_t> file;
    std::vector<uint8_t> tables[3];
    ml_shape::Rules rules;

    explicit Font(const char* path) {
        std::ifstream in(path, std::ios::binary);
        file.assign(std::istreambuf_iterator<char>(in), {});
        assert(FT_Init_FreeType(&library) == 0 && FT_New_Memory_Face(library, file.data(), long(file.size()), 0, &face) == 0);
        const FT_ULong tags[3] = {FT_MAKE_TAG('G', 'S', 'U', 'B'), FT_MAKE_TAG('G', 'P', 'O', 'S'), FT_MAKE_TAG('G', 'D', 'E', 'F')};
        for (int i = 0; i < 3; ++i) {
            FT_ULong size = 0;
            assert(FT_Load_Sfnt_Table(face, tags[i], 0, nullptr, &size) == 0);
            tables[i].resize(size);
            assert(FT_Load_Sfnt_Table(face, tags[i], 0, tables[i].data(), &size) == 0);
        }
        Prepare();
    }
    ~Font() {
        FT_Done_Face(face);
        FT_Done_FreeType(library);
    }
    void Prepare() {
        ml_shape::Source source;
        source.context = face;
        source.glyph_of = [](void* f, uint32_t cp) -> uint32_t { return FT_Get_Char_Index(static_cast<FT_Face>(f), cp); };
        source.advance_of = [](void* f, uint32_t glyph) -> int {
            FT_Fixed advance = 0;
            return FT_Get_Advance(static_cast<FT_Face>(f), glyph, FT_LOAD_NO_SCALE, &advance) == 0 ? int(advance) : 0;
        };
        source.gsub = {tables[0].data(), tables[0].size()};
        source.gpos = {tables[1].data(), tables[1].size()};
        source.gdef = {tables[2].data(), tables[2].size()};
        rules.Prepare(source);
    }
};

// The clusters of each line of the input, one after the other: "glyph,x,y ..;advance".
static void Shape(const char* font_path, const char* words) {
    Font font(font_path);
    std::ifstream in(words);
    for (std::string word; std::getline(in, word);) {
        std::vector<uint32_t> cps;
        Letters(word, &cps);
        for (size_t i = 0; i < cps.size(); ++i) {
            std::array<uint32_t, bengali::kLongest> letters{cps[i]};
            bool start = i == 0;
            size_t count = bengali::Characters(cps[i], letters, &start);
            if (count == 0) count = 1;
            ml_shape::Shaped shaped;
            assert(font.rules.Shape(letters.data(), count, start, shaped));
            for (size_t k = 0; k < shaped.count; ++k)
                std::cout << shaped.glyphs[k].glyph << ',' << shaped.glyphs[k].x << ',' << shaped.glyphs[k].y << ' ';
            std::cout << ';' << shaped.advance << (i + 1 < cps.size() ? "|" : "");
        }
        std::cout << '\n';
    }
}

// A font that was damaged on the card must not take the reader down with it: whatever comes out, nothing is read or
// written outside its tables (the sanitizers watch), and it ends.
static void Break(const char* font_path) {
    Font font(font_path);
    const std::string text = "র্ক্ষ্মি স্ত্রী জ্ঞৌ ন্দ্রেঁ র‍্যা দ্ভু হৃ ত্ত্ব কো শ্রূ";
    std::vector<uint32_t> cps;
    Letters(text, &cps);
    std::mt19937 random(11);
    const std::vector<uint8_t> whole[3] = {font.tables[0], font.tables[1], font.tables[2]};
    for (int round = 0; round < 3000; ++round) {
        for (int i = 0; i < 3; ++i) font.tables[i] = whole[i];
        auto& table = font.tables[random() % 3];
        if (round % 5 == 0) {
            table.resize(random() % table.size());
            table.shrink_to_fit();
        } else {
            const size_t near = round % 2 ? std::min<size_t>(table.size(), 600) : table.size();
            for (int k = 0; k < 1 + round % 40; ++k) table[random() % near] = random() % 3 ? uint8_t(random()) : (random() % 2 ? 0xFF : 0);
        }
        font.Prepare();
        for (const uint32_t cp : cps) {
            std::array<uint32_t, bengali::kLongest> letters{cp};
            size_t count = bengali::Characters(cp, letters);
            ml_shape::Shaped shaped;
            font.rules.Shape(letters.data(), count ? count : 1, round & 1, shaped);
            assert(shaped.count <= ml_shape::kMaxGlyphs);
        }
    }
    std::cout << "bengali damaged fonts: ok\n";
}

static std::vector<PageItem> Lay(const std::string& text, const lv_font_t* font, int width) {
    std::vector<PageItem> items;
    std::istringstream paragraphs(text);
    for (std::string paragraph; std::getline(paragraphs, paragraph);) {
        std::istringstream words(paragraph);
        std::string line;
        const auto put = [&](bool justify) {
            PageItem item;
            item.text = line;
            item.justify = justify;
            items.push_back(item);
            line.clear();
        };
        for (std::string word; words >> word;) {
            const std::string longer = line.empty() ? word : line + " " + word;
            if (!line.empty() && MakeTextLineSpacing(font, longer, width, false).width > width) {
                put(true);
                line = word;
            } else {
                line = longer;
            }
        }
        if (!line.empty()) put(false);
    }
    return items;
}

static void TestPage(int argc, char** argv) {
    const int size = argc > 6 ? std::atoi(argv[6]) : 40, width = argc > 5 ? std::atoi(argv[5]) : 500;
    std::string text = "আমার সোনার বাংলা, আমি তোমায় ভালোবাসি। র‍্যাব ও স্ত্রী বিজ্ঞান পড়ে, \"কর্ম\" ২০২৬।\nMonoleaf ক্ষ্ম";
    if (argc > 4) {
        std::ifstream in(argv[4]);
        text.assign(std::istreambuf_iterator<char>(in), {});
    }
    for (const bool fallback : {false, true}) {
        TtfRuntime* font = TtfRuntimeOpen(argv[fallback ? 3 : 2], size, TtfRuntimeUse::Reader);
        assert(font);
        if (fallback) {
            // Asked before the font with the letters is there: missing, then found.
            lv_font_glyph_dsc_t glyph{};
            uint32_t cp = 0;
            assert(ReaderUtf8Decode("ক্ষ", 0, &cp) == 9 && !lv_font_get_glyph_dsc(TtfRuntimeFont(font), &glyph, cp, 0));
            assert(!lv_font_get_glyph_dsc(TtfRuntimeLayoutFont(font), &glyph, cp, 0));
            assert(TtfRuntimeAddFallback(font, argv[2]));
        }
        const auto* layout = TtfRuntimeLayoutFont(font);
        const auto* drawing = TtfRuntimeFont(font);
        Page page;
        page.items = Lay(text, layout, width);
        page.items.resize(std::min<size_t>(page.items.size(), 13));
        // Layout and drawing measure the same, letter by letter.
        size_t clusters = 0;
        for (const auto& item : page.items) {
            std::vector<uint32_t> cps;
            Letters(item.text, &cps);
            for (const uint32_t cp : cps) {
                lv_font_glyph_dsc_t a{}, b{};
                const bool known = lv_font_get_glyph_dsc(layout, &a, cp, 0);
                assert(known == lv_font_get_glyph_dsc(drawing, &b, cp, 0) && known);
                assert(a.adv_w == b.adv_w);
                clusters += bengali::IsCluster(cp);
            }
        }
        assert(clusters > 5);
        for (const int weight : {0, 3}) {
            TextStyle style;
            style.weight = weight;
            RasterImage picture;
            assert(RasterPageTextToL8(page, drawing, 30, 8, width, 1200, 0, picture, true, nullptr, style));
            size_t ink = 0;
            for (const uint8_t pixel : picture.pixels) ink += pixel < 128;
            assert(ink > 2000);
            // Letters that were drawn before the page was asked for give the same picture.
            if (weight == 0) {
                TtfRuntime* warm = TtfRuntimeOpen(argv[fallback ? 3 : 2], size, TtfRuntimeUse::ReaderSpare);
                assert(warm && (!fallback || TtfRuntimeAddFallback(warm, argv[2])));
                std::vector<uint32_t> cps;
                for (const auto& item : page.items) Letters(item.text, &cps);
                std::atomic<bool> stop{false};
                assert(TtfRuntimePrewarm(warm, cps.data(), cps.size(), &stop));
                TtfRuntimeAdopt(warm);
                RasterImage again;
                assert(RasterPageTextToL8(page, TtfRuntimeFont(warm), 30, 8, width, 1200, 0, again, true, nullptr, style));
                assert(again.pixels == picture.pixels);
                TtfRuntimeClose(warm);
                if (argc > 7 && !fallback) {
                    std::ofstream out(argv[7], std::ios::binary);
                    out << "P5\n" << picture.width << ' ' << picture.height << "\n255\n";
                    out.write(reinterpret_cast<const char*>(picture.pixels.data()), long(picture.pixels.size()));
                }
            }
        }
        // A word is found under a finger as a whole.
        TextStyle style;
        TextWordHit hit;
        const Page& shown = page;
        const bool found = TextWordAt(shown, drawing, 30, 8, width, 1200, 12, 20, hit, style, {});
        assert(argc > 4 || (found && hit.word == "আমার"));
        TtfRuntimeClose(font);
    }
    std::cout << "bengali page: ok\n";
}
#endif

int main(int argc, char** argv) {
    const std::string what = argc > 1 ? argv[1] : "letters";
    if (what == "letters") TestLetters();
#ifdef FONTS
    if (what == "shape") Shape(argv[2], argv[3]);
    if (what == "break") Break(argv[2]);
    if (what == "page") TestPage(argc, argv);
#endif
}
