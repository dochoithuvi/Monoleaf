#!/usr/bin/env python3
"""Monoleaf: what a tap waits for before its picture can be drawn.

The letters of the interface are looked for in the real font pack with the loader of the firmware: the kept answers are
the ones of the pack, also for letters it does not have and with two tasks asking, and a page asks flash for each letter
once. The pictures that are held back, and the summary of the times from a tap to its picture, are checked in the source.
"""
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = ROOT / "overlay/main"


def read(path: str) -> str:
    return (MAIN / path).read_text(encoding="utf-8")


LOOKUP = r"""
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>
#include "monoleaf_glyph_lookup.h"

// The layout of the pack and of its answers, as font_loader.h has them.
struct Glyph { uint16_t width, height; int16_t x, y; uint16_t advance, bytes; const uint8_t* bitmap; };
struct Pack {
    std::string data;
    uint32_t items = 0;
    uint64_t index = 0;
    std::atomic<int> searches{0};
    explicit Pack(const char* path) {
        std::ifstream file(path, std::ios::binary);
        data.assign(std::istreambuf_iterator<char>(file), {});
        assert(data.compare(0, 4, "EFNT") == 0);
        std::memcpy(&items, data.data() + 8, 4);
        std::memcpy(&index, data.data() + 12, 8);
    }
    uint64_t Key(uint32_t i) const { uint64_t key; std::memcpy(&key, data.data() + index + 16 * i, 8); return key; }
    GlyphAnswer Find(uint64_t key, Glyph* out) {
        ++searches;
        for (int64_t low = 0, high = int64_t{items} - 1; low <= high;) {
            const int64_t middle = (low + high) / 2;
            const uint64_t at = Key(middle);
            if (at < key) low = middle + 1;
            else if (at > key) high = middle - 1;
            else {
                uint32_t offset; uint16_t size;
                std::memcpy(&offset, data.data() + index + 16 * middle + 8, 4);
                std::memcpy(&size, data.data() + index + 16 * middle + 12, 2);
                std::memcpy(out, data.data() + offset, 10);
                out->bytes = size - 10;
                out->bitmap = reinterpret_cast<const uint8_t*>(data.data()) + offset + 10;
                return GlyphAnswer::Found;
            }
        }
        return GlyphAnswer::Missing;
    }
};
static std::mutex mutex;
struct Lock { std::lock_guard<std::mutex> lock{mutex}; };
using Lookup = GlyphLookup<Glyph, Lock>;
static uint64_t Key(uint32_t letter, uint16_t size, uint16_t bpp) { return uint64_t{letter} << 32 | uint32_t{size} << 16 | bpp; }
static bool Same(const Glyph& a, const Glyph& b) {
    return a.width == b.width && a.height == b.height && a.x == b.x && a.y == b.y && a.advance == b.advance &&
           a.bytes == b.bytes && a.bitmap == b.bitmap;
}

int main(int, char** argv) {
    Pack pack(argv[1]);
    std::vector<Lookup::Entry> memory(Lookup::kEntries);
    static_assert(sizeof(Lookup::Entry) * Lookup::kEntries <= 32 * 1024);
    static Lookup lookup;
    const auto ask = [&](uint64_t key, Glyph* out) {
        return lookup.Get(key, out, [&](Glyph* glyph) { return pack.Find(key, glyph); });
    };
    Glyph got{};
    assert(ask(Key('A', 25, 2), &got) && ask(Key('A', 25, 2), &got) && pack.searches == 2);  // no memory yet: as before
    lookup.Start(memory.data());

    // Every letter of the pack and as many that it does not have, in any order and again and again.
    std::vector<uint64_t> keys;
    for (uint32_t i = 0; i < pack.items; ++i) {
        keys.push_back(pack.Key(i));
        keys.push_back(pack.Key(i) + (uint64_t{0x30000} << 32));
    }
    const auto check = [&](unsigned seed, int count) {
        std::mt19937 random(seed);
        for (int i = 0; i < count; ++i) {
            // Half of them from a few, so that kept answers are used as well.
            const uint64_t key = keys[random() % (i % 2 ? keys.size() : 300)];
            Glyph a{}, b{};
            const bool found = ask(key, &a);
            assert(found == (pack.Find(key, &b) == GlyphAnswer::Found) && Same(a, b));
        }
    };
    check(1, 200000);
    std::thread other([&] { check(2, 200000); });
    check(3, 200000);
    other.join();

    // A letter that could not be read is asked for again.
    const uint64_t failing = Key(0x40000, 25, 2);
    int tries = 0;
    for (int i = 0; i < 3; ++i) {
        assert(!lookup.Get(failing, &got, [&](Glyph*) { ++tries; return GlyphAnswer::Failed; }));
    }
    assert(tries == 3);

    // The text of one page of the settings, in three sizes, each letter asked for ten times.
    std::fill(memory.begin(), memory.end(), Lookup::Entry{});
    const std::string text =
        "Display Frontlight Refresh Clear Balanced Fast Clear is the sharpest. Fast responds sooner and leaves more "
        "ghosting. Full refresh (pages) 1 5 10 20 Never Text edges Crisp Strong Medium Light Sharp UI text Battery percentage";
    pack.searches = 0;
    g_glyph_lookups.asked = g_glyph_lookups.read = 0;
    std::vector<uint64_t> different;
    for (int round = 0; round < 10; ++round)
        for (const uint16_t size : {uint16_t{25}, uint16_t(25 | 0x8000), uint16_t(30 | 0x8000)})
            for (const unsigned char c : text) {
                const auto key = Key(c, size, 2);
                assert(ask(key, &got));
                if (round == 0 && std::find(different.begin(), different.end(), key) == different.end()) different.push_back(key);
            }
    assert(g_glyph_lookups.asked == 30 * text.size() && g_glyph_lookups.read == uint32_t(pack.searches));
    assert(pack.searches <= int(different.size()) * 5 / 4);  // a letter pushed out by two others is looked for again
    std::printf("PASS letters of the interface: %u asked for, %d looked for in flash\n", unsigned(30 * text.size()), int(pack.searches));
}
"""

