"""The runtime log: it starts before the board does, a whole start-up fits the ring, and the card is written in short batches so that a panel refresh,
which waits for the file lock, is never held back by a long one. Runs the real capture and flush code."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
source = (ROOT / "boards/common/storage/sd_log_writer.cc").read_text()
code = source[source.index("static constexpr size_t kRingCap"):source.index("template <typename Operation>")]
assert "EXT_RAM_BSS_ATTR static char s_ring" in code
start = source[source.index("void SdLogWriter_Start() {"):source.index("void SdLogWriter_LockForDisplayRefresh() {")]
assert source.count("esp_log_set_vprintf(CaptureLog)") == 1 and "s_capturing.exchange(true)" in source
assert start.index('GetBool("sd_log", true)') < start.index("s_head = s_tail = s_used = 0;") < start.index("SdLogWriter_BeginCapture();")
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
#define EXT_RAM_BSS_ATTR
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) (void)(m)
#define portEXIT_CRITICAL(m) (void)(m)
using portMUX_TYPE = int;
using vprintf_like_t = int (*)(const char*, va_list);
static bool xPortInIsrContext() { return false; }
static bool SdEnsureDirectory(const char*) { return true; }
#define SD_PATH_LOGS "."
#define SD_PATH_RUNTIME_LOG "runtime.log"
CODE
static int Quiet(const char*, va_list) { return 0; }
static void Log(const char* fmt, ...) { va_list a; va_start(a, fmt); CaptureLog(fmt, a); va_end(a); }
static std::string File() {
    std::string out; FILE* f = std::fopen(SD_PATH_RUNTIME_LOG, "rb"); assert(f);
    for (int c; (c = std::fgetc(f)) != EOF;) out += char(c);
    std::fclose(f); return out;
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
    std::puts("PASS runtime log ring: start-up kept, short card writes, bounded file");
}
'''.replace("CODE", code)
with tempfile.TemporaryDirectory() as tmp:
    (Path(tmp) / "t.cc").write_text(test)
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                    f"{tmp}/t.cc", "-o", f"{tmp}/t"], check=True)
    subprocess.run([f"{tmp}/t"], check=True, cwd=tmp)
