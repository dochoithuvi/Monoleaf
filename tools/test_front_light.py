"""Front light: − and + beside the sliders of the quick panel, and the warmth row on the Front light page."""
from pathlib import Path
import re
import subprocess
import tempfile

MAIN = Path(__file__).resolve().parents[1] / "overlay/main"
panel = (MAIN / "ui/common/widgets/screen_frontlight.cc").read_text()
page = (MAIN / "ui/apps/settings/settings_frontlight_tab.cc").read_text()
light = (MAIN / "boards/common/display/frontlight.cc").read_text()


def function(text, head):
    start = text.index(head)
    return text[start:text.index("\n}\n", start) + 3]


# The rule the stand-in below follows: the ends of the warmth are one light alone, and Dual starts in the middle.
assert "cct_ = warmth_ == 0 ? FrontlightCct::kCool : warmth_ == 100 ? FrontlightCct::kWarm : FrontlightCct::kBoth;" in light

STUB = r'''
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
enum class FrontlightCct { kWarm, kCool, kBoth, kOff };
constexpr uint8_t kFrontlightDefaultBrightness = 40;
struct Frontlight {
    int brightness = 40, warm = 50, saves = 0; FrontlightCct mode = FrontlightCct::kBoth;
    static Frontlight& GetInstance() { static Frontlight f; return f; }
    bool initialized() { return true; }
    int target_brightness() { return brightness; } int warmth() { return warm; } FrontlightCct cct() { return mode; }
    void SetBrightness(uint8_t v, bool = false) { brightness = v; }
    void SetWarmth(uint8_t v) { warm = v; mode = v == 0 ? FrontlightCct::kCool : v == 100 ? FrontlightCct::kWarm : FrontlightCct::kBoth; }
    void SetCct(FrontlightCct c) { mode = c; if (c != FrontlightCct::kOff) warm = c == FrontlightCct::kCool ? 0 : c == FrontlightCct::kWarm ? 100 : 50; }
    bool SavePreferences() { ++saves; return true; }
};
struct lv_obj_t { int value = 0; bool hidden = false; };
struct lv_event_t { int code; lv_obj_t* target; void* data; };
enum { LV_EVENT_VALUE_CHANGED, LV_EVENT_PRESSED, LV_EVENT_LONG_PRESSED_REPEAT, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST, LV_ANIM_OFF, LV_OBJ_FLAG_HIDDEN };
int lv_event_get_code(lv_event_t* e) { return e->code; }
void* lv_event_get_target(lv_event_t* e) { return e->target; }
void* lv_event_get_user_data(lv_event_t* e) { return e->data; }
int lv_slider_get_value(lv_obj_t* o) { return o->value; }
void lv_slider_set_value(lv_obj_t* o, int v, int) { o->value = v; }
void lv_obj_set_flag(lv_obj_t* o, int, bool on) { o->hidden = on; }
template <class... A> void lv_label_set_text_fmt(lv_obj_t*, const char*, A...) {}
lv_obj_t brightness, warmth, section, label;
void* Data(int v) { return reinterpret_cast<void*>(static_cast<intptr_t>(v)); }
void Send(void (*cb)(lv_event_t*), int code, int data, lv_obj_t* target = nullptr) { lv_event_t e{code, target, Data(data)}; cb(&e); }
'''

