"""Library view > List: rows of title, author and progress in every Home style. No cover is read, the titles of the page
on screen are read first, and a page changes only where its text changes. Compiles the real code of monoleaf_library.cc
with a small stand-in for LVGL and the card."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
library = (ROOT / "ui/home/monoleaf_library.cc").read_text()
settings = (ROOT / "ui/apps/settings/settings_screen.cc").read_text()
prefs = (ROOT / "infra/monoleaf_status_prefs.h").read_text()


def cut(start, end):
    a = library.index(start)
    return library[a:library.index(end, a)]


# The setting: Covers unless List was chosen, one place in Settings, read when the Library is made.
assert "GetInt(kLibraryListKey, 0)" in prefs
display = settings[settings.index("kHomeStyles[]="):settings.index("static void DisplayRows(")]
styles = "&LangString_SETTINGS_HOME_MINIMAL,&LangString_SETTINGS_HOME_CLASSIC,&LangString_SETTINGS_HOME_ONE_BOOK"
assert display.index(styles) < display.index("LangString_SETTINGS_HOME_LAYOUT") < display.index("LangString_SETTINGS_LIBRARY_VIEW")
assert "case kHomePage: BuildHomePage(page); break;" in settings  # Settings > Home & library
assert 'DisplayChoice(views,LangString_SETTINGS_LIBRARY_COVERS,!MonoleafLibraryList(),SelectLibraryView,0);' in display
assert 'DisplayChoice(views,LangString_SETTINGS_LIBRARY_LIST,MonoleafLibraryList(),SelectLibraryView,1);' in display
assert library.count("MonoleafLibraryList()") == 2
assert "MonoleafLibraryList()" in cut("void MonoleafLibrary_GetReady() {", "return;"), "no cover is prepared for the list"

parts = {
    "UI": cut("struct Book {", "}  // namespace\n\nstatic LibraryUi s;"),
    "PERPAGE": cut("static int PerPage() {", "static std::atomic<uint32_t> s_generation"),
    "GROUPS": cut("static bool GroupList(){", "static bool GroupsPending(){"),
    "PROGRESS": cut("static void LoadMissingProgress(", "static void SetRowProgress("),
    "STATUS": cut("// List: the progress at the right end", "// Only the UI task changes these counters"),
    "REFRESH": cut("static void RefreshProgress() {", "/* ---------- Rows and pages"),
    "PAGES": cut("static int PageCount() {", "struct LibraryCoverResult {"),
    "SETTEXT": cut("static void SetTextIfNew(lv_obj_t* label,const std::string& text) {", "static void ApplyLibraryCover("),
    "ROWS": cut("// As SetTextIfNew: LVGL also", "// One book: nine covers (a title card until"),
    "SHOWPAGE": cut("static void ShowPage() {", "// The time of the first page counts from opening"),
    "INDEX": cut("struct IndexBatch{", "static void OnFilter("),
}
assert "    if(s.list||(s.one&&group_covers)){frame_hold::End();return;}" in cut("static void LoadVisibleCovers() {", "job.paths=")
page = cut("static void ShowOneBookPage() {", "static void ShowPage() {")
assert page.count("&&!s.list;++i)") == 2 and page.count("&& !s.list; ++i)") == 1, "no cover row is touched in the list"

test = r'''
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <vector>
#include "ui/home/monoleaf_one_book.h"
#define LV_OBJ_FLAG_HIDDEN 1
#define LV_ALIGN_LEFT_MID 1
#define LV_ALIGN_RIGHT_MID 2
#define LV_LABEL_LONG_DOT 1
using lv_coord_t = int;
struct lv_obj_t { std::string text; bool hidden = false; int y = 0, w = 0, h = 0; };
struct lv_timer_t { bool running = true; };
static int redraws = 0;
static std::deque<lv_obj_t> objects;
static lv_obj_t* lv_screen_active();
static lv_obj_t* New(const char* text = "") { objects.push_back({text}); return &objects.back(); }
static bool lv_obj_has_flag(lv_obj_t* o, int) { return o->hidden; }
static void lv_obj_set_flag(lv_obj_t* o, int, bool on) { ++redraws; o->hidden = on; }
static void lv_obj_add_flag(lv_obj_t* o, int f) { lv_obj_set_flag(o, f, true); }
static void lv_obj_align(lv_obj_t* o, int, int, int y) { ++redraws; o->y = y; }
static void lv_obj_set_size(lv_obj_t* o, int w, int h) { o->w = w; o->h = h; }
static void lv_obj_set_height(lv_obj_t* o, int h) { o->h = h; }
static const char* lv_label_get_text(lv_obj_t* o) { return o->text.c_str(); }
static void lv_label_set_text(lv_obj_t* o, const char* t) { ++redraws; o->text = t; }
static void lv_timer_pause(lv_timer_t* t) { t->running = false; }
static void lv_timer_resume(lv_timer_t* t) { t->running = true; }
enum class MlText { Title, Meta, Body };
static MlText MlFont(MlText t) { return t; }
static int lv_font_get_line_height(MlText t) { return t == MlText::Title ? 44 : t == MlText::Meta ? 32 : 38; }
static lv_obj_t* MlBox(lv_obj_t*, bool) { return New(); }
static lv_obj_t* MlLabel(lv_obj_t*, const char* t, MlText, int w = 0, int = 0) { auto* o = New(t); o->w = w; return o; }
static constexpr auto LangString_LIBRARY_NEW = "New";
static constexpr auto LangString_LIBRARY_DONE = "Done";
static constexpr auto LangString_LIBRARY_SD_NOT_READY = "SD card not ready";
static constexpr auto LangString_COMMON_BUSY_RETRY = "Device busy";
static std::string toast;
static void ScreenShowToast(const char* t) { toast = t; }

// The card: opening a book is what takes long.
struct File { std::string title, author; long size = 1; int opens = 0; int x10 = -1; };
static std::map<std::string, File> card;
static bool quiescing = false;
static int stats = 0;
static bool SdAccessIsQuiescing() { return quiescing; }
struct SdAccessTransaction { explicit operator bool() const { return !quiescing; } };
struct Stat { long st_size; };
static int FakeStat(const char* p, Stat* s) { ++stats; s->st_size = card[p].size; return 0; }
struct EpubDocument {
    File* f = nullptr;
    bool Open(const char* p, bool) { f = &card[p]; ++f->opens; return true; }
    std::string Title() { return f->title; }
    std::string Author() { return f->author; }
    void Close() {}
};
enum class BookFormat { kEpub, kTxt };
static BookFormat DetectFormatByPath(const char* p) { return std::string(p).ends_with(".txt") ? BookFormat::kTxt : BookFormat::kEpub; }
struct Meta { size_t size; std::string title, author; };
static std::map<std::string, Meta> metadata;
static int saves = 0;
static bool MetaLookup(const std::string& p, size_t size, std::string& t, std::string& a) {
    auto i = metadata.find(p);
    if (i == metadata.end() || (size && i->second.size != size)) return false;
    t = i->second.title; a = i->second.author; return true;
}
static void MetaStore(const std::string& p, size_t n, const std::string& t, const std::string& a) { metadata[p] = {n, t, a}; }
static void MetaSave() { ++saves; }
static int BatchesPerSave() { return 8; }
struct BookSession {
    struct ProgressPeek { int progress_x10 = -1; };
    static ProgressPeek PeekProgress(const char* p) { return {card[p].x10}; }
};
static std::map<std::string, BookSession::ProgressPeek> cached;
static bool BookProgressCacheTryGet(const char* p, BookSession::ProgressPeek& o) {
    auto i = cached.find(p); if (i == cached.end()) return false; o = i->second; return true;
}
static void BookProgressCacheUpsert(const char* p, BookSession::ProgressPeek v) { cached[p] = v; }

enum class TaskDomain { Image, Storage };
struct TaskExecutor {
    static inline std::deque<std::function<void()>> jobs;
    static bool Schedule(std::function<void()> f, TaskDomain d) { assert(d == TaskDomain::Storage); jobs.push_back(std::move(f)); return true; }
    static void Step() { auto f = std::move(jobs.front()); jobs.pop_front(); f(); }
    static int All() { int n = 0; for (; !jobs.empty(); ++n) { assert(n < 500); Step(); } return n; }
};
static bool ScreenLvAsync(void (*f)(void*), void* p) { f(p); return true; }
static int64_t esp_timer_get_time() { return 1; }
static struct { void CancelDetails() {} } s_page_frames;
static constexpr int kListRows = 4;
static constexpr int kMaxRows = one_book::kPerPage;
namespace ml_library { struct Group { std::string label; int count = 0; }; }
UI
static LibraryUi s;
static lv_obj_t* lv_screen_active() { return s.screen; }
PERPAGE
static std::atomic<uint32_t> s_generation{0};
static std::atomic<bool> s_progress_loading{false};
static void EnsureIndex();
static void RefreshProgress();
static void SetTextIfNew(lv_obj_t* label, const std::string& text);
static int filtered = 0;
static void ApplyFilter() { ++filtered; }
GROUPS
PROGRESS
static void SetRowProgress(RowUi&, int, bool) { assert(false); }
STATUS
static void RefreshSubtitle() {}
REFRESH
PAGES
SETTEXT
ROWS
static void LeaveCoverPage() {}
// One book makes its rows of text when they are first shown.
static void CreateGridTextRow(int i) { CreateTextRow(s.screen, i, 612, 102)->hidden = true; }
static void ShowPageContent() { ShowTextRows(); RefreshProgress(); }
SHOWPAGE
INDEX
static lv_timer_t timer;
static void Start(bool one, int books, bool known) {
    objects.clear(); TaskExecutor::jobs.clear(); cached.clear(); metadata.clear(); card.clear(); toast.clear();
    saves = stats = filtered = 0; quiescing = false; s_progress_loading = false;
    s_generation.fetch_add(1);
    s = LibraryUi{};
    s.one = one; s.list = true; s.screen = New(); s.timer = &timer; s.loaded = true;
    for (int i = 0; i < PerPage() && !one; ++i) CreateTextRow(s.screen, i, 612, 102);
    for (int i = 0; i < books; ++i) {
        const auto p = "/b" + std::to_string(i) + ".epub";
        card[p] = {"Title " + std::to_string(i), i % 3 ? "Author" : "", 10, 0, i == 0 ? 453 : i == 1 ? 998 : i == 2 ? 4 : -1};
        if (known) metadata[p] = {10, card[p].title, card[p].author};
        s.all.push_back({p, known ? card[p].title : p, known ? card[p].author : "", known});
    }
    for (auto& b : s.all) s.books.push_back(&b);
}
static std::string Row(int i) { auto& r = s.names[i]; return !r.row || r.row->hidden ? "-" : r.title->text + "|" + r.author->text + "|" + r.status->text; }

int main() {
    // A known library: one look at the card for the progress, then nothing more.
    Start(true, 12, true);
    assert(PerPage() == 9 && PageCount() == 2);
    ShowPage();
    assert(Row(0) == "Title 0||" && Row(1) == "Title 1|Author|");
    redraws = 0; TaskExecutor::All();
    assert(Row(0) == "Title 0||45%" && Row(1) == "Title 1|Author|Done" && Row(2) == "Title 2|Author|1%" && Row(3) == "Title 3||New");
    assert(redraws == 9 && !timer.running && stats == 9);  // nine words, in one go
    for (auto& [p, f] : card) assert(f.opens == 0);
    // A title without an author stands in the middle of the row, with one it moves up.
    assert(s.names[0].title->y == 0 && s.names[0].author->hidden && s.names[1].title->y == -18 && s.names[1].author->y == 24);
    assert(one_book::ListLineY(0, 44, 32) - 22 >= -51 && one_book::ListLineY(1, 44, 32) + 16 <= 51);
    // The second page, and back: the files are not looked at twice and rows without a book are hidden.
    s.page = 1; ShowPage(); TaskExecutor::All();
    assert(Row(2) == "Title 11|Author|New" && Row(3) == "-" && stats == 12);
    s.page = 0; ShowPage(); assert(Row(0) == "Title 0||45%" && TaskExecutor::jobs.empty());
    redraws = 0; ShowPage(); assert(redraws == 0 && TaskExecutor::jobs.empty());

    // New books: those on screen are opened first, and turning the page moves the reading there.
    Start(false, 60, false);
    assert(PerPage() == 7);
    ShowPage(); TaskExecutor::Step(); TaskExecutor::Step();  // progress, then the page
    assert(Row(6) == "Title 6||New" && card["/b7.epub"].opens == 0);
    s.page = 5; ShowPage(); TaskExecutor::Step();  // the batch that was already queued
    assert(card["/b18.epub"].opens == 1 && card["/b19.epub"].opens == 0 && Row(0) == "/b35.epub||");
    TaskExecutor::Step(); TaskExecutor::Step();
    assert(Row(0) == "Title 35|Author|New" && card["/b41.epub"].opens == 1 && card["/b19.epub"].opens == 0 && saves == 0);
    TaskExecutor::All();
    for (auto& [p, f] : card) assert(f.opens == 1);
    assert(saves == 1 && !s.indexing && filtered == 0 && s.page == 5 && metadata.size() == 60);

    // A book replaced on the card with other text keeps its place and shows the new title.
    Start(true, 9, true);
    card["/b4.epub"].size = 11; card["/b4.epub"].title = "Second edition";
    ShowPage(); TaskExecutor::All();
    assert(Row(4) == "Second edition|Author|New" && card["/b4.epub"].opens == 1 && card["/b5.epub"].opens == 0);
    ShowPage(); assert(TaskExecutor::jobs.empty());

    // A plain text file has no title inside: it is not opened and not asked about again.
    Start(true, 1, false); s.all[0].path = "/note.txt"; s.all[0].title = "note"; card["/note.txt"] = {};
    ShowPage(); TaskExecutor::All(); assert(Row(0) == "note||New" && card["/note.txt"].opens == 0);
    ShowPage(); assert(TaskExecutor::jobs.empty());

    // The card is away: no loop, no message, and the next page tries again.
    Start(true, 12, false); quiescing = true;
    ShowPage(); assert(TaskExecutor::All() <= 3 && toast.empty() && !s.indexing);
    quiescing = false; s.page = 1; ShowPage(); TaskExecutor::All();
    assert(Row(0) == "Title 9||New" && card["/b0.epub"].opens == 1);

    // Leaving in the middle ends the reading after the book that is open.
    Start(true, 30, false); ShowPage(); TaskExecutor::Step(); s_generation.fetch_add(1); TaskExecutor::All();
    for (auto& [p, f] : card) assert(f.opens == 0);

    // Authors and collections: a name and its number of books.
    Start(false, 3, true); s.filter = 1; s.groups = {{"Nam Cao", 4}, {"Tô Hoài", 1}}; ShowPage();
    assert(Row(0) == "Nam Cao||4" && Row(1) == "Tô Hoài||1" && Row(2) == "-" && TaskExecutor::jobs.empty());

    // Seven rows fit under the tallest header, and nine on the panel of One book.
    assert(one_book::ListRowHeight(742) == 106 && one_book::ListRowHeight(720) == 102);
    assert(one_book::GroupRow(8).y + 102 <= one_book::kPagerY);
    std::puts("PASS Library list: text rows, no covers, the page on screen first, replaced books, card away");
}
'''
for name, text in parts.items():
    assert test.count(f"\n{name}\n") == 1, name
    test = test.replace(f"\n{name}\n", "\n" + text + "\n")
test = test.replace("struct stat st{};", "Stat st{};").replace("stat(path.c_str(),&st)", "FakeStat(path.c_str(),&st)")
test = test.replace("stat(b.path.c_str(),&st)", "FakeStat(b.path.c_str(),&st)")
with tempfile.TemporaryDirectory() as tmp:
    (Path(tmp) / "t.cc").write_text(test)
    subprocess.run(["g++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers", "-g",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all", f"-I{ROOT}", f"{tmp}/t.cc", "-o",
                    f"{tmp}/t"], check=True)
    subprocess.run([f"{tmp}/t"], check=True)
