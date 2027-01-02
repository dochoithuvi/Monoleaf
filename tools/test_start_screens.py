"""1.7.5: the leaf while the reader starts, and the page that asks for a Home layout once. 1.9.5: the language before it."""
from pathlib import Path
import re
import subprocess
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
ADAPTER = ROOT / "ui/common/drawing/adapter/epdiy"
refresh = (ADAPTER / "epd_refresh.cc").read_text()
flags = ["-std=c++17", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]


def run(code, files=None, extra=()):
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        for name, text in (files or {}).items():
            path = tmp / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)
        (tmp / "test.cc").write_text(code)
        subprocess.run(["g++", *flags, f"-I{tmp}", f"-I{ROOT}", str(tmp / "test.cc"), "-o", str(tmp / "test"), *extra], check=True)
        subprocess.run([str(tmp / "test")], check=True)


# zlib's one function, answered from the picture unpacked here: the test needs no zlib headers.
def unpacked(header, name):
    text = (ROOT / header).read_text()
    body = re.search(rf"{name}\[\] = \{{(.*?)\}};", text, re.S).group(1)
    return zlib.decompress(bytes(int(v) for v in body.replace("\n", "").replace(" ", "").strip(",").split(",")))


def c_array(name, data):
    return f"static const unsigned char {name}[] = {{{','.join(map(str, data))}}};\n"


ZLIB = r'''#pragma once
#include <cstring>
typedef unsigned long uLongf;
#define Z_OK 0
extern int zlib_result;
int Unpack(unsigned char* out, unsigned long* size, const unsigned char* in);
inline int uncompress(unsigned char* out, uLongf* size, const unsigned char* in, unsigned long) { return Unpack(out, size, in); }
'''

leaf_code = refresh[refresh.index("static uint32_t start_leaf_sequence;"):refresh.index("EpdRefreshStats EpdGetStats() {")]
leaf = unpacked("ui/common/drawing/adapter/epdiy/monoleaf_start_leaf_picture.h", "kData")
run(r'''
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "zlib.h"
#include "ui/common/drawing/adapter/epdiy/monoleaf_start_leaf_picture.h"
static void Log(const char*, const char*, ...) {}
#define TAG "x"
#define ESP_LOGI(...) Log(__VA_ARGS__)
#define MALLOC_CAP_SPIRAM 0
#define MALLOC_CAP_8BIT 0
int zlib_result = 0;
static bool memory = true, init = true, waited = true;
static void* heap_caps_malloc(size_t n, int) { return memory ? std::malloc(n) : nullptr; }
static void heap_caps_free(void* p) { std::free(p); }
static int64_t esp_timer_get_time() { return 0; }
static int epd_width() { return 1216; }
static int epd_height() { return 684; }
static size_t fb_bytes = 608 * 684;
static uint8_t* render_fb;
static std::vector<uint8_t> panel;
static uint32_t submitted;
static bool EpdRefreshInit() { return init; }
static uint32_t EpdSubmit(bool full) { assert(!full); panel.assign(render_fb, render_fb + fb_bytes); return ++submitted; }
static bool EpdWait(uint32_t sequence, uint32_t ms) { assert(sequence == submitted && ms <= 5000); return waited; }
LEAF
int Unpack(unsigned char* out, unsigned long* size, const unsigned char* in) {
    assert(in == start_leaf::kData && *size == sizeof(kLeaf));
    if (zlib_result == Z_OK) std::memcpy(out, kLeaf, sizeof(kLeaf));
    return zlib_result;
}
static int Page(int x, int y) {  // a pixel of the upright page, as epd_logical_to_physical places it
    const uint8_t v = panel[(683 - x) * 608 + y / 2];
    return y & 1 ? v >> 4 : v & 15;
}
CODE
int main() {
    std::vector<uint8_t> frame(fb_bytes, 255);
    render_fb = frame.data();
    // Not shown: the start goes on as before.
    init = false; assert(!DisplaySetup_ShowStartLeaf() && !DisplaySetup_StartLeafShown()); init = true;
    memory = false; assert(!DisplaySetup_ShowStartLeaf() && !DisplaySetup_StartLeafShown()); memory = true;
    zlib_result = -3; assert(!DisplaySetup_ShowStartLeaf() && !DisplaySetup_StartLeafShown()); zlib_result = 0;
    assert(submitted == 0);
    assert(DisplaySetup_ShowStartLeaf() && DisplaySetup_StartLeafShown() && submitted == 1);
    assert(std::all_of(frame.begin(), frame.end(), [](uint8_t v) { return v == 255; }));  // Home starts on white
    int x0 = 999, x1 = 0, y0 = 9999, y1 = 0, black = 0, grey = 0;
    for (int y = 0; y < 1216; ++y) for (int x = 0; x < 684; ++x) if (const int v = Page(x, y); v < 15) {
        x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y);
        ++(v == 0 ? black : grey);
    }
    assert(x0 >= 166 && x1 <= 517 && y0 >= 378 && y1 <= 943);
    assert(black > 5000 && grey > 1000);
    // Upright and not mirrored: the stem ends at the lower left, the tip at the upper right.
    const auto ink = [](int ax, int ay, int bx, int by) { int n = 0; for (int y = ay; y < by; ++y) for (int x = ax; x < bx; ++x) n += Page(x, y) < 8; return n; };
    assert(ink(190, 690, 230, 725) > 20 && ink(450, 690, 490, 725) == 0);
    assert(ink(410, 375, 445, 400) > 20 && ink(240, 375, 275, 400) == 0);
    assert(ink(160, 790, 520, 870) > 5000);  // the name below it
    waited = false; assert(!DisplaySetup_StartLeafShown());
    waited = true; assert(!DisplaySetup_ShowStartLeaf() && submitted == 1);  // once per start
    std::puts("PASS leaf: upright, in its place, and the page behind it stays white");
}
'''.replace("LEAF", c_array("kLeaf", leaf)).replace("CODE", leaf_code), {"zlib.h": ZLIB})