PANEL = STUB + r'''
struct { lv_obj_t *brightness = &::brightness, *warmth = &::warmth; } s_ui;
bool s_light_dirty = false;
void RefreshLightSwitch() {}
''' + function(panel, "static void SaveLight() {") + function(panel, "static void ApplyLight(") + \
    function(panel, "static void LightChanged(") + function(panel, "static void LightStep(") + r'''
int main() {
    auto& f = Frontlight::GetInstance();
    Send(LightStep, LV_EVENT_PRESSED, 1); assert(f.brightness == 41 && brightness.value == 41 && f.warm == 50 && f.saves == 0);
    Send(LightStep, LV_EVENT_RELEASED, 1); assert(f.brightness == 41 && f.saves == 1);
    Send(LightStep, LV_EVENT_PRESSED, -1); Send(LightStep, LV_EVENT_LONG_PRESSED_REPEAT, -1); Send(LightStep, LV_EVENT_PRESS_LOST, -1);
    assert(f.brightness == 39 && f.saves == 2);  // held: one save, at the end
    Send(LightStep, LV_EVENT_PRESSED, 2); assert(f.warm == 51 && warmth.value == 51 && f.brightness == 39);
    for (int i = 0; i < 200; ++i) Send(LightStep, LV_EVENT_LONG_PRESSED_REPEAT, 2);
    assert(f.warm == 100 && f.mode == FrontlightCct::kWarm); Send(LightStep, LV_EVENT_RELEASED, 2);
    Send(LightStep, LV_EVENT_PRESSED, -2); assert(f.warm == 99 && f.mode == FrontlightCct::kBoth); Send(LightStep, LV_EVENT_RELEASED, -2);
    for (int i = 0; i < 200; ++i) Send(LightStep, LV_EVENT_LONG_PRESSED_REPEAT, -1);
    assert(f.brightness == 0); Send(LightStep, LV_EVENT_RELEASED, -1);
    const int saves = f.saves;
    Send(LightStep, LV_EVENT_PRESSED, -1); Send(LightStep, LV_EVENT_RELEASED, -1); assert(f.saves == saves);  // nothing changed
    f.brightness = 100; f.mode = FrontlightCct::kOff;
    Send(LightStep, LV_EVENT_PRESSED, 1); assert(f.brightness == 100 && f.mode == FrontlightCct::kBoth);  // off, at the end: + is on
    f.brightness = 0; Send(LightStep, LV_EVENT_PRESSED, 2); assert(f.brightness == 40 && brightness.value == 40);  // as the slider does
    brightness.value = 70; Send(LightChanged, LV_EVENT_VALUE_CHANGED, 0, &brightness); assert(f.brightness == 70);
    warmth.value = 20; Send(LightChanged, LV_EVENT_VALUE_CHANGED, 0, &warmth); assert(f.warm == 20 && f.brightness == 70);
    puts("PASS quick panel: steps, holding, both ends, one save");
}
'''

refresh = page[page.index("    if (s_ui.warmth_slider) {"):]
refresh = refresh[:refresh.index("\n    }\n") + 7]
PAGE = STUB + r'''
constexpr FrontlightCct kLightModes[] = {FrontlightCct::kCool, FrontlightCct::kWarm, FrontlightCct::kBoth, FrontlightCct::kOff};
struct { lv_obj_t *brightness_slider = &brightness, *warmth_slider = &warmth, *warmth_section = &section, *warmth_label = &label; bool warmth_in_use = false; } s_ui;
void RefreshOptions() { auto& light = Frontlight::GetInstance(); brightness.value = light.target_brightness();
''' + refresh + "}\n" + function(page, "static void OnLightOptionClicked(") + function(page, "static void ApplyWarmth(") + \
    function(page, "static void OnBrightnessChanged(") + function(page, "static void OnBrightnessStep(") + \
    function(page, "void SettingsFrontlightTab_Refresh(") + r'''
int main() {
    auto& f = Frontlight::GetInstance();
    for (int mode : {0, 1, 3}) { Send(OnLightOptionClicked, 0, mode); assert(section.hidden); }
    Send(OnLightOptionClicked, 0, 2); assert(!section.hidden && warmth.value == 50);
    Send(OnBrightnessStep, LV_EVENT_PRESSED, 2); assert(f.warm == 51 && f.brightness == 40);
    Send(OnBrightnessStep, LV_EVENT_PRESSED, 1); assert(f.warm == 51 && f.brightness == 41);
    for (int i = 0; i < 200; ++i) Send(OnBrightnessStep, LV_EVENT_LONG_PRESSED_REPEAT, -2);
    assert(f.warm == 0 && f.mode == FrontlightCct::kCool && !section.hidden);  // under the finger: it stays, the way back too
    const int saves = f.saves; Send(OnBrightnessStep, LV_EVENT_RELEASED, -2); assert(f.saves == saves + 1);
    Send(OnBrightnessStep, LV_EVENT_PRESSED, 2); assert(f.warm == 1 && f.mode == FrontlightCct::kBoth);
    warmth.value = 100; Send(OnBrightnessChanged, LV_EVENT_VALUE_CHANGED, 0, &warmth); assert(f.warm == 100 && !section.hidden);
    brightness.value = 30; Send(OnBrightnessChanged, LV_EVENT_VALUE_CHANGED, 0, &brightness); assert(f.brightness == 30 && f.warm == 100);
    SettingsFrontlightTab_Refresh(); assert(section.hidden);  // back from the quick panel with one light
    f.SetWarmth(64); SettingsFrontlightTab_Refresh(); assert(!section.hidden && warmth.value == 64);
    f.SetCct(FrontlightCct::kOff); SettingsFrontlightTab_Refresh(); assert(section.hidden);
    f.brightness = 0; f.SetWarmth(50); Send(OnBrightnessStep, LV_EVENT_PRESSED, -2); assert(f.brightness == 40);
    puts("PASS Front light page: the warmth row belongs to Dual, and does not go away while it is used");
}
'''

