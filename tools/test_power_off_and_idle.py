"""1.6.8: power off with a book open must not read flash, a contact that only rests on the glass is not use, and the
power log tells sleep from waking time."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"

# The configuration functions exactly as they are in the source, against a counting stand-in for NVS.
source = (ROOT / "business/reader/monoleaf_kosync.cc").read_text()
config = source[source.index("/* ---------- Configuration ---------- */"):source.index("bool KosyncReady(")]
header = (ROOT / "business/reader/monoleaf_kosync.h").read_text()
struct = header[header.index("struct KosyncConfig {"):header.index("};", header.index("struct KosyncConfig {")) + 2]

test = r'''
#include <cassert>
#include <cstdio>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include "boards/common/power/cx25601n/power_trace.h"
#include "ui/common/runtime/input/resting_touch.h"
STRUCT
bool KosyncConfigLoaded();
static constexpr const char* kNamespace = "kosync";
int opens = 0;
bool read_fails = false, write_fails = false;
std::map<std::string, std::string> nvs;
struct Settings {
    Settings(const char*, bool) { ++opens; }
    bool GetBool(const char* k, bool d) { return nvs.count(k) ? nvs[k] == "1" : d; }
    std::string GetString(const char* k, const std::string& d) { return nvs.count(k) ? nvs[k] : d; }
    bool SetBool(const char* k, bool v) { return SetString(k, v ? "1" : "0"); }
    bool SetString(const char* k, const std::string& v) { if (write_fails) return false; nvs[k] = v; return true; }
    bool Commit() { return !write_fails; }
    bool ReadFailed() const { return read_fails; }
};
CONFIG
constexpr int64_t kSec = 1000000;

void Config() {
    assert(!KosyncConfigLoaded());
    read_fails = true;
    KosyncLoadConfig();
    assert(!KosyncConfigLoaded());  // a failed read is not remembered as "off"
    read_fails = false;
    nvs["enabled"] = "1";
    nvs["user"] = "reader";
    assert(KosyncLoadConfig().enabled && KosyncConfigLoaded());
    const int before = opens;
    for (int i = 0; i < 3; ++i) assert(KosyncLoadConfig().username == "reader");
    assert(opens == before);  // no flash after the first read
    KosyncConfig changed = KosyncLoadConfig();
    changed.username = "other";
    assert(KosyncSaveConfig(changed) && KosyncLoadConfig().username == "other" && opens == before + 1);
    write_fails = true;
    changed.username = "third";
    assert(!KosyncSaveConfig(changed) && !KosyncConfigLoaded());
    write_fails = false;
    assert(KosyncLoadConfig().username == "other");  // what is really saved
}

void Touch() {
    RestingTouch t;
    int64_t now = 100 * kSec;
    assert(t.Pressed(300, 400, now));
    assert(t.Pressed(305, 395, now + 14 * kSec));   // a long press is use
    assert(!t.Pressed(303, 402, now + 15 * kSec));  // resting, with sensor jitter
    assert(!t.Pressed(296, 398, now + 300 * kSec));
    assert(t.Pressed(340, 400, now + 301 * kSec));  // it moves: use again
    assert(!t.Pressed(341, 400, now + 317 * kSec));
    t.Released();
    assert(t.Pressed(341, 400, now + 318 * kSec));  // a new touch at the same place
    for (int i = 0; i < 100; ++i) assert(t.Pressed(341, 400 + 2 * i, now + (318 + i) * kSec));  // a slow drag
}

void Trace() {
    power_trace::Trace t;
    int64_t now = 50 * kSec, tick = 50 * kSec;
    power_trace::Reports r;
    for (int i = 0; i <= 30; ++i) {
        r = t.Add(now, tick, i == 5 ? 200 : 90, 1700 - i / 10, i < 10);
        assert((r.awake.samples != 0) == (i == 30) && r.sleep.slept_us == 0);
        now += 10 * kSec;
        tick += 10 * kSec;
    }
    assert(r.awake.samples == 31 && r.awake.lowest_ma == 90 && r.awake.highest_ma == 200);
    assert(r.awake.fast_cpu == 10 && r.awake.remaining_mah == 1697 && r.awake.until_us - r.awake.since_us == 300 * kSec);
    r = t.Add(now, tick, 90, 1697, false);
    assert(r.awake.samples == 0);
    // 887 s pass, the tick only ran for 20 of them.
    now += 887 * kSec;
    tick += 20 * kSec;
    r = t.Add(now, tick, 157, 1695, true);
    assert(r.sleep.slept_us == 867 * kSec && r.sleep.before_mah == 1697 && r.sleep.after_mah == 1695);
    assert(r.awake.samples == 1 && r.awake.until_us == r.awake.since_us && r.awake.highest_ma == 90);  // before the sleep
    r = t.Add(now + 11 * kSec, tick + 10 * kSec, 157, 1695, true);
    assert(r.sleep.slept_us == 0);  // scheduling noise
    t.Reset();
    r = t.Add(now + 9000 * kSec, tick + 11 * kSec, 90, 1500, true);
    assert(r.sleep.slept_us == 0 && r.awake.samples == 0);  // charged in between
}

int main() {
    Config();
    Touch();
    Trace();
    std::puts("PASS sync settings from RAM, resting contact, sleep in the power log");
}
'''.replace("STRUCT", struct).replace("CONFIG", config)
with tempfile.TemporaryDirectory() as tmp:
    cc = Path(tmp) / "test.cc"
    cc.write_text(test)
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                    f"-I{ROOT}", str(cc), "-o", f"{tmp}/test"], check=True)
    subprocess.run([f"{tmp}/test"], check=True)

# The power-off task has its stack in PSRAM: the upload there starts only with the settings already in RAM.
reader = (ROOT / "ui/apps/book/reader/monoleaf_kosync_reader.cc").read_text()
off = reader[reader.index("void MonoleafKosyncOnPowerOff() {"):]
assert off.index("if (!KosyncConfigLoaded()) return;") < off.index('PushCurrent("power_off", true, true);')
touch = (ROOT / "ui/common/drawing/adapter/epdiy/lv_adapter_epdiy_touch.cc").read_text()
assert touch.count("NotifyUserActivity()") == 1 and "NotifyTouchPressed(in_use);" in touch
assert touch.index("if (in_use) {") < touch.index("NotifyUserActivity()")
print("PASS power-off and touch wiring")
