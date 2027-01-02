"""Library covers: kept covers are in the first picture of a page, which waits a moment for those on the card; the
others arrive together, neighbouring pages are prepared, and Home prepares the first page. Compiles the real cover code
of monoleaf_library.cc and list_thumbnail_cache.cc with a small stand-in for LVGL, the card and the book decoder."""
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
sort = cut("static std::string Lower(std::string text)", "// What the walk may not go on for.") + cut("static void SortBooks(", "// The books on the card with")
ready = cut("namespace {\nstruct Ready {", "// Keys, the progress timer")
hold = (ROOT / "ui/common/drawing/adapter/monoleaf_frame_hold.h").read_text()
hold = "\n".join(line for line in hold.splitlines() if not line.startswith("#"))
cache = (ROOT / "business/reader/list_thumbnail_cache.cc").read_text()
cache = "\n".join(line for line in cache.splitlines() if not line.startswith("#include"))
header = (ROOT / "business/reader/list_thumbnail_cache.h").read_text().replace('#include "reader_types.h"', "")
page = cut("static void ShowPageContent() {", "static void ApplyScan(void* user_data) {")
one = cut("static void ShowOneBookPage() {", "static void ShowPageContent() {")
assert "    LeaveCoverPage();\n    s_page_frames.CancelDetails();\n" in page
assert "std::fill(std::begin(s.covers),std::end(s.covers),ShownCover{});\n    ShowPageContent();" in page
assert page.count("if(!ShowKeptCover(i,") == 2 and one.count("if(ShowKeptCover(i,s.books[idx]->path))continue;") == 1
assert one.index("lv_obj_clean(tile.cover);") < one.index("if(ShowKeptCover(")
assert library.count("s_cover_epoch.fetch_add(1)") == 1, "a page is only left through LeaveCoverPage()"
create = library[library.index("lv_obj_t* MonoleafLibrary_Create() {"):]
assert create.index("LeaveCoverPage();") < create.index("s = LibraryUi{};") < create.index("ReadyListUsable(recent)")
assert create.index("frame_hold::Begin(kFirstPictureMs)") < create.index("if (!s.recheck) ScheduleScan(") < create.index("ScreenCreateStatusBar")
assert create.index("frame_hold::EndOwn(s.hold_us);") < create.index("LV_EVENT_DELETE") and "frame_hold::End();" not in create, \
    "a page that is gone holds nothing, and the book that replaced it keeps its own wait"