with tempfile.TemporaryDirectory() as tmp:
    for name, source in (("panel", PANEL), ("page", PAGE)):
        (Path(tmp) / f"{name}.cc").write_text(source)
        subprocess.run(["g++", "-std=c++20", "-Wall", "-Werror", "-fsanitize=address,undefined", f"{tmp}/{name}.cc",
                        "-o", f"{tmp}/{name}"], check=True)
        subprocess.run([f"{tmp}/{name}"], check=True)

# Places on the row: worked out from the lines of the source, for the panel in portrait and in landscape.
geometry = panel.split("const int content_w=width-2*margin;", 1)[1].split("for(int i=0;i<2;++i", 1)[0]
helpers = [re.search(rf"static int {name}\(.*", panel).group(0) for name in ("StepSlack", "KnobPad")]
show = panel.split("void ScreenFrontlightShow() {", 1)[1]
sizes = [re.search(rf"const int {name}=.*", show).group(0) for name in ("row_h", "width=LV_HOR_RES,status_h")][:1]
gap = re.search(r"const int gap=.*", show).group(0)
slack = re.search(r"lv_obj_set_ext_click_area\(slider,(.*)\);", panel).group(1)
GEOMETRY = "#include <algorithm>\n#include <cassert>\n#include <cstdio>\n" + \
    "int UiSx(int n){return (n*680+240)/480;} int UiSy(int n){return (n*1212+400)/800;}\n" + "\n".join(helpers) + \
    "\nint main(){for(int width:{684,1216}){" + gap + "\n" + sizes[0] + "\nconst int content_w=width-2*margin;" + geometry + r'''
    const int slider_end=slider_x+slider_w, knob=track_h/2+KnobPad(track_h), touch=''' + slack + r''', hit=StepSlack();
    assert(step_x>=icon_w && step_x+step_w+4<=slider_x-knob && slider_end+knob+4<=plus_x && plus_x+step_w+value_w<=content_w);
    assert(step_x+step_w+hit<=slider_x-touch && slider_end+touch<=plus_x-hit);  // a finger on a button never moves the slider
    assert(step_w>=44 && step_w<=row_h && slider_w>=width/3);
    printf("PASS places at %d: slider %d of %d, buttons %d\n",width,slider_w,content_w,step_w);}}
'''
with tempfile.TemporaryDirectory() as tmp:
    (Path(tmp) / "g.cc").write_text(GEOMETRY)
    subprocess.run(["g++", "-std=c++20", f"{tmp}/g.cc", "-o", f"{tmp}/g"], check=True)
    subprocess.run([f"{tmp}/g"], check=True)
assert "StepButton(row,step_x,step_w,i?-2:-1,row_h);" in panel and "StepButton(row,plus_x,step_w,i?2:1,row_h);" in panel
