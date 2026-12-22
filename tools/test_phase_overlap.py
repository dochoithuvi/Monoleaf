"""Monoleaf 1.6.0 faster page turns: the panel loop prepares phase k+1 while phase k
is scanned, skips leading phases that drive no pixel, and keeps a 12 ms floor per
phase. Static checks of the overlay copy of render_lcd.c; the threaded behaviour is
covered by tools/epd_phase_sim (run in the firmware build job)."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
src = (ROOT / "overlay/main/boards/common/display/epdiy/output_lcd/render_lcd.c").read_text()

# Panel timing stays as it was: 85 Hz target, 63-line prefill, no driver changes.
assert "#define EPD_PHASE_HZ 85" in src and "static const int s_prefill_lines = 63;" in src
assert "#define EPD_MIN_PHASE_US 12000" in src
assert "pace_phase(previous_phase_start+s_phase_floor_us)" in src, "phases never start closer than the floor"
assert not (ROOT / "overlay/main/boards/common/display/epdiy/output_lcd/lcd_driver.c").exists()
assert not list((ROOT / "overlay/main/boards/common/display/epdiy").glob("panel/*")), "no VCOM or voltage changes"

loop = src[src.index("void lcd_do_update(RenderContext_t* ctx) {"):src.index("push_pixels_isr")]
# Only leading all-hold phases are skipped; the last phase always runs.
assert "while (first<ctx->cycle_frames-1 && frame_drives_nothing(ctx,first))" in loop
assert loop.count("frame_drives_nothing(") == 1
assert "for (int k=first;k<ctx->cycle_frames;++k)" in loop
# Phase k+1 is built only after phase k started, when phase k-1 is fully scanned.
start = loop.index("if (!start_scan(ctx)) goto failed;")
overlap = loop.index("if (s_overlap && k+1<ctx->cycle_frames) {")
done = loop.index("if (xSemaphoreTake(ctx->frame_done,pdMS_TO_TICKS(2000))!=pdTRUE)")
assert start < overlap < done
assert loop.index("if (!s_overlap && k+1<ctx->cycle_frames) {") > done, "one-slot fallback builds after the scan"
# Underrun recovery is unchanged: cancel, wait for both feeders, reset the queues.
failed = loop[loop.index("failed:"):loop.index("finished:")]
assert "cancel_scan(ctx);" in failed and "wait_feeders(ctx,&active)" in failed and "lq_reset" in failed
assert 'ESP_LOGD("EpdTiming","turn phases=%d skipped=%d' in loop, "release builds keep the timing line at debug level"

feeder = src[src.index("lcd_calculate_frame(RenderContext_t* ctx, int thread_id) {"):]
assert "if (!wait_frame_slot(ctx, line_frame, thread_id)) return;" in feeder
# The owner table is written only once the slot is published.
assert feeder.index("wait_frame_slot(") < feeder.index("owners[l]=(uint8_t)thread_id;")
assert "int thread = s_scan_threads[ctx->lines_consumed];" in src
print("PASS phase overlap: next phase prepared during the scan, leading holds skipped, 12 ms floor")
