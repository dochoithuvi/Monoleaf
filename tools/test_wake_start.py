"""Waking and starting: the power key wakes on the way down and still switches off after 3 s, the light comes on before
the page, nothing waits for a USB computer, and Back returns to where a page was opened. Host check only."""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
read = lambda name: (ROOT / name).read_text()
standby = read("sysmgmt/power/policy/power_policy_standby_lp.cc")
light = read("boards/common/display/frontlight.cc")
light_h = read("boards/common/display/frontlight.h")
settings = read("ui/apps/settings/settings_screen.cc")

# Order after a wake: rails, light, the kept page, card, page, and only then the rest of a long press.
end = standby[standby.index("while (!shutting_down && power_hw_standby_rails_restore()"):]
order = ["power_hw_standby_rails_restore()", "ResumeAfterForceLow();", "UiShowCoveredPage(", "power_hw_sd_restore();", "FinishWake()", "FinishPowerHold();"]
assert [end.index(x) for x in order] == sorted(end.index(x) for x in order)
assert end.index("if (wake_exit && !shutting_down) {") < end.index("ResumeAfterForceLow();"), "no light on the way to off"
usb = read("boards/common/power/topology/eink4_plus_power_hw.cc")
usb = usb[usb.index("static void ReviveUsjAfterSdRestore(void) {"):]
usb = usb[:usb.index("\n}\n")]
assert "vTaskDelay" not in usb and "while" not in usb and "phy_enable_pad(true)" in usb

# Starting: the page that says the book is opening is drawn (when the leaf is not there already) before updates stop; no camera is looked for.
display = read("ui/common/drawing/adapter/epdiy/lv_adapter_epdiy.cc")
init = display[display.index("lv_screen_load(startup);"):display.index('"LVGL home ready"')]
assert init.index("RefreshDisplayNow(s_disp, true)") < init.index("FreezeFlush(true);")
startup = read("ui/application_ui.cc")
assert "pending = BookScreen::CreateBootResume;\n        return CreateOpeningPage();" in startup
app = read("sysmgmt/application.cc")
assert "#if !METALIO_MINIMAL_UI" in app[:app.index("board.GetCamera();")].rsplit("#endif", 1)[-1]

# Back from Import and from the functions of a key goes to the page they were opened from.
landing = read("ui/home/monoleaf_ui.cc")
landing = landing[landing.index("static lv_obj_t* CreateTransferLanding() {"):]
back = landing[landing.index('MlPillButton(col,"‹"'):].split("\n", 1)[0]
assert "ScreenNavigateBack();" in back and "MlOpenTab" not in back
assert "return CreateOnCategory<kButtonsPage>();" in settings.split("SettingsScreen::CreateKeys() {", 1)[1].split("\n}", 1)[0]
category = settings[settings.index("static void ShowAtelierCategory(int cat){"):settings.index("static void ShowHome(){")]
assert "VkKey_SetScreenFactory(kScreenId,kCategoryFactories[cat]);" in category
table = settings[settings.index("kCategoryFactories[]={"):].split("}", 1)[0].split("{", 1)[1].replace("\n", "").replace(" ", "").split(",")
pages = re.search(r"enum AtelierPage:int\{(.*?)\};", settings)[1].split(",")
assert table == ["SettingsScreen::Create" if name in ("kSyncPage", "kImportPage") else f"CreateOnCategory<{name}>"
                 for name in pages[:pages.index("kUpdatePage")]]  # those two open a screen of their own from the first page
for path in ROOT.rglob("*"):
    if path.suffix in (".cc", ".h"):
        text = path.read_text()
        assert "Wi-Fi & Bluetooth" not in text and "Settings › Wi-Fi" not in text and "Settings > Wi-Fi" not in text, path


def body(text, start, stop):
    a = text.index(start)
    return text[a:text.index(stop, a)]


