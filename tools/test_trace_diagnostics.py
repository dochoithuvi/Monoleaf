"""Monoleaf 1.5.8 trace (Patch 1) and VCOM diagnostics (Patch 3): log only, no change in behaviour."""
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"


def read(path):
    return (ROOT / path).read_text()


# Patch 1: every timing point is wired.
perf = read("infra/monoleaf_perf.h")
dispatch = read("ui/common/runtime/lvgl/ui_dispatch.cc")
assert '#include "infra/monoleaf_perf.h"' in dispatch
assert "auto* const apply = completion->apply;" in dispatch, "apply() may free the completion"
assert "mlperf::Record(mlperf::Stat::UiCompletionRun, run_us);" in dispatch
assert "mlperf::Record(mlperf::Stat::UiCallbackWait, started - message.queued_us);" in dispatch
assert "mlperf::Record(mlperf::Stat::UiCallbackRun, finished - started);" in dispatch

adapter = read("ui/common/drawing/adapter/epdiy/lv_adapter_epdiy.cc")
for line in ("mlperf::Record(mlperf::Stat::UiLockWait,", "mlperf::Record(mlperf::Stat::UiRound, round_us);",
             "mlperf::Record(mlperf::Stat::UiTimers, dt);", "if (mlperf::ReportDue() && EpdTryBeginUiRender()) {",
             "mlperf::ReportIfDue(Display::IsPanelBusy());"):
    assert line in adapter, line
# The summary is printed outside the display lock.
tick = adapter[adapter.index("void LvAdapterEpdiy::Tick()"):adapter.index("void LvAdapterEpdiy::SetSystemReady()")]
assert tick.index("Unlock();") < tick.index("mlperf::ReportIfDue(")
# 1.5.8 test build: the report ran during a scan and caused "line buffer underrun" (double flash). Never again:
assert "now - start < kWindowUs || panel_busy" in perf
assert "heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM)" not in perf, "no PSRAM heap walk"

refresh = read("ui/common/drawing/adapter/epdiy/epd_refresh.cc")
draw = refresh[refresh.index("static EpdDrawError Draw("):refresh.index("static EpdDrawError FullRefreshBeforeFrame(")]
order = ["const int64_t guard_begin", "EpdRefreshPanelRenderGuard render_guard;", "Stat::EpdGuardWait",
         "Stat::EpdPowerUp", "const int64_t scan_begin", "Stat::EpdScan", "Stat::EpdPowerDown", "Stat::EpdTotal"]
positions = [draw.index(item) for item in order]
assert positions == sorted(positions), "Draw timing points out of order"
# Timing does not change what the panel does.
assert "epd_poweron();\n        panel_powered = true;" in draw
assert "if (!keep_power || result != EPD_DRAW_SUCCESS) {" in draw

nav = read("ui/apps/book/book_nav.cc")
for line in ("Stat::PageQueue, ready->queue_us", "Stat::PageWork, ready->navigation_us + ready->raster_us",
             "Stat::PageTotal, now - ready->started_us"):
    assert line in nav, line

application = read("sysmgmt/application.cc")
assert "esp_app_get_elf_sha256(elf, sizeof(elf));" in application

# Patch 3: VCOM diagnostics log, but never apply or write a value.
storage = read("boards/common/display/panel_calibration_storage.cc")
assert 'ESP_LOGW("PanelVcomDiag", "timeout cmd=%s' in storage
assert "CopyCommandName(command_name, sizeof(command_name), command);" in storage
assert "CopyCommandName(s_last_other, sizeof(s_last_other), s_line);" in storage, "long lines: command name only"
vcom = read("business/diagnostics/panel_vcom.cc")
worker = vcom[vcom.index("static void Worker("):vcom.index("void PanelVcomInit(")]
assert worker.count("Execute(boot)") == 1 and "PanelCalibrationStorage" not in worker, "one boot read, no second one"
assert "usb_serial_jtag_is_connected();" in worker and "host ? 0 : pdMS_TO_TICKS(1000)" in worker, "no serial polling without a computer"

