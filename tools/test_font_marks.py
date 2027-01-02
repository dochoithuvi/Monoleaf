"""1.8.1: choosing another font changes the open Fonts sheet and does not build it again.

The functions are the ones of the firmware, on widgets that only remember what was done to them. After any choice the
changed sheet has to be the same, property by property, as a sheet that is built with that font.
"""
import subprocess
import tempfile
from pathlib import Path

main = Path(__file__).resolve().parents[1] / "overlay/main"
sheet = (main / "ui/apps/book/settings/book_settings_sheet.cc").read_text()


def part(text, begin, end):
    start = text.index(begin)
    return text[start:text.index(end, start + len(begin))]


program = r"""
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <strings.h>
#include <vector>

struct lv_font_t { int line_height; const char* name; };
using lv_color_t = int;
struct lv_event_t {};
using lv_event_cb_t = void (*)(lv_event_t*);
struct lv_obj_t {
    std::map<std::string, std::string> is;
    std::vector<std::unique_ptr<lv_obj_t>> children;
    std::multimap<std::string, const void*> events;
    std::string text;
    void* user = nullptr;
    lv_obj_t* parent = nullptr;
    int w = 0, h = 0, option = -1, value = 0, clears = 0;
};
static int made = 0;
static lv_obj_t* New(lv_obj_t* parent) {
    ++made;
    parent->children.push_back(std::make_unique<lv_obj_t>());
    parent->children.back()->parent = parent;
    return parent->children.back().get();
}
static void Dump(const lv_obj_t* o, std::string& out, int depth = 0) {
    out += std::string(depth, ' ') + o->text + " " + std::to_string(o->w) + "x" + std::to_string(o->h) + " user=" +
           std::to_string(reinterpret_cast<intptr_t>(o->user)) + " value=" + std::to_string(o->value);
    for (const auto& [k, v] : o->is) if (v != "default") out += " " + k + "=" + v;
    std::vector<std::string> events;
    for (const auto& [k, v] : o->events) events.push_back(k + ":" + std::to_string(reinterpret_cast<uintptr_t>(v)));
    std::sort(events.begin(), events.end());
    for (const auto& e : events) out += " " + e;
    out += "\n";
    for (const auto& c : o->children) Dump(c.get(), out, depth + 1);
}
#define SET(name) static void name(lv_obj_t* o, int v, int) { o->is[#name] = std::to_string(v); }
SET(lv_obj_set_style_bg_color) SET(lv_obj_set_style_bg_opa) SET(lv_obj_set_style_radius) SET(lv_obj_set_style_border_width)
SET(lv_obj_set_style_border_color) SET(lv_obj_set_style_text_color) SET(lv_obj_set_style_text_align) SET(lv_obj_set_style_pad_row)
#undef SET
static void lv_obj_set_style_text_font(lv_obj_t* o, const lv_font_t* f, int) { o->is["font"] = f->name; }
static int lv_obj_get_style_bg_color(lv_obj_t* o, int) { return std::stoi(o->is["lv_obj_set_style_bg_color"]); }
static int lv_obj_get_style_width(lv_obj_t* o, int) { return o->w; }
static int lv_obj_get_style_height(lv_obj_t* o, int) { return o->h; }
static bool lv_color_eq(int a, int b) { return a == b; }
static void lv_obj_set_size(lv_obj_t* o, int w, int h) { o->w = w, o->h = h; }
static void lv_obj_set_pos(lv_obj_t* o, int x, int y) { o->is["at"] = std::to_string(x) + "," + std::to_string(y); }
static void lv_obj_align(lv_obj_t* o, int a, int x, int y) { o->is["at"] = "align" + std::to_string(a) + "," + std::to_string(x) + "," + std::to_string(y); }
static void lv_obj_align_to(lv_obj_t* o, lv_obj_t*, int a, int x, int y) { lv_obj_align(o, a, x, y); }
static void lv_obj_center(lv_obj_t* o) { lv_obj_align(o, 0, 0, 0); }
static void lv_obj_set_user_data(lv_obj_t* o, void* d) { o->user = d; }
static void lv_obj_add_event_cb(lv_obj_t* o, lv_event_cb_t cb, int code, void*) { o->events.emplace(std::to_string(code), reinterpret_cast<const void*>(cb)); }
static void lv_obj_remove_event_cb(lv_obj_t* o, lv_event_cb_t cb) { std::erase_if(o->events, [&](const auto& e) { return e.second == reinterpret_cast<const void*>(cb); }); }
static void lv_obj_add_flag(lv_obj_t* o, int f) { o->is["flag" + std::to_string(f)] = "1"; }
static void lv_obj_clear_flag(lv_obj_t* o, int f) { o->is["flag" + std::to_string(f)] = "default"; }
static void lv_obj_set_scroll_dir(lv_obj_t* o, int d) { o->is["dir"] = std::to_string(d); }
static void lv_obj_scroll_to_x(lv_obj_t*, int, int) {}
static void lv_obj_clean(lv_obj_t* o) { o->children.clear(); }
static void lv_obj_update_layout(lv_obj_t*) {}
static lv_obj_t* lv_obj_get_child(lv_obj_t* o, int i) { return o->children.at(i).get(); }
static uint32_t lv_obj_get_child_count(lv_obj_t* o) { return o->children.size(); }
static int lv_obj_get_content_width(lv_obj_t* o) { return o->w; }
static int lv_obj_get_content_height(lv_obj_t* o) { return o->h; }
static void lv_label_set_long_mode(lv_obj_t* o, int m) { o->is["long"] = std::to_string(m); }
static void lv_event_stop_bubbling(lv_event_t*) {}
enum { LV_PART_MAIN, LV_ANIM_OFF, LV_OPA_COVER = 255, LV_OPA_TRANSP = 0, LV_DIR_HOR = 3, LV_LABEL_LONG_DOT = 1, LV_TEXT_ALIGN_RIGHT = 2,
       LV_TEXT_ALIGN_CENTER = 1, LV_ALIGN_LEFT_MID = 4, LV_ALIGN_RIGHT_MID = 5, LV_ALIGN_OUT_LEFT_MID = 6, LV_EVENT_LONG_PRESSED = 7,
       LV_EVENT_CLICKED = 8, LV_OBJ_FLAG_CLICKABLE = 1, LV_OBJ_FLAG_SCROLLABLE = 2, LV_OBJ_FLAG_SCROLL_ELASTIC = 3,
       LV_OBJ_FLAG_SCROLL_MOMENTUM = 4 };
static int LV_HOR_RES = 684, LV_VER_RES = 1216;
using lv_coord_t = int;
enum class UiFontRole { Caption, CaptionEmphasis };
static const lv_font_t kPlain{30, "plain"}, kBold{31, "bold"};
static const lv_font_t* UiFont(UiFontRole r) { return r == UiFontRole::Caption ? &kPlain : &kBold; }
static const lv_font_t* BookFont() { return &kPlain; }
static int UiSx(int v) { return v; }
static int UiSy(int v) { return v; }
static int UiColorForeground() { return 1; }
static int UiColorBackground() { return 2; }
static int AtelierEdge() { return 3; }
static int AtelierMuted() { return 4; }
static int AtelierTrack() { return 5; }
static int AtelierSliderHeight() { return 56; }
static void ScreenFitLabel(lv_obj_t* o, int w, int h, const lv_font_t* f) { lv_obj_set_size(o, w, h); lv_obj_set_style_text_font(o, f, 0); }
static void Book_DisableScroll(lv_obj_t* o) { lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE); o->is["dir"] = "default"; o->is["flag3"] = o->is["flag4"] = "default"; }
static void ConfigureSheetScroll(lv_obj_t* o) { lv_obj_add_flag(o, LV_OBJ_FLAG_SCROLLABLE); }
static lv_obj_t* SheetBox(lv_obj_t* p, int w, int h) { auto* o = New(p); lv_obj_set_size(o, w, h); Book_DisableScroll(o); lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE); return o; }
static lv_obj_t* SheetLabel(lv_obj_t* p, const char* t, const lv_font_t* f) { auto* o = New(p); o->text = t; lv_obj_set_style_text_font(o, f, 0); lv_obj_set_style_text_color(o, UiColorForeground(), 0); return o; }
static lv_obj_t* SheetButton(lv_obj_t* p, const char* t, int w, int h, lv_event_cb_t cb, intptr_t = 0, bool active = false, int radius = 99) {
    auto* o = SheetBox(p, w, h);
    lv_obj_set_style_radius(o, radius, 0); lv_obj_set_style_border_width(o, 2, 0); lv_obj_set_style_border_color(o, 1, 0);
    lv_obj_set_style_bg_color(o, active ? UiColorForeground() : UiColorBackground(), 0); lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE); lv_obj_add_event_cb(o, cb, LV_EVENT_CLICKED, nullptr);
    auto* label = SheetLabel(o, t, &kPlain);
    ScreenFitLabel(label, w - 12, h - 6, active ? &kBold : &kPlain);
    lv_obj_set_style_text_color(label, active ? UiColorBackground() : UiColorForeground(), 0);
    lv_obj_center(label);
    return o;
}
static lv_obj_t* AtelierChevron(lv_obj_t* p, int w, int h, lv_event_cb_t cb, intptr_t v, int, bool) { return SheetButton(p, "", w, h, cb, v); }
static constexpr int kAdjustFont = 1000, kReaderWeightMax = 5;
enum class BookTextOption { Weight = 7 };
#define BOARD_READER_FONT_MIN 20
#define BOARD_READER_FONT_MAX 60
static int weight = 0;
static int TextValue(BookTextOption) { return weight; }
static lv_obj_t* rows[2];
static void AtelierSlider(lv_obj_t* p, const char* t, int option, int value, int, int, bool enabled = true) {
    auto* o = SheetBox(p, 10, 10); o->text = t; o->option = option; o->value = value; o->is["enabled"] = std::to_string(enabled);
    rows[option == kAdjustFont ? 0 : 1] = o;
}
static lv_obj_t* AtelierLiveRow(int option) { return rows[option == kAdjustFont ? 0 : 1]; }
static void AtelierSyncRow(lv_obj_t* row, int option, int value) { assert(row->option == option); row->value = value; }
struct ReadFontEntry { std::string file; int size_px = 0; };
struct BookUiState {
    enum class TtfMode { kNone, kOpen };
    struct { TtfMode ttf_mode = TtfMode::kNone; } ttf;
    struct { std::vector<ReadFontEntry> font_entries; bool font_scan_loading = false, font_scan_failed = false, font_multi = false;
             int font_list_page = 0, font_scan_error = 0; unsigned font_list_revision = 1; int reader_scroll[4] = {}; lv_obj_t* settings_sheet = nullptr; } settings;
    struct { bool opening_ = false; struct { bool load() { return false; } } opening; } reader;
};
static BookUiState state;
static BookUiState& Book_State() { return state; }
static std::string used_file; static int used_size = 40;
static const char* BookReaderPrefsFontFile() { return used_file.c_str(); }
static int BookReaderPrefsFontSize() { return used_size; }
static bool IsTtfFileName(const char* f) { return std::strstr(f, ".ttf") != nullptr; }
static std::pair<std::string, std::string> MlFontName(const std::string& f) {
    const auto stem = f.substr(0, f.rfind('.')); const auto dash = stem.find('-');
    return {stem.substr(0, dash), dash == std::string::npos ? "Regular" : stem.substr(dash + 1)};
}
static std::string MlFamilyLabel(const std::string& n) { return n; }
static int pages = 1;
static int FontListPageCount() { return pages; }
static struct { lv_obj_t* list; int pages; } s_font_pages;
static void ChangeSheetListPage(decltype(s_font_pages)&, int) {}
static void* lv_event_get_user_data(lv_event_t*) { return nullptr; }
static void OnSheetFontSelect(lv_event_t*) {}
static void OnSheetFontLongPressed(lv_event_t*) {}
static void OpenReadingFontStore() {}
static void Book_ShowMessage(lv_obj_t* p, const char* t, const lv_font_t* f) { SheetLabel(p, t, f); }
static const char* StorageErrorText(int) { return "error"; }
#define LangString_BOOK_FONT_LOADING "loading"
#define LangString_BOOK_FONT_STYLE_REGULAR "Regular"
#define LangString_BOOK_FONT_STYLE_BOLD "Bold"
#define LangString_BOOK_FONT_STYLE_ITALIC "Italic"
#define LangString_BOOK_FONT_STYLE_BOLD_ITALIC "Bold italic"
#define LangString_BOOK_STYLE "Style"
#define LangString_BOOK_GET_FONTS "Get fonts"
#define LangString_BOOK_TYPEFACE "Typeface"
#define LangString_BOOK_SIZE "Size"
#define LangString_BOOK_WEIGHT "Weight"
#define LangString_BOOK_FONT_EMPTY "empty"
#define ESP_LOGI(...) ((void)0)
static int64_t esp_timer_get_time() { return 0; }
static int64_t s_sheet_from_us = 0;
static void LogSheetSeen() {}
static void EpdRequestBlackEqualization() {}
struct { void Bind(lv_obj_t*, std::initializer_list<int>, bool) {} void DeferDetails(void (*)()) {} } s_sheet_picture;
static unsigned s_live_font_revision = 1;
static std::string s_live_font_file;
""" + part(sheet, "static void FontFamilyPage(lv_event_t* e){", "\n#endif\nstatic void BuildSheetFonts(") + part(
    sheet, "static bool RefreshAtelierFontFamilies() {", "\n#endif") + r"""
static std::unique_ptr<lv_obj_t> Build() {
    auto body = std::make_unique<lv_obj_t>();
    body->w = 640, body->h = 700;
    state.settings.reader_scroll[1] = 0;
    s_live_font_file = used_file;
    BuildAtelierFontFamilies(body.get());
    return body;
}
static std::string Of(const lv_obj_t* o) { std::string text; Dump(o, text); return text; }
int main() {
    std::mt19937 random(7);
    const char* all[] = {"Literata-Regular.ttf", "Literata-Bold.ttf", "Literata-Italic.ttf", "Literata-Bold Italic.ttf", "Literata-Light.ttf",
        "Bitter-Regular.ttf", "Bitter-Bold.ttf", "Alegreya-Regular.ttf", "Lora-Italic.ttf", "Lora-Medium.ttf", "Vollkorn-Regular.ttf",
        "Zilla-Bold.ttf", "Zilla-Regular.ttf"};
    size_t changes = 0;
    for (int round = 0; round < 300; ++round) {
        std::vector<ReadFontEntry> entries;
        for (const char* file : all) if (random() % 4) entries.push_back({file, 0});
        if (entries.empty()) continue;
        std::shuffle(entries.begin(), entries.end(), random);
        state.settings.font_entries = entries;
        LV_HOR_RES = random() % 3 ? 684 : 1216, LV_VER_RES = 1900 - LV_HOR_RES;
        used_file = entries[random() % entries.size()].file, used_size = 40, weight = 0;
        auto body = Build();
        for (int step = 0; step < 8; ++step) {
            used_file = entries[random() % entries.size()].file;
            if (step == 5) used_file = "Elsewhere-Regular.ttf";  // on another page of the list
            used_size = 20 + random() % 41, weight = random() % 6;
            const int before = made;
            assert(RefreshAtelierFontFamilies() && s_live_font_file == used_file);
            assert(made - before <= 10);  // at most the styles of one family, two widgets each
            const auto cards = s_font_cards;
            const auto changed = Of(body.get());
            lv_obj_t* const rows_before[] = {rows[0], rows[1]};
            auto fresh = Build();
            assert(changed == Of(fresh.get()));
            assert(cards.files == s_font_cards.files && cards.styles == s_font_cards.styles && cards.members == s_font_cards.members);
            s_font_cards = cards, rows[0] = rows_before[0], rows[1] = rows_before[1];
            ++changes;
        }
        // The same font again: nothing is made.
        const int before = made;
        assert(RefreshAtelierFontFamilies() && made == before);
        // Everything else is for a sheet that is built.
        const auto refused = [] { return !RefreshAtelierFontFamilies(); };
        used_size = 0; assert(refused()); used_size = 40;  // a bitmap font has no size to set
        state.settings.font_multi = true; assert(refused()); state.settings.font_multi = false;
        state.settings.font_scan_loading = true; assert(refused()); state.settings.font_scan_loading = false;
        ++state.settings.font_list_revision; assert(refused()); --state.settings.font_list_revision;
        pages = 2; assert(refused()); pages = 1;
        s_font_cards = {}; assert(refused());
    }
    std::cout << changes << " choices look like a new sheet\n";
}
"""

with tempfile.TemporaryDirectory(prefix="monoleaf-marks-") as folder:
    source = Path(folder) / "marks.cc"
    source.write_text(program)
    subprocess.run(["g++", "-std=c++20", "-O1", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-Wall", "-Wextra",
                    "-Wno-unused-function", "-Wno-unused-parameter", "-Wno-missing-field-initializers", str(source), "-o", folder + "/marks"], check=True)
    print(subprocess.run([folder + "/marks"], check=True, stdout=subprocess.PIPE, text=True).stdout.strip())

# The sheet forgets its cards together with its other widgets.
assert "s_font_cards = {};" in part(sheet, "void ResetReadingSheetLiveRefs() {", "\n}")
# 1.8.1: Back leaves the selection of several books in every layout of the shelf.
keys = part((main / "ui/apps/book/book_vk.cc").read_text(), "static bool CancelBookBatchForKey(", "OnShelfMultiCancel")
assert "reading_layout" not in keys
