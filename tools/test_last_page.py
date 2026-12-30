"""1.8.4: a book opens with the picture of the page it was left on.

Compiles the real monoleaf_last_page.cc and monoleaf_page_pack.h on the host: a page comes back pixel for pixel, and only for
the file, the place and the settings it was drawn with; damaged files are never used; and several tasks may ask at the same
time. The reader's side is checked by its source. No timing claim.
"""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
READER = ROOT / "business/reader"
UI = ROOT / "ui/apps/book"

STUBS = {
    "esp_log.h": "#pragma once\n__attribute__((format(printf, 2, 3))) inline void Log(const char*, const char*, ...) {}\n"
                 "#define ESP_LOGW Log\n#define ESP_LOGI Log\n",
    "esp_timer.h": "#pragma once\n#include <cstdint>\ninline int64_t esp_timer_get_time() { return 0; }\n",
    "infra/storage/sd_paths.h": '#pragma once\n#define SD_PATH_BOOK_CACHE "cache"\n',
    "infra/image/raster_image.h": """#pragma once
#include <cstdint>
#include <utility>
#include <vector>
struct RasterImage {
    std::vector<uint8_t> pixels; uint16_t width = 0, height = 0; const uint8_t* bound = nullptr;
    RasterImage() = default;
    RasterImage(const RasterImage& other) { *this = other; }
    RasterImage& operator=(const RasterImage& other) {
        pixels = other.pixels; width = other.width; height = other.height; BindDsc();
        return *this;
    }
    void BindDsc() { bound = pixels.data(); }
    bool empty() const { return pixels.empty() || !width || !height; }
};
""",
    "business/reader/book_bookmarks.h": "#pragma once\n#include <cstdint>\n"
                                        "struct BookSourcePosition { uint32_t chapter = 0, block = 0, offset = 0; };\n",
    "business/reader/book_library.h": "#pragma once\n#include <atomic>\n#include <cstdint>\n"
                                      "inline std::atomic<uint32_t> revision{1};\n"
                                      "inline uint32_t BookLibraryRevision() { return revision; }\n",
    "business/reader/book_session.h": """#pragma once
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include "business/reader/book_bookmarks.h"
struct SavedPlace { BookSourcePosition at; uint64_t size; int64_t mtime; };
inline std::map<std::string, SavedPlace> places;  // the .pos files
inline std::mutex places_mutex;
struct BookSession {
    static bool PeekSavedPlace(const char* path, BookSourcePosition& at, uint64_t& size, int64_t& mtime) {
        std::lock_guard<std::mutex> lock(places_mutex);
        const auto found = places.find(path);
        if (found == places.end()) return false;
        at = found->second.at; size = found->second.size; mtime = found->second.mtime;
        return true;
    }
};
""",
    "infra/diagnostics/firmware_memory.h": """#pragma once
#include <atomic>
#include <cstddef>
constexpr size_t kFirmwarePsramReserveBytes = 1 << 20;
inline std::atomic<bool> memory_left{true};
inline void (*reclaim)(void*) = nullptr;
inline bool FirmwarePsramCanAllocate(size_t, size_t = 0) { return memory_left; }
struct FirmwareCacheReclaimer { FirmwareCacheReclaimer(void (*f)(void*), void*) { reclaim = f; } };
""",
    "boards/common/storage/sd_access.h": """#pragma once
#include <atomic>
inline std::atomic<bool> quiescing{false};
inline bool SdAccessIsQuiescing() { return quiescing; }
struct SdAccessTransaction { bool ok = !quiescing; explicit operator bool() const { return ok; } };
""",
}

