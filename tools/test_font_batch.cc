// Monoleaf 1.9.4: letters drawn together have the pixels of letters drawn one by one. Built by test_font_batch.py.
#undef NDEBUG
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <thread>
#include <vector>
#include "ui/common/drawing/font/ttf_runtime.h"
#include <ft2build.h>
#include FT_FREETYPE_H
#include <esp_heap_caps.h>
#include <freertos/queue.h>

// The allocation that fails, counted from where it is set; negative: none.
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
    int advance = 0, w = 0, h = 0, x = 0, y = 0;
    std::vector<uint8_t> pixels;
    bool operator==(const Drawn&) const = default;
};
static bool Draw(TtfRuntime* font, uint32_t cp, Drawn& out) {
    const auto* lv = TtfRuntimeFont(font);
    lv_font_glyph_dsc_t dsc{};
    if (!lv->get_glyph_dsc(lv, &dsc, cp, 0)) return false;
    out = {dsc.adv_w, dsc.box_w, dsc.box_h, dsc.ofs_x, dsc.ofs_y, {}};
    if (dsc.box_w == 0 || dsc.box_h == 0) return true;
    dsc.resolved_font = lv;
    const uint32_t stride = lv_draw_buf_width_to_stride(dsc.box_w, LV_COLOR_FORMAT_A8);
    std::vector<uint8_t> bytes(static_cast<size_t>(stride) * dsc.box_h);
    lv_draw_buf_t buffer{};
    buffer.header.stride = stride;
    buffer.data = bytes.data();
    buffer.data_size = bytes.size();
    if (!lv->get_glyph_bitmap(&dsc, &buffer)) return false;
    for (int y = 0; y < dsc.box_h; ++y) {
        out.pixels.insert(out.pixels.end(), bytes.begin() + y * stride, bytes.begin() + y * stride + dsc.box_w);
    }
    return true;
}

static std::vector<uint32_t> Letters() {
    const char32_t text[] = U"etaoinhsrdlucmwfgypbvkxzqj ,.đàáảãạăằắẳẵặâầấẩẫậèéẻẽẹêềếểễệìíỉĩịòóỏõọôồốổỗộơờớởỡợùúủũụưừứửữựỳýỷỹỵ"
                            U"ETAOINHSRDLUCMWFGYPBVKXZQJĐÀÁÂÃÈÉÊÌÍÒÓÔÕÙÚÝĂĨŨƠƯ0123456789“”‘’–—…-?!:;()[]/&%@#*+=<>åäöøæœßñç\x4e2d";
    return {text, text + std::size(text) - 1};
}

struct Counts {
    size_t letters = 0, marked = 0;
};

static void Font(FT_Library library, const char* path, int size, Counts& counts) {
    const auto letters = Letters();
    TtfRuntime* one = TtfRuntimeOpen(path, size);
    TtfRuntime* batch = TtfRuntimeOpen(path, size);
    assert(one && batch);
    assert(TtfRuntimePrewarm(batch, letters.data(), letters.size()));
    FT_Face face = nullptr;
    assert(FT_New_Face(library, path, 0, &face) == 0 && FT_Set_Pixel_Sizes(face, 0, size) == 0);
    for (const uint32_t cp : letters) {
        Drawn a, b;
        const bool has = Draw(one, cp, a);
        assert(Draw(batch, cp, b) == has);
        assert(a == b);
        ++counts.letters;
        if (!has || a.pixels.empty() || FT_Get_Char_Index(face, cp) == 0) continue;
        assert(FT_Load_Char(face, cp, FT_LOAD_BITMAP_METRICS_ONLY | FT_LOAD_TARGET_NORMAL) == 0);
        counts.marked += (face->glyph->outline.flags & FT_OUTLINE_OVERLAP) != 0;
        assert(FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL) == 0);
        const auto& bitmap = face->glyph->bitmap;
        assert(int(bitmap.width) == a.w && int(bitmap.rows) == a.h);
        for (int y = 0; y < a.h; ++y) {
            assert(std::memcmp(&a.pixels[y * a.w], bitmap.buffer + y * bitmap.pitch, a.w) == 0);
        }
    }
    FT_Done_Face(face);
    TtfRuntimeClose(one);
    TtfRuntimeClose(batch);
}

// Stopped, short of memory, with a small cache: what is drawn in the end is the same.
static void Trouble(const char* path) {
    const auto letters = Letters();
    TtfRuntime* one = TtfRuntimeOpen(path, 38);
    std::vector<Drawn> right(letters.size());
    std::vector<bool> has;
    for (size_t i = 0; i < letters.size(); ++i) has.push_back(Draw(one, letters[i], right[i]));
    TtfRuntimeClose(one);
    const auto check = [&](TtfRuntime* font) {
        for (size_t i = 0; i < letters.size(); ++i) {
            Drawn drawn;
            assert(Draw(font, letters[i], drawn) == has[i] && drawn == right[i]);
        }
        TtfRuntimeClose(font);
    };
    for (int us = 0; us < 4000; us += 150) {
        TtfRuntime* font = TtfRuntimeOpen(path, 38);
        std::atomic<bool> stop{false};
        std::thread tap([&] {
            std::this_thread::sleep_for(std::chrono::microseconds(us));
            stop = true;
        });
        TtfRuntimePrewarm(font, letters.data(), letters.size(), &stop);
        tap.join();
        if (us % 300 == 0) assert(TtfRuntimePrewarm(font, letters.data(), letters.size()));
        check(font);
    }
    int refused = 0;
    for (long n = 0; n < 60; ++n) {
        TtfRuntime* font = TtfRuntimeOpen(path, 38);
        fails_in = n;
        bool ready = false;
        try {
            ready = TtfRuntimePrewarm(font, letters.data(), letters.size());
        } catch (const std::bad_alloc&) {
        }
        fails_in = -1;
        refused += !ready;
        check(font);
    }
    assert(refused < 60);
    for (const size_t free : {size_t(12) << 20, size_t(2) << 20, size_t(1300) << 10, size_t(600) << 10}) {
        stub_psram_free = free;
        for (const auto use : {TtfRuntimeUse::Reader, TtfRuntimeUse::SystemUi, TtfRuntimeUse::ReaderSpare}) {
            TtfRuntime* font = TtfRuntimeOpen(path, 38, use);
            if (!font) continue;
            TtfRuntimePrewarm(font, letters.data(), letters.size());
            TtfRuntimeTrim(font);
            TtfRuntimeAdopt(font);
            check(font);
        }
        stub_psram_free = size_t(12) << 20;
    }
}

int main(int argc, char** argv) {
    FT_Library library = nullptr;
    assert(FT_Init_FreeType(&library) == 0);
    Counts counts;
    if (std::string(argv[1]) == "trouble") {
        for (int i = 2; i < argc; ++i) Trouble(argv[i]);
        std::puts("stopped, no memory, small cache ok");
    } else {
        for (int i = 1; i < argc; ++i) {
            for (const int size : {22, 38, 61}) Font(library, argv[i], size, counts);
        }
        std::printf("%d fonts: %zu letters the same, %zu with lines that may cross\n", argc - 1, counts.letters, counts.marked);
    }
    FT_Done_FreeType(library);
}
