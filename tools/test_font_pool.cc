// Monoleaf 1.7.6: the fonts kept ready while the Fonts sheet is open. Built by test_font_pool.py.
//   logic  the pool itself, with fonts that only count (ThreadSanitizer)
//   fonts  the pool with the real font runtime, FreeType and font files (AddressSanitizer)
#undef NDEBUG
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <vector>
#include "ui/apps/book/monoleaf_font_pool.h"

using font_pool::Key;

#ifndef FONTS
struct Font {
    Key key;
    bool warm = false;
};
static std::atomic<int> alive{0}, opened{0};
struct Ops {
    int open_us = 0, letter_us = 0;
    bool room = true;
    Font* open(const Key& key) {
        std::this_thread::sleep_for(std::chrono::microseconds(open_us));
        if (!room) return nullptr;
        ++alive, ++opened;
        return new Font{key};
    }
    bool warm(Font* font, const std::atomic<bool>& stop) {
        for (int i = 0; i < 5; ++i) {
            if (stop.load()) return false;
            std::this_thread::sleep_for(std::chrono::microseconds(letter_us));
        }
        return font->warm = true;
    }
    void close(Font* font) { --alive, delete font; }
};
using Pool = font_pool::Pool<Font>;
static void Close(Font* font) { --alive, delete font; }

static std::string Names(const std::vector<Key>& keys) {
    std::string text;
    for (const auto& key : keys) text += key.file + std::to_string(key.size) + " ";
    return text;
}
static void Choices() {
    using font_pool::NextChoices;
    const std::vector<std::string> near = {"b", "c", "d", "e", "a"};
    // The Fonts sheet was just opened, or another font was chosen: the next fonts come before [+] and [-].
    assert(Names(NextChoices("a", 40, 20, 60, near, 40, "", 0, 6)) == "b40 c40 a41 a39 d40 e40 ");
    // The font that was left is often chosen again, to compare; it is still there.
    assert(Names(NextChoices("a", 40, 20, 60, near, 40, "e", 0, 6)) == "e40 b40 a41 a39 c40 d40 ");
    assert(Names(NextChoices("a", 40, 20, 60, near, 40, "gone", 0, 3)) == "b40 c40 a41 ");
    // After them: more sizes of this font, then the other fonts, none of them twice and none that is open already.
    using font_pool::ChoicesAhead;
    const auto ready = NextChoices("a", 40, 20, 60, near, 40, "", 0, 6);
    assert(Names(ready) == "b40 c40 a41 a39 d40 e40 ");
    assert(Names(ChoicesAhead(ready, "a", 40, 20, 60, {"b", "c", "d", "e", "a", "f", "g", "f"}, 40, 0, 20)) ==
           "a42 a38 a43 a37 a44 a36 f40 g40 ");
    assert(Names(ChoicesAhead(ready, "a", 40, 20, 60, {"f", "g"}, 40, -1, 7)) == "a38 a42 a37 a43 a36 a44 f40 ");
    assert(Names(ChoicesAhead({}, "a", 21, 20, 22, {"b"}, 21, 1, 9)) == "a22 a20 b21 ");
    assert(Names(ChoicesAhead({}, "a.ef", 0, 20, 60, {"b"}, 40, 0, 9)) == "b40 ");
    assert(ChoicesAhead({}, "a", 40, 20, 60, {"b"}, 40, 0, 0).empty());
    // Who changes the size goes on with it.
    // The same way again: two sizes ahead, then back, then the fonts.
    assert(Names(NextChoices("a", 40, 20, 60, near, 40, "e", 1, 6)) == "a41 a42 a39 e40 b40 c40 ");
    assert(Names(NextChoices("a", 40, 20, 60, near, 40, "e", -1, 6)) == "a39 a38 a41 e40 b40 c40 ");
    assert(Names(NextChoices("a", 40, 20, 60, near, 40, "", 6, 2)) == "a41 a42 ");
    assert(Names(NextChoices("a", 59, 20, 60, {}, 60, "", 1, 6)) == "a60 a58 ");
    assert(Names(NextChoices("a", 21, 20, 60, {}, 60, "", -1, 6)) == "a20 a22 ");
    // At the ends of the range, with a bitmap font (it has no size), and with nothing else on the card.
    assert(Names(NextChoices("a", 60, 20, 60, {}, 60, "", 0, 6)) == "a59 ");
    assert(Names(NextChoices("a", 20, 20, 60, {"a"}, 20, "a", -1, 6)) == "a21 ");
    assert(Names(NextChoices("a.ef", 0, 20, 60, {"b"}, 40, "", 0, 6)) == "b40 ");
    assert(NextChoices("a", 40, 20, 60, near, 40, "", 0, 0).empty());
    // Going through the fonts one after the other finds each one ready, also when only two were made ready meanwhile.
    std::vector<std::string> cards = {"a", "b", "c", "d", "e", "f"};
    std::string used = "a", left;
    for (int step = 0; step < 12; ++step) {
        auto files = cards;
        std::rotate(files.begin(), std::find(files.begin(), files.end(), used) + 1, files.end());
        const auto keys = NextChoices(used, 40, 20, 60, files, 40, left, 0, 6);
        const std::string next = files.front();
        const auto at = std::find(keys.begin(), keys.end(), Key{next, 40});
        assert(at - keys.begin() < 2);
        left = std::exchange(used, next);
    }
}