# The counters themselves, compiled and run on the host.
STUBS = {
    "esp_heap_caps.h": "#pragma once\n#include <cstddef>\n#define MALLOC_CAP_DMA 1\n#define MALLOC_CAP_INTERNAL 2\n"
                       "#define MALLOC_CAP_8BIT 4\n#define MALLOC_CAP_SPIRAM 8\n"
                       "inline size_t heap_caps_get_free_size(int){return 0;}\n"
                       "inline size_t heap_caps_get_minimum_free_size(int){return 0;}\n"
                       "inline size_t heap_caps_get_largest_free_block(int){return 0;}\n",
    "esp_log.h": "#pragma once\n#include <cstdio>\n#define ESP_LOGI(tag, fmt, ...) std::printf(\"I %s: \" fmt \"\\n\", tag, ##__VA_ARGS__)\n",
    "esp_timer.h": "#pragma once\n#include <cstdint>\ninline int64_t g_now_us = 1;\ninline int64_t esp_timer_get_time(){return g_now_us;}\n",
}
PROGRAM = r'''
#include "monoleaf_perf.h"
#include <cassert>
#include <cstring>
int main() {
    using mlperf::Stat;
    mlperf::Record(Stat::PageQueue, 562000);
    mlperf::Record(Stat::PageQueue, 8000);
    mlperf::Record(Stat::PageQueue, -5);          // ignored
    mlperf::Record(Stat::EpdScan, 1200400);       // slow (> 1000 ms)
    char out[160];
    uint32_t slow = 0;
    assert(mlperf::FormatGroup(out, sizeof(out), Stat::PageQueue, Stat::PageTotal, &slow));
    assert(std::strcmp(out, "queue=2/285/562/1") == 0);
    assert(slow == 1);
    assert(!mlperf::FormatGroup(out, sizeof(out), Stat::PageQueue, Stat::PageTotal));  // window was reset
    assert(mlperf::FormatGroup(out, sizeof(out), Stat::EpdGuardWait, Stat::EpdTotal));
    assert(std::strcmp(out, "scan=1/1200/1200/1") == 0);
    // The first call opens the window; nothing is printed before 5 minutes have passed.
    mlperf::ReportIfDue(false);
    mlperf::Record(Stat::PageTotal, 300000);
    // 1.7.8: the slowest page of the window, whichever came first.
    mlperf::RecordPage({g_now_us, 200000, 1000, 2000, 3000, 0, 0, 0, 0, "none"});
    mlperf::RecordPage({g_now_us, 3559000, 3100000, 250000, 209000, 12000, 2, 3, 4, "layout"});
    mlperf::RecordPage({g_now_us, 300000, 1000, 2000, 3000, 0, 0, 0, 0, "none"});
    g_now_us += 100'000'000;
    mlperf::ReportIfDue(false);
    g_now_us += 205'000'000;
    mlperf::ReportIfDue(true);   // due, but the panel is scanning: nothing is printed
    mlperf::ReportIfDue(false);
    assert(mlperf::g_slowest_page.total_us == 0);  // and the next window begins anew
    return 0;
}
'''

with tempfile.TemporaryDirectory() as work:
    work = Path(work)
    for name, text in STUBS.items():
        (work / name).write_text(text)
    (work / "monoleaf_perf.h").write_text(perf)
    (work / "main.cc").write_text(PROGRAM)
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(work), str(work / "main.cc"),
                    "-o", str(work / "perf")], check=True)
    output = subprocess.run([str(work / "perf")], check=True, capture_output=True, text=True).stdout
    lines = output.splitlines()
    assert len(lines) == 4, output  # window line, page lines, mem line; printed once, after 5 minutes
    assert "window=305s" in lines[0], output
    assert lines[1].endswith("page total=1/300/300/0"), output
    assert lines[2].endswith("slowest page total=3559ms kind=2 queue=3100 navigation=250 raster=209 fonts=4/12 wait=layout "
                             "stage=3 ago=305s"), output
print("trace diagnostics ok")

# Patch 2: at book open, the first page job starts in AsyncOpenDone and the cover prewarm waits for that page.
worker = read("ui/apps/book/reader/book_open_worker.cc")
done = worker[worker.index("static void AsyncOpenDone(void* user_data) {"):worker.index("void BookRunPostOpenWork() {")]
assert done.index("RenderReaderPage();") < done.index("PollReaderPageWork();") < done.index("ShowReadSettingsSheet(false);")
assert "s_post_open.pending = true;" in done
assert "s_post_open.fallback = lv_timer_create(OnPostOpenTimer, 3000, nullptr);" in done
assert "MonoleafKosyncOnBookOpened();" in done, "KOReader sync keeps its place (its revision guard)"
assert "MonoleafKosyncAskForPosition" not in done, "asking the server took part of the first page's time"
# The timer comes first after 3 s, page or not. A published page is only waited for until it is drawn.
look = worker[worker.index("static void OnPostOpenTimer(lv_timer_t*) {"):worker.index("static UiModal s_window_modal;")]
assert "s_reader_paint.seq.load() != s_reader_paint.done.load() || TextPictureUnderWay()" in look
assert "if (!Book_State().reader.standby_paused && !(s_post_open.published && drawing)) {\n        RunPostOpenWork();" in look
published = worker[worker.index("void BookRunPostOpenWork() {"):worker.index("static void RunPostOpenWork() {")]
assert "if (!s_post_open.pending || s_post_open.published) {\n        return;" in published, "once for each book"
assert "lv_timer_set_period(s_post_open.fallback, kPostOpenLookMs);" in published
post = worker[worker.index("static void RunPostOpenWork() {"):worker.index("static void ApplyOpenCompletion(")]
assert post.index("lv_timer_delete(s_post_open.fallback);") < post.index("s_post_open.token != st.reader.open_token.load()")
assert "s_post_open.token != st.reader.open_token.load() || !st.reader.session" in post, "a stale open never prewarms"
assert post.index("HomeMinimal_PrewarmCover(s_post_open.path, s_post_open.title, s_post_open.author);") < post.index(
    "MonoleafKosyncAskForPosition();")
publish = nav[nav.index("static void PublishReaderPage("):nav.index("void PollReaderPageWork() {")]
assert "BookRunPostOpenWork();" in publish
print("open first page ok")
