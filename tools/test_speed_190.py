"""1.9.0: what kept the panel or the cores busy without need. Real firmware code on the host; no timing claim.

- Four-pixel groups to panel bytes: the shortened path writes the bytes of the old one, for every table and every line.
- A scroll bar is drawn as a narrow strip, and nothing is drawn again only to take one away.
- The Library's queue does not wait for the records of the card.
- LVGL's layout change goes into the file it was written for only.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
MAIN = ROOT / "overlay/main"

stub = (MAIN / "boards/common/display/epdiy/epdiy_riscv_ve_stub.c").read_text()
feed = stub[stub.index("__attribute__((optimize(\"O3\"))) void IRAM_ATTR calc_epd_input_1ppB_1k_S3_VE_aligned("):
            stub.index("#if defined(CONFIG_IDF_TARGET_ESP32S31)\n#include")]
feed_test = r'''
#define CONFIG_IDF_TARGET_ESP32S31 1
#define IRAM_ATTR
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
''' + feed + r'''
static void plain(const uint32_t* ld, uint8_t* out, const uint8_t* lut, uint32_t width) {  // as before 1.9.0
    if (width < 4) return;
    for (uint32_t j = 0; j < width / 4; ++j) {
        const uint32_t in = ld[j];
        out[j] = lut[0x300 + (in & 255)] | lut[0x200 + (in >> 8 & 255)] | lut[0x100 + (in >> 16 & 255)] | lut[in >> 24];
    }
}
int main(void) {
    enum { kMax = 1216 };
    static uint32_t line[kMax / 4];
    static uint8_t lut[1024], want[kMax / 4 + 8], have[kMax / 4 + 8];
    srand(7);
    for (int round = 0; round < 60000; ++round) {
        if (round % 50 == 0) for (int i = 0; i < 1024; ++i) lut[i] = rand() >> 4;
        const int kind = round % 5, width = rand() % (kMax + 1), shift = rand() % 4;
        for (int i = 0; i < kMax / 4; ++i) {
            const uint32_t noise = (uint32_t)rand() << 16 ^ rand();
            if (kind == 0) line[i] = noise;                                        // a photo
            else if (kind == 1) line[i] = 0xffffffffu;                             // paper
            else if (kind == 2) line[i] = rand() % 12 ? 0xffffffffu : noise;       // text
            else if (kind == 3) line[i] = i && rand() % 6 ? line[i - 1] : noise;   // runs of anything
            else line[i] = i && rand() % 6 ? line[i - 1] : rand() % 2 ? 0 : 0xffffffffu;  // starts with zeros
        }
        memset(want, 0xa5, sizeof want); memset(have, 0xa5, sizeof have);
        plain(line, want + shift, lut, width);
        calc_epd_input_1ppB_1k_S3_VE_aligned(line, have + shift, lut, width);
        assert(memcmp(want, have, sizeof want) == 0);                              // nothing beside the line either
    }
    return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    source, binary = Path(tmp, "feed.c"), Path(tmp, "feed")
    source.write_text(feed_test)
    subprocess.run(["cc", "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                    str(source), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

render = (MAIN / "boards/common/display/epdiy/output_lcd/render_lcd.c").read_text()
perf = (MAIN / "infra/monoleaf_perf.h").read_text()
refresh = (MAIN / "ui/common/drawing/adapter/epdiy/epd_refresh.cc").read_text()
assert render.count("s_feed_waited_us[thread]+=(int)(esp_timer_get_time()-now);") == 2
assert refresh.index("Stat::EpdScan,") < refresh.index("Stat::EpdFeed, epd_lcd_take_feed_busy_us()")
stats = re.findall(r"^    (\w+),", perf[perf.index("enum class Stat"):perf.index("kCount\n")], re.M)
names = re.findall(r'"(\w+)"', perf[perf.index("kNames["):perf.index("};", perf.index("kNames["))])
slow = re.findall(r"\d+", perf[perf.index("{", perf.index("kSlowMs[")):perf.index("};", perf.index("kSlowMs["))])
assert len(stats) == len(names) == len(slow), "every counter has its name and its limit"
assert names[stats.index("EpdFeed")] == "feed" and names[stats.index("TapWake")] == "wake"

bar_test = r'''
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <vector>
struct lv_area_t { int x1, y1, x2, y2; };
enum lv_event_code_t { LV_EVENT_SCROLL, LV_EVENT_CHILD_CHANGED };
enum lv_scrollbar_mode_t { LV_SCROLLBAR_MODE_OFF, LV_SCROLLBAR_MODE_ACTIVE, LV_SCROLLBAR_MODE_AUTO };
struct lv_event_t; using lv_event_cb_t = void (*)(lv_event_t*);
struct lv_obj_t { lv_area_t at; bool scrollable = false; lv_scrollbar_mode_t mode = LV_SCROLLBAR_MODE_OFF; int below = 0;
    std::vector<lv_obj_t*> children; struct Listener { lv_event_cb_t cb; lv_event_code_t code; }; std::vector<Listener> listeners; };
struct lv_event_t { lv_obj_t *target, *current; };
struct lv_draw_rect_dsc_t { int bg_color, bg_opa, radius; };
enum { LV_OPA_COVER = 255, LV_RADIUS_CIRCLE = 999, LV_OBJ_FLAG_SCROLLABLE = 1 };
static uint32_t now = 1000; static std::vector<lv_area_t> dirty, drawn; static lv_obj_t *screen, *top, *sys;
uint32_t lv_tick_get() { return now; }
lv_obj_t* lv_event_get_current_target_obj(lv_event_t* e) { return e->current; }
lv_obj_t* lv_event_get_target_obj(lv_event_t* e) { return e->target; }
int* lv_event_get_layer(lv_event_t*) { return nullptr; }
bool lv_obj_is_visible(lv_obj_t*) { return true; }
bool lv_obj_has_flag(lv_obj_t* o, int) { return o->scrollable; }
lv_scrollbar_mode_t lv_obj_get_scrollbar_mode(lv_obj_t* o) { return o->mode; }
void lv_obj_set_scrollbar_mode(lv_obj_t* o, lv_scrollbar_mode_t m) { o->mode = m; dirty.push_back(o->at); }
int lv_obj_get_scroll_top(lv_obj_t*) { return 0; } int lv_obj_get_scroll_bottom(lv_obj_t* o) { return o->below; }
int lv_obj_get_scroll_left(lv_obj_t*) { return 0; } int lv_obj_get_scroll_right(lv_obj_t*) { return 0; }
uint32_t lv_obj_get_child_count(lv_obj_t* o) { return o->children.size(); }
lv_obj_t* lv_obj_get_child(lv_obj_t* o, uint32_t i) { return o->children[i]; }
void lv_obj_get_coords(lv_obj_t* o, lv_area_t* a) { *a = o->at; }
int lv_area_get_height(const lv_area_t* a) { return a->y2 - a->y1 + 1; }
void lv_draw_rect_dsc_init(lv_draw_rect_dsc_t*) {}
void lv_draw_rect(int*, lv_draw_rect_dsc_t*, const lv_area_t* a) { drawn.push_back(*a); }
void lv_obj_invalidate_area(lv_obj_t*, const lv_area_t* a) { dirty.push_back(*a); }
void lv_obj_add_event_cb(lv_obj_t* o, lv_event_cb_t cb, lv_event_code_t c, void*) { o->listeners.push_back({cb, c}); }
void lv_obj_remove_event_cb(lv_obj_t* o, lv_event_cb_t cb) {
    std::erase_if(o->listeners, [cb](auto& l) { return l.cb == cb; }); }
lv_obj_t* lv_screen_active() { return screen; } lv_obj_t* lv_layer_top() { return top; } lv_obj_t* lv_layer_sys() { return sys; }
int UiSx(int v) { return v; } int UiSy(int v) { return v; } int UiColorForeground() { return 0; }
struct ScreenScrollbarRangeStyle { int width, right_inset, minimum_length; };
void ScreenScrollbarShow(lv_obj_t*);
''' + re.sub(r"^#include.*$", "", (MAIN / "ui/common/widgets/screen_scrollbar.cc").read_text(), flags=re.M) + r'''
int main() {
    lv_obj_t page{{11, 146, 668, 1187}}, row{{20, 200, 600, 260}}, list{{0, 0, 400, 400}, true, LV_SCROLLBAR_MODE_ACTIVE, 90};
    lv_obj_t home{{0, 0, 683, 1215}}, empty{{0, 0, 683, 1215}};
    page.children = {&row}; home.children = {&page, &list}; screen = &home; top = sys = &empty;
    ScreenScrollbarAttach(&page); ScreenScrollbarAttach(&page);
    assert(page.listeners.size() == 2);
    for (const auto& area : dirty) assert(area.x2 == 668 && area.x1 > 640 && area.y1 == 146 && area.y2 == 1187);
    ScreenScrollbarPoll();
    assert(list.mode == LV_SCROLLBAR_MODE_AUTO);
    // The page is left alone, however long it is open: nothing is drawn to take the bar away.
    dirty.clear();
    for (int i = 0; i < 100; ++i) { now += 200; ScreenScrollbarPoll(); }
    assert(dirty.empty());
    // Rows that were added, or a scroll: the strip again. An event of a child is not one of the page.
    lv_event_t own{&page, &page}, child{&row, &page};
    page.listeners[0].cb(&own); assert(dirty.size() == 1 && dirty[0].x1 > 640);
    page.listeners[1].cb(&child); assert(dirty.size() == 1);
    // Every bar in use lies inside the strip, also after 20 s, and follows the position from the top to the bottom.
    const auto strip = dirty[0];
    for (const auto& style : {ScreenScrollbarRangeStyle{3, 4, 16}, {5, 1, 12}}) {
        int before = -1;
        for (int at = 0; at < 4; ++at) {
            drawn.clear(); ScreenScrollbarDrawRange(&own, at, 3, 1, style);
            assert(drawn.size() == 1);
            const auto bar = drawn[0];
            assert(bar.x1 >= strip.x1 && bar.x2 <= strip.x2 && bar.x2 - bar.x1 + 1 == style.width);
            assert(bar.y1 >= 150 && bar.y2 <= 1183 && bar.y1 > before); before = bar.y1;
        }
        assert(drawn[0].y2 == 1183);
    }
    drawn.clear(); ScreenScrollbarDrawRange(&own, 0, 0, 1, {3, 4, 16}); assert(drawn.empty());  // one page: no bar
    ScreenScrollbarShow(nullptr); ScreenScrollbarAttach(nullptr);
}
'''
with tempfile.TemporaryDirectory() as tmp:
    source, binary = Path(tmp, "bar.cc"), Path(tmp, "bar")
    source.write_text(bar_test)
    subprocess.run(["g++", "-std=c++20", "-O1", "-Wall", "-Werror", "-fsanitize=address,undefined", str(source), "-o",
                    str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
# Whoever draws a bar keeps to the strip that is drawn again.
styles = [style for path in MAIN.rglob("*.cc") for style in
          re.findall(r"\{UiSx\((\d+)\), (UiSx\(2\) \+ 2|1), UiSy", path.read_text())]
assert styles and all((int(width), inset) in ((3, "UiSx(2) + 2"), (5, "1")) for width, inset in styles)

home = (MAIN / "ui/home/home_minimal.cc").read_text()
fonts = home[home.index("static void InstallFontsOnce() {"):home.index("static void WarmLettersOnce() {")]
assert "TaskDomain::Storage" in fonts and "SdDataLearnBookSizes" not in fonts and "CompleteBookRecords" not in fonts
records = home[home.index("static void CompleteBookRecordsSoon(){"):home.index("static void CompleteBookRecordsLater(){")]
assert records.index("if(stop())return;") < records.index("SdDataLearnBookSizes();") < \
    records.index("SdDataCompleteBookRecords(stop);") < records.index("TaskDomain::Cleanup")
build = home[home.index("void HomeMinimal_Build("):]
assert build.index("s_covers_paused.store(false);") < build.index("CompleteBookRecordsLater();")

sys.path.insert(0, str(ROOT / "overlay/patches/lvgl_layout"))
import apply_patch  # noqa: E402
changed = apply_patch.patched("void f(void)\n{\n" + apply_patch.BEFORE + "}\n")
assert changed.index("lv_timer_get_paused(disp->refr_timer)) return;") < changed.index("lv_display_send_event(")
for other in ("", apply_patch.BEFORE * 2, changed):
    try:
        apply_patch.patched(other)
    except SystemExit:
        continue
    raise AssertionError("another lv_obj_pos.c was changed")
cmake = (MAIN / "CMakeLists.txt").read_text()
assert "patches/lvgl_layout/apply_patch.py" in cmake and "list(REMOVE_ITEM _layout_sources" in cmake
print("PASS 1.9.0: same panel bytes, scroll bars leave the panel alone, the Library's queue is free, layout change applies")