int main() {
    Choices();
    const auto never = [] { assert(!"nothing to wait for"); };
    {   // Opened in the order of the list, taken out ready, and never opened twice.
        Pool pool;
        Ops ops;
        assert(pool.Empty() && !pool.Want({}));
        assert(pool.Want({{"a", 41}, {"a", 39}, {"b", 40}}) && pool.Busy());
        assert(!pool.Want({{"a", 41}, {"a", 39}, {"b", 40}}));  // one task at a time
        pool.Work(ops);
        assert(!pool.Busy() && pool.Size() == 3 && opened == 3 && !pool.Want({{"a", 41}, {"a", 39}, {"b", 40}}));
        assert(pool.Take({"c", 40}, never) == nullptr);
        Font* b = pool.Take({"b", 40}, never);
        assert(b && b->warm && b->key == (Key{"b", 40}) && pool.Size() == 2);
        // The font that was left goes in; after the change other sizes are wanted, and only those are opened.
        Font* a = new Font{{"a", 40}};
        ++alive;
        assert(pool.Give({"a", 40}, a) && !pool.Give({"a", 40}, a));
        assert(pool.Want({{"b", 41}, {"b", 39}, {"a", 40}}));
        pool.Work(ops);
        assert(opened == 5 && alive == 4 && pool.Size() == 3 && a->warm);  // a/41 and a/39 are closed
        assert(pool.Take({"a", 40}, never) == a);
        Close(a), Close(b);
        // The sheet is closed: the task closes the rest, and a font given late is not kept.
        assert(pool.Want({}));
        pool.Work(ops);
        assert(pool.Empty() && alive == 0 && !pool.Give({"a", 40}, nullptr));
        Font late{{"a", 40}};
        assert(!pool.Give({"a", 40}, &late));
    }
    {   // No room: tried once, and again only when something else is wanted.
        Pool pool;
        Ops ops;
        ops.room = false;
        assert(pool.Want({{"a", 1}, {"b", 1}}));
        pool.Work(ops);
        assert(pool.Size() == 0 && !pool.Want({{"a", 1}, {"b", 1}}));
        ops.room = true;
        assert(pool.Want({{"b", 1}}));
        pool.Work(ops);
        assert(pool.Size() == 1);
        pool.Drop(Close);
        assert(pool.Empty() && alive == 0);
        // A task that could not be started does not block the next one, nor a choice.
        assert(pool.Want({{"a", 1}}));
        pool.Abandon();
        assert(!pool.Busy() && !pool.Take({"a", 1}, never) && pool.Want({{"a", 1}}));
        pool.Work(ops);
        pool.Drop(Close);
        assert(alive == 0);
    }
    {   // A choice of the font that is just being opened waits for it; a choice of another one does not.
        Pool pool;
        Ops slow;
        slow.open_us = 60000, slow.letter_us = 20000;
        assert(pool.Want({{"a", 1}, {"b", 1}}));
        std::thread task([&] { pool.Work(slow); });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        assert(!pool.Take({"b", 1}, never));
        int waits = 0;
        Font* a = pool.Take({"a", 1}, [&] { ++waits, std::this_thread::sleep_for(std::chrono::milliseconds(1)); });
        assert(a && waits > 5 && !a->warm);  // stopped at the next letter, not after the last one
        task.join();
        assert(!pool.Busy() && pool.Size() == 0);  // b is not opened behind the back of a choice
        Close(a);
        // Dropped while a font is being opened: the task closes it.
        assert(pool.Want({{"a", 1}}));
        std::thread last([&] { pool.Work(slow); });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        pool.Drop(Close);
        last.join();
        assert(pool.Empty() && alive == 0);
    }
    {   // Everything at once, for the sanitizer: no font is lost, used twice or closed twice.
        Pool pool;
        std::vector<std::thread> tasks;
        std::mt19937 random(7);
        Font* current = nullptr;
        const auto pick = [&] { return Key{std::string(1, char('a' + random() % 4)), int(random() % 3)}; };
        int taken = 0;
        for (int i = 0; i < 6000; ++i) {
            const unsigned what = random() % 100;
            if (what < 60) {
                std::vector<Key> keys;
                for (unsigned n = what < 6 ? 0 : 1 + random() % 5; n > 0; --n) keys.push_back(pick());
                if (pool.Want(keys)) {
                    tasks.emplace_back([&pool] {
                        Ops ops;
                        ops.open_us = 5, ops.letter_us = 1;
                        pool.Work(ops);
                    });
                }
            } else if (what < 97) {
                const Key key = pick();
                Font* font = pool.Take(key, [] { std::this_thread::yield(); });
                if (font) {
                    ++taken;
                    assert(font->key == key);
                    if (current && !pool.Give(current->key, current)) Close(current);
                    current = font;
                }
            } else {
                pool.Drop(Close);
            }
            if (random() % 8 == 0) std::this_thread::sleep_for(std::chrono::microseconds(random() % 200));
        }
        pool.Drop(Close);
        for (auto& task : tasks) task.join();
        pool.Drop(Close);
        if (current) Close(current);
        std::printf("taken %d alive %d, ", taken, alive.load());
        assert(pool.Empty() && alive == 0 && taken > 10);
    }
    std::puts("logic ok");
}
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>
#include "ui/common/drawing/font/ttf_runtime.h"
#include "infra/diagnostics/monoleaf_font_reads.h"
#include <esp_heap_caps.h>
#include <freertos/task.h>
#include "boards/common/storage/sd_access.h"