# Where it is shown, and what follows it.
board = (ROOT / "boards/metalio-e-ink4-plus/metalio_e_ink4_plus_board.cc").read_text()
order = ["SdmmcStorage_Init();", "LoadPreferences();", "TouchFirmware_PrepareOnBoot()", "DisplaySetup_ShowStartLeaf();",
         "BatteryGauge::GetInstance().Begin(", "DisplaySetup_StartLeafShown();", "touch_input_init();", "DisplaySetup_Create("]
places = [board.index(text) for text in order]
assert places == sorted(places)
adapter = (ADAPTER / "lv_adapter_epdiy.cc").read_text()
setup = adapter[adapter.index("DisplayUiCreateStartup(true"):adapter.index('ESP_LOGI(TAG, "LVGL home ready");')]
assert "if (!leaf || !boot_resume_factory_) {\n        s_force_full.store(leaf);" in setup
assert setup.index("DisplaySetup_StartLeafShown()") < setup.index("RefreshDisplayNow(s_disp, true)") < setup.index("FreezeFlush(true)")
application = (ROOT / "ui/application_ui.cc").read_text()
startup = application[application.index("static lv_obj_t* CreateStartupPage("):]
startup = startup[:startup.index("\n}\n")]
places = [startup.index(t) for t in ("TouchMissingScreen", "AgingTestLoadBootState", "LoadBootResume", "LangNeverChosen", "MonoleafFirstHomeDue", "= HomeScreen::Create()")]
assert places == sorted(places)
users = [p for p in ROOT.rglob("*.cc") if "DisplaySetup_ShowStartLeaf()" in p.read_text()]
assert sorted(p.name for p in users) == ["epd_refresh.cc", "metalio_e_ink4_plus_board.cc"]  # never on waking
print("PASS leaf: after the card and the settings, before the slow parts; a full refresh follows it")

# The page: the real file and the real layout setting over a small stand-in for LVGL.
snap = (ROOT / "business/reader/book_home_snapshot.cc").read_text()
read = snap[snap.index("    if(!s_home_style_loaded.load()){"):snap.index("    const std::string sec = settings.GetString(kKeyHsSec")]
functions = snap[snap.index("HomeStyle BookHomeSnapshotHomeStyle()"):]
functions = functions[:functions.index("\n}\n", functions.index("bool BookHomeSnapshotSaveHomeStyle(")) + 3]
state = snap[snap.index("static std::atomic<HomeStyle> s_home_style{"):]
state = state[:state.index("\n", state.index("s_home_style_never_chosen")) + 1]
header = (ROOT / "business/reader/book_home_snapshot.h").read_text()
declared = header[header.index("enum class HomeStyle"):header.index("bool BookHomeSnapshotHomeNeverChosen();")] + "bool BookHomeSnapshotHomeNeverChosen();\n"

