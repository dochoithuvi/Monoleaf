"""The three sleep screens and the arrows of the wallpaper page. Compiles the real preference and the real paging code of
wallpaper_list.cc with stand-ins for LVGL and the folder. Host check only."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"


def read(name):
    return (ROOT / name).read_text()


def between(text, first, last):
    start = text.index(first)
    return text[start:text.index(last, start)]


active = read("business/wallpaper/wallpaper_active.cc")
has = between(active, "bool Wallpaper_HasStandbySelection()", "\n}\n")
assert "s_standby_selected.load(std::memory_order_acquire) && MonoleafSleepScreen() == MlSleepScreen::Picture" in has, \
    "the preference is not read before the picture is known: this is asked by tasks that must not read flash"
chosen = between(active, "bool Wallpaper_SetStandbyFromFile(", "\n}\n")
assert chosen.index("return false;") < chosen.index("MonoleafSetSleepScreen(MlSleepScreen::Picture);")
adapter = read("ui/common/drawing/adapter/epdiy/lv_adapter_epdiy.cc")
assert "Wallpaper_HasStandbySelection() && Wallpaper_IsOverlay(true)" in between(
    adapter, "void LvAdapterEpdiy::PrepareWallpaperOverlay()", "\n}\n")
standby = read("ui/apps/standby/standby_classic.cc")
assert "MonoleafSleepScreen() != MlSleepScreen::Cover || !StandbyCover_BuildUi(root)" in standby
off = between(standby, "void MonoleafPoweredOff_BuildUi(", "\n}\n")
assert "MonoleafSleepScreen() != MlSleepScreen::Cover || !StandbyCover_BuildUi(root, true)" in off, \
    "1.9.0: the cover stays when the device switches itself off"
# The picture as well: drawn as the sleep screen draws it, and Monoleaf when it cannot be read.
shown = between(adapter, "bool LvAdapterEpdiy::ShowPoweredOffScreen()", "\n}\n")
picture = shown[shown.index("const bool sleep_picture = Wallpaper_HasStandbySelection();"):]
assert picture.index("FreezeFlush(true);") < picture.index("if (sleep_picture && DrawSleepPictureForPowerOff()) {") \
    < picture.index("return EpdWait(EpdSubmit(false));") < picture.index("MonoleafPoweredOff_BuildUi(off_screen);")
assert shown.index("DisplayUiPreparePowerOff()") < shown.index("sleep_picture"), "the place in the book is saved first"
decode = between(adapter, "static void DecodeSleepPictureTask(", "\n}\n")
assert decode.index("SdAccessPermit permit;") < decode.index("UiDecodeSleepPicture(") < decode.index("work->done.store(true")
home = read("ui/home/home_minimal.cc")
cover = between(home, "bool HomeMinimal_AttachSleepCover(", "\n}\n")
assert "Sd" not in cover and "Decode" not in cover and "AttachHeroImage(parent,image,max_w,max_h,true)" in cover
request = between(home, "static void RequestHero(", "TaskExecutor::Schedule")
assert request.index("MlSleepScreen::Cover") < request.index("s_pending_hero==path")

listing = read("ui/apps/wallpaper/wallpaper_list.cc")
preview = read("ui/apps/wallpaper/preview/wallpaper_preview.cc")
opened = between(preview, "void OpenPreview(int index) {", "\n}\n")
assert opened.index("Wallpaper_PauseDirectory();") < opened.index("ShowMode(UiMode::kPreview);")
assert "Wallpaper_ReloadPage();" in between(preview, "void ClosePreview() {", "\n}\n"), "back to the page of the picture"
body = between(listing, "void BuildListBody(", "\n}\n")
assert "s_arrows[0] = s_arrows[1] = s_picture_label = nullptr;" in body
page_key = between(read("ui/apps/wallpaper/wallpaper_screen.cc"), "static bool Wallpaper_OnPageKey(", "\n}\n")
assert "if (!long_press)" in page_key, "a held key does not run through the pictures"

STUB = r'''
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>
inline std::map<std::string, int> nvs; inline int writes = 0, reads = 0;
struct Settings {
    explicit Settings(const std::string&, bool = false) {}
    int GetInt(const std::string& k, int d = 0) { ++reads; auto i = nvs.find(k); return i == nvs.end() ? d : i->second; }
    bool SetInt(const std::string& k, int v) { assert(k.size() <= 15); ++writes; nvs[k] = v; return true; }
    bool GetBool(const std::string& k, bool d = false) { return GetInt(k, d); }
    bool SetBool(const std::string& k, bool v) { return SetInt(k, v); }
    std::string GetString(const std::string&, const std::string& d = "") { return d; }
    bool SetString(const std::string&, const std::string&) { return true; }
    bool Commit() { return true; }
};
'''
PAGER = r'''
struct lv_obj_t { bool hidden = true; std::string text; };
struct lv_timer_t {};
constexpr int LV_OBJ_FLAG_HIDDEN = 1;
void lv_obj_set_flag(lv_obj_t* o, int, bool on) { o->hidden = on; }
const char* lv_label_get_text(lv_obj_t* o) { return o->text.c_str(); }
void lv_label_set_text(lv_obj_t* o, const char* t) { o->text = t; }
void lv_timer_del(lv_timer_t*) {}
enum class UiMode { kList, kPreview };
enum class WallpaperOperation { None, Select, Save, Delete };
struct StorageError {};
const char* StorageErrorText(const StorageError&) { return "error"; }
int toasts = 0; void ScreenShowToast(const char*) { ++toasts; }
struct FileEntry { std::string path; };
struct State {
    struct { lv_obj_t* footer; void* manage_button = nullptr; void* dialog_mask = nullptr; } ui;
    UiMode mode = UiMode::kList; bool sd_ready = true, decode_paused = false;
    struct { int idx = -1; bool adjust_open = false; } preview;
    struct { int list_page = 0, list_per_page = 9, loaded_page = -1; bool loading = false, failed = false, multi = false;
             std::vector<FileEntry> files; } list;
} state;
State& Wallpaper_State() { return state; }
WallpaperOperation pending{}; bool Wallpaper_OperationPending(WallpaperOperation o) { return pending == o; }
// The folder: counts when told to, forgets it all when cancelled.
struct SdDirectoryPage {
    struct Entry { std::string path; };
    struct Result { std::vector<Entry> entries; int page = 0; bool ok = true; StorageError error; };
    int total = -1, known = 1; bool asked = false;
    bool Counted() const { return total >= 0; } int Total() const { return total; }
    int Pages() const { return total < 0 ? known : std::max(1, (total + 8) / 9); }
    void Cancel() { total = -1; known = 1; asked = false; }
} s_wallpaper_directory;
lv_obj_t arrows[2], number, foot; lv_obj_t* s_arrows[2] = {&arrows[0], &arrows[1]}; lv_obj_t* s_picture_label = &number;
int s_pictures = -1, s_picture_step = 0, s_requested_page = -1; lv_timer_t timer; lv_timer_t* s_wallpaper_directory_timer = nullptr;
bool can_start = true;
void EndPageHold() {} void ClearListThumbnailCache() {}
void RequestWallpaperDirectory(bool refresh) {
    s_requested_page = state.list.list_page; state.list.loading = can_start; state.list.failed = !can_start;
    if (refresh) { s_pictures = -1; s_wallpaper_directory.total = -1; }
    s_wallpaper_directory.known = s_requested_page + 1; s_wallpaper_directory.asked = true;
    s_wallpaper_directory_timer = can_start ? &timer : nullptr;
}
int Wallpaper_ListPageCount() { return s_wallpaper_directory.Pages(); }
void TakeFiles(const SdDirectoryPage::Result& r) { state.list.files.clear(); for (auto& e : r.entries) state.list.files.push_back({e.path}); }
void Wallpaper_RefreshPager(); void Wallpaper_PauseDirectory(); void CancelWallpaperDirectory(); void Wallpaper_ReloadPage();
void OpenPreview(int index) { Wallpaper_PauseDirectory(); state.preview.idx = index; state.mode = UiMode::kPreview; Wallpaper_RefreshPager(); }
void ClosePreview() { state.preview.idx = -1; state.mode = UiMode::kList; Wallpaper_ReloadPage(); }
'''
TEST = r'''
int in_folder = 0;
SdDirectoryPage::Result Page(int page) {
    SdDirectoryPage::Result r; r.page = page;
    for (int i = page * 9; i < std::min(in_folder, page * 9 + 9); ++i) r.entries.push_back({"/p" + std::to_string(i)});
    return r;
}
std::string Shown() { return state.list.files.at(state.preview.idx).path; }
bool Left() { return !arrows[0].hidden; } bool Right() { return !arrows[1].hidden; }
void Arrive(bool counted) { if (counted) s_wallpaper_directory.total = in_folder; PictureDirectoryTick(true, Page(state.list.list_page)); }
void Start(int count, bool counted) {
    in_folder = count; state.list = {}; state.preview = {}; state.mode = UiMode::kList; pending = {}; s_picture_step = 0;
    s_wallpaper_directory.Cancel(); RequestWallpaperDirectory(true); TakeFiles(Page(0)); state.list.loading = false;
    if (counted) { s_wallpaper_directory.total = count; s_wallpaper_directory_timer = nullptr; }
    Wallpaper_RefreshPager();
}
int main() {
    // --- which sleep screen ---
    assert(MonoleafSleepScreen() == MlSleepScreen::Picture && "who had chosen a picture before keeps it");
    MonoleafSetSleepScreen(MlSleepScreen::Picture); assert(writes == 0 && reads == 1);
    MonoleafSetSleepScreen(MlSleepScreen::Cover); assert(writes == 1 && MonoleafSleepScreen() == MlSleepScreen::Cover);
    monoleaf_status_detail::sleep_screen = -1; assert(MonoleafSleepScreen() == MlSleepScreen::Cover && "after a restart");
    for (int bad : {-3, 3, 99}) { nvs[monoleaf_status_detail::kSleepScreenKey] = bad; monoleaf_status_detail::sleep_screen = -1;
        assert(MonoleafSleepScreen() == MlSleepScreen::Picture); }

    // --- the arrows of the list ---
    state.ui.footer = &foot;
    Start(5, true); assert(!Left() && !Right() && number.hidden);
    Start(20, true); assert(!Left() && Right());
    state.list.list_page = 1; Wallpaper_RefreshPager(); assert(Left() && Right());
    state.list.list_page = 2; Wallpaper_RefreshPager(); assert(Left() && !Right());
    state.list.multi = true; Wallpaper_RefreshPager(); assert(!Left() && !Right()); state.list.multi = false;

    // --- picture by picture through 20 of them and back, over three pages ---
    Start(20, true); OpenPreview(0); assert(number.text == "1/20" && !number.hidden && !Left() && Right());
    for (int i = 1; i < 20; ++i) {
        assert(Wallpaper_StepPicture(1));
        if (state.list.loading) { assert(Shown() == "/p" + std::to_string(i - 1)); assert(!Wallpaper_StepPicture(1)); Arrive(i % 2); }
        assert(Shown() == "/p" + std::to_string(i) && number.text == std::to_string(i + 1) + "/20" && Left() && Right() == (i < 19));
    }
    assert(!Wallpaper_StepPicture(1) && !state.list.loading && state.list.list_page == 2);
    for (int i = 18; i >= 0; --i) { assert(Wallpaper_StepPicture(-1)); if (state.list.loading) Arrive(false); assert(Shown() == "/p" + std::to_string(i)); }
    assert(!Wallpaper_StepPicture(-1) && state.list.list_page == 0 && !Left());
    // Closed on the second page: that page is read again, not the first one.
    state.list.list_page = 1; TakeFiles(Page(1)); OpenPreview(3); ClosePreview();
    assert(s_requested_page == 1 && state.list.list_page == 1 && s_pictures == -1);

    // --- opened before the folder was counted: the reader goes on until it is, then stops ---
    Start(9, false); OpenPreview(8); assert(number.text == "9/…" && Right() && s_wallpaper_directory_timer);
    PictureDirectoryTick(false, {}); assert(s_wallpaper_directory_timer);
    s_wallpaper_directory.total = 9; PictureDirectoryTick(false, {});
    assert(number.text == "9/9" && !Right() && !s_wallpaper_directory_timer && !Wallpaper_StepPicture(1));
    // The next page was asked for all the same, and there is none.
    Start(9, false); OpenPreview(8); assert(Wallpaper_StepPicture(1)); Arrive(false);
    assert(Shown() == "/p8" && state.list.list_page == 0 && !state.list.loading && !Right() && number.text == "9/9" && toasts == 0);
    // Fewer than a page can have nothing after them.
    Start(4, false); OpenPreview(3); assert(!Right() && !Wallpaper_StepPicture(1));

    // --- the picture stays when the page does not come ---
    Start(20, true); OpenPreview(8); assert(Wallpaper_StepPicture(1));
    SdDirectoryPage::Result bad; bad.page = 1; bad.ok = false; PictureDirectoryTick(true, bad);
    assert(toasts == 1 && state.list.list_page == 0 && Shown() == "/p8" && !state.list.loading && !state.list.failed && Right());
    assert(Wallpaper_StepPicture(1)); CancelWallpaperDirectory();  // standby, or the card taken out
    assert(state.list.list_page == 0 && !s_picture_step && !state.list.loading && Shown() == "/p8");
    can_start = false; assert(!Wallpaper_StepPicture(1) && state.list.list_page == 0 && !state.list.failed); can_start = true;
    assert(Wallpaper_StepPicture(1)); ClosePreview(); assert(state.list.list_page == 0 && s_requested_page == 0 && !s_picture_step);
    // Being set for sleep, deleted, adjusted, or asked about: neither a step now nor the page of an earlier one.
    for (auto op : {WallpaperOperation::Select, WallpaperOperation::Save, WallpaperOperation::Delete}) {
        Start(20, true); OpenPreview(8); assert(Wallpaper_StepPicture(1)); pending = op; Arrive(false);
        assert(Shown() == "/p8" && state.list.list_page == 0 && !state.list.loading && !Wallpaper_StepPicture(-1)); }
    Start(20, true); OpenPreview(4); state.preview.adjust_open = true; Wallpaper_RefreshPager();
    assert(!Left() && !Right() && !Wallpaper_StepPicture(1)); state.preview.adjust_open = false;
    state.ui.dialog_mask = &foot; assert(!Wallpaper_StepPicture(1)); state.ui.dialog_mask = nullptr;
    state.decode_paused = true; assert(!Wallpaper_StepPicture(1)); state.decode_paused = false;
    // Deleted while the next page was on its way: the list starts anew, and nothing is subtracted from its page later.
    assert(!s_picture_step); state.preview.idx = 8; assert(Wallpaper_StepPicture(1)); CollectWallpapers(); state.mode = UiMode::kList;
    CancelWallpaperDirectory(); assert(state.list.list_page == 0);
    std::puts("PASS sleep screens and arrows of the wallpaper page");
}
'''
parts = [between(listing, "void Wallpaper_RefreshPager() {", "static bool RefreshWallpaperPageNumber()"),
         between(listing, "static bool PictureInUse() {", "static void WallpaperDirectoryTick("),
         between(listing, "void CollectWallpapers() {", "int Wallpaper_ListPageCount()")]
with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    prefs = read("infra/monoleaf_status_prefs.h")
    lines = [line for line in prefs.splitlines() if not line.startswith('#include "')]
    (tmp / "t.cc").write_text(STUB + "\n".join(lines).replace("#pragma once", "") + PAGER + "".join(parts) + TEST)
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-g",
                    str(tmp / "t.cc"), "-o", str(tmp / "t")], check=True)
    print(subprocess.run([str(tmp / "t")], check=True, capture_output=True, text=True).stdout, end="")
