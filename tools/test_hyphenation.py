"""Host tests for Monoleaf 1.5.0 language support.

* Liang hyphenation (hyphenation.h + generated hyphenation_tries.cc) gives the same points as Typst hypher for
  sample words in every built-in language, maps book language tags, and survives damaged SD-card tries.
* The line planner splits a word at a Liang point when it does not fit.
* Thai line breaking never splits a character cluster; Japanese kinsoku keeps small kana off the line start.
* Combining marks take no width; furigana (<rt>/<rp>) is skipped by the EPUB parser.
"""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
reader = root / "overlay/main/business/reader"

subprocess.run(["python3", str(root / "tools/build_hyphenation_tries.py"), "--check"], check=True)

source = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>
#include "hyphenation.h"
#include "vertical_text.h"

static std::string Mark(const char* code, const std::string& word) {
    const auto p = ReaderBuiltinHyphPatterns(code);
    assert(p.valid());
    const auto pts = ReaderHyphenateWord(p, word);
    std::string out;
    size_t k = 0;
    for (size_t i = 0; i < word.size(); ++i) {
        if (k < pts.count && pts.at[k] == i) { out += '-'; ++k; }
        out += word[i];
    }
    return out;
}

static std::string Code(const char* tag) {
    char out[3];
    ReaderHyphLanguageCode(tag, out);
    return out;
}

static VerticalBreakState Observe(const std::string& text) {
    VerticalBreakState s;
    for (size_t i = 0; i < text.size();) {
        uint32_t cp = 0;
        const size_t n = ReaderUtf8Decode(text, i, &cp);
        s.Observe(cp, static_cast<uint32_t>(i), i, true);
        i += n;
    }
    return s;
}

static int Width(uint32_t cp) { return cp == '-' ? 5 : 10; }

static bool ThaiBreaks(const std::string& text, size_t at) {
    // True when VerticalBreakState allows a break right before byte offset `at`.
    VerticalBreakState s;
    size_t i = 0;
    while (i < text.size()) {
        uint32_t cp = 0;
        const size_t n = ReaderUtf8Decode(text, i, &cp);
        s.Observe(cp, static_cast<uint32_t>(i), i, true);
        i += n;
        if (i > at) break;
    }
    return s.valid && s.offset == at;
}