fake = r'''#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>
inline void Log(const char*, const char*, ...) {}
#define ESP_LOGW(...) Log(__VA_ARGS__)
typedef int lv_coord_t;
struct lv_image_dsc_t { int w = 0; };
struct lv_obj_t;
struct lv_event_t { lv_obj_t* target; lv_obj_t* current; void* data; };
typedef void (*lv_event_cb_t)(lv_event_t*);
struct Handler { lv_event_cb_t cb; int code; void* data; };
struct lv_obj_t {
    lv_obj_t* parent = nullptr; std::vector<lv_obj_t*> children; std::vector<Handler> handlers;
    int x = 0, y = 0, w = 0, h = 0, align = 0; bool clickable = false; std::string text; const void* image = nullptr;
};
struct lv_point_t { int x = 0, y = 0; };
struct lv_font_t { int px; };
#define LV_COORD_MAX 99999
enum { LV_TEXT_FLAG_NONE };
inline int letter_width = 30;
inline void lv_text_get_size(lv_point_t* size, const char* text, const lv_font_t*, int, int, int, int) { size->x = letter_width * static_cast<int>(std::string(text).size()); }
enum { LV_EVENT_CLICKED = 1, LV_EVENT_DELETE, LV_OBJ_FLAG_SCROLLABLE, LV_OBJ_FLAG_CLICKABLE, LV_ALIGN_LEFT_MID, LV_OPA_COVER };
enum lv_label_long_mode_t { LV_LABEL_LONG_DOT, LV_LABEL_LONG_WRAP };
#define LV_HOR_RES 680
#define LV_VER_RES 1212
inline lv_obj_t* lv_obj_create(lv_obj_t* p) { auto* o = new lv_obj_t; o->parent = p; if (p) p->children.push_back(o); return o; }
inline lv_obj_t* lv_image_create(lv_obj_t* p) { return lv_obj_create(p); }
inline void lv_image_set_src(lv_obj_t* o, const void* s) { o->image = s; }
inline void lv_obj_set_pos(lv_obj_t* o, int x, int y) { o->x = x; o->y = y; }
inline void lv_obj_set_size(lv_obj_t* o, int w, int h) { o->w = w; o->h = h; }
inline void lv_obj_align(lv_obj_t* o, int a, int x, int y) { o->align = a; o->x = x; o->y = y; }
inline void lv_obj_center(lv_obj_t*) {}
inline void lv_obj_add_flag(lv_obj_t* o, int f) { if (f == LV_OBJ_FLAG_CLICKABLE) o->clickable = true; }
inline void lv_obj_clear_flag(lv_obj_t* o, int f) { if (f == LV_OBJ_FLAG_CLICKABLE) o->clickable = false; }
inline void lv_obj_set_style_bg_color(lv_obj_t*, int, int) {}
inline void lv_obj_set_style_bg_opa(lv_obj_t*, int, int) {}
inline void lv_obj_set_style_border_width(lv_obj_t*, int, int) {}
inline void lv_obj_set_style_border_color(lv_obj_t*, int, int) {}
inline void lv_obj_add_event_cb(lv_obj_t* o, lv_event_cb_t cb, int code, void* d) { o->handlers.push_back({cb, code, d}); }
inline void* lv_event_get_user_data(lv_event_t* e) { return e->data; }
inline lv_obj_t* lv_event_get_target(lv_event_t* e) { return e->target; }
inline lv_obj_t* lv_event_get_current_target(lv_event_t* e) { return e->current; }
inline void Fire(lv_obj_t* o, int code) { for (const auto h : std::vector<Handler>(o->handlers)) if (h.code == code) { lv_event_t e{o, o, h.data}; h.cb(&e); } }
inline void Delete(lv_obj_t* o) { Fire(o, LV_EVENT_DELETE); for (auto* c : o->children) Delete(c); delete o; }
inline int UiColorBackground() { return 1; }
inline int UiColorForeground() { return 0; }
enum class MlText { Page, Body, Hero, Meta };
inline const lv_font_t* MlFont(MlText) { return nullptr; }
inline lv_obj_t* MlBox(lv_obj_t* p, bool) { return lv_obj_create(p); }
inline lv_obj_t* MlColumn(lv_obj_t* p, int) { return lv_obj_create(p); }
inline lv_obj_t* MlLabel(lv_obj_t* p, const char* t, MlText, int w = 0, lv_label_long_mode_t = LV_LABEL_LONG_DOT) { auto* o = lv_obj_create(p); o->text = t; o->w = w; return o; }
inline lv_obj_t* loaded = nullptr;
inline void ScreenLoadReplace(lv_obj_t* o) { loaded = o; }
inline void HapticAttachClick(lv_obj_t*) {}
enum class EpdContentRole { ApplicationImage };
inline int roles = 0;
inline void EpdSetContentRole(lv_obj_t*, EpdContentRole) { ++roles; }
struct RasterImage { std::vector<uint8_t> pixels; uint16_t width = 0, height = 0; lv_image_dsc_t dsc; void BindDsc() { dsc.w = width; } };
struct VkKeyScreenDesc { lv_obj_t* (*factory)() = nullptr; };
inline void VkKey_AttachScreen(lv_obj_t*, const char*, const VkKeyScreenDesc& d) { if (!d.factory) std::abort(); }
inline bool on_home = false;
inline int home_requests = 0, style_changes = 0, toasts = 0;
inline void ScreenSetIsHome(bool v) { on_home = v; }
inline bool ScreenIsHome() { return on_home; }
inline void ScreenGoHome() { ++home_requests; }
inline void HomeMinimal_OnStyleChanged() { ++style_changes; }
inline void ScreenShowToast(const char* t) { if (std::string(t) != "TOAST") std::abort(); ++toasts; }
inline bool ScreenLvAsync(void (*f)(void*), void* a) { f(a); return true; }
enum class TaskDomain { Storage };
inline std::vector<std::function<void()>> jobs;
inline bool queue_full = false;
struct TaskExecutor { static bool Schedule(std::function<void()> f, TaskDomain) { if (queue_full) return false; jobs.push_back(std::move(f)); return true; } };
inline std::map<std::string, int> nvs;
inline bool nvs_broken = false;
struct Settings {
    Settings(const char*, bool) {}
    int GetInt(const std::string& k, int d) { return nvs_broken || !nvs.count(k) ? d : nvs[k]; }
    bool SetInt(const std::string& k, int v) { if (nvs_broken) return false; nvs[k] = v; return true; }
    bool Commit() { return !nvs_broken; }
    bool ReadFailed() const { return nvs_broken; }
};
'''
names = ["esp_log.h", "infra/image/raster_image.h", "sysmgmt/tasks/task_executor.h", "ui/common/drawing/rendering/epd_content_policy.h",
         "ui/common/drawing/ui_theme.h", "ui/common/runtime/haptic_feedback.h", "ui/common/runtime/input/vk_key_handler.h",
         "ui/common/runtime/lvgl/ui_dispatch.h", "ui/common/runtime/screen_common_nav.h", "ui/common/widgets/screen_common.h",
         "ui/home/home_minimal.h", "ui/home/monoleaf_ui.h", "lvgl.h"]
