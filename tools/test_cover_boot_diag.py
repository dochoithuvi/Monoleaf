"""Cover after power-on (test build): the runtime log keeps its write position across the
card remount at each standby wake, and Home logs every cover request decision."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
writer = (ROOT / "boards/common/storage/sd_log_writer.cc").read_text()
mounted = writer[writer.index("void SdLogWriter_OnSdMounted()"):writer.index("void SdLogWriter_OnSdUnmounting()")]
assert "if (!s_position_known || !have) {" in mounted and "s_position_known = true;" in mounted
assert "static constexpr size_t kMaxFile = 256 * 1024;" in writer  # file size unchanged

home = (ROOT / "ui/home/home_minimal.cc").read_text()
for line in ('"hero request skipped reason=known_missing', '"hero request skipped reason=pending',
             '"hero request gen=%u', '"hero task gen=%u dropped', '"hero result gen=%u dropped',
             'card=%lldms decode=%lldms', '"hero apply gen=%u card remounted', '"hero shown"'):
    assert line in home, line
print("PASS cover boot diagnostics: log survives standby remounts, cover decisions logged")

# 1.6.1 fix: a finished request (even one whose result never reached the screen, as at power-on) no longer holds
# back Home's next request; an unfinished one holds it back for 10 s at most (was 30 s).
assert "s_hero_finished.load()<s_pending_gen" in home
assert "s_pending_until=now+10*1000000LL;s_pending_gen=gen;" in home and "now+30*1000000LL" not in home
task = home[home.index("const bool scheduled=TaskExecutor::Schedule([gen,path,max_w,max_h"):]
assert task.index("} finished{gen};") < task.index("if(gen!=s_cover_gen.load())"), "marked finished on every exit"
assert "KeepEarlyCover(raw);" in task  # 1.7.8: and its cover is kept for the screen
print("PASS cover after power-on: finished requests release Home, 10 s cap")