static int OpenFiles(const std::string& name) {
    int count = 0;
    DIR* dir = opendir("/proc/self/fd");
    while (dirent* entry = readdir(dir)) {
        char target[512] = {};
        const std::string link = std::string("/proc/self/fd/") + entry->d_name;
        if (readlink(link.c_str(), target, sizeof(target) - 1) > 0 && std::string(target).find(name) != std::string::npos) {
            ++count;
        }
    }
    closedir(dir);
    return count;
}
struct Drawn {
    int advance, w, h, x, y;
    std::vector<uint8_t> pixels;
    bool operator==(const Drawn& o) const {
        return advance == o.advance && w == o.w && h == o.h && x == o.x && y == o.y && pixels == o.pixels;
    }
};
static bool Draw(TtfRuntime* font, uint32_t cp, Drawn& out) {
    const auto* lv = TtfRuntimeFont(font);
    lv_font_glyph_dsc_t dsc{};
    if (!lv->get_glyph_dsc(lv, &dsc, cp, 0)) return false;
    dsc.resolved_font = lv;
    out = {dsc.adv_w, dsc.box_w, dsc.box_h, dsc.ofs_x, dsc.ofs_y, {}};
    if (dsc.box_w && dsc.box_h) {
        out.pixels.assign(size_t(dsc.box_w) * dsc.box_h, 0xEE);
        lv_draw_buf_t buffer{};
        buffer.data = out.pixels.data(), buffer.data_size = out.pixels.size();
        if (!lv->get_glyph_bitmap(&dsc, &buffer)) return false;
    }
    lv_font_glyph_dsc_t layout{};
    const auto* narrow = TtfRuntimeLayoutFont(font);
    return narrow->get_glyph_dsc(narrow, &layout, cp, 0) && layout.adv_w == dsc.adv_w;
}
static std::vector<uint32_t> Range(uint32_t from, uint32_t to) {
    std::vector<uint32_t> v;
    for (uint32_t c = from; c <= to; ++c) v.push_back(c);
    return v;
}
static void Same(TtfRuntime* font, TtfRuntime* fresh, const std::vector<uint32_t>& letters) {
    int seen = 0;
    for (uint32_t cp : letters) {
        Drawn a, b;
        const bool have = Draw(fresh, cp, b);
        assert(Draw(font, cp, a) == have && (!have || a == b));
        seen += have;
    }
    assert(seen > int(letters.size()) / 2);
}