test = r'''
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <mutex>
#define ESP_LOGI(...) ((void)0)
#define pdMS_TO_TICKS(x) (x)
static int64_t now_us = 1000000;
static int64_t esp_timer_get_time() { return now_us; }
static void vTaskDelay(int ms) { now_us += ms * 1000; }
enum class BindingKey { Power, Boot };
enum class BindingAction { None, Wake, Shutdown };
enum InputKey { InputKeyPower, InputKeyBoot, InputKeyCount };
static constexpr int kPowerLongPressMs = 3000, kBootLongPressMs = 1000;
static BindingAction power_short = BindingAction::Wake, power_long = BindingAction::Shutdown;
static BindingAction KeyBindingsStandbyAction(BindingKey k, bool l) {
    return k == BindingKey::Power ? (l ? power_long : power_short) : BindingAction::None;
}
static bool KeyBindingsNeedsWake(BindingKey k) { return k == BindingKey::Power; }
static int64_t down_from = 0, down_to = 0;  // the finger
static int64_t bad_read = 0;                // one read of the key port that fails
static bool InputKeyIsDown(InputKey k) {
    if (bad_read && now_us >= bad_read) { bad_read = 0; return false; }
    return k == InputKeyPower && now_us >= down_from && now_us < down_to;
}
static bool taken = false;
static bool InputTakeStandbyPress(InputKey k, int64_t* held) {
    if (k != InputKeyPower || now_us < down_from || taken) return false;
    taken = true; *held = std::min(now_us, down_to) - down_from; return true;
}
static uint32_t power_hw_take_key_wake_latch() { return 0; }
static bool active = true;
static int64_t page_at = 0, woke_at = 0, off_at = 0;
struct StandbyPresentation {
    static bool HasWakeRequest() { return false; }
    static bool IsActive() { return active && !(page_at && now_us >= page_at); }
};
static void PowerPolicyRequestDismissStandbyOverlay() { woke_at = now_us; }
struct PowerPolicy {
    static PowerPolicy& GetInstance() { static PowerPolicy p; return p; }
    void RequestPowerOff() { assert(!off_at); off_at = now_us; }
};
static uint32_t s_standby_consumed = 0;
static int64_t s_power_hold_us = 0;
static bool DispatchStandbyBinding(BindingKey key, bool long_press) {
    const auto action = KeyBindingsStandbyAction(key, long_press);
    if (action == BindingAction::Wake) PowerPolicyRequestDismissStandbyOverlay();
    if (action == BindingAction::Shutdown) PowerPolicy::GetInstance().RequestPowerOff();
    return action != BindingAction::None;
}
POLL
HOLD
// One standby: the finger goes down after 500 ms, the device is polled every 50 ms, the page is there 1300 ms after the wake.
static void Session(int held_ms, int poll_late_ms = 0, bool fails = false) {
    s_standby_consumed = 0; s_power_hold_us = 0; taken = false; active = true;
    page_at = woke_at = off_at = 0;
    down_from = now_us + 500000; down_to = down_from + held_ms * 1000LL;
    now_us += poll_late_ms * 1000LL;
    while (!PollStandbyPhysicalKeys()) vTaskDelay(50);
    bad_read = fails ? now_us + 700000 : 0;
    if (off_at) return;
    page_at = now_us + 1300000;
    vTaskDelay(400);  // rails and card
    FinishPowerHold();
}
static int Woke() { return woke_at ? int((woke_at - down_from) / 1000) : -1; }
static int Off() { return off_at ? int((off_at - down_from) / 1000) : -1; }

struct gpio { };
enum class FrontlightCct { kBoth, kOff };
struct Frontlight {
    std::recursive_mutex mutex_;
    bool initialized_ = true, forced_low_ = false;
    uint8_t before_low_ = 0, brightness_ = 30, target_brightness_ = 30;
    int step_ = 0; void* transition_timer_ = nullptr;
    int out = 30, writes = 0;
    void ApplyOutput(uint8_t v) { out = v; ++writes; }
    void ForceAllLow();
    void ResumeAfterForceLow();
};
static void esp_timer_stop(void*) {}
LIGHT

int main() {
    // A tap, a slow press and a press that began while the device was busy: awake while the key is still down.
    for (int held : {80, 600, 2000}) { Session(held); assert(Woke() >= 0 && Woke() <= 50 && Off() < 0); }
    Session(900, 1100); assert(Woke() >= 600 && Woke() < 700 && Off() < 0);
    // Held on: off, 3 s after the key went down and not 3 s after the wake. A failed read in between is not a release.
    Session(5000); assert(Woke() <= 50 && Off() >= 3000 && Off() <= 3040);
    Session(5000, 0, true); assert(Off() >= 3000 && Off() <= 3060);
    Session(2990); assert(Off() < 0);
    // Released before anything looked: as before, by how long it was held.
    Session(100, 900); assert(Woke() >= 0 && Off() < 0);
    // A long press that is not bound to "off" only wakes.
    power_long = BindingAction::None; Session(5000); assert(Woke() <= 50 && Off() < 0); power_long = BindingAction::Shutdown;
    // A power key that does not wake with a short press is timed as before.
    power_short = BindingAction::None; Session(5000); assert(Woke() < 0 && Off() >= 3000); power_short = BindingAction::Wake;

    Frontlight l;
    l.ForceAllLow(); l.ForceAllLow();  // rails and presentation both do this
    assert(l.out == 0);
    l.ResumeAfterForceLow(); assert(l.out == 30 && l.target_brightness_ == 30);
    const int writes = l.writes; l.ResumeAfterForceLow(); assert(l.writes == writes);  // only after a forced low
    l.brightness_ = l.target_brightness_ = 0; l.ForceAllLow(); l.ResumeAfterForceLow(); assert(l.out == 0);  // it was dark
    std::puts("PASS wake: on key down, off after 3 s, light first, no USB wait; Back returns to its page");
}
'''
test = test.replace("\nPOLL\n", "\n" + body(standby, "static bool PollStandbyPhysicalKeys() {", "// Monoleaf: the press that woke") + "\n")
test = test.replace("\nHOLD\n", "\n" + body(standby, "static void FinishPowerHold() {", "static bool DelayMsWithStandbyKeyPoll(") + "\n")
test = test.replace("\nLIGHT\n", "\n" + body(light, "void Frontlight::ForceAllLow() {", "void Frontlight::OnTransitionTimer() {") + "\n")
assert light.count("forced_low_ = false;") == 3, "every other way to set the light ends the forced low"
assert "bool forced_low_ = false;" in light_h
with tempfile.TemporaryDirectory() as tmp:
    (Path(tmp) / "t.cc").write_text(test)
    subprocess.run(["g++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-g", "-fsanitize=address,undefined",
                    "-fno-sanitize-recover=all", f"{tmp}/t.cc", "-o", f"{tmp}/t"], check=True)
    subprocess.run([f"{tmp}/t"], check=True)