TEST = r'''
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>
#include <sys/stat.h>
#include "boards/common/storage/sd_access.h"
#include "business/reader/book_library.h"
#include "business/reader/book_session.h"
#include "business/reader/monoleaf_last_page.h"
#include "business/reader/monoleaf_page_pack.h"
#include "infra/diagnostics/firmware_memory.h"
namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;

static std::mt19937 random_(184);

// Something like a page: rows of dark strokes on paper, with grey edges, and rows that repeat the one above.
static Bytes Page(size_t width, size_t height, bool grey) {
    Bytes pixels(width * height, 255);
    for (size_t y = 0; y < height; ++y) {
        uint8_t* row = pixels.data() + y * width;
        if (y % 40 > 24 || y / 40 % 9 == 8) continue;
        if (y && random_() % 3 == 0) { std::memcpy(row, row - width, width); continue; }
        for (size_t x = 10; x + 12 < width; x += 6 + random_() % 9) {
            const size_t stroke = 1 + random_() % 5;
            for (size_t i = 0; i < stroke; ++i) row[x + i] = 0;
            if (grey) row[x - 1] = uint8_t(random_()), row[x + stroke] = uint8_t(random_());
        }
    }
    return pixels;
}

static void SamePixels(const Bytes& pixels, size_t width, size_t limit = SIZE_MAX / 2) {
    Bytes packed{1, 2, 3}, back(pixels.size(), 77);
    assert(page_pack::Pack(pixels.data(), pixels.size(), width, packed, limit) && packed[2] == 3);
    assert(packed.size() <= pixels.size() + pixels.size() / 64 + 8);  // never much more than the page itself
    assert(page_pack::Unpack(packed.data() + 3, packed.size() - 3, width, back.data(), back.size()) && back == pixels);
}

static void TestPack() {
    for (const size_t run : {1, 2, 3, 47, 48, 49, 50, 303, 304, 305, 4143, 4144, 4145, 9000}) {
        for (const int value : {255, 0, 7}) {
            for (const size_t width : {run, size_t(1)}) {
                Bytes pixels(run, uint8_t(value));
                SamePixels(pixels, width);
                Bytes noise(run);
                for (auto& p : noise) p = uint8_t(random_());
                SamePixels(noise, width);
                pixels.insert(pixels.end(), noise.begin(), noise.end());
                SamePixels(pixels, width);
                noise.insert(noise.end(), pixels.begin(), pixels.end());
                SamePixels(noise, width);
            }
        }
    }
    for (int round = 0; round < 300; ++round) {  // short runs of everything, in rows of any width
        const size_t width = 1 + random_() % 700, height = 1 + random_() % 12;
        Bytes pixels(width * height);
        for (size_t i = 0; i < pixels.size();) {
            const unsigned kind = random_() % 4;
            for (size_t n = 1 + random_() % (random_() % 2 ? 6 : 400); n && i < pixels.size(); --n, ++i) {
                pixels[i] = kind == 0 && i >= width ? pixels[i - width] : kind == 1 ? 255 : kind == 2 ? 0 : uint8_t(random_());
            }
        }
        SamePixels(pixels, width);
    }
    for (const bool grey : {false, true}) {
        const Bytes pixels = Page(612, 1090, grey);
        SamePixels(pixels, 612);
        Bytes packed, back(pixels.size());
        assert(page_pack::Pack(pixels.data(), pixels.size(), 612, packed, pixels.size()));
        const size_t whole = packed.size();
        assert(whole < pixels.size() / 2);
        packed.clear();
        assert(!page_pack::Pack(pixels.data(), pixels.size(), 612, packed, whole - 1));
        packed.clear();
        assert(page_pack::Pack(pixels.data(), pixels.size(), 612, packed, whole));
        // Cut short, longer, or with wrong bytes: refused or another page, but never past an end.
        assert(!page_pack::Unpack(packed.data(), whole - 1, 612, back.data(), back.size()));
        assert(!page_pack::Unpack(packed.data(), whole, 612, back.data(), back.size() - 612));
        for (int round = 0; round < 400; ++round) {
            Bytes wrong(packed.begin(), packed.begin() + random_() % (whole + 1));
            for (int i = 0; i < 3 && !wrong.empty(); ++i) wrong[random_() % wrong.size()] = uint8_t(random_());
            wrong.shrink_to_fit();
            page_pack::Unpack(wrong.data(), wrong.size(), 612, back.data(), back.size());
        }
    }
    uint8_t one = 0;
    Bytes out;
    assert(!page_pack::Pack(&one, 1, 0, out, 9) && !page_pack::Pack(&one, 1, 2, out, 9) && !page_pack::Pack(nullptr, 0, 1, out, 9));
    assert(!page_pack::Unpack(&one, 1, 0, &one, 1) && !page_pack::Unpack(nullptr, 0, 1, &one, 1));
}

static unsigned Slot(const std::string& path) {
    uint64_t hash = 14695981039346656037ull;
    for (const unsigned char c : path) hash = (hash ^ c) * 1099511628211ull;
    return unsigned((hash >> 32) % 128);
}

static fs::path File(const std::string& path) {
    char name[40];
    std::snprintf(name, sizeof(name), "cache/pages/%02X.MLP", Slot(path));
    return name;
}

// A name whose page has another file than that of `other`: the folder of a test run is part of it, so by chance (1 of 128) two
// books would have the same one.
static std::string Apart(const std::string& name, const std::string& type, const std::string& other) {
    std::string found = name + type;
    for (int i = 0; Slot(fs::absolute(found).string()) == Slot(other); ++i) found = name + std::to_string(i) + type;
    return found;
}

static std::string Book(const std::string& name, uint32_t block) {
    const std::string path = fs::absolute(name).string();
    std::ofstream(path) << name;
    struct stat info{};
    assert(stat(path.c_str(), &info) == 0);
    std::lock_guard<std::mutex> lock(places_mutex);
    places[path] = {{1, block, 3}, uint64_t(info.st_size), int64_t(info.st_mtime)};
    return path;
}

static std::unique_ptr<LastPage> Closed(const std::string& path, uint64_t look, const Bytes& pixels, uint16_t width = 612) {
    auto page = std::make_unique<LastPage>();
    std::lock_guard<std::mutex> lock(places_mutex);
    const auto& place = places.at(path);
    page->path = path; page->size = place.size; page->mtime = place.mtime; page->look = look; page->at = place.at;
    page->title = "Chương 3 — Trở về"; page->percent = "12.3%"; page->pages = look % 2 ? "" : "18 / 402";
    page->picture.pixels = pixels; page->picture.width = width; page->picture.height = uint16_t(pixels.size() / width);
    return page;
}

static void SamePage(const std::unique_ptr<LastPage>& page, const std::string& path, uint64_t look, const Bytes& pixels) {
    assert(page && page->path == path && page->look == look && page->at.chapter == 1 && page->at.offset == 3);
    assert(page->title == "Chương 3 — Trở về" && page->percent == "12.3%" && page->pages == (look % 2 ? "" : "18 / 402"));
    assert(page->picture.width == 612 && page->picture.pixels == pixels && page->picture.bound == page->picture.pixels.data());
}

static void TestStore() {
    fs::create_directory("cache");
    const Bytes first = Page(612, 1090, true), second = Page(612, 1000, false);
    const std::string a = Book("Truyện Kiều.epub", 5), b = Book(Apart("b", ".txt", a), 9);
    assert(File(a) != File(b));
    assert(!FindLastPage(a, 2) && !LoadLastPage(a, 2) && !FindLastPage("", 2) && !LoadLastPage("", 2));
    KeepLastPage(nullptr);
    SaveLastPage();
    assert(!fs::exists("cache/pages"));

    // In memory at once, before and after it was packed, for as often as it is asked. Only with the settings it was drawn with.
    KeepLastPage(Closed(a, 2, first));
    SamePage(FindLastPage(a, 2), a, 2, first);
    assert(!FindLastPage(a, 3) && !FindLastPage(b, 2) && !fs::exists(File(a)));
    SaveLastPage();
    assert(fs::exists(File(a)) && fs::file_size(File(a)) < first.size() / 2);
    SamePage(FindLastPage(a, 2), a, 2, first);
    SamePage(FindLastPage(a, 2), a, 2, first);
    assert(!FindLastPage(a, 3) && !FindLastPage(b, 2));
    // The same page is not written twice, and another one is.
    fs::remove(File(a));
    KeepLastPage(Closed(a, 2, first));
    SaveLastPage();
    assert(!fs::exists(File(a)));
    KeepLastPage(Closed(a, 2, second));
    SaveLastPage();
    assert(fs::exists(File(a)));
    KeepLastPage(Closed(a, 2, first));
    SaveLastPage();

    // From the card, when it is no longer in memory.
    KeepLastPage(Closed(b, 3, second));
    SaveLastPage();
    assert(!FindLastPage(a, 2));
    SamePage(LoadLastPage(a, 2), a, 2, first);
    SamePage(LoadLastPage(b, 3), b, 3, second);
    assert(!LoadLastPage(a, 3) && !LoadLastPage(b, 2));
    // The book was read on, was replaced, is gone, or has no saved place.
    const auto place = places[a];
    places[a].at.block = 6;
    assert(!LoadLastPage(a, 2));
    places[a] = place; places[a].at.offset = 4;
    assert(!LoadLastPage(a, 2));
    places[a] = place; places[a].size += 1;
    assert(!LoadLastPage(a, 2));
    places[a] = place; places[a].mtime += 1;
    assert(!LoadLastPage(a, 2));
    places.erase(a);
    assert(!LoadLastPage(a, 2));
    places[a] = place;
    std::ofstream(a, std::ios::app) << "more";
    assert(!LoadLastPage(a, 2));
    fs::remove(a);
    assert(!LoadLastPage(a, 2));
    Book("Truyện Kiều.epub", 5);
    KeepLastPage(Closed(a, 2, first));
    SaveLastPage();
    SamePage(LoadLastPage(a, 2), a, 2, first);

    // Another book with the same number takes the file, and does not pass for the first.
    std::string c;
    for (int i = 0; c.empty(); ++i) {
        const std::string name = "c" + std::to_string(i) + ".epub";
        if (Slot(fs::absolute(name).string()) == Slot(a)) c = Book(name, 1);
    }
    assert(!LoadLastPage(c, 2));
    KeepLastPage(Closed(c, 2, second));
    SaveLastPage();
    assert(!LoadLastPage(a, 2) && !FindLastPage(a, 2));
    SamePage(LoadLastPage(c, 2), c, 2, second);

    // Cut short, one byte wrong, or not a page at all.
    KeepLastPage(Closed(a, 2, first));
    SaveLastPage();
    const auto file = File(a);
    Bytes good(fs::file_size(file));
    std::ifstream(file, std::ios::binary).read(reinterpret_cast<char*>(good.data()), good.size());
    const auto put = [&](const Bytes& data) {
        std::ofstream(file, std::ios::binary | std::ios::trunc).write(reinterpret_cast<const char*>(data.data()), data.size());
    };
    for (int round = 0; round < 300; ++round) {
        Bytes wrong = good;
        if (round < 100) {
            wrong[round < 72 ? wrong.size() - 1 - round : random_() % wrong.size()] ^= uint8_t(1 + random_() % 255);
        } else if (round < 200) {
            wrong.resize(round < 110 ? round - 100 : random_() % wrong.size());
        } else {
            for (auto& value : wrong) value = uint8_t(random_());
        }
        put(wrong);
        assert(!LoadLastPage(a, 2));
    }
    put(good);
    SamePage(LoadLastPage(a, 2), a, 2, first);

    // A page that does not pack, or is no page of text, is not kept on the card.
    Bytes noise(612 * 1090);
    for (auto& p : noise) p = uint8_t(random_());
    KeepLastPage(Closed(b, 3, noise));
    SaveLastPage();
    SamePage(LoadLastPage(b, 3), b, 3, second);
    assert(!FindLastPage(b, 3));
    auto broken = Closed(b, 3, first);
    broken->picture.height -= 1;
    KeepLastPage(std::move(broken));
    SaveLastPage();
    SamePage(LoadLastPage(b, 3), b, 3, second);
    auto nameless = Closed(b, 3, first);
    nameless->title.assign(5000, 'x');
    KeepLastPage(std::move(nameless));
    SaveLastPage();
    SamePage(LoadLastPage(b, 3), b, 3, second);
}

static void TestMemory() {
    const Bytes first = Page(612, 700, true), second = Page(612, 710, true);
    const std::string a = Book("d.epub", 5), b = Book(Apart("e", ".epub", a), 6);
    // Home shows a book: its page comes into memory, unless the book was read on somewhere else.
    KeepLastPage(Closed(a, 2, first));
    SaveLastPage();
    KeepLastPage(Closed(b, 2, second));
    SaveLastPage();
    PrepareLastPage(a);
    SamePage(FindLastPage(a, 2), a, 2, first);
    assert(!FindLastPage(b, 2));
    places[b].at.block = 7;
    PrepareLastPage(b);
    assert(!FindLastPage(b, 2));
    SamePage(FindLastPage(a, 2), a, 2, first);
    places[b].at.block = 6;
    // A changed card: the page is not used before it was compared with the book again.
    ++revision;
    assert(!FindLastPage(a, 2));
    PrepareLastPage(a);
    SamePage(FindLastPage(a, 2), a, 2, first);
    ++revision;
    places[a].at.block = 8;
    PrepareLastPage(a);
    assert(!FindLastPage(a, 2));
    places[a].at.block = 5;
    // The book that was just closed goes before the one that Home shows.
    KeepLastPage(Closed(b, 4, second));
    PrepareLastPage(a);
    SamePage(FindLastPage(b, 4), b, 4, second);
    SaveLastPage();

    // Nothing is held when memory is short, or after it was asked back.
    PrepareLastPage(a);
    assert(FindLastPage(a, 2));
    reclaim(nullptr);
    assert(!FindLastPage(a, 2));
    memory_left = false;
    PrepareLastPage(a);
    KeepLastPage(Closed(b, 4, second));
    assert(!FindLastPage(b, 4) && !LoadLastPage(a, 2));
    memory_left = true;
    assert(!FindLastPage(a, 2));
    SamePage(LoadLastPage(a, 2), a, 2, first);

    // The card is about to go: the page waits in memory, and is written when it is asked for again.
    KeepLastPage(Closed(a, 6, second));
    quiescing = true;
    SaveLastPage();
    assert(!LoadLastPage(a, 2));
    PrepareLastPage(b);
    quiescing = false;
    SamePage(FindLastPage(a, 6), a, 6, second);
    assert(!LoadLastPage(a, 6));
    PrepareLastPage(a);
    SamePage(LoadLastPage(a, 6), a, 6, second);

    // The reader goes on, or the book is deleted.
    ForgetLastPage(b);
    SamePage(FindLastPage(a, 6), a, 6, second);
    ForgetLastPage(a);
    assert(!FindLastPage(a, 6) && fs::exists(File(a)));
    KeepLastPage(Closed(a, 6, second));
    RemoveLastPage(a);
    assert(!FindLastPage(a, 6) && !fs::exists(File(a)));
    KeepLastPage(Closed(a, 6, second));
    SaveLastPage();
    assert(fs::exists(File(a)));
}

static void TestTasks() {
    const Bytes first = Page(612, 300, true), second = Page(612, 310, true);
    const std::string a = Book("f.epub", 5), b = Book(Apart("g", ".epub", a), 6);
    std::vector<std::thread> tasks;
    std::atomic<int> found{0};
    for (int task = 0; task < 5; ++task) {
        tasks.emplace_back([&, task] {
            for (int round = 0; round < 60; ++round) {
                if (task == 0) KeepLastPage(round % 2 ? Closed(a, 2, first) : Closed(b, 2, second));
                if (task == 1) SaveLastPage();
                if (task == 2) PrepareLastPage(round % 2 ? a : b);
                if (task == 3 && round % 10 == 0) reclaim(nullptr);
                if (task == 3 && round % 10 == 5) ForgetLastPage(a);
                if (task == 4) {
                    if (const auto page = FindLastPage(a, 2)) SamePage(page, a, 2, first), ++found;
                    if (const auto page = LoadLastPage(b, 2)) SamePage(page, b, 2, second), ++found;
                }
                std::this_thread::yield();
            }
        });
    }
    for (auto& task : tasks) task.join();
    KeepLastPage(Closed(a, 2, first));
    SaveLastPage();
    SamePage(LoadLastPage(a, 2), a, 2, first);
}

int main() {
    TestPack();
    TestStore();
    TestMemory();
    TestTasks();
    std::puts("last page ok");
}
'''