assert library.count("frame_hold::Begin(") == library.count("s.hold_us = frame_hold::until_us.load();") + library.count("s.hold_us=frame_hold::until_us.load();") == 2
drawing = (ROOT / "ui/common/drawing/adapter/epdiy/lv_adapter_epdiy.cc").read_text()
timer = drawing[drawing.index("static void DisplayRefreshTimer("):]
assert "frame_hold::Active()" in timer[:400] and drawing.count("frame_hold::Active") == 2, "only the periodic drawing waits"
assert "static void KeepWakeFrame() {\n    if (!frame_hold::Active()) {" in drawing, "and standby does not draw a page that waits for its covers"
assert drawing.index("UiPageLifecycle::FrameSubmitted(root, sequence);\n            frame_hold::Drawn();") > drawing.index("EpdSubmit(force")
panel = (ROOT / "ui/common/drawing/adapter/epdiy/epd_refresh.cc").read_text()
assert "pending_at = frame_hold::TakeWhole() ? 0 : esp_timer_get_time();" in panel and panel.count("TakeWhole") == 1
assert "const int64_t remaining_us = 60000 - (esp_timer_get_time() - pending_at);" in panel
# The first picture of the prepared list has the card and the Storage task to itself; the list is compared afterwards.
end = cut("static void EndFirstPictureWait() {", "static int PageCount() {")
assert "frame_hold::SetWhole(s.whole);" in end and "DeferDetails(LogCoversSeen, RecheckList);" in end
assert "s.whole = missing.empty();" in library and "bool whole = true;" in library
assert "s.recheck = s.filter == 0;" in create and "if (!s.recheck) ScheduleScan(" in create
assert "s.screen != lv_screen_active() || !std::exchange(s.recheck, false)" in library
assert "    RecheckList();\n    if (!s.screen || !s.asked_us) return;" in library
assert "frame_hold::SetWhole(false);" in create, "a page that is gone leaves no mark for the next"
home = (ROOT / "ui/home/home_minimal.cc").read_text()
assert "MonoleafLibrary_MakeRoomForBook();" in home[home.index("static void OpenPendingAsync("):][:120]
assert "MonoleafLibrary_StopGettingReady();" in home[home.index("void HomeMinimal_Stop() {"):][:600]
assert home.index("PauseApplications") < home.index("s_page.Bind(s.root, hooks);")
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
#include "business/reader/monoleaf_library_groups.h"
#include "ui/home/monoleaf_cover_page.h"
static constexpr size_t kLightBooks = 2000;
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
#define pdMS_TO_TICKS(ms) (ms)
static std::function<void()> on_delay;
static int delays = 0;
static void vTaskDelay(int ms) { now_us += ms * 1000; ++delays; if (on_delay) on_delay(); }
HOLD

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
enum class BookFormat { kEpub, kTxt };
struct BookInfo { std::string path, title, author; BookFormat format{}; size_t file_size = 0; int64_t mtime = 0; };
static std::string TitleFromPath(const char* p) { return std::string("file ") + p; }
static BookFormat DetectFormatByPath(const char* p) { return std::strstr(p, ".txt") ? BookFormat::kTxt : BookFormat::kEpub; }
static bool BookCoverSidecarPath(const char* p, char* out, size_t n) { std::snprintf(out, n, "%s", p); return true; }
static int FakeAccess(const char* p, int) { return card[p].saved ? 0 : -1; }
HEADER
CACHE
struct MlCoverMemoEntry { bool missing = false; };
static std::map<std::string, bool> memo_missing;
static bool MlCoverMemoFind(const std::string& p, uint64_t, int64_t, MlCoverMemoEntry& e) {
    e.missing = memo_missing.count(p) != 0; return e.missing;
}
static bool MlCoverMemoSkipDecode(const MlCoverMemoEntry& e) { return e.missing; }
static bool MlCoverMemoKnownMissing(const std::string& p) { return memo_missing.count(p) != 0; }
struct MlCoverTileKey { std::string path; uint64_t bytes; int64_t mtime; int width, height; ThumbnailFit fit; };
static std::map<std::string, std::pair<int64_t, RasterImage>> tiles;
static bool use_tiles = false;  // off: as before there were any
static int tile_saves = 0;
static bool MlCoverTileExists(const MlCoverTileKey& k) {
    auto i = tiles.find(k.path); return i != tiles.end() && i->second.first == k.mtime && i->second.second.width == k.width;
}
static bool MlCoverTileLoad(const MlCoverTileKey& k, RasterImage& out) {
    if (!MlCoverTileExists(k)) return false;
    now_us += 25000; out = tiles[k.path].second; return true;
}
static bool MlCoverTileSave(const MlCoverTileKey& k, const RasterImage& image) {
    if (!use_tiles) return false;
    ++tile_saves; now_us += 60000; tiles[k.path] = {k.mtime, image}; return true;
}
struct Meta { std::string title, author; };
static std::map<std::string, Meta> metadata;
static int saves = 0;
// How far a book was read: kept for some books, and otherwise a look at the card.
struct BookSession { struct ProgressPeek { int progress_x10 = 0; }; static ProgressPeek PeekProgress(const char* p); };
static std::map<std::string, int> progress_kept; static std::vector<std::string> progress_read;
BookSession::ProgressPeek BookSession::PeekProgress(const char* p) { progress_read.push_back(p); return {420}; }
static bool BookProgressCacheTryGet(const char* p, BookSession::ProgressPeek& out) {
    const auto it = progress_kept.find(p); if (it == progress_kept.end()) return false; out.progress_x10 = it->second; return true; }
