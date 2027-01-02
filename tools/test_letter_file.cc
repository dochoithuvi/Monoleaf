// Monoleaf 1.9.4: letters kept on the card. Built by test_letter_file.py, which gives each part a folder of its own.
#undef NDEBUG
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <new>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include "ui/common/drawing/font/monoleaf_letter_file.h"
#include "ui/common/drawing/font/ttf_runtime.h"
#include <ft2build.h>
#include FT_FREETYPE_H
#include <esp_heap_caps.h>
#include <freertos/queue.h>

namespace fs = std::filesystem;
static std::atomic<unsigned> loaded{0};  // outlines read from a font
extern "C" FT_Error __real_FT_Load_Glyph(FT_Face, FT_UInt, FT_Int32);
extern "C" FT_Error __wrap_FT_Load_Glyph(FT_Face face, FT_UInt glyph, FT_Int32 flags) {
    ++loaded;
    return __real_FT_Load_Glyph(face, glyph, flags);
}

static std::atomic<long> fails_in{-1};
void* operator new(size_t size) {
    if (fails_in.load() >= 0 && fails_in.fetch_sub(1) == 0) throw std::bad_alloc();
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void* operator new(size_t size, const std::nothrow_t&) noexcept {
    if (fails_in.load() >= 0 && fails_in.fetch_sub(1) == 0) return nullptr;
    return std::malloc(size ? size : 1);
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

struct Drawn {
    bool has = false;
    int advance = 0, w = 0, h = 0, x = 0, y = 0;
    std::vector<uint8_t> pixels;
    bool operator==(const Drawn&) const = default;
};
static Drawn Draw(TtfRuntime* font, uint32_t cp) {
    const auto* lv = TtfRuntimeFont(font);
    lv_font_glyph_dsc_t dsc{};
    if (!lv->get_glyph_dsc(lv, &dsc, cp, 0)) return {};
    Drawn out{true, dsc.adv_w, dsc.box_w, dsc.box_h, dsc.ofs_x, dsc.ofs_y, {}};
    if (dsc.box_w == 0 || dsc.box_h == 0) return out;
    dsc.resolved_font = lv;
    const uint32_t stride = lv_draw_buf_width_to_stride(dsc.box_w, LV_COLOR_FORMAT_A8);
    std::vector<uint8_t> bytes(static_cast<size_t>(stride) * dsc.box_h);
    lv_draw_buf_t buffer{};
    buffer.header.stride = stride;
    buffer.data = bytes.data();
    buffer.data_size = bytes.size();
    assert(lv->get_glyph_bitmap(&dsc, &buffer));
    for (int y = 0; y < dsc.box_h; ++y) {
        out.pixels.insert(out.pixels.end(), bytes.begin() + y * stride, bytes.begin() + y * stride + dsc.box_w);
    }
    return out;
}
static std::vector<Drawn> DrawAll(TtfRuntime* font, const std::vector<uint32_t>& letters) {
    std::vector<Drawn> drawn;
    for (const uint32_t cp : letters) drawn.push_back(Draw(font, cp));
    return drawn;
}

static const std::u32string kLatin = U"etaoinhsrdlucmwfgypbvkxzqjETAOINHSRDLUCMWFGYPBVKXZQJ0123456789 ,.“”‘’–—…-?!:;()";
static const std::u32string kVietnamese = U"đàáảãạăằắẳẵặâầấẩẫậèéẻẽẹêềếểễệìíỉĩịòóỏõọôồốổỗộơờớởỡợùúủũụưừứửữựỳýỷỹỵĐ";
static std::vector<uint32_t> List(const std::u32string& text) { return {text.begin(), text.end()}; }
static void Write() {
    letter_file::WriteKept([] { return false; });
    assert(!letter_file::Waiting());
}
static TtfRuntime* Open(const char* path, int size, TtfRuntimeUse use = TtfRuntimeUse::Reader, const char* fallback = nullptr) {
    TtfRuntime* font = TtfRuntimeOpen(path, size, use);
    assert(font && (!fallback || TtfRuntimeAddFallback(font, fallback)));
    return font;
}
static void Learn(const char* path, int size, const std::vector<uint32_t>& letters, const char* fallback = nullptr) {
    TtfRuntime* font = Open(path, size, TtfRuntimeUse::Reader, fallback);
    assert(TtfRuntimePrewarm(font, letters.data(), letters.size()));
    TtfRuntimeKeepLetters(font);
    TtfRuntimeClose(font);
    Write();
}
static std::vector<Drawn> Truth(const char* path, int size, const std::vector<uint32_t>& letters, const char* fallback = nullptr) {
    TtfRuntime* font = Open(path, size, TtfRuntimeUse::Reader, fallback);
    auto drawn = DrawAll(font, letters);  // one by one: nothing is read for that
    TtfRuntimeClose(font);
    return drawn;
}
static std::vector<fs::path> Files() {
    std::vector<fs::path> files;
    if (fs::exists("cache/letters")) {
        for (const auto& entry : fs::directory_iterator("cache/letters")) files.push_back(entry.path());
    }
    return files;
}

static void Same(const std::vector<const char*>& fonts) {
    const auto letters = List(kLatin + kVietnamese);
    size_t count = 0, bytes = 0;
    for (const char* path : fonts) {
        for (const int size : {24, 38, 60}) {
            const auto truth = Truth(path, size, letters);
            Learn(path, size, letters);
            for (const auto use : {TtfRuntimeUse::Reader, TtfRuntimeUse::ReaderSpare}) {
                TtfRuntime* font = Open(path, size, use);
                loaded = 0;
                assert(TtfRuntimePrewarm(font, letters.data(), letters.size()));
                if (use == TtfRuntimeUse::ReaderSpare) {
                    TtfRuntimeTrim(font);
                    assert(TtfRuntimePark(font));
                    TtfRuntimeAdopt(font);
                    assert(TtfRuntimePrewarm(font, letters.data(), letters.size()));
                }
                assert(DrawAll(font, letters) == truth);
                assert(loaded == 0);  // not one was drawn
                TtfRuntimeKeepLetters(font);
                assert(!letter_file::Waiting());  // nor is there anything to write
                TtfRuntimeClose(font);
            }
            count += letters.size();
        }
    }
    for (const auto& file : Files()) bytes += fs::file_size(file);
    std::printf("%zu fonts: %zu letters read, the same as drawn; %zu KB a file\n", fonts.size(), count, bytes / Files().size() / 1024);
}

// A spare font takes what it is asked for. The reading font takes all there is, so the next page finds them.
static void Spare(const char* path) {
    const auto all = List(kLatin + kVietnamese), page = List(U"The quick brown fox, 1984"), next = List(U"Đường về nhà; jumps over the lazy dog");
    Learn(path, 40, all);
    TtfRuntime* font = Open(path, 40, TtfRuntimeUse::ReaderSpare);
    const auto used = [] { return stub_psram_used.load(); };
    assert(TtfRuntimePrewarm(font, page.data(), page.size()));
    TtfRuntimeTrim(font);
    const size_t small = used();
    loaded = 0;
    assert(DrawAll(font, page).size() == page.size() && loaded == 0);
    TtfRuntimeAdopt(font);
    assert(TtfRuntimePrewarm(font, page.data(), page.size()));
    assert(TtfRuntimePrewarm(font, next.data(), next.size()) && loaded == 0);
    assert(DrawAll(font, all) == Truth(path, 40, all));
    TtfRuntimeClose(font);
    font = Open(path, 40, TtfRuntimeUse::ReaderSpare);
    assert(TtfRuntimePrewarm(font, all.data(), all.size()));
    TtfRuntimeTrim(font);
    assert(used() > small + 32 * 1024);
    TtfRuntimeClose(font);
    // Letters of a few pages come together in one file. A few new ones are not worth a write, and none are no reason for one.
    Learn(path, 41, page);
    Learn(path, 41, next);
    font = Open(path, 41);
    loaded = 0;
    for (const auto* letters : {&page, &next}) assert(TtfRuntimePrewarm(font, letters->data(), letters->size()));
    assert(loaded == 0);
    const auto few = List(U"+=<>");
    assert(TtfRuntimePrewarm(font, few.data(), few.size()) && loaded > 0);
    TtfRuntimeKeepLetters(font);
    assert(!letter_file::Waiting());
    TtfRuntimeClose(font);
    // Two fonts with one file each drew the same letters before either was written.
    TtfRuntime* twins[] = {Open(path, 42), Open(path, 42)};
    for (auto* twin : twins) {
        assert(TtfRuntimePrewarm(twin, page.data(), page.size()));
        TtfRuntimeKeepLetters(twin);
    }
    Write();
    std::vector<std::pair<fs::path, fs::file_time_type>> before;
    for (const auto& file : Files()) {
        fs::last_write_time(file, fs::file_time_type::clock::now() - std::chrono::hours(1));
        before.push_back({file, fs::last_write_time(file)});
    }
    loaded = 0;
    for (auto* twin : twins) TtfRuntimeClose(twin);
    for (const int size : {40, 41, 42}) Learn(path, size, page);
    assert(loaded == 0);
    for (const auto& [file, time] : before) assert(fs::last_write_time(file) == time);
    std::puts("a spare font stays small, pages add up in one file, nothing is written twice");
}

// Which font a letter comes from depends on the fonts that are open together; the file of each only has its own.
static void Fallback(const char* main, const char* other) {
    const auto latin = List(kLatin), both = List(kLatin + kVietnamese + U"ΑΒΓλπΣЖдя→★\u0e01\u4e2d");
    for (const char* first : {main, other}) {
        const char* second = first == main ? other : main;
        const auto truth = Truth(first, 36, both, second);
        Learn(first, 36, both, second);
        Learn(second, 36, latin);  // letters that the first one has as well
        for (int again = 0; again < 2; ++again) {
            TtfRuntime* font = Open(first, 36, again ? TtfRuntimeUse::ReaderSpare : TtfRuntimeUse::Reader, second);
            loaded = 0;
            assert(TtfRuntimePrewarm(font, both.data(), both.size()));
            assert(DrawAll(font, both) == truth && loaded == 0);
            TtfRuntimeClose(font);
        }
        // Without the other one its letters are missing, as they should be.
        TtfRuntime* alone = Open(first, 36);
        assert(TtfRuntimePrewarm(alone, both.data(), both.size()));
        assert(DrawAll(alone, both) == Truth(first, 36, both));
        // And it may come later.
        assert(TtfRuntimeAddFallback(alone, second));
        assert(TtfRuntimePrewarm(alone, both.data(), both.size()));
        assert(DrawAll(alone, both) == truth);
        TtfRuntimeClose(alone);
    }
    assert(!letter_file::IsKept(0x4e2d) && !letter_file::IsKept(0xe000) && letter_file::IsKept(0x1ea1));
    std::puts("letters of two fonts are not mixed up");
}

static void Damage(const char* path, const char* other) {
    const auto letters = List(kLatin);
    const auto truth = Truth(path, 30, letters);
    Learn(path, 30, letters);
    const auto files = Files();
    assert(files.size() == 1);
    std::vector<char> good;
    {
        std::ifstream in(files[0], std::ios::binary);
        good.assign(std::istreambuf_iterator<char>(in), {});
    }
    const auto check = [&](const std::vector<char>& bytes) {
        std::ofstream(files[0], std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        TtfRuntime* font = Open(path, 30);
        loaded = 0;
        assert(TtfRuntimePrewarm(font, letters.data(), letters.size()));
        const bool used = loaded == 0;
        assert(DrawAll(font, letters) == truth);
        TtfRuntimeClose(font);
        return used;
    };
    assert(check(good));
    std::mt19937 random(7);
    for (int i = 0; i < 300; ++i) {
        auto bad = good;
        const size_t at = i < 60 ? i : i < 200 ? random() % 2000 : random() % bad.size();
        bad[at] = static_cast<char>(bad[at] ^ (1 << random() % 8));
        assert(!check(bad));
    }
    for (const size_t size : {size_t(0), size_t(1), size_t(23), size_t(24), size_t(25), size_t(500), good.size() / 2, good.size() - 1}) {
        assert(!check({good.begin(), good.begin() + static_cast<std::ptrdiff_t>(size)}));
    }
    auto longer = good;
    longer.push_back(0);
    assert(!check(longer));
    longer.resize(3 << 20);
    assert(!check(longer));
    assert(Files().size() == 1);
    // It is replaced by the next good one.
    Learn(path, 30, letters);
    assert(check([&] {
        std::ifstream in(files[0], std::ios::binary);
        return std::vector<char>(std::istreambuf_iterator<char>(in), {});
    }()));
    // Another font under the same name.
    fs::copy_file(path, "font.ttf");
    Learn("font.ttf", 30, letters);
    fs::copy_file(other, "font.ttf", fs::copy_options::overwrite_existing);
    fs::last_write_time("font.ttf", fs::last_write_time(path) + std::chrono::hours(5));
    TtfRuntime* font = Open("font.ttf", 30);
    assert(TtfRuntimePrewarm(font, letters.data(), letters.size()));
    assert(DrawAll(font, letters) == Truth(other, 30, letters));
    TtfRuntimeClose(font);
    std::puts("damaged and old files are not used");
}

static void Trouble(const char* path, const char* other) {
    const auto letters = List(kLatin + kVietnamese);
    const auto truth = Truth(path, 38, letters);
    // No memory, at each place where some is asked for, with and without a file.
    for (int round = 0; round < 2; ++round) {
        for (long n = 0; n < 80; ++n) {
            TtfRuntime* font = Open(path, 38);
            fails_in = n;
            try {
                TtfRuntimePrewarm(font, letters.data(), letters.size());
            } catch (const std::bad_alloc&) {
            }
            fails_in = -1;
            assert(DrawAll(font, letters) == truth);
            assert(TtfRuntimePrewarm(font, letters.data(), letters.size()));
            fails_in = n;
            TtfRuntimeKeepLetters(font);
            if (round == 1) {
                try {
                    letter_file::WriteKept([] { return false; });
                } catch (const std::bad_alloc&) {
                }
            }
            fails_in = -1;
            assert(DrawAll(font, letters) == truth);
            TtfRuntimeClose(font);
        }
        Write();
    }
    for (const size_t free : {size_t(2) << 20, size_t(1500) << 10, size_t(1100) << 10}) {
        stub_psram_free = free;
        if (TtfRuntime* font = TtfRuntimeOpen(path, 38)) {
            TtfRuntimePrewarm(font, letters.data(), letters.size());
            TtfRuntimeKeepLetters(font);
            assert(DrawAll(font, letters) == truth);
            TtfRuntimeClose(font);
        }
        stub_psram_free = size_t(12) << 20;
    }
    Write();
    // Stopped at any time, then asked again.
    for (int us = 0; us < 3000; us += 100) {
        TtfRuntime* font = Open(path, 38);
        std::atomic<bool> stop{false};
        std::thread tap([&] {
            std::this_thread::sleep_for(std::chrono::microseconds(us));
            stop = true;
        });
        TtfRuntimePrewarm(font, letters.data(), letters.size(), &stop);
        tap.join();
        loaded = 0;
        assert(TtfRuntimePrewarm(font, letters.data(), letters.size()));
        assert(DrawAll(font, letters) == truth);
        TtfRuntimeClose(font);
    }
    // Fonts are opened while others are written.
    std::atomic<bool> done{false};
    std::thread writer([&] {
        while (!done) letter_file::WriteKept([&] { return done.load(); });
    });
    for (int i = 0; i < 40; ++i) {
        const char* name = i % 2 ? path : other;
        const int size = 25 + i % 5;
        TtfRuntime* font = Open(name, size);
        TtfRuntimePrewarm(font, letters.data(), letters.size());
        TtfRuntimeKeepLetters(font);
        if (i % 7 == 0) assert(DrawAll(font, letters) == Truth(name, size, letters));
        TtfRuntimeClose(font);
    }
    done = true;
    writer.join();
    Write();
    // The card is full or cannot be written: reading goes on.
    fs::remove_all("cache/letters");
    std::ofstream("cache/letters") << "not a folder";
    TtfRuntime* font = Open(path, 38);
    assert(TtfRuntimePrewarm(font, letters.data(), letters.size()));
    TtfRuntimeKeepLetters(font);
    Write();
    assert(DrawAll(font, letters) == truth);
    TtfRuntimeClose(font);
    // The system font keeps none.
    TtfRuntime* ui = TtfRuntimeOpen(path, 38, TtfRuntimeUse::SystemUi);
    assert(ui && TtfRuntimePrewarm(ui, letters.data(), letters.size()));
    TtfRuntimeKeepLetters(ui);
    assert(!letter_file::Waiting());
    TtfRuntimeClose(ui);
    std::puts("no memory, stopped, full card ok");
}

static void Limits() {
    std::vector<uint8_t> picture(64 * 64);
    std::mt19937 random(3);
    for (auto& pixel : picture) pixel = static_cast<uint8_t>(random());
    const auto make = [&](uint32_t first, size_t count, int side) {
        std::vector<letter_file::Letter> letters;
        for (size_t i = 0; i < count; ++i) {
            const auto s = static_cast<uint16_t>(side);
            letters.push_back({first + uint32_t(i), uint32_t(i) + 1, 9, s, s, -2, 3, picture.data()});
        }
        return letters;
    };
    const auto save = [&](const letter_file::Font& font, const std::vector<letter_file::Letter>& letters) {
        assert(letter_file::Keep(font, letter_file::File::Make(font, letters)));
        Write();
    };
    // Hundreds of fonts: the files stay few, and what is read is always the right one.
    size_t found = 0;
    for (int i = 0; i < 600; ++i) {
        save({"font" + std::to_string(i), 1000, 5, 40}, make(0x100 + i, 3, 8));
        if (i == 79) {
            for (int k = 0; k < 80; ++k) found += letter_file::Exists({"font" + std::to_string(k), 1000, 5, 40});
            assert(found >= 76);  // as many as a reader with many fonts and sizes uses
        }
    }
    assert(Files().size() <= 256);
    for (int i = 0; i < 600; ++i) {
        const letter_file::Font font{"font" + std::to_string(i), 1000, 5, 40};
        const auto file = letter_file::Read(font);
        assert((file != nullptr) == letter_file::Exists(font));
        if (!file) continue;
        const auto letters = file->Letters();
        assert(letters.size() == 3 && letters[0].codepoint == 0x100u + i && letters[2].left == -2 && letters[2].bottom == 3);
        assert(std::memcmp(letters[1].picture, picture.data(), 64) == 0);
        for (const letter_file::Font& twin : {letter_file::Font{font.path, 1001, 5, 40}, {font.path, 1000, 6, 40}, {font.path, 1000, 5, 41}}) {
            assert(!letter_file::Read(twin));
        }
    }
    // More letters than a file may have: those of the last page are among them.
    const letter_file::Font font{"many", 1, 1, 40};
    save(font, make(0x100, 300, 10));
    save(font, make(0x1000, 300, 10));
    auto letters = letter_file::Read(font)->Letters();
    assert(letters.size() == letter_file::kMostLetters && letters[0].codepoint == 0x1000 && letters[300].codepoint == 0x100);
    const letter_file::Font large{"large", 1, 1, 80};
    save(large, make(0x100, 200, 64));
    const auto file = letter_file::Read(large);
    assert(file->Letters().size() == letter_file::kMostBytes / (64 * 64));
    assert(!letter_file::File::Make(large, {}));
    // What waits is bounded.
    int kept = 0;
    for (int i = 0; i < 40; ++i) {
        const letter_file::Font one{"wait" + std::to_string(i), 1, 1, 40};
        kept += letter_file::Keep(one, letter_file::File::Make(one, make(0x100, 50, 40)));
    }
    assert(kept == 9);
    int asked = 0;
    letter_file::WriteKept([&] { return ++asked > 3; });
    assert(letter_file::Waiting() && asked == 4);
    Write();
    std::puts("files stay few and small");
}

int main(int argc, char** argv) {
    const std::string part = argv[1];
    const std::vector<const char*> fonts(argv + 2, argv + argc);
    if (part == "same") Same(fonts);
    if (part == "spare") Spare(fonts[0]);
    if (part == "fallback") Fallback(fonts[0], fonts[1]);
    if (part == "damage") Damage(fonts[0], fonts[1]);
    if (part == "trouble") Trouble(fonts[0], fonts[1]);
    if (part == "files") Limits();
}
