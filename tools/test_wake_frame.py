"""Waking up: the panel gets the page that standby covered before the card is mounted, once, and the page drawn after that is
not refreshed as a whole a second time. Runs the real mailbox code of epd_refresh.cc; no speed of the panel is claimed."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
read = lambda name: (ROOT / name).read_text()
epd = read("ui/common/drawing/adapter/epdiy/epd_refresh.cc")
display = read("ui/common/drawing/adapter/epdiy/lv_adapter_epdiy.cc")
standby = read("sysmgmt/power/policy/power_policy_standby_lp.cc")
nav = read("ui/apps/book/book_nav.cc")
keys = read("ui/apps/book/book_vk.cc")


def part(text, start, stop):
    a = text.index(start)
    return text[a:text.index(stop, a)]


# Only on the way back to the page, never on the way to off, and never in place of the "off" picture.
end = standby[standby.index("while (!shutting_down && power_hw_standby_rails_restore()"):]
assert end.index("if (wake_exit && !shutting_down) {") < end.index("UiShowCoveredPage(wake_key_us);") < end.index("power_hw_sd_restore();")
assert standby.count("UiShowCoveredPage(") == 1
overlay = part(display, "void LvAdapterEpdiy::PrepareWallpaperOverlay() {", "\n}\n")
assert overlay.index("if (!powering_off_) {\n        KeepWakeFrame();") < overlay.index("WallpaperFrame_HasBase()")
keep = part(display, "static void KeepWakeFrame() {", "\n}\n")
assert keep.index("s_defer_standby_commit.exchange(true)") < keep.index("RefreshDisplayNow(s_disp);") < \
    keep.index("s_defer_standby_commit.store(deferred)") < keep.index("EpdKeepWakeFrame();")
wake = part(display, "void LvAdapterEpdiy::WakeEpdFromStandby() {", "\n}\n")
assert wake.index("EpdDropWakeFrame();") < wake.index("if (!EpdWakeFrameShown()) {\n        EpdRequestScreenChange(true);")
# What standby closes is not in the kept page; a page on its side is not cleaned twice.
hook = nav[nav.index("if (event == UiPagePowerEvent::PrepareOverlay) {"):]
assert hook.index("CloseBookmarkMessage();") < hook.index("CloseDictionaryCard();") < hook.index("PauseApplications")
assert "if (DisplayUiSetOrient(ReaderDisplayOrient()) && !EpdWakeFrameShown()) {" in keys
# The buffer is there from the start, in place of the one of an effect that nobody can choose.
assert "effect_source_fb" not in epd and "ripple_columns" not in epd
assert "wake_fb = static_cast<uint8_t*>(heap_caps_aligned_alloc(16, fb_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));" in epd

code = (part(epd, "enum class WakeFrame : uint8_t", "static SemaphoreHandle_t mailbox;")
        + part(epd, "uint32_t EpdSubmit(", "bool EpdWait(uint32_t sequence")
        + part(epd, "void EpdRequestScreenChange(bool full_gc) {", "void EpdRequestBlackEqualization()"))
test = r'''
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#define portMAX_DELAY 0
#define ESP_LOGI(...) ((void)0)
static int64_t now_us = 1000000;
static int64_t esp_timer_get_time() { return now_us; }
static int locked = 0, notified = 0, worker_task = 0;
static int mailbox;
static void xSemaphoreTake(int, int) { assert(++locked == 1); }
static void xSemaphoreGive(int) { assert(--locked == 0); }
static int* worker = &worker_task;
static void xTaskNotifyGive(int*) { assert(!locked); ++notified; }
static uint8_t render_store[4], pending_store[4], wake_store[4];
static uint8_t *render_fb = render_store, *pending_fb = pending_store;
static size_t fb_bytes = 4;
static uint32_t submitted = 0, coalesced = 0;
static std::atomic<uint32_t> completed{0};
static bool pending_full, pending_stream, pending_light, pending_reader_aa, pending_details, pending_scroll, pending_scroll_settle;
static int pending_turn, pending_orient, orient = 0;
static bool aa = false;
static std::atomic<int> next_turn{0};
static constexpr unsigned kScreenChange = 1, kFullGc = 2;
static std::atomic<unsigned> next_screen_change{0};
static unsigned pending_screen_change = 0;
static int64_t pending_at = 0;
static std::atomic<bool> ui_scrolling{false}, next_scroll_settle{false}, content_change{false}, navigation_pending{false};
static int DisplayUiGetOrient() { return orient; }
static bool EpdReaderAaEnabled() { return aa; }
namespace mlperf { inline std::atomic<int64_t> g_wake_us{0}; }
namespace frame_hold { static bool TakeWhole() { return false; } }
uint32_t EpdSubmit(bool full, bool stream = false, bool restore_light = false, bool details = false);
void EpdRequestScreenChange(bool full_gc);
''' + code + r'''
static void Draw(uint8_t value) { std::memset(render_fb, value, fb_bytes); }
// What the panel task does with a frame. Returns its first byte.
static int Panel() {
    assert(submitted != completed);
    completed = submitted;
    pending_screen_change = 0; pending_full = pending_light = false; pending_turn = 0; pending_wake_us = 0;
    return pending_fb[0];
}
static void Wallpaper() {  // the loading notice and the wallpaper are submitted after the page was kept
    Draw(9); EpdSubmit(false); assert(Panel() == 9);
    EpdRequestScreenChange(true); Draw(8); EpdSubmit(false); assert(Panel() == 8);
}
int main() {
    // Without the buffer nothing is kept, and waking up goes on as before.
    Draw(1); EpdKeepWakeFrame(); assert(!EpdShowWakeFrame(now_us) && !EpdWakeFrameShown());
    wake_fb = wake_store;
    // Nothing kept yet.
    assert(!EpdShowWakeFrame(now_us));
    // A page on its side with smooth letters, covered, and shown again with one cleaning refresh and without the 60 ms.
    orient = 1; aa = true; Draw(1); EpdSubmit(false); assert(Panel() == 1);
    EpdKeepWakeFrame();
    orient = 0; aa = false; Wallpaper();
    std::memset(render_fb, 0xFF, fb_bytes);  // whatever is drawn meanwhile does not matter
    pending_details = pending_stream = true; navigation_pending = true; next_turn = 0;
    const auto before = submitted;
    const int told = notified;
    assert(EpdShowWakeFrame(777) && EpdWakeFrameShown() && notified == told + 1);
    assert(submitted == before + 1 && pending_fb[0] == 1 && pending_orient == 1 && pending_reader_aa);
    assert(pending_screen_change == (kScreenChange | kFullGc) && next_screen_change == 0 && pending_at == 0);
    assert(!pending_details && !pending_stream && !pending_turn && !navigation_pending && pending_wake_us == 777);
    assert(!EpdShowWakeFrame(778));  // once
    // The rest of standby's end finds it shown and asks for no second cleaning; the next frame is an ordinary one.
    EpdDropWakeFrame(); assert(EpdWakeFrameShown());
    assert(Panel() == 1);
    mlperf::g_wake_us = 777;
    Draw(1); EpdSubmit(false, false, true, false);
    assert(!EpdWakeFrameShown() && pending_screen_change == 0 && pending_wake_us == 0 && pending_light);
    assert(Panel() == 1);
    // Standby ends another way (it was cancelled, or switching off failed): the kept page is dropped, and the time from the
    // key goes with the page that is drawn.
    EpdKeepWakeFrame(); Wallpaper(); EpdDropWakeFrame();
    assert(!EpdWakeFrameShown() && !EpdShowWakeFrame(1));
    EpdRequestScreenChange(true); mlperf::g_wake_us = 555;
    Draw(3); EpdSubmit(false, false, true, false);
    assert(pending_screen_change == (kScreenChange | kFullGc) && pending_wake_us == 555 && Panel() == 3);
    // The wallpaper comes late, after the wake key: it takes the place of the page, and the page is drawn anew.
    Draw(4); EpdKeepWakeFrame(); assert(EpdShowWakeFrame(2));
    EpdRequestScreenChange(true); Draw(8); EpdSubmit(false);
    assert(!EpdWakeFrameShown() && Panel() == 8);
    std::puts("PASS wake frame: the covered page comes back once, cleaned once, and not on other ways out of standby");
}
'''
with tempfile.TemporaryDirectory(prefix="monoleaf-wake-frame-") as tmp:
    source = Path(tmp) / "test.cc"
    source.write_text(test)
    binary = Path(tmp) / "test"
    subprocess.run(["c++", "-std=gnu++20", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-O1", "-g",
                    "-fsanitize=address,undefined", str(source), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