catalog = re.findall(r'X\((\w+), "[^"]*", "([^"]*)"\)', (ROOT / "assets/lang_home.cc").read_text())
english = dict(catalog)
languages = re.findall(r'LANG_LOCALE\("([^"]+)", "([^"]+)"', (ROOT / "assets/lang_home.cc").read_text())
used = sorted(set(re.findall(r"LangString_(\w+)", (ROOT / "ui/home/monoleaf_first_home.cc").read_text())))
assert len(used) == 10 and len(languages) == 20
files = {name: '#pragma once\n#include "fake.h"\n' for name in names}
files["fake.h"] = "#include <cstdlib>\n" + fake
files["zlib.h"] = ZLIB
files["assets/lang_config.h"] = """#pragma once
#include <cstddef>
struct LangLanguageChoice { const char* code; const char* name; };
const LangLanguageChoice* LangLanguageAt(size_t index);
bool LangSetLanguage(const char* code, bool persist = true);
const char* LangCurrent();
""" + "".join(f"extern const char* LangString_{name};\n" for name in used)
files["business/reader/book_home_snapshot.h"] = "#pragma once\n#include \"fake.h\"\n" + declared
pictures = "ui/home/monoleaf_home_pictures.h"
data = {name: unpacked(pictures, name) for name in ("kMinimal", "kClassic", "kOneBook")}
code = r'''
#include <algorithm>
#include <cassert>
#include <cstdio>
#include "business/reader/book_home_snapshot.h"
#define TAG "x"
static const char* kNvsNs = "reader";
static std::mutex s_mu;
STATE
FUNCTIONS
static void Start() {  // power on: RAM is empty, the settings are read
    s_home_style.store(HomeStyle::Minimal); s_home_style_loaded.store(false); s_home_style_never_chosen.store(false);
    Settings settings(kNvsNs, false);
READ
}
// The .cc is found beside its header; the fakes come first on the include path.
#include "assets/lang_config.h"
#include "ui/home/monoleaf_first_home.h"
#include "ui/home/monoleaf_first_language.h"
namespace language_page {  // both files have a kMargin and an OnDeleted of their own
#include "ui/home/monoleaf_first_language.cc"
}
#include "ui/home/monoleaf_first_home.cc"
STRINGS
static constexpr LangLanguageChoice kChoices[] = {{"en-US", "English"}, LANGUAGES};
static std::string language = "en-US";
static int language_saves = 0;
const LangLanguageChoice* LangLanguageAt(size_t i) { return i < sizeof(kChoices) / sizeof(kChoices[0]) ? &kChoices[i] : nullptr; }
const char* LangCurrent() { return language.c_str(); }
bool LangSetLanguage(const char* code, bool persist) {
    assert(persist);
    ++language_saves;
    const bool changed = language != code;
    if (changed) { language = code; LangString_FIRST_HOME_TITLE = "Translated"; }
    return changed;
}
int zlib_result = 0;
namespace plain { PICTURES }
int Unpack(unsigned char* out, unsigned long* size, const unsigned char* in) {
    const auto* from = in == home_pictures::kMinimal ? plain::kMinimal : in == home_pictures::kClassic ? plain::kClassic : plain::kOneBook;
    assert(*size == sizeof(plain::kMinimal));
    if (zlib_result == Z_OK) std::memcpy(out, from, *size);
    return zlib_result;
}
static void Work() { auto todo = std::move(jobs); jobs.clear(); for (auto& f : todo) f(); }
static std::vector<lv_obj_t*> Rows(lv_obj_t* page) {
    std::vector<lv_obj_t*> rows;
    for (auto* o : page->children) if (o->clickable) rows.push_back(o);
    return rows;
}
int main() {
    // A new reader: nothing saved.
    Start(); assert(MonoleafFirstHomeDue() && BookHomeSnapshotHomeStyle() == HomeStyle::Minimal);
    auto* page = MonoleafCreateFirstHome();
    auto rows = Rows(page);
    assert(rows.size() == 3 && !on_home && roles == 3);
    int below = 0;
    for (auto* row : rows) {
        assert(row->y >= below && row->w == LV_HOR_RES && row->h >= 120);  // easy to hit, none over another
        below = row->y + row->h;
        auto* frame = row->children[0];
        assert(frame->h <= row->h && frame->x + frame->w < row->children[1]->x);
        const auto* image = reinterpret_cast<const lv_image_dsc_t*>(frame->children[0]->image);
        assert(image->w == home_pictures::kW);
    }
    assert(rows[2]->children[1]->children[0]->text == "One book" && rows[2]->children[1]->children[0]->w == 416);
    assert(page->children[0]->text == "Choose your Home" && page->children[0]->y == 32);
    assert(page->children.back()->text == "You can change this later in Settings > Home & library." && page->children.back()->y >= below &&
           page->children.back()->y + 72 <= LV_VER_RES);  // two lines in some languages
    // One tap, and a second one on another row before the page is gone.
    Fire(rows[1], LV_EVENT_CLICKED); Fire(rows[2], LV_EVENT_CLICKED);
    assert(home_requests == 1 && style_changes == 1 && jobs.size() == 1 && BookHomeSnapshotHomeStyle() == HomeStyle::Classic);
    on_home = true; Delete(page); assert(jobs.size() == 1);
    Work(); assert(nvs["home_classic"] == 1 && toasts == 0);
    Start(); assert(!MonoleafFirstHomeDue() && BookHomeSnapshotHomeStyle() == HomeStyle::Classic);
    // Readers that have chosen before, Minimal included, are not asked.
    for (int saved : {0, 1, 2}) { nvs["home_classic"] = saved; Start(); assert(!MonoleafFirstHomeDue() && static_cast<int>(BookHomeSnapshotHomeStyle()) == saved); }
    // Unreadable settings are not "never chosen".
    nvs.clear(); nvs_broken = true; Start(); assert(!MonoleafFirstHomeDue()); nvs_broken = false;
    // The choice cannot be saved: that Home is open all the same, one message, asked again at the next start.
    Start(); page = MonoleafCreateFirstHome(); nvs_broken = true; Fire(Rows(page)[2], LV_EVENT_CLICKED); Work();
    assert(toasts == 1 && BookHomeSnapshotHomeStyle() == HomeStyle::OneBook && home_requests == 2);
    on_home = true; Delete(page); nvs_broken = false; Start(); assert(MonoleafFirstHomeDue());
    page = MonoleafCreateFirstHome(); queue_full = true; Fire(Rows(page)[0], LV_EVENT_CLICKED); assert(toasts == 2 && home_requests == 3);
    queue_full = false; on_home = true; Delete(page); assert(jobs.empty());
    // Home or Back: Minimal, not asked again.
    Start(); page = MonoleafCreateFirstHome(); on_home = true; Delete(page); Work();
    assert(nvs["home_classic"] == 0); Start(); assert(!MonoleafFirstHomeDue());
    // Left for another page, or switched off: asked again.
    nvs.clear(); Start(); page = MonoleafCreateFirstHome(); Delete(page); assert(jobs.empty()); Start(); assert(MonoleafFirstHomeDue());
    // A picture that cannot be unpacked leaves the names, and the page works.
    zlib_result = -3; page = MonoleafCreateFirstHome(); assert(Rows(page).size() == 3); Delete(page);
    // A title that is too long for the large letters.
    letter_width = 60; page = MonoleafCreateFirstHome(); assert(page->children[0]->y == 42); Delete(page); letter_width = 30;

    // The language page: all of them, each row easy to hit, none over another or outside.
    on_home = true; page = language_page::MonoleafCreateFirstLanguage(); assert(!on_home);
    rows = Rows(page); assert(rows.size() == 21 && rows[0]->children[0]->text == "English" && rows[20]->children[0]->text == "日本語");
    for (size_t a = 0; a < rows.size(); ++a) {
        assert(rows[a]->x >= 36 && rows[a]->x + rows[a]->w <= LV_HOR_RES - 36 && rows[a]->y >= 160 && rows[a]->y + rows[a]->h <= LV_VER_RES - 16);
        assert(rows[a]->h >= 80 && rows[a]->w >= 270);
        for (size_t b = 0; b < a; ++b) assert(rows[a]->x >= rows[b]->x + rows[b]->w || rows[a]->y >= rows[b]->y + rows[b]->h);
    }
    // One tap leads to "Choose your Home" in that language; a second tap before the page is gone does nothing.
    assert(MonoleafFirstHomeDue()); home_requests = 0;
    Fire(rows[14], LV_EVENT_CLICKED); Fire(rows[3], LV_EVENT_CLICKED);
    assert(language == kChoices[14].code && language_saves == 1 && home_requests == 0 && loaded && loaded->children[0]->text == "Translated");
    Delete(page); assert(language_saves == 1);
    Fire(Rows(loaded)[1], LV_EVENT_CLICKED); assert(home_requests == 1); on_home = true; Delete(loaded); loaded = nullptr; Work();
    // A reader that has its Home goes there.
    assert(!MonoleafFirstHomeDue()); language = "en-US"; page = language_page::MonoleafCreateFirstLanguage(); Fire(Rows(page)[0], LV_EVENT_CLICKED);
    assert(language == "en-US" && language_saves == 2 && home_requests == 2 && !loaded); on_home = true; Delete(page); assert(language_saves == 2);
    // Home or Back keeps English and settles it; another page or the power switch does not.
    page = language_page::MonoleafCreateFirstLanguage(); on_home = true; Delete(page); assert(language == "en-US" && language_saves == 3);
    page = language_page::MonoleafCreateFirstLanguage(); Delete(page); assert(language_saves == 3);
    nvs.clear(); Start(); assert(MonoleafFirstHomeDue());
    std::puts("PASS first language: 21 names, one tap, then the Home page in that language or Home");
    // Settings > Display settles it too.
    assert(BookHomeSnapshotSaveHomeStyle(HomeStyle::OneBook) && !MonoleafFirstHomeDue());
    std::puts("PASS first Home: asked once, one tap, kept through a failed save, a failed read and a switch-off");
}
'''.replace("STATE", state).replace("FUNCTIONS", functions).replace("READ", read).replace("STRINGS", "".join(
    f'const char* LangString_{name} = "{"TOAST" if name == "SETTINGS_HOME_SAVE_FAILED" else english[name]}";\n' for name in used)).replace(
    "LANGUAGES", ", ".join(f'{{"{code}", "{name}"}}' for code, name in languages)).replace("PICTURES", "".join(c_array(k, v) for k, v in data.items()))
run(code, files)
size = sum((ROOT / p).read_text().count(",") for p in (pictures, "ui/common/drawing/adapter/epdiy/monoleaf_start_leaf_picture.h"))
assert size < 24 * 1024  # in the application, which has to stay below its update size