static void BookProgressCacheUpsert(const char* p, const BookSession::ProgressPeek& peek) { progress_kept[p] = peek.progress_x10; }
static bool MetaLookup(const std::string& p, size_t, std::string& t, std::string& a) {
    auto i = metadata.find(p); if (i == metadata.end()) return false;
    t = i->second.title; a = i->second.author; return true;
}
static void MetaStore(const std::string& p, size_t, const std::string& t, const std::string& a) { metadata[p] = {t, a}; }
static void MetaSave() { ++saves; }
static std::function<void(const std::string&)> during;
static int64_t saved_us = 40000;
static bool Decode(const std::string& path, int w, int h, RasterImage& out, const std::atomic<bool>* abort) {
    auto& book = card[path];
    ++book.decodes;
    now_us += book.saved ? saved_us : 1500000;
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
    if (!abort->load()) memo_missing[i.path] = true;
    if (!abort->load()) CacheListThumbnail(i.path.c_str(), w, h, i.file_size, i.mtime, RasterImage{}, fit);
    return false;
}

static int searches = 0;
static bool BookCoverLoadSaved(const char* p, int w, int h, RasterImage& out, ThumbnailFit, const std::atomic<bool>* abort) {
    ++searches; return card[p].saved && Decode(p, w, h, out, abort);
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
static std::vector<int> refreshes;  // redraws in each panel refresh after the first picture of a page
static bool ScreenLvAsync(void (*f)(void*), void* p);
static constexpr int kListRows = 4;
static constexpr int kMaxRows = one_book::kPerPage;
static constexpr uint32_t kFirstPictureMs = 500;
UI
struct Library {
    lv_obj_t* screen = nullptr; bool one = true, list = false; RowUi rows[kMaxRows]; ShownCover covers[kMaxRows];
    std::vector<Book*> books; std::vector<Book> all; std::vector<ml_library::Group> groups; int page = 0; bool names = false;
    bool loaded = true; std::vector<Book*> all_books; int64_t built_us = 0, hold_us = 0;
} s;
static int first_pictures = 0;
static void EndFirstPictureWait() { frame_hold::End(); ++first_pictures; }
static bool GroupList() { return s.names; }
static int PerPage() { return s.one ? one_book::kPerPage : kListRows; }
static std::atomic<uint32_t> s_cover_epoch{0};
CONTROL
COVERS
// What Home and the rest of the Library give to the preparation.
static bool one_style = true, list_view = false, powering_off = false;
static uint32_t revision = 7;
static bool HomeMinimal_IsOneBook() { return one_style; }
static bool MonoleafLibraryList() { return list_view; }
static bool PowerLifecycleIsPoweringOff() { return powering_off; }
static uint32_t BookLibraryRevision() { return revision; }
static std::vector<std::string> recents{"/b0"};
static void BookHomeSnapshotLoadRecentAbsPaths(std::vector<std::string>& out) { out = recents; }
struct ScanResult { uint32_t generation = 0; std::vector<Book> books; bool more = false; };
SORT
static int scans = 0;
static bool ScheduleScan(const std::atomic<uint32_t>& current, std::vector<std::string>, void (*apply)(void*)) {
    return TaskExecutor::Schedule([generation = current.load(), apply] {
        ++scans;
        auto* result = new ScanResult{generation, {}};
        for (auto& [path, book] : card) {
            Book b{path, "~file " + path};
            auto known = metadata.find(path);
            if (known != metadata.end()) b.title = known->second.title, b.author = known->second.author, b.indexed = true;
            result->books.push_back(b);
        }
        SortBooks(recents, result->books);
        apply(result);
    }, TaskDomain::Storage);
}
void MonoleafLibrary_GetReady();
READY
static bool ScreenLvAsync(void (*f)(void*), void* p) {
    const int before = redraws;
    const bool held = frame_hold::Active();  // still part of the first picture
    f(p);
    if (redraws != before && !held) refreshes.push_back(redraws - before);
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

    on_delay = [] { frame_hold::Drawn(); };
    // First visit: nine saved covers in the first picture, and the next page is prepared (there is none before).
    assert(Show(0) == 0); TaskExecutor::RunAll();
    assert(Pictures() == 9 && refreshes.empty() && s.all[0].title == "New /b0");
    for (int i = 0; i < 40; ++i) assert(card[Name(i)].decodes == (i < 18 ? 1 : 0));
    // Turning to it: complete in the first picture, no refresh afterwards. Its other neighbour is prepared.
    assert(Show(1) == 9 && Pictures() == 9);
    TaskExecutor::RunAll(); assert(refreshes.empty() && card["/b20"].decodes == 1 && card["/b0"].decodes == 1);
    assert(s.all[10].title == "New /b10");  // the title found while preparing still reaches the list
    assert(Show(0) == 9); TaskExecutor::RunAll(); assert(refreshes.empty() && card["/b0"].decodes == 1);

    // Every cover is on the page: the card is not touched until the page was given to the panel. That wait ends after
    // 0.3 s, or when the page is left.
    int reads_before = -1;
    on_delay = [&] { reads_before = card_reads; if (delays == 9) frame_hold::Drawn(); };
    delays = 0; card_reads = 0; assert(Show(0) == 9); TaskExecutor::RunAll(); assert(delays == 9 && reads_before == 0 && card_reads > 0);
    on_delay = nullptr; delays = 0; Show(0); TaskExecutor::RunAll(); assert(delays == 30 && card["/b0"].decodes == 1);
    on_delay = [] { LeaveCoverPage(); }; delays = 0; card_reads = 0; Show(0); TaskExecutor::RunAll(); assert(delays == 1 && card_reads == 0);
    on_delay = [] { frame_hold::Drawn(); };

    // A book file replaced on the card: the kept cover first, then the new one. Nothing else is read again.
    card["/b3"].mtime = 9;
    assert(Show(0) == 9); TaskExecutor::RunAll();
    assert(refreshes.size() == 1 && card["/b3"].decodes == 2 && card["/b4"].decodes == 1 && Pictures() == 9);
    assert(s.rows[3].cover->children[0]->image->pixels[0] == 9);

    // Books without a saved cover: the saved ones are shown before the first of these is opened, then each as it comes.
    ClearListThumbnailCache();
    for (const char* p : {"/b1", "/b2"}) { card[p].saved = false; metadata.erase(p); }
    assert(Show(0) == 0); TaskExecutor::RunAll();
    assert(Pictures() == 9 && refreshes == (std::vector<int>{2, 2}));
    assert(s.all[1].title == "Title /b1" && saves == 1);

    // A book without a cover keeps its title card and is asked once.
    ClearListThumbnailCache(); card["/b5"].cover = false; card["/b5"].saved = false; card["/b5"].decodes = 0;
    Show(0); TaskExecutor::RunAll(); assert(Pictures() == 8 && s.rows[5].cover->children[0]->text == "New /b5");
    Show(0); TaskExecutor::RunAll(); assert(card["/b5"].decodes == 1);

    // What is quick for the next page comes before a book is opened for this one: turning the page ends that.
    ClearListThumbnailCache(); for (auto& [p, b] : card) b.saved = true, b.decodes = 0;
    card["/b1"].saved = false; card["/b11"].saved = false; bool next_there = false;
    during = [&](const std::string& p) { if (p == "/b1") { during = nullptr; next_there = card["/b10"].decodes == 1 && card["/b17"].decodes == 1 && card["/b11"].decodes == 0; LeaveCoverPage(); } };
    Show(0); TaskExecutor::RunAll(); assert(next_there && Show(1) == 8); TaskExecutor::RunAll(); card["/b11"].saved = true;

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

    // The first picture waits for covers on the card, but not longer than the limit, and not for books to open.
    ClearListThumbnailCache(); for (auto& [p, b] : card) b.decodes = 0;
    first_pictures = 0; int64_t asked = now_us; saved_us = 30000;
    delays = 0; Show(0); assert(frame_hold::Active() && first_pictures == 0); TaskExecutor::RunAll();
    assert(delays == 0);  // covers on the card are wanted at once
    assert(!frame_hold::Active() && first_pictures == 1 && Pictures() == 9 && std::strstr(last_log, "ahead"));
    ClearListThumbnailCache(); asked = now_us; saved_us = 100000;
    int in_time = 0;
    during = [&](const std::string& p) { if (!frame_hold::Active() && !in_time) in_time = Pictures(); (void)p; };
    Show(0); TaskExecutor::RunAll();  // too slow: what came in half a second is in the first picture
    assert(in_time == 4 && now_us - asked > 500000 && Pictures() == 9); during = nullptr; saved_us = 40000;
    assert(Show(0) == 9 && !frame_hold::Active()); TaskExecutor::RunAll();  // all kept: drawn at once
    ClearListThumbnailCache(); for (int i = 0; i < 9; ++i) card[Name(i)].saved = false;
    asked = now_us; int64_t drawn = 0;
    during = [&](const std::string&) { if (!drawn) drawn = frame_hold::Active() ? -1 : now_us; };
    Show(0); TaskExecutor::RunAll(); assert(drawn > 0 && Pictures() == 9); during = nullptr;  // only books to open
    s.loaded = false; std::swap(s.books, s.all_books); frame_hold::Begin(500); LoadVisibleCovers(); assert(frame_hold::Active());
    s.loaded = true; LoadVisibleCovers(); assert(!frame_hold::Active()); std::swap(s.books, s.all_books);

    // Home prepares: the list and the covers of the first page, then the books without a cover of this size or a title.
    use_tiles = true; s.screen = nullptr; LeaveCoverPage(); ClearListThumbnailCache();
    for (auto& [p, b] : card) b.decodes = 0, b.saved = p != "/b38" && p != "/b39", b.cover = true;
    metadata.erase("/b37"); metadata.erase("/b39"); saves = 0; scans = 0;
    const auto tick = [] { MonoleafLibrary_GetReady(); TaskExecutor::RunAll(); };
    tick();
    assert(progress_read.empty());  // the grid of the One book form does not show it
    assert(scans == 1 && s_ready.page && ReadyListUsable(recents) && s_ready.books[0].path == "/b0");
    // Another book was read since: only the order changes. A long list, new files or new titles need the card.
    const auto by_scan = [&](std::vector<std::string> recent) { auto b = s_ready.books; std::reverse(b.begin(), b.end()); SortBooks(recent, b);
        std::vector<std::string> p; for (auto& x : b) p.push_back(x.path); return p; };
    const auto want = by_scan({"/b7", "/b0"}); std::vector<std::string> have;
    assert(ReadyListUsable({"/b7", "/b0"})); for (auto& b : s_ready.books) have.push_back(b.path);
    assert(have == want && have[0] == "/b7" && have[1] == "/b0");
    assert(ReadyListUsable(recents) && s_ready.books[0].path == "/b0");
    { const auto held_books = s_ready.books; s_ready.books.resize(201); assert(!ReadyListUsable({"/b1"}) && ReadyListUsable(recents));
      s_ready.rest = {"/b1"}; MonoleafLibrary_MakeRoomForBook(); assert(s_ready.books.size() == 201 && s_ready.rest.empty() && !s_ready.listed);
      s_ready.books.resize(2001); MonoleafLibrary_MakeRoomForBook(); assert(s_ready.books.empty() && !s_ready.books.capacity());
      s_ready.listed = s_ready.page = true; for (const auto& b : held_books) if (!std::binary_search(s_ready.checked.begin(), s_ready.checked.end(), PathHash(b.path))) s_ready.rest.push_back(b.path);
      s_ready.books = held_books; ++revision; assert(!ReadyListUsable(recents)); --revision; }
    const auto first_page = [&] { for (int i = 0; i < 9; ++i) { size_t b; int64_t m; RasterImage image;
        if (!GetListThumbnailNow(s_ready.books[i].path.c_str(), one_book::kTileW, one_book::kTileH, image, ThumbnailFit::Cover, b, m)) return false; }
        return true; };
    assert(first_page());
    int ticks = 0;
    while (++ticks < 60 && !(s_ready.again && s_ready.listed && s_ready.page && s_ready.next == s_ready.rest.size())) tick();
    assert(ticks < 40 && scans == 2 && saves == 1 && first_page() && ReadyListUsable(recents));
    int opened = 0, read_twice = 0;
    for (auto& [p, b] : card) { assert(b.saved && metadata.count(p)); opened += b.decodes > 0; read_twice += b.decodes > 2; }
    assert(opened == 40 && read_twice == 0 && tiles.size() == 40);
    for (auto& [p, b] : card) b.decodes = 0;
    card_reads = 0; for (int i = 0; i < 20; ++i) tick();
    assert(card_reads == 0 && scans == 2);  // all is ready: nothing more is read
    // Back on Home: listed again, the covers are still there and no book is checked twice.
    MonoleafLibrary_StopGettingReady(); tick(); for (int i = 0; i < 5; ++i) tick();
    assert(scans == 3 && card_reads == 9 && std::all_of(card.begin(), card.end(), [](auto& c) { return c.second.decodes == 0; }));
    // The covers were dropped from memory (sleep): put back from the saved ones.
    ClearListThumbnailCache(); MonoleafLibrary_StopGettingReady(); revision = 8; tick(); assert(first_page());
    // Opening a book ends the work under way; the text list and powering off prepare nothing.
    const auto kept_tiles = tiles; tiles.clear();
    for (auto& [p, b] : card) b.decodes = 0;
    ClearListThumbnailCache(); MonoleafLibrary_StopGettingReady();
    during = [](const std::string&) { during = nullptr; MonoleafLibrary_StopGettingReady(); }; tick();
    int decoded = 0; for (auto& [p, b] : card) decoded += b.decodes;
    assert(decoded == 1 && !s_ready.running && !s_ready.page);
    list_view = true; tick(); list_view = false; powering_off = true; tick(); powering_off = false;
    s.screen = &screen; tick(); assert(scans == 5 && TaskExecutor::jobs.empty());
    // Too little memory for a page: only what is missing on the card is made.
    tiles = kept_tiles; s.screen = nullptr; psram_budget = 1000; for (auto& [p, b] : card) b.decodes = 0; tick();
    assert(s_ready.page && std::all_of(card.begin(), card.end(), [](auto& c) { return c.second.decodes == 0; }));
    psram_budget = 64 << 20; MonoleafLibrary_StopGettingReady(); s.screen = &screen;

    // Covers at the size of the tile: written after the page is shown, then read instead of the larger saved ones, also
    // after a start. A replaced book gets a new one.
    tiles.clear(); tile_saves = 0; saved_us = 300000;
    ClearListThumbnailCache(); for (auto& [p, b] : card) b.decodes = 0, b.saved = true;
    int before_done = -1; during = [&](const std::string&) { if (first_pictures == 0) before_done = tile_saves; };
    first_pictures = 0; Show(0); TaskExecutor::RunAll(); during = nullptr;
    assert(before_done == 0 && tile_saves == 18 && Pictures() == 9);
    ClearListThumbnailCache(); for (auto& [p, b] : card) b.decodes = 0;
    first_pictures = 0; const int kept_now = Show(0);
    while (!first_pictures) { auto f = std::move(TaskExecutor::jobs.front().second); TaskExecutor::jobs.pop_front(); f(); }
    assert(kept_now == 0 && Pictures() == 9 && refreshes.empty());  // all in the first picture
    TaskExecutor::RunAll(); assert(card["/b0"].decodes == 0 && card["/b17"].decodes == 0 && tile_saves == 18);
    ClearListThumbnailCache(); card["/b3"].mtime = 77; Show(0); TaskExecutor::RunAll();
    assert(card["/b3"].decodes == 1 && card["/b4"].decodes == 0 && tile_saves == 19 && tiles["/b3"].first == 77);
    // Home makes the missing ones, once; a cover that is in memory only is written from there.
    s.screen = nullptr; tiles.erase("/b0"); s_ready = {}; tile_saves = 0; for (auto& [p, b] : card) b.decodes = 0;
    for (int i = 0; i < 60; ++i) tick();
    assert(tile_saves == 40 - 17 && tiles.size() == 40 && card["/b0"].decodes == 0 && first_page());
    ClearListThumbnailCache(); MonoleafLibrary_StopGettingReady(); for (auto& [p, b] : card) b.decodes = 0;
    for (int i = 0; i < 60; ++i) tick();
    assert(first_page() && tile_saves == 40 - 17);
    for (auto& [p, b] : card) assert(b.decodes == 0);
    use_tiles = false; tiles.clear(); saved_us = 40000; MonoleafLibrary_StopGettingReady(); s.screen = &screen;

    // A page that shows how far its books were read gets that ready too, once, and not for books that are known.
    one_style = false; s.screen = nullptr; s_ready = {}; MonoleafLibrary_StopGettingReady(); progress_kept = {{"/b10", 7}};
    tick(); tick(); assert(s_ready.page && progress_read.size() == ReadyPageSize() - 1 && progress_kept["/b10"] == 7 && progress_kept["/b0"] == 420);
    MonoleafLibrary_StopGettingReady(); tick(); tick(); assert(progress_read.size() == ReadyPageSize() - 1);
    one_style = true; MonoleafLibrary_StopGettingReady(); s.screen = &screen;

    // Collections in the list form: the picture of a group, its name untouched; an empty path keeps the placeholder.
    for (auto& row : s.rows) lv_obj_clean(row.cover);
    s.one = false; s.names = true; s.groups = {{"a", "a", 1, "/b0"}, {"b", "b", 1, ""}, {"c", "c", 1, "/b2"}};
    Show(0); TaskExecutor::RunAll(); assert(Pictures() == 2 && Show(0) == 2); TaskExecutor::RunAll();
    // The same as a list of titles: no cover is asked for.
    s.list = true; LoadVisibleCovers(); s.names = false; LoadVisibleCovers(); assert(TaskExecutor::jobs.empty());
    for (auto& row : s.rows) Drop(row.cover);
    std::puts("PASS Library covers: kept covers at once, the first picture waits for saved ones, neighbours and Home's page prepared, stops on leaving");
}
'''
for name, text in (("HEADER", header.replace("#pragma once", "")), ("CACHE", cache), ("CONTROL", control), ("COVERS", covers),
                   ("HOLD", hold), ("READY", ready), ("SORT", sort)):
    test = test.replace(f"\n{name}\n", "\n" + text + "\n")
test = test.replace("\nUI\n", "\n" + ui + "\n")
test = test.replace("struct stat st{};", "Stat st{};")
with tempfile.TemporaryDirectory() as tmp:
    (Path(tmp) / "t.cc").write_text(test)
    subprocess.run(["g++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers", "-g",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all", f"-I{ROOT}", f"{tmp}/t.cc", "-o",
                    f"{tmp}/t"], check=True)
    subprocess.run([f"{tmp}/t"], check=True)