int main(int argc, char** argv) {
    // Expected strings are hypher 0.1.8 output (tests/words in the Monoleaf build notes).
    assert(Mark("en", "hyphenation") == "hy-phen-ation");
    assert(Mark("en", "wonderful") == "won-der-ful");
    assert(Mark("it", "sostenibilità") == "so-ste-ni-bi-li-tà");
    assert(Mark("it", "responsabilità") == "re-spon-sa-bi-li-tà");
    assert(Mark("it", "Michelangelo") == "Mi-che-lan-ge-lo");
    assert(Mark("it", "trasformazione") == "tra-sfor-ma-zio-ne");
    assert(Mark("fr", "bibliothèque") == "bi-blio-thèque");
    assert(Mark("fr", "anticonstitutionnellement") == "an-ti-cons-ti-tu-tion-nel-le-ment");
    assert(Mark("es", "desafortunadamente") == "des-afor-tu-na-da-men-te");
    assert(Mark("pt", "paralelepípedo") == "pa-ra-le-le-pí-pedo");
    // Apostrophes split runs; digits are never hyphenated.
    assert(Mark("it", "dell'informazione") == "dell'in-for-ma-zio-ne");
    assert(Mark("en", "20261216") == "20261216");

    assert(Code("it") == "it" && Code("it-IT") == "it" && Code("ITA") == "it" && Code("pt_BR") == "pt");
    assert(Code("fre") == "fr" && Code("ger") == "de" && Code("nb") == "no" && Code("en-GB") == "en");
    // Russian and Ukrainian use external SD-card tries, but their language tags must map to those files.
    assert(Code("ru") == "ru" && Code("RU") == "ru" && Code("rus") == "ru");
    assert(Code("uk") == "uk" && Code("UK") == "uk" && Code("ukr") == "uk");
    assert(Code("sv") == "sv" && Code("sv-SE") == "sv" && Code("swe") == "sv" && !ReaderBuiltinHyphPatterns("sv").valid());
    assert(!ReaderBuiltinHyphPatterns("ru").valid() && !ReaderBuiltinHyphPatterns("uk").valid());
    assert(Code("ja") == "" && Code("th") == "" && Code("zh-Hans") == "" && Code("") == "" && Code("x") == "");
    assert(!ReaderBuiltinHyphPatterns("de").valid());  // German is an SD-card file, not built in

    // Damaged tries (as from an SD card) never read out of bounds; run under ASan in CI-like builds.
    FILE* f = std::fopen(argv[1], "rb");
    assert(f);
    std::vector<uint8_t> trie;
    for (int c; (c = std::fgetc(f)) != EOF;) trie.push_back(static_cast<uint8_t>(c));
    std::fclose(f);
    std::mt19937 rng(7);
    for (int it = 0; it < 4000; ++it) {
        std::vector<uint8_t> m = trie;
        for (int k = 0, n = 1 + rng() % 30; k < n; ++k) m[rng() % m.size()] = static_cast<uint8_t>(rng());
        if (it % 5 == 0) m.resize(rng() % m.size() + 1);
        ReaderHyphPatterns p;
        p.data = m.data();
        p.size = m.size();
        p.code[0] = 'd'; p.code[1] = 'e';
        for (const char* w : {"Donaudampfschifffahrt", "Überraschung", "a", "ab"}) {
            const auto pts = ReaderHyphenateWord(p, w);
            for (unsigned i = 0; i < pts.count; ++i) assert(pts.at[i] > 0 && pts.at[i] < std::strlen(w));
        }
    }

    // Planner: "responsabilità" (15 bytes) on a 100 px line: Liang points re-spon-sa-...; with the hyphen (5 px),
    // "respon-" (65 px) is the longest fragment within 70 px.
    {
        const std::string word = "responsabilit\xc3\xa0";
        const auto pts = ReaderHyphenateWord(ReaderBuiltinHyphPatterns("it"), word);
        const ReaderBreakPoints bp{pts.at, pts.count, 0};
        const auto plan = ReaderPlanEnglishBreak(word, 70, 512, false, Width, true, &bp);
        assert(!plan.move_word && plan.hyphen && plan.prefix == 6);
        // Without points the word moves whole to the next line (it fits there).
        const auto legacy = ReaderPlanEnglishBreak(word, 70, 512, false, Width, true);
        assert(legacy.move_word);
        // Later fragment of the same word keeps the points of the whole word (base offset).
        const ReaderBreakPoints rest{pts.at, pts.count, 6};
        const auto second = ReaderPlanEnglishBreak(word.substr(6), 45, 512, true, Width, true, &rest);
        assert(second.hyphen && second.prefix == 4);  // "sabi-"
    }

    // Thai: "ที่นี่" = ท ี ่ น ี ่ ; a break may come before น but never before a vowel or tone mark.
    {
        const std::string thai = "\xe0\xb8\x97\xe0\xb8\xb5\xe0\xb9\x88\xe0\xb8\x99\xe0\xb8\xb5\xe0\xb9\x88";
        assert(ThaiBreaks(thai, 9));    // before น
        assert(!ThaiBreaks(thai, 3));   // before ี
        assert(!ThaiBreaks(thai, 6));   // before ่
        assert(!ReaderThaiCanBreak(0x0E40, 0x0E01));  // never after a leading vowel เ
        assert(!ReaderThaiCanBreak(0x0E01, 0x0E30));  // never before sara a
        assert(ReaderThaiCanBreak(0x0E01, 0x0E02));
        assert(ReaderThaiCanBreak(0x0E01, 0x200B) && ReaderThaiCanBreak(0x200B, 0x0E33));
        // Thanthakhat silences the consonant before it: "ศักดิ์" never breaks before ด or ิ ์.
        const std::string sak = "\xe0\xb8\xa8\xe0\xb8\xb1\xe0\xb8\x81\xe0\xb8\x94\xe0\xb8\xb4\xe0\xb9\x8c";
        const auto whole = Observe(sak);
        assert(!(whole.valid && whole.offset == 9));
        assert(ThaiBreaks(sak, 9));  // until the thanthakhat arrives, the break before ด looked fine
        // จันทร์: no break before ท (it is silenced together with ร).
        const std::string jan = "\xe0\xb8\x88\xe0\xb8\xb1\xe0\xb8\x99\xe0\xb8\x97\xe0\xb8\xa3\xe0\xb9\x8c";
        const auto j = Observe(jan);
        assert(!(j.valid && j.offset == 12));
        assert(ReaderZeroWidthMark(0x0E48) && ReaderZeroWidthMark(0x0301) && !ReaderZeroWidthMark(0x0E33));
    }

    // Japanese kinsoku: small kana and the prolonged sound mark never start a line.
    assert(!VerticalCanBreak(0x30AB, 0x30C3) && !VerticalCanBreak(0x30B3, 0x30FC) && VerticalCanBreak(0x3042, 0x3044));
    std::puts("PASS hyphenation (en/it/fr/es/pt vs hypher), language tags, damaged tries, Liang line planning, "
              "Thai clusters, kinsoku");
    return 0;
}
'''

with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "test.cc"
    src.write_text(source)
    exe = Path(tmp) / "test"
    flags = ["-std=c++17", "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined"]
    subprocess.run(["g++", *flags, f"-I{reader}", str(src), str(reader / "hyphenation_tries.cc"), "-o", str(exe)],
                   check=True)
    subprocess.run([str(exe), str(root / "hyphenation/de.bin")], check=True)

# Languages from the card: the patterns of a book are found after the settings asked for languages without a file, and Swedish,
# with its own letters and capitals, is split where Swedish is. A trie that was handed out stays where it is.
card_source = r'''
#include <cassert>
#include <cstdio>
#include <string>
#include "hyphenation.h"
int64_t now_us = 1;
static std::string Split(const ReaderHyphPatterns& p, const std::string& word) {
    assert(p.valid());
    const auto pts = ReaderHyphenateWord(p, word);
    std::string out;
    size_t k = 0;
    for (size_t i = 0; i < word.size(); ++i) {
        if (k < pts.count && pts.at[k] == i) { out += '-'; ++k; }
        out += word[i];
    }
    return out;
}
int main() {
    for (const char* code : {"ru", "uk", "bg", "cs", "da", "fi"}) { ++now_us; assert(!ReaderHyphPatternsFor(code, "").valid()); }
    const auto sv = ReaderHyphPatternsFor("sv", "");
    for (const char* word : {"själv-stän-dig-het", "be-rät-tel-se", "fort-fa-ran-de", "Män-ni-skor-na", "små-stä-der-na", "bok", "År"}) {
        std::string whole;
        for (const char* c = word; *c; ++c) if (*c != '-') whole += *c;
        const auto split = Split(sv, whole);
        if (split != word) { std::printf("%s, not %s\n", split.c_str(), word); return 1; }
    }
    for (const char* tag : {"sv", "sv-SE", "swe"}) assert(ReaderHyphPatternsFor("", tag).data == sv.data);
    for (const char* code : {"de", "nl", "pl", "hu"}) { ++now_us; assert(ReaderHyphPatternsFor(code, "").valid()); }
    ++now_us;
    assert(!ReaderHyphPatternsFor("sk", "").valid());  // full: what is in use is never given up for another one
    assert(ReaderHyphPatternsFor("sv", "").data == sv.data && ReaderHyphPatternsFor("en", "").valid());
    std::puts("PASS hyphenation from the card: Swedish, and no language is kept out by one that is missing");
    return 0;
}
'''
stubs = {
    "esp_heap_caps.h": "#pragma once\n#include <cstdlib>\n#define MALLOC_CAP_SPIRAM 0\n#define MALLOC_CAP_8BIT 0\n"
                       "inline void* heap_caps_malloc(size_t n, int) { return std::malloc(n); }\n"
                       "inline void heap_caps_free(void* p) { std::free(p); }\n",
    "esp_log.h": "#pragma once\n#define ESP_LOGI(tag, ...) ((void)tag)\n",
    "esp_timer.h": "#pragma once\n#include <cstdint>\nextern int64_t now_us;\ninline int64_t esp_timer_get_time() { return now_us; }\n",
    "infra/storage/sd_paths.h": '#pragma once\n#define SD_APP_ROOT "."\n',
}
with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    (tmp / "hyphenation").mkdir()
    (tmp / "infra/storage").mkdir(parents=True)
    for name, text in stubs.items():
        (tmp / name).write_text(text)
    for code in ("sv", "de", "nl", "pl", "hu", "sk"):
        (tmp / f"hyphenation/{code}.bin").write_bytes((root / f"hyphenation/{code}.bin").read_bytes())
    (tmp / "card.cc").write_text(card_source)
    subprocess.run(["g++", "-std=c++17", "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined",
                    f"-I{tmp}", f"-I{reader}", "card.cc", str(reader / "hyphenation_store.cc"), str(reader / "hyphenation_tries.cc"),
                    "-o", "card"], check=True, cwd=tmp)
    subprocess.run(["./card"], check=True, cwd=tmp)

# A language that is chosen is saved as its place in this list: it only grows at the end, and the settings follow it.
prefs = (reader / "book_reader_prefs.cc").read_text()
assert '{"", "en", "it", "fr", "es", "pt", "ru", "uk", "sv"};' in prefs
sheet = (root / "overlay/main/ui/apps/book/settings/book_settings_sheet.cc").read_text()
for value, code in ((6, "ru"), (7, "uk"), (8, "sv")):
    shown = sheet[sheet.index(f'ReaderHyphPatternsFor("{code}", "").valid()'):]
    assert f"hyph_values.push_back({value});" in shown[:shown.index("}")]

html = (reader / "html_content.cc").read_text()
assert 'name == "rt" || name == "rp"' in html and "in_ruby_text_)" in html
raster = (reader / "page_text_raster.cc").read_text()
spacing = (reader / "text_spacing.h").read_text()
session = (reader / "book_session.cc").read_text()
assert "TextZeroAdvanceMark(cp, gdsc.adv_w)" in raster and "mark_x" in raster
assert "if (TextZeroAdvanceMark(cp, glyph.adv_w))" in spacing
assert "TextZeroAdvanceMark(cp, static_cast<int>(lv_font_get_glyph_width(font_, cp, 0)))" in session
assert "0x42524B36u" in session and "kTxtIdxVersion = 27" in session  # stale layouts are rebuilt
print("PASS zero-width marks wired into layout/raster, ruby text skipped, layout caches versioned")

# 1.5.1: the display defaults go into the microSD settings file (imported over NVS at every mount), not only NVS.
config = (root / "overlay/main/sysmgmt/storage/user_config.cc").read_text()
assert "ApplyMonoleafDefaults(root.get(), reading)" in config and '"d153q_read"' in config
assert 'HasKey(field, "aa")' in config and 'HasKey(field, "refresh_profile")' in config
assert "BookReaderPrefsSetAntialias(BOARD_READER_AA_DEFAULT);" in config
assert "MonoleafSetUiAntialias(false)" not in config
assert "BookReaderPrefsSetTextValue(BookTextOption::AaStrength, BOARD_READER_AA_STRENGTH_DEFAULT);" in config
assert "BookReaderPrefsSetPageTurn(BOARD_READER_PAGE_TURN_DEFAULT);" in config
print("PASS 1.5.3 Clear and AA defaults applied to the settings file")