with tempfile.TemporaryDirectory(prefix="monoleaf-last-page-") as directory:
    d = Path(directory)
    for name, text in STUBS.items():
        (d / name).parent.mkdir(parents=True, exist_ok=True)
        (d / name).write_text(text)
    for name in ("monoleaf_last_page.h", "monoleaf_last_page.cc", "monoleaf_page_pack.h"):
        (d / "business/reader" / name).write_text((READER / name).read_text())
    (d / "test.cc").write_text(TEST)
    jobs = []
    for name, flags in (("memory", "-fsanitize=address,undefined"), ("tasks", "-fsanitize=thread")):
        (d / name).mkdir()
        jobs.append(subprocess.Popen(["g++", "-std=c++20", "-O1", "-g1", "-Wall", "-Wextra", "-Werror", flags,
                                      "-fno-sanitize-recover=all", "-pthread", f"-I{d}", str(d / "test.cc"),
                                      str(d / "business/reader/monoleaf_last_page.cc"), "-o", str(d / name / "test")]))
    assert all([job.wait() == 0 for job in jobs])
    runs = [subprocess.Popen(["./test"], cwd=d / name, stdout=subprocess.DEVNULL) for name in ("memory", "tasks")]
    assert all([run.wait() == 0 for run in runs])


def body(text, start):
    return text.split(start, 1)[1].split("\n}\n", 1)[0]