with tempfile.TemporaryDirectory() as name:
    temp = Path(name)
    (temp / "lookup.cc").write_text("#include <algorithm>\n" + LOOKUP, encoding="utf-8")
    (temp / "empty.cc").write_text("", encoding="utf-8")
    warning = "-Wno-class-memaccess"
    supported = subprocess.run(["g++", "-Werror", warning, "-c", str(temp / "empty.cc"), "-o", str(temp / "empty.o")],
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0
    warning_flags = [warning] if supported else []
    subprocess.run(["g++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror", *warning_flags, "-pthread",
                    "-fsanitize=address,undefined", "-I", str(MAIN / "ui/common/drawing/font"), str(temp / "lookup.cc"),
                    "-o", str(temp / "lookup")], check=True)
    subprocess.run([str(temp / "lookup"), str(MAIN / "assets/fonts/font.fontpack")], check=True)

pack = read("ui/common/drawing/font/fontpack_lvgl.cc")
# Letters are measured and drawn with the kept answers; the pack itself is asked in one place, and for the set-up of a font.
body = pack[pack.index("static bool LookupGlyph("):pack.index("static void EstimateMetrics(")]
assert "get_glyph(" not in body and body.count("PackGlyph(") == 4
assert pack.index('"fontpack ready items') < pack.index("s_lookup.Start(")
fonts = read("ui/common/drawing/font/ui_fonts.cc")
assert re.search(r"s_other_font\.load\([^)]*\)\) \{\s*std::lock_guard", fonts)
assert fonts.count("s_other_font.store(") == 1 and "other |= UpdateFontView(i, resource)" in fonts
fit = read("ui/common/widgets/screen_text.h")
fit = fit[fit.index("ScreenFitLabel("):fit.index("ScreenLayoutTextButton(")]
assert fit.count("lv_text_get_size(") == 1

# A book from the card and the list of fonts come in one picture, when they are quick enough.
hold = read("ui/apps/book/reader/book_layout_debounce.cc")
assert "frame_hold::Restart(kept ? kOpenPictureHoldMs : kReadPictureHoldMs);" in hold
assert int(re.search(r"kReadPictureHoldMs = (\d+)", hold)[1]) <= 1000
lists = read("ui/apps/book/settings/book_font_multi.cc")
assert int(re.search(r"kFontListHoldMs = (\d+)", lists)[1]) <= 700
later = read("ui/apps/book/reader/book_open_worker.cc")
later = later[later.index("void BookRunPostOpenWork() {"):later.index("static void ApplyOpenCompletion")]
assert later.index("DictionaryLookForFiles();") < later.index("PrepareReadFontList();")

# Every kind of tap is counted, slow is more than a second.
perf = read("infra/monoleaf_perf.h")
stats = re.findall(r"^    (\w+),", perf[perf.index("enum class Stat"):perf.index("kCount\n")], re.M)
slow = [int(n) for n in re.search(r"kSlowMs\[.*?\] = \{([^}]*)\}", perf, re.S)[1].split(",")]
names = re.findall(r'"(\w+)"', re.search(r"kNames\[.*?\] = \{([^}]*)\}", perf, re.S)[1])
assert len(stats) == len(slow) == len(names)
assert [(s, n) for s, n, ms in zip(stats, names, slow) if s.startswith("Tap") and ms == 1000] == [
    ("TapBook", "book"), ("TapText", "text"), ("TapSheet", "sheet"), ("TapSettings", "settings"),
    ("TapLibrary", "library"), ("TapWord", "word"), ("TapWake", "wake")]
for stat, path in (("TapBook", "ui/apps/book/reader/book_layout_debounce.cc"),
                   ("TapText", "ui/apps/book/reader/book_layout_debounce.cc"),
                   ("TapSheet", "ui/apps/book/settings/book_settings_sheet.cc"),
                   ("TapSettings", "ui/apps/settings/settings_screen.cc"), ("TapLibrary", "ui/home/monoleaf_library.cc"),
                   ("TapWake", "ui/common/drawing/adapter/epdiy/epd_refresh.cc"),
                   ("TapWord", "ui/apps/book/reader/monoleaf_dictionary_card.cc")):
    assert f"mlperf::Stat::{stat}" in read(path), stat
print("PASS one picture for a book and for the fonts; times from a tap to its picture")