int main(int argc, char** argv) {
    assert(argc == 4);
    const std::string first = argv[1], second = argv[2], folder = argv[3];
    const auto name = [](const std::string& path) { return path.substr(path.rfind('/') + 1); };
    const auto page = Range('a', 'z'), rest = Range(0xC0, 0x17F), capitals = Range('A', 'Z');
    std::atomic<bool> go{false};

    auto* current = TtfRuntimeOpen(first.c_str(), 40);
    auto* reference = TtfRuntimeOpen(second.c_str(), 40);
    auto* spare = TtfRuntimeOpen(second.c_str(), 40, TtfRuntimeUse::ReaderSpare);
    assert(current && reference && spare && TtfRuntimePrewarm(spare, page.data(), page.size(), &go));
    assert(OpenFiles(name(second)) == 1);
    TtfRuntimePark(spare);
    assert(OpenFiles(name(second)) == 1);  // the other font reads the same file: it stays open
    TtfRuntimeClose(reference);
    TtfRuntimePark(spare);
    assert(OpenFiles(name(second)) == 0);  // nothing keeps the card busy
    // What was drawn before is still there without the file.
    const auto blocks = font_reads::blocks.load();
    for (uint32_t cp : page) {
        Drawn d;
        assert(Draw(spare, cp, d));
    }
    assert(OpenFiles(name(second)) == 0 && font_reads::blocks.load() == blocks);
    // Kept ready it has only the memory these letters need, and they are the same.
    const size_t before = stub_psram_used;
    TtfRuntimeTrim(spare);
    TtfRuntimeTrim(spare);
    assert(before - stub_psram_used > 256 * 1024);
    for (uint32_t cp : page) {
        Drawn d;
        assert(Draw(spare, cp, d));
    }
    assert(OpenFiles(name(second)) == 0 && font_reads::blocks.load() == blocks);
    // In use: the bitmaps move into the full cache, other letters open the file again, everything looks the same.
    TtfRuntimeAdopt(spare);
    TtfRuntimeAdopt(spare);
    TtfRuntimeAdopt(nullptr);
    TtfRuntimePark(nullptr);
    TtfRuntimeTrim(nullptr);
    assert(OpenFiles(name(second)) == 0);
    reference = TtfRuntimeOpen(second.c_str(), 40);
    Same(spare, reference, page);
    assert(font_reads::blocks.load() >= blocks);
    Same(spare, reference, rest);
    Same(spare, reference, capitals);
    Same(spare, reference, page);
    TtfRuntimePark(spare);
    TtfRuntimeClose(reference);
    // Memory is short: the font keeps the small cache and still draws.
    auto* small = TtfRuntimeOpen(first.c_str(), 41, TtfRuntimeUse::ReaderSpare);
    assert(small && TtfRuntimePrewarm(small, page.data(), page.size(), nullptr));
    stub_psram_free = 1u << 20;
    TtfRuntimeAdopt(small);
    stub_psram_free = 12u << 20;
    auto* small_reference = TtfRuntimeOpen(first.c_str(), 41);
    Same(small, small_reference, page);
    Same(small, small_reference, rest);
    // As small as its letters, and there is no memory for the full cache: it takes the small one, or none at all.
    for (const size_t left : {size_t(1) << 20, size_t(0)}) {
        TtfRuntimeTrim(small);
        stub_psram_free = left;
        TtfRuntimeAdopt(small);
        Same(small, small_reference, rest);
        stub_psram_free = 12u << 20;
        Same(small, small_reference, capitals);
        TtfRuntimeAdopt(small);
        Same(small, small_reference, page);
    }
    // One letter, then letters that are larger than all the memory it kept.
    auto* tiny = TtfRuntimeOpen(first.c_str(), 80, TtfRuntimeUse::ReaderSpare);
    auto* tiny_reference = TtfRuntimeOpen(first.c_str(), 80);
    const std::vector<uint32_t> dot{'.'};
    assert(TtfRuntimePrewarm(tiny, dot.data(), 1, nullptr));
    TtfRuntimeTrim(tiny);
    Same(tiny, tiny_reference, capitals);
    TtfRuntimeClose(tiny);
    TtfRuntimeClose(tiny_reference);
    // The bitmap ring has gone round before the font is taken: only what is still in it moves.
    const auto many = Range(0x20, 0x24F);
    auto* huge = TtfRuntimeOpen(first.c_str(), 80, TtfRuntimeUse::ReaderSpare);
    auto* huge_reference = TtfRuntimeOpen(first.c_str(), 80);
    for (int i = 0; i < 3; ++i) TtfRuntimePrewarm(huge, many.data(), many.size(), nullptr);
    TtfRuntimeAdopt(huge);
    Same(huge, huge_reference, many);
    // Stopped at once.
    go = true;
    const auto letters = Range(0x250, 0x2FF);
    assert(!TtfRuntimePrewarm(huge, letters.data(), letters.size(), &go));
    for (auto* font : {current, spare, small, small_reference, huge, huge_reference}) TtfRuntimeClose(font);

    // A file that was replaced, or a card that was changed, while the font was parked: no letters, no wrong letters.
    for (int how = 0; how < 2; ++how) {
        const std::string copy = folder + "/copy.ttf";
        assert(std::system(("cp '" + second + "' '" + copy + "'").c_str()) == 0);
        auto* parked = TtfRuntimeOpen(copy.c_str(), 40, TtfRuntimeUse::ReaderSpare);
        assert(parked && TtfRuntimePrewarm(parked, page.data(), page.size(), nullptr));
        TtfRuntimePark(parked);
        if (how == 0) {
            assert(std::system(("cp '" + first + "' '" + copy + "'").c_str()) == 0);
            const utimbuf old{1000, 1000};
            utime(copy.c_str(), &old);
        } else {
            ++stub_mount;
        }
        Drawn d;
        assert(Draw(parked, 'a', d) && !Draw(parked, 'W', d) && OpenFiles("copy.ttf") == 0);
        TtfRuntimeClose(parked);
    }

    // The pool with real fonts, as the Fonts sheet uses it: a font is opened, taken, used and given back.
    struct Work {
        std::vector<uint32_t> letters;
        TtfRuntime* open(const Key& key) { return TtfRuntimeOpen(key.file.c_str(), key.size, TtfRuntimeUse::ReaderSpare); }
        bool warm(TtfRuntime* font, const std::atomic<bool>& stop) {
            TtfRuntimePrewarm(font, letters.data(), letters.size(), &stop);
            if (stop.load()) return false;
            TtfRuntimeTrim(font);
            TtfRuntimePark(font);
            return true;
        }
        void close(TtfRuntime* font) { TtfRuntimeClose(font); }
    } work{page};
    font_pool::Pool<TtfRuntime> pool;
    Key now{first, 30};
    auto* used = TtfRuntimeOpen(first.c_str(), 30);
    for (int turn = 0; turn < 6; ++turn) {
        const std::string other = now.file == first ? second : first;
        if (pool.Want({{now.file, now.size + 1}, {now.file, now.size - 1}, {other, now.size}})) {
            std::thread([&] { pool.Work(work); }).join();
        }
        assert(pool.Size() == 3);
        const Key next = turn % 3 == 0 ? Key{other, now.size} : Key{now.file, now.size + 1};
        auto* font = pool.Take(next, [] { vTaskDelay(1); });
        assert(font);
        TtfRuntimeAdopt(font);
        auto* fresh = TtfRuntimeOpen(next.file.c_str(), next.size);
        Same(font, fresh, page);
        Same(font, fresh, capitals);
        TtfRuntimeClose(fresh);
        assert(pool.Give(now, used));
        used = font, now = next;
    }
    pool.Drop(TtfRuntimeClose);
    TtfRuntimeClose(used);
    assert(pool.Empty() && OpenFiles(".ttf") == 0);
    std::puts("fonts ok");
}
#endif