def source(name):
    return (UI / name).read_text()


opening = source("reader/monoleaf_opening_page.cc")
worker = source("reader/book_open_worker.cc")
render = source("reader/book_reader_body.cc")

# Everything that changes a page changes the number its picture is kept under.
look = body(opening, "uint64_t ReaderPageLook() {")
prefs = (READER / "book_reader_prefs.h").read_text()
for name in ("FontFile", "FontSize", "LineSpacingPercent", "ParaGap", "Antialias", "UnderlineMode", "WritingMode", "TextAlign",
             "TextDirection", "InlineImages", "Hyphenation", "HyphenationLanguage"):
    assert f"BookReaderPrefs{name}(" in prefs and f"BookReaderPrefs{name}()" in look, name
assert "BookTextOption::Count" in look and "esp_app_get_description()->version" in look and "ReadContentArea()" in look

# The kept page is shown before the book is read, and the book starts whether there is one or not.
queue = body(worker, "void QueueReaderOpen() {")
assert queue.index("HoldOpeningPicture(") < queue.index("OpeningPageBegin(path);") < queue.index("StartOpenWorkerWhenFontReady();")
job = body(worker, "void OpenBookWorker(void* arg) {")
assert job.index("SdAccessPermit permit;") < job.index("OpeningPageLoad(ctx->last_page);") < job.index("session->Open(ctx->info)")
# Its own page replaces it only when it looks different; then nothing is left for the panel to do.
page = body(render, "void RenderReaderPage() {")
assert "reuse_raster && prepared->direction == 0 && OpeningPageIs(prepared->raster)" in page
assert page.index("OpeningPageIs(") < page.index("if (OpeningPageEnd()) {") < page.index("if (!same_page) {\n            lv_obj_t* col = PlacePageRaster(")
assert re.search(r"ReaderPageDrawn\(background == 0 && !prepared->partial && PageIsTextOnly\(\*page\)\);", page)
assert page.index("ReaderPageDrawn(false);") < page.index("PlacePageRaster(")
# A message takes its place, a touch waits for the book, and a page is only kept while its book is open.
assert "OpeningPageDrop();" in body(source("book_text_util.cc"), "void Book_ShowMessage(")
# 1.9.2: back from another screen with the Fonts or Settings sheet: the kept page and the sheet are the first picture. Only a
# page and a list from memory, only the sheets that do not ask the book, and nothing on them can be touched before it is open.
begin = body(opening, "void OpeningPageBegin(const std::string& path)")
again = begin[begin.index("settings_resume_after_open"):begin.index("s_opening.card = {")]
assert "tab == 3 || (tab == 1 && ReadFontListKept())" in again and "FindLastPage(path, look)" in again and "return;" in again
show = body(opening, "bool Show(LastPage& page, const char* from) {")
assert show.index("ShowReaderPicture(") < show.index("ShowReadSettingsSheet(false);") < show.index("PlacePane(") < show.index("ShowLayoutPicture(")
assert "RemovePane();" in body(opening, "void EndOpening() {")
done = body(source("reader/book_open_worker.cc"), "static void AsyncOpenDone(void* user_data) {")
assert done.index("HideReadChrome();") < done.index("OpeningSheetShown()") < done.index("RenderReaderPage();") < done.index("OpeningSheetReady();")
sheet = source("settings/book_settings_sheet.cc")
assert "SheetWaitsForBook()" in body(sheet, "void RebuildSettingsSheet() {")
assert "SheetWaitsForBook()" in body(source("reader/book_reader_overlay.cc"), "void RefreshSettingsSheet() {")
keys = body(source("book_vk.cc"), "bool BookScreen::OnVkKey(const char* key_name) {")
assert keys.index("OpeningSheetShown()") < keys.index("AsyncHideReadChrome")
assert "OpeningPageShown() ? 0 : ReadingSheetTextAbove()" in source("reader/book_page_work.cc")
# Looking at the fonts to download changes nothing on the card: the list and the font of the book stay. A download ends both.
assert "ForgetReadFontList" not in body(source("book_nav.cc"), "void OpenReadingFontStore() {")
store = source("../../home/monoleaf_font_store_ui.cc")
install = body(store, "void ApplyInstall(void* data) {")
assert install.index("ForgetReadFontList();") < install.index("event->family != s_family")
remember = body(opening, "void OpeningPageRemember(BookTapZoneAction action) {")
assert remember.index("if (!s_opening.seen) {") < remember.index("s_opening.action = action;")
assert body(source("book_nav.cc"), "void ReleaseReaderSessionForLeave() {").strip().startswith("ReaderPageKeep();")
off = body(source("book_screen.cc"), "bool BookScreen::PreparePowerOff() {")
assert off.index("SaveProgress()") < off.index("ReaderPageKeep(true);") < off.index("SaveLastPage();") < off.index("saved.store(2, std::memory_order_release);\n            },")
session = (READER / "book_session.cc").read_text()
assert "RemoveLastPage(book);" in body(session, "bool BookSession::DeleteFile(const char* book) {")
assert "ForgetLastPage(book);" in body(session, "bool BookSession::SetFinished(")
print("PASS last page: exact, only for its book, place and settings, and never from a damaged file")
