"""Library covers: kept covers are in the first picture of a page, the others arrive together, and neighbouring pages
are prepared. Compiles the real cover code of monoleaf_library.cc and list_thumbnail_cache.cc with a small stand-in for
LVGL, the card and the book decoder."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
library = (ROOT / "ui/home/monoleaf_library.cc").read_text()


def cut(start, end):
    return library[library.index(start):library.index(end)]


ui = cut("struct Book {", "struct LibraryUi {")
control = cut("// Shared by the page on screen and its cover job.", "static std::atomic<bool> s_progress_loading")
covers = cut("static int PageCount() {", "// As SetTextIfNew: LVGL also")
cache = (ROOT / "business/reader/list_thumbnail_cache.cc").read_text()
cache = "\n".join(line for line in cache.splitlines() if not line.startswith("#include"))
header = (ROOT / "business/reader/list_thumbnail_cache.h").read_text().replace('#include "reader_types.h"', "")
page = cut("static void ShowPageContent() {", "static void ApplyScan(void* user_data) {")
one = cut("static void ShowOneBookPage() {", "static void ShowPageContent() {")
assert "    LeaveCoverPage();\n    std::fill(std::begin(s.covers)" in page
assert page.count("if(!ShowKeptCover(i,") == 2 and one.count("if(ShowKeptCover(i,s.books[idx]->path))continue;") == 1
assert one.index("lv_obj_clean(tile.cover);") < one.index("if(ShowKeptCover(")
assert library.count("s_cover_epoch.fetch_add(1)") == 1, "a page is only left through LeaveCoverPage()"
click = cut("static void OnRowClicked(", "static bool TurnPage(")
assert "StopCoverPrefetch();" in click

test = r'''
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <utility>
#include <vector>
#include "ui/home/monoleaf_cover_page.h"
#include "ui/home/monoleaf_one_book.h"
#define ESP_LOGI(tag, ...) ((void)(tag), std::snprintf(last_log, sizeof(last_log), __VA_ARGS__))
#define ESP_LOGD(...) ((void)0)
#define LV_EVENT_DELETE 0
#define LV_OBJ_FLAG_CLICKABLE 0
#define LV_ALIGN_BOTTOM_LEFT 0
#define LV_OPA_COVER 0
#define access FakeAccess
#define SD_FILE_PATH_CAPACITY 256
static char last_log[400];
static int64_t now_us = 1;
static int64_t esp_timer_get_time() { return now_us; }

// Pictures and widgets: an object remembers its text or picture and what frees it.
struct RasterImage {
    int dsc = 0; std::vector<uint8_t> pixels; uint16_t width = 0, height = 0;
    bool empty() const { return pixels.empty(); }
    void BindDsc() {}
};
struct lv_event_t { void* data; };
struct lv_obj_t {
    std::string text; const RasterImage* image = nullptr; std::vector<lv_obj_t*> children;
    void (*on_delete)(lv_event_t*) = nullptr; void* data = nullptr;
};
static int redraws = 0;
static void Drop(lv_obj_t* o) {
    for (auto* c : o->children) Drop(c);
    lv_event_t e{o->data};
    if (o->on_delete) o->on_delete(&e);
    delete o;
}
static void lv_obj_clean(lv_obj_t* o) { for (auto* c : o->children) Drop(c); o->children.clear(); }
static void* lv_event_get_user_data(lv_event_t* e) { return e->data; }
static lv_obj_t* lv_image_create(lv_obj_t* parent) { auto* o = new lv_obj_t; parent->children.push_back(o); return o; }
static void lv_image_set_src(lv_obj_t*, const int*) { ++redraws; }
static void lv_obj_add_event_cb(lv_obj_t* o, void (*cb)(lv_event_t*), int, RasterImage* data) {
    o->on_delete = cb; o->data = data; o->image = data;
}
enum class EpdContentRole { Cover };
static void EpdSetContentRole(lv_obj_t*, EpdContentRole) {}
static void lv_obj_clear_flag(lv_obj_t*, int) {}
static void lv_obj_center(lv_obj_t*) {}
static void lv_obj_align(lv_obj_t*, int, int, int) {}
static void lv_obj_set_style_outline_width(lv_obj_t*, int, int) {}
static void lv_obj_set_style_outline_color(lv_obj_t*, int, int) {}
static void lv_obj_set_style_outline_opa(lv_obj_t*, int, int) {}
static int UiColorForeground() { return 0; }
static const char* lv_label_get_text(lv_obj_t* o) { return o->text.c_str(); }
static void lv_label_set_text(lv_obj_t* o, const char* t) { o->text = t; ++redraws; }
static int MlD(int v) { return v; }

// Memory
static size_t psram_budget = 64 << 20;
static size_t FirmwarePsramCacheBudget(size_t) { return psram_budget; }
static bool FirmwarePsramCanAllocate(size_t) { return true; }
struct FirmwareMemoryDemand { explicit FirmwareMemoryDemand(size_t) {} };
struct FirmwarePrefetchScope { explicit FirmwarePrefetchScope(size_t) {} bool Valid() const { return true; } };
struct FirmwareCacheReclaimer { FirmwareCacheReclaimer(void (*)(void*), void*) {} };
static uint32_t FirmwareMemoryReclaimGeneration() { return 0; }
static unsigned SdAccessMountGeneration() { return 1; }

// The card and its books
struct FakeBook { long size = 1000, mtime = 5; bool saved = false, cover = true; int decodes = 0; };
static std::map<std::string, FakeBook> card;
static bool quiescing = false;
static bool SdAccessIsQuiescing() { return quiescing; }
struct SdAccessTransaction { explicit operator bool() const { return !quiescing; } };
struct Stat { long st_size, st_mtime; };
static int card_reads = 0;
static int FakeStat(const char* p, Stat* out) {
    ++card_reads;
    auto i = card.find(p); if (i == card.end()) return -1;
    *out = {i->second.size, i->second.mtime}; return 0;
}
#define stat(p, s) FakeStat(p, reinterpret_cast<Stat*>(s))
enum class BookFormat { kEpub };
struct BookInfo { std::string path, title, author; BookFormat format{}; size_t file_size = 0; int64_t mtime = 0; };
static std::string TitleFromPath(const char* p) { return std::string("file ") + p; }
static BookFormat DetectFormatByPath(const char*) { return BookFormat::kEpub; }
static bool BookCoverSidecarPath(const char* p, char* out, size_t n) { std::snprintf(out, n, "%s", p); return true; }
static int FakeAccess(const char* p, int) { return card[p].saved ? 0 : -1; }
HEADER
CACHE
struct Meta { std::string title, author; };
static std::map<std::string, Meta> metadata;
static int saves = 0;
static bool MetaLookup(const std::string& p, size_t, std::string& t, std::string& a) {
    auto i = metadata.find(p); if (i == metadata.end()) return false;
    t = i->second.title; a = i->second.author; return true;
}
static void MetaStore(const std::string& p, size_t, const std::string& t, const std::string& a) { metadata[p] = {t, a}; }
static void MetaSave() { ++saves; }
static std::function<void(const std::string&)> during;
static bool Decode(const std::string& path, int w, int h, RasterImage& out, const std::atomic<bool>* abort) {
    auto& book = card[path];
    ++book.decodes;
    now_us += book.saved ? 60000 : 1500000;
    if (during) during(path);
    if ((abort && abort->load()) || !book.cover) return false;
    book.saved = true;
    out.pixels.assign(size_t(w) * h, uint8_t(book.mtime)); out.width = w; out.height = h;
    return true;
}
struct MonoleafEpubJobResult { bool opened = false, cover_ready = false; };
struct MonoleafEpubCoverOptions {
    const std::atomic<uint32_t>* generation = nullptr; uint32_t expected_generation = 0;
    const std::atomic<bool>* abort = nullptr; ThumbnailFit fit{};
};
static MonoleafEpubJobResult MonoleafLoadEpubMetadataAndCover(BookInfo& i, int w, int h, RasterImage* out,
                                                              const MonoleafEpubCoverOptions& o) {
    i.title = "Title " + i.path; i.author = "Author";
    if (!out) { now_us += 300000; return {true, false}; }
    return {true, Decode(i.path, w, h, *out, o.abort)};
}
static bool BookCoverLoader_LoadBookDetailCover(BookInfo& i, int w, int h, RasterImage& out, ThumbnailFit fit,
                                                const std::atomic<bool>* abort) {
    if (Decode(i.path, w, h, out, abort)) return true;
    if (!abort->load()) CacheListThumbnail(i.path.c_str(), w, h, i.file_size, i.mtime, RasterImage{}, fit);
    return false;
}

// Tasks
enum class TaskDomain { Image, Storage };
struct TaskExecutor {
    static inline std::deque<std::pair<TaskDomain, std::function<void()>>> jobs;
    static inline bool image_full = false;
    static bool Schedule(std::function<void()> f, TaskDomain d) {
        if (d == TaskDomain::Image && image_full) return false;
        jobs.emplace_back(d, std::move(f)); return true;
    }
    static void RunAll() { while (!jobs.empty()) { auto f = std::move(jobs.front().second); jobs.pop_front(); f(); } }
};
static std::vector<int> refreshes;  // covers in each hand-over that drew something
static bool ScreenLvAsync(void (*f)(void*), void* p);
static constexpr int kListRows = 4;
static constexpr int kMaxRows = one_book::kPerPage;
UI
namespace ml_library { struct Group { std::string cover_path; }; }
struct Library {
    lv_obj_t* screen = nullptr; bool one = true, list = false; RowUi rows[kMaxRows]; ShownCover covers[kMaxRows];
    std::vector<Book*> books; std::vector<Book> all; std::vector<ml_library::Group> groups; int page = 0; bool names = false;
} s;
static bool GroupList() { return s.names; }
static int PerPage() { return s.one ? one_book::kPerPage : kListRows; }
static std::atomic<uint32_t> s_cover_epoch{0};
CONTROL
COVERS
static bool ScreenLvAsync(void (*f)(void*), void* p) {
    const int before = redraws;
    f(p);
    if (redraws != before) refreshes.push_back(redraws - before);
    return true;
}
// What ShowPage and ShowOneBookPage do around the covers.
static int Show(int number) {
    int kept = 0;
    s.page = number;
    LeaveCoverPage();
    std::fill(std::begin(s.covers), std::end(s.covers), ShownCover{});
    const auto paths = CoverPathsOfPage(number);
    for (int i = 0; i < PerPage(); ++i) {
        lv_obj_clean(s.rows[i].cover);
        s.rows[i].title = nullptr;
        if (i >= int(paths.size())) continue;
        if (ShowKeptCover(i, paths[i])) { ++kept; continue; }
        auto* card_label = new lv_obj_t; card_label->text = s.names ? "" : s.books[number * PerPage() + i]->title;
        s.rows[i].cover->children.push_back(card_label);
        s.rows[i].title = card_label;
    }
    redraws = 0; refreshes.clear();
    LoadVisibleCovers();
    return kept;
}
static int Pictures() {
    int n = 0;
    for (auto& row : s.rows) for (auto* c : row.cover->children) n += c->image != nullptr;
    return n;
}
static std::string Name(int i) { return "/b" + std::to_string(i); }

int main() {
    lv_obj_t screen; s.screen = &screen;
    for (auto& row : s.rows) row.cover = new lv_obj_t;
    for (int i = 0; i < 40; ++i) { card[Name(i)].saved = i < 36; s.all.push_back({Name(i), "Old " + Name(i)}); metadata[Name(i)] = {"New " + Name(i), "A"}; }
    for (auto& b : s.all) s.books.push_back(&b);

    // First visit: nine saved covers, one refresh, and the next page is prepared (there is none before).
    assert(Show(0) == 0); TaskExecutor::RunAll();
    assert(Pictures() == 9 && refreshes.size() == 1 && s.all[0].title == "New /b0");
    for (int i = 0; i < 40; ++i) assert(card[Name(i)].decodes == (i < 18 ? 1 : 0));
    // Turning to it: complete in the first picture, no refresh afterwards. Its other neighbour is prepared.
    assert(Show(1) == 9 && Pictures() == 9);
    TaskExecutor::RunAll(); assert(refreshes.empty() && card["/b20"].decodes == 1 && card["/b0"].decodes == 1);
    assert(s.all[10].title == "New /b10");  // the title found while preparing still reaches the list
    assert(Show(0) == 9); TaskExecutor::RunAll(); assert(refreshes.empty() && card["/b0"].decodes == 1);

    // A book file replaced on the card: the kept cover first, then the new one. Nothing else is read again.
    card["/b3"].mtime = 9;
    assert(Show(0) == 9); TaskExecutor::RunAll();
    assert(refreshes.size() == 1 && card["/b3"].decodes == 2 && card["/b4"].decodes == 1 && Pictures() == 9);
    assert(s.rows[3].cover->children[0]->image->pixels[0] == 9);

    // Books without a saved cover: the saved ones are shown before the first of these is opened, then each as it comes.
    ClearListThumbnailCache();
    for (const char* p : {"/b1", "/b2"}) { card[p].saved = false; metadata.erase(p); }
    assert(Show(0) == 0); TaskExecutor::RunAll();
    assert(Pictures() == 9 && refreshes == (std::vector<int>{7, 2, 2}));
    assert(s.all[1].title == "Title /b1" && saves == 1);

    // A book without a cover keeps its title card and is asked once.
    ClearListThumbnailCache(); card["/b5"].cover = false; card["/b5"].saved = false; card["/b5"].decodes = 0;
    Show(0); TaskExecutor::RunAll(); assert(Pictures() == 8 && s.rows[5].cover->children[0]->text == "New /b5");
    Show(0); TaskExecutor::RunAll(); assert(card["/b5"].decodes == 1);

    // Leaving a page ends the decode that is running: nothing of it is shown, kept or continued.
    ClearListThumbnailCache();
    for (auto& [p, b] : card) b.saved = false, b.cover = true, b.decodes = 0;
    during = [](const std::string& p) { if (p == "/b2") { during = nullptr; LeaveCoverPage(); refreshes.clear(); redraws = 0; } };
    Show(0); TaskExecutor::RunAll();
    assert(card["/b2"].decodes == 1 && card["/b3"].decodes == 0 && refreshes.empty());

    // Opening a book: the covers on screen are finished, preparing other pages stops at once.
    for (auto& [p, b] : card) b.decodes = 0;
    during = [](const std::string& p) { if (p == "/b4") StopCoverPrefetch(); };
    Show(0); TaskExecutor::RunAll(); assert(Pictures() == 9 && card["/b9"].decodes == 0);
    during = [](const std::string& p) { if (p == "/b10") StopCoverPrefetch(); };
    Show(0); TaskExecutor::RunAll(); assert(card["/b9"].decodes == 1 && card["/b10"].decodes == 1 && card["/b11"].decodes == 0);
    during = nullptr;

    // Too little memory for two pages: the neighbour is not prepared, so it cannot push out the page on screen.
    ClearListThumbnailCache(); for (auto& [p, b] : card) b.decodes = 0, b.saved = true;
    psram_budget = 188 * 282 * 12; Show(0); TaskExecutor::RunAll();
    assert(card["/b8"].decodes == 1 && card["/b9"].decodes == 0 && Show(0) == 9); TaskExecutor::RunAll();
    psram_budget = 64 << 20;

    // Standby in the middle: what is ready is shown, the card is left alone.
    ClearListThumbnailCache(); for (auto& [p, b] : card) b.decodes = 0;
    during = [](const std::string& p) { if (p == "/b3") quiescing = true; };
    Show(0); TaskExecutor::RunAll(); assert(Pictures() == 4 && card["/b5"].decodes == 0);
    during = nullptr; quiescing = false;

    // The first picture is made without the card, and a full image task falls back to the storage task.
    Show(0); TaskExecutor::RunAll(); card_reads = 0; assert(Show(0) == 9 && card_reads == 0); TaskExecutor::RunAll();
    TaskExecutor::image_full = true; Show(1);
    assert(TaskExecutor::jobs.size() == 1 && TaskExecutor::jobs[0].first == TaskDomain::Storage); TaskExecutor::RunAll();
    assert(Pictures() == 9); TaskExecutor::image_full = false;

    // Collections in the list form: the picture of a group, its name untouched; an empty path keeps the placeholder.
    for (auto& row : s.rows) lv_obj_clean(row.cover);
    s.one = false; s.names = true; s.groups = {{"/b0"}, {""}, {"/b2"}};
    Show(0); TaskExecutor::RunAll(); assert(Pictures() == 2 && Show(0) == 2); TaskExecutor::RunAll();
    // The same as a list of titles: no cover is asked for.
    s.list = true; LoadVisibleCovers(); s.names = false; LoadVisibleCovers(); assert(TaskExecutor::jobs.empty());
    for (auto& row : s.rows) Drop(row.cover);
    std::puts("PASS Library covers: kept covers at once, one refresh for the rest, neighbours prepared, stops on leaving");
}
'''
for name, text in (("HEADER", header.replace("#pragma once", "")), ("CACHE", cache), ("CONTROL", control), ("COVERS", covers)):
    test = test.replace(f"\n{name}\n", "\n" + text + "\n")
test = test.replace("\nUI\n", "\n" + ui + "\n")
test = test.replace("struct stat st{};", "Stat st{};")
with tempfile.TemporaryDirectory() as tmp:
    (Path(tmp) / "t.cc").write_text(test)
    subprocess.run(["g++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers", "-g",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all", f"-I{ROOT}", f"{tmp}/t.cc", "-o",
                    f"{tmp}/t"], check=True)
    subprocess.run([f"{tmp}/t"], check=True)
