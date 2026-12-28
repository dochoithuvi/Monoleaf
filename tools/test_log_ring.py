"""The runtime log: it starts before the board does, a whole start-up fits the ring, and the card is written in short batches so that a panel refresh,
which waits for the file lock, is never held back by a long one. No task waits for the serial port, which takes 9 ms for a
line: a task of the lowest priority hands it the same text. Runs the real capture, port and flush code."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
source = (ROOT / "boards/common/storage/sd_log_writer.cc").read_text()
code = source[source.index("static constexpr size_t kRingCap"):source.index("template <typename Operation>")]
assert "EXT_RAM_BSS_ATTR static char s_ring" in code and "EXT_RAM_BSS_ATTR static char s_port_ring" in code
begin = source[source.index("void SdLogWriter_BeginCapture() {"):source.index("void SdLogWriter_Start() {")]
assert begin.index('FirmwareCreateTask(PortWriter, "log_port", 3072, nullptr, tskIDLE_PRIORITY + 1, &port, 0,') < \
    begin.index("s_port_task.store(port") < begin.index("esp_log_set_vprintf(CaptureLog)")
start = source[source.index("void SdLogWriter_Start() {"):source.index("void SdLogWriter_LockForDisplayRefresh() {")]
assert source.count("esp_log_set_vprintf(CaptureLog)") == 1 and "s_capturing.exchange(true)" in source
assert start.index('GetBool("sd_log", true)') < start.index("s_tail = s_used = 0;") < start.index("SdLogWriter_BeginCapture();")
app = (ROOT / "sysmgmt/application.cc").read_text()
app = app[app.index("bool Application::Start() try {"):]
assert app.index("SdLogWriter_BeginCapture();") < app.index("InitializeRuntime()") < app.index("Board::GetInstance()")
assert "flushed = FlushLocked(kFlushBatch);" in source and "if (!FlushLocked()) {" in source  # a snapshot takes all

test = r'''
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#define EXT_RAM_BSS_ATTR
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) (void)(m)
#define portEXIT_CRITICAL(m) (void)(m)
using portMUX_TYPE = int;
using vprintf_like_t = int (*)(const char*, va_list);
static bool in_isr = false;
static bool xPortInIsrContext() { return in_isr; }
using TaskHandle_t = int*;
static int notified = 0, ticks = 0;
static void xTaskNotifyGive(TaskHandle_t) { ++notified; }
struct Nothing {};
#define pdTRUE 1
#define portMAX_DELAY -1
static void ulTaskNotifyTake(int, int) { throw Nothing{}; }  // the port task has nothing more to do
static void vTaskDelay(int n) { ticks += n; }
static bool SdEnsureDirectory(const char*) { return true; }
#define SD_PATH_LOGS "."
#define SD_PATH_RUNTIME_LOG "runtime.log"
CODE
static int direct = 0;  // calls that went to the port themselves
static int Quiet(const char*, va_list) { ++direct; return 0; }
static void Log(const char* fmt, ...) { va_list a; va_start(a, fmt); CaptureLog(fmt, a); va_end(a); }
static std::string File() {
    std::string out; FILE* f = std::fopen(SD_PATH_RUNTIME_LOG, "rb"); assert(f);
    for (int c; (c = std::fgetc(f)) != EOF;) out += char(c);
    std::fclose(f); return out;
}
// What the port task writes until it has nothing left.
static std::string Port() {
    std::fflush(stdout);
    FILE* out = std::tmpfile();
    const int keep = dup(1);
    assert(out && keep >= 0 && dup2(fileno(out), 1) == 1);
    try { PortWriter(nullptr); } catch (const Nothing&) {}
    std::fflush(stdout);
    dup2(keep, 1); close(keep);
    std::string text; std::rewind(out);
    for (int c; (c = std::fgetc(out)) != EOF;) text += char(c);
    std::fclose(out); return text;
}
static int Lines(const std::string& s) { return int(std::count(s.begin(), s.end(), '\n')); }
int main() {
    (void)s_crash_checked; (void)s_crash_erase_pending; (void)s_position_known;
    (void)s_persist.load(); (void)s_started.load(); (void)s_capturing.load();
    s_previous = Quiet;
    // 250 start-up lines before the card is ready.
    for (int i = 0; i < 250; ++i) Log("I (%d) Boot: start-up line %d with some more text\n", i * 10, i);
    assert(!FlushLocked(kFlushBatch) && s_dropped.load() == 0);
    s_ready = true;
    const size_t total = s_used;
    int passes = 0;
    for (size_t left = s_used; s_used; left = s_used, ++passes) {
        assert(FlushLocked(kFlushBatch) && left - s_used <= kFlushBatch);
    }
    assert(passes == int((total + kFlushBatch - 1) / kFlushBatch));
    auto text = File();
    assert(text.size() == total && Lines(text) == 250);
    assert(text.find("line 0 ") != std::string::npos && text.find("line 249 ") != std::string::npos);
    // More than the ring holds: the oldest goes, it is counted, and one full flush writes the rest.
    for (int i = 0; i < 1000; ++i) Log("I (%d) Boot: start-up line %d with some more text\n", i, 1000 + i);
    assert(s_used <= kRingCap && s_dropped.load() > 0);
    assert(FlushLocked() && s_used == 0);
    assert(File().find("line 1999 ") != std::string::npos);
    // The file stays a ring of its own size.
    for (int i = 0; i < 6000; ++i) { Log("I (%d) Boot: start-up line %d with some more text\n", i, i); if (i % 50 == 0) FlushLocked(kFlushBatch); }
    assert(FlushLocked() && File().size() == kMaxFile);
    // Until its task is there, and in an interrupt, a call writes to the port itself. From then on none does.
    assert(direct == 7250);
    int handle = 0;
    s_port_task.store(&handle);
    const size_t card = s_used;
    in_isr = true; Log("early"); in_isr = false;
    assert(direct == 7251 && s_used == card && s_port_used == 0);
    // The same text as before: no time in front of it, and a line that takes several calls stays one line.
    Log("W (%d) wifi:", 469390); Log("rate:%#x, pwr:%d", 3, 12); Log("\n"); Log("I (2) Tag: next\n");
    assert(direct == 7251 && notified == 1);
    ticks = 0;
    assert(Port() == "W (469390) wifi:rate:0x3, pwr:12\nI (2) Tag: next\n" && ticks == 1);
    assert(FlushLocked() && File().find("I (2) Tag: next\n") != std::string::npos);
    // Never more at a time than the port has room for, in the order in which it was said, around the end of the ring.
    std::string said;
    for (int round = 0; round < 40; ++round) {
        for (int i = 0; i < 20; ++i) {
            char text[64]; std::snprintf(text, sizeof(text), "I (%d) Tag: round %d line %d\n", i, round, i);
            said += text; Log("%s", text);
        }
        const size_t waiting = s_port_used;
        ticks = 0;
        const auto got = Port();
        assert(got == said && got.size() == waiting && ticks == int((waiting + kPortChunk - 1) / kPortChunk));
        said.clear();
    }
    static_assert(kPortChunk * 1000 / 10 < 115200 / 10 && kPortChunk < 128);
    // Too long for one call: it ends with its line. More than the ring holds: the newest text is there.
    Log("I (3) Tag: %s", std::string(400, 'x').c_str()); Log("I (4) Tag: after\n");
    const auto cut = Port();
    assert(cut.size() < 260 && Lines(cut) == 2 && cut.substr(cut.size() - 17) == "I (4) Tag: after\n");
    for (int i = 0; i < 1000; ++i) Log("I (%d) Tag: burst %d\n", i, i);
    assert(s_port_used == kPortCap);
    const auto burst = Port();
    assert(burst.size() == kPortCap && burst.find("burst 999\n") == burst.size() - 10 && burst.find("burst 100\n") == std::string::npos);
    // The log on the card is switched off: the port still has every line.
    assert(FlushLocked());
    s_enabled.store(false);
    Log("I (5) Tag: port only\n");
    assert(s_used == 0 && Port() == "I (5) Tag: port only\n" && direct == 7251);
    std::puts("PASS runtime log ring: start-up kept, short card writes, bounded file, nobody waits for the serial port");
}
'''.replace("CODE", code)
with tempfile.TemporaryDirectory() as tmp:
    (Path(tmp) / "t.cc").write_text(test)
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                    f"{tmp}/t.cc", "-o", f"{tmp}/t"], check=True)
    subprocess.run([f"{tmp}/t"], check=True, cwd=tmp)
