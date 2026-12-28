"""The changes after 1.8.6: tabs of the reading menu that stay, what waits for the picture of new text, the first look at the
settings, the covers of the Library, no notice about missing letters, and pages without the drawing behind their list."""
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"


def read(path):
    return (ROOT / path).read_text()


def body(text, start):
    return text.split(start, 1)[1].split("\n}\n", 1)[0]


def chunk(text, first, after):
    start = text.index(first)
    return text[start:text.index(after, start)]


sheet = read("ui/apps/book/settings/book_settings_sheet.cc")

# The tabs. The widgets are stubs that know their parent, whether they are hidden, and who listens to their end.
PROGRAM = r"""
#undef NDEBUG
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#define METALIO_MINIMAL_UI 1
struct lv_event_t;
using lv_event_cb_t = void (*)(lv_event_t*);
struct lv_obj_t { lv_obj_t* parent = nullptr; std::vector<lv_obj_t*> kids; bool hidden = false; int height = 0; std::vector<lv_event_cb_t> on_delete; };
struct lv_event_t { lv_obj_t* target; };
static int alive = 0;
enum { LV_EVENT_DELETE, LV_OBJ_FLAG_HIDDEN, LV_PART_MAIN };
static lv_obj_t* New(lv_obj_t* parent, int height = 0) {
    auto* o = new lv_obj_t; o->parent = parent; o->height = height; if (parent) parent->kids.push_back(o); ++alive; return o; }
static void lv_obj_delete(lv_obj_t* o) {
    lv_event_t event{o}; for (auto cb : o->on_delete) cb(&event);
    while (!o->kids.empty()) lv_obj_delete(o->kids.back());
    if (o->parent) { auto& k = o->parent->kids; k.erase(std::find(k.begin(), k.end(), o)); }
    delete o; --alive; }
static lv_obj_t* lv_event_get_target(lv_event_t* e) { return e->target; }
static void lv_obj_add_event_cb(lv_obj_t* o, lv_event_cb_t cb, int, void*) { o->on_delete.push_back(cb); }
static void lv_obj_remove_event_cb(lv_obj_t* o, lv_event_cb_t cb) { auto& v = o->on_delete; v.erase(std::remove(v.begin(), v.end(), cb), v.end()); }
static void lv_obj_add_flag(lv_obj_t* o, int) { o->hidden = true; }
static void lv_obj_remove_flag(lv_obj_t* o, int) { o->hidden = false; }
static int lv_obj_get_style_height(lv_obj_t* o, int) { return o->height; }

struct ReadFontEntry { std::string file; int size_px = 0; };
struct Session { int current = 0; bool relayout = false; int CurrentTocIndex() const { return current; } bool LiveRelayoutPending() const { return relayout; } };
struct Settings {
    int reader_tab = 0, reader_settings_page = 0, reader_scroll[4] = {-1, -1, 0, 0}, font_list_page = 0;
    unsigned font_list_revision = 1;
    bool font_scan_loading = false, font_scan_failed = false;
    lv_obj_t *settings_sheet = nullptr, *reader_sheet_body = nullptr, *reader_sheet_scroll = nullptr;
    std::vector<ReadFontEntry> font_entries;
};
struct State { Settings settings; struct { std::unique_ptr<Session> session = std::make_unique<Session>(); } reader; };
static State& Book_State() { static State state; return state; }
static std::string font_in_use = "b.ttf";
static const char* BookReaderPrefsFontFile() { return font_in_use.c_str(); }
enum { kSettingsHome, kAtelierAdvanced };
struct BookSettingsSheetSheetBinding { lv_obj_t* button; };
struct BookSettingsSheetSheetPageGesture { lv_obj_t* list = nullptr; int stride = 1, pages = 1; };
struct AtelierFontCards { std::vector<std::string> files; lv_obj_t* list = nullptr; int columns = 1, pitch = 1; };
static AtelierFontCards s_font_cards;
static BookSettingsSheetSheetPageGesture s_font_pages, s_toc_pages;
static std::vector<BookSettingsSheetSheetBinding> s_sheet_bindings;
static std::vector<int> s_numeric_rows, s_switch_rows;
static lv_obj_t *s_live_header, *s_live_body, *s_toc_list, *s_toc_previous, *s_toc_next, *s_toc_page_label;
static std::vector<lv_obj_t*> s_toc_rows;
static int s_live_tab = -1, s_live_settings_page = 0, s_settings_body_height = 0, s_toc_count = 0, s_toc_items = 0, s_toc_page_rows = 5, s_toc_height = 100;
static unsigned s_live_font_revision = 0;
static std::string s_live_font_file;
static bool s_toc_home = false, s_toc_building = false, can_refresh = true;
static int refreshed = 0, lists_shown = 0;
static bool RefreshReadingSheetInPlace() { ++refreshed; return can_refresh && s_live_body == Book_State().settings.reader_sheet_body; }
static void ReadFontListShown() { ++lists_shown; }
static void ClearSettingsSheetWidgetRefs() {
    s_font_pages = {}; s_font_cards = {}; s_toc_pages = {}; s_numeric_rows.clear(); s_switch_rows.clear();
    s_toc_list = s_toc_previous = s_toc_next = s_toc_page_label = nullptr; s_toc_rows.clear(); s_toc_count = s_toc_items = 0;
    s_toc_home = s_toc_building = false; s_sheet_bindings.clear(); s_live_header = s_live_body = nullptr; s_live_tab = -1; s_live_font_revision = 0; }
""" + chunk(sheet, "// The page of the contents with the chapter that is being read", "static void BuildSheetToc(") + \
    chunk(sheet, "// Monoleaf: the contents, the fonts and the first page of the settings", "static void BuildReadingBottomSheet() {") + r"""
static int built = 0;
// As BuildReadingBottomSheet() goes about it.
static void Show(int tab, int page = kSettingsHome) {
    auto& st = Book_State(); auto* sheet = st.settings.settings_sheet;
    st.settings.reader_tab = tab; st.settings.reader_settings_page = page;
    KeepSheetTab(); ClearSettingsSheetWidgetRefs();
    for (int i = int(sheet->kids.size()) - 1; i >= 0; --i) if (!IsKeptTab(sheet->kids[i])) lv_obj_delete(sheet->kids[i]);
    if (!ShowKeptTab()) {
        ++built;
        s_live_header = New(sheet); s_live_body = st.settings.reader_sheet_body = New(sheet);
        s_live_tab = tab; s_live_settings_page = page; s_sheet_bindings.push_back({New(s_live_body)});
        if (tab == 0) {
            s_toc_list = st.settings.reader_sheet_scroll = s_toc_pages.list = New(s_live_body);
            for (int i = 0; i < 7; ++i) s_toc_rows.push_back(New(s_toc_list));
            s_toc_count = s_toc_items = 40; s_toc_building = st.reader.session->relayout; ScrollTocToCurrent();
        } else if (tab == 1) {
            s_font_cards.list = s_font_pages.list = st.settings.reader_sheet_scroll = New(s_live_body);
            for (auto& f : st.settings.font_entries) { s_font_cards.files.push_back(f.file); New(s_font_cards.list); }
            s_font_cards.columns = 2; s_font_cards.pitch = 90; s_live_font_file = font_in_use; s_live_font_revision = st.settings.font_list_revision;
        } else if (tab == 3 && page != kSettingsHome) s_numeric_rows.push_back(1);
    }
    // Exactly one header and one body can be seen, and they are the live ones.
    int seen = 0; for (auto* o : sheet->kids) seen += !o->hidden;
    assert(seen == 2 && !s_live_header->hidden && !s_live_body->hidden && s_live_body == st.settings.reader_sheet_body && s_live_tab == tab);
    if (tab == 0) assert(s_toc_rows.size() == 7 && s_toc_list == st.settings.reader_sheet_scroll && s_toc_list->parent == s_live_body);
    if (tab == 1) assert(s_font_cards.list && s_font_cards.list->parent == s_live_body && s_font_cards.files.size() == st.settings.font_entries.size());
    if (tab != 1) assert(!s_font_cards.list);
    if (tab != 0) assert(s_toc_rows.empty());
}
static int Kept() { return std::count_if(s_kept_tabs.begin(), s_kept_tabs.end(), [](auto& k) { return k.body != nullptr; }); }
int main() {
    auto& st = Book_State(); auto& set = st.settings;
    set.font_entries = {{"a.ttf", 0}, {"b.ttf", 0}, {"c.ttf", 0}};
    set.settings_sheet = New(nullptr, 700);
    Show(1); Show(0); Show(3); assert(built == 3 && Kept() == 2);
    // From here on nothing is built, and what is shown was brought up to date.
    for (int i = 0; i < 12; ++i) { refreshed = 0; Show(i % 3 == 2 ? 3 : i % 3); assert(refreshed == 1); }
    assert(built == 3 && alive == 1 + 3 * 2 + 3 + 1 + 7 + 1 + 3);
    // The contents open at the chapter that is read now.
    set.reader_scroll[0] = -1; st.reader.session->current = 23; Show(0); assert(set.reader_scroll[0] == 2300 && built == 3);
    Show(3); set.reader_scroll[0] = 400; Show(0); assert(set.reader_scroll[0] == 400);
    // Fonts at the font in use; its list was seen.
    Show(3); set.reader_scroll[1] = -1; font_in_use = "c.ttf"; lists_shown = 0; Show(1); assert(set.reader_scroll[1] == 90 && lists_shown == 1 && built == 3);
    // A page below the settings, and the bookmarks, are always built; the page before stays.
    Show(3, kAtelierAdvanced); assert(built == 4); Show(3); assert(built == 4); Show(2); assert(built == 5); Show(2); assert(built == 6);
    // The same tab again is built again: something on it changed.
    Show(1); assert(built == 6); Show(1); assert(built == 7);
    // Another list of fonts, another page of it, or a list being read.
    Show(0); set.font_entries.push_back({"d.ttf", 0}); Show(1); assert(built == 8);
    Show(0); set.font_list_page = 1; Show(1); assert(built == 9);
    Show(0); set.font_scan_loading = true; Show(1); assert(built == 10); set.font_scan_loading = false;
    Show(0); ++set.font_list_revision; Show(1); assert(built == 10);   // read again, the same fonts
    ++set.font_list_revision; Show(0); assert(built == 10); Show(1); assert(built == 11);  // the cards were made before the new list
    // Another height of the sheet; the book gets other pages; the refresh finds something it cannot do.
    Show(0); set.settings_sheet->height = 640; Show(1); assert(built == 12);
    Show(3); st.reader.session->relayout = true; Show(0); assert(built >= 13); const int before = built;
    Show(1); st.reader.session->relayout = false; Show(0); assert(built == before + 1);
    Show(1); can_refresh = false; const int again = built; Show(0); assert(built == again + 1); can_refresh = true;
    // Everything was deleted that is not kept, and nothing points at the sheet when it is gone.
    Show(3); Show(0); Show(1); assert(Kept() == 2);
    lv_obj_delete(set.settings_sheet); assert(alive == 0 && Kept() == 0);
    ClearSettingsSheetWidgetRefs(); set.reader_sheet_body = nullptr; set.settings_sheet = New(nullptr, 700);
    { const int empty = built; Show(0); assert(built == empty + 1); }
    lv_obj_delete(set.settings_sheet); assert(alive == 0);
    std::puts("PASS tabs of the reading menu: built once, up to date, gone with the sheet");
}
"""
with tempfile.TemporaryDirectory() as temp:
    source, program = Path(temp) / "tabs.cc", Path(temp) / "tabs"
    source.write_text(PROGRAM)
    subprocess.run(["g++", "-std=c++20", "-O1", "-g", "-Wall", "-Wextra", "-Wno-unused-function", "-Wno-enum-compare",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all", str(source), "-o", str(program)], check=True)
    subprocess.run([str(program)], check=True)

build = body(sheet, "static void BuildReadingBottomSheet() {")
assert build.index("KeepSheetTab();") < build.index("ClearSettingsSheetWidgetRefs();") < build.index("ShowKeptTab()")
assert "child != s_tab_nav && !IsKeptTab(child)" in build

# New text: the rows behind the sheet, the chapter, the spare fonts and the old font wait until its picture is on its way.
poll = body(read("ui/apps/book/book_nav.cc"), "void PollReaderPageWork() {")
held = re.search(r"if \(from_preview && st\.reader\.text_outdated && TextPictureUnderWay\(\)\) \{\s+navigation_wait = \"picture\";\s+return;", poll)
assert held and held.start() < poll.index("std::unique_ptr<ReaderPageResult> result;")
fonts = read("ui/apps/book/book_font_runtime.cc")
assert "CloseRetiredFont(CloseFontLater);" in body(fonts, "void ReleaseRetiredBookFont() {")
assert "TtfRuntimeClose(" not in body(fonts, "BookFontReloadResult PollBookFontReload(bool apply) {")

# Saving the place in the book: a tap leaves a note of it under a lock that is never held while the card is used.
session = read("business/reader/book_session.cc")
queue = session[session.index("    std::lock_guard<std::mutex> lock(progress_write_mu);\n    if (progress_inflight && progress_inflight->path"):]
queue = queue[:queue.index("\n}\n")]
writer = session[session.index("            job = std::move(progress_writes.front());"):]
for card in ("SdAccess", "WriteFile", "fopen(", "rename(", "ReadSavedProgress("):
    assert card not in queue, card
assert writer.index("progress_inflight = job.get();\n        }\n") < writer.index("BookSessionProgressInFlightGuard")

# The first page of the settings: letters are looked up after the start, not by the UI task, and only for the built-in fonts.
home = read("ui/home/home_minimal.cc")
assert "std::exchange(asked, true)" in body(home, "static void WarmLettersOnce() {")
assert "TaskExecutor::Schedule(UiFontWarmLetters, TaskDomain::Image)" in home
warm = body(read("ui/common/drawing/font/ui_fonts.cc"), "void UiFontWarmLetters() {")
assert warm.index("s_other_font.load(") < warm.index("get_glyph_dsc(") < warm.index("vTaskDelay(1);")

# The Library: a book is only opened for its cover when the page is on its way to the panel.
library = read("ui/home/monoleaf_library.cc")
job = body(library, "static void RunCoverJob(const CoverJob& job) {")
assert re.search(r"if\(may_open_book&&!page_drawn\)\{\s+WaitForPagePicture\(job,\d+\);", job)
assert job.index("WaitForPagePicture(job,50)") < job.index("LoadCover(job,job.paths[i]")
assert "!job.Cancelled()" in body(library, "static void WaitForPagePicture(const CoverJob& job,int rounds) {")

# No notice about letters a font does not have, anywhere.
for path in ROOT.rglob("*.cc"):
    text = path.read_text(errors="replace")
    assert "BookInstallMissingFontHint" not in text and "epdfont_set_missing_glyph_notify(Request" not in text, path
    assert "LangString_BOOK_FONT_COMPLETE_HINT" not in text, path

# The drawing lies behind Home, standby and the page of Import only: the boxes of a list are opaque and cut into it.
for path in ("ui/home/monoleaf_opds_ui.cc", "ui/home/monoleaf_font_store_ui.cc", "ui/home/monoleaf_library.cc"):
    assert "MlAtelierArt(" not in read(path), path
for path in ("ui/home/home_minimal.cc", "ui/apps/standby/standby_classic.cc"):
    assert "MlAtelierArt(" in read(path), path
assert "MlAtelierArt(" in body(read("ui/home/monoleaf_ui.cc"), "static lv_obj_t* CreateTransferLanding() {")
print("PASS after 1.8.6")
