"""1.7.7: the battery gauge is set up by a task of its own and only when the chip needs it; the touch chip is reset once
and gets two more tries. The real files run against a pretended BQ27220, CX2271 and FT6336U with a pretended clock."""
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
GAUGE = ROOT / "boards/common/power/battery_gauge"
TOUCH = ROOT / "boards/common/input/touch/ft6336u"

STUBS = {
    "esp_log.h": '''#pragma once
#include <cstdio>
#define ESP_LOGI(tag, ...) ((void)(tag), (void)std::snprintf(nullptr, 0, __VA_ARGS__))
#define ESP_LOGW ESP_LOGI
#define ESP_LOGE ESP_LOGI
''',
    "esp_err.h": '''#pragma once
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_TIMEOUT 0x107
inline const char* esp_err_to_name(esp_err_t) { return "error"; }
''',
    "esp_timer.h": "#pragma once\n#include <cstdint>\nint64_t esp_timer_get_time();\n",
    "freertos/FreeRTOS.h": '''#pragma once
#include <cstdint>
#include <cstddef>
typedef uint32_t TickType_t;
typedef int BaseType_t;
#define pdPASS 1
#define pdMS_TO_TICKS(ms) (ms)
#define tskNO_AFFINITY 0x7fffffff
''',
    "freertos/task.h": '''#pragma once
#include "FreeRTOS.h"
void vTaskDelay(TickType_t ticks);
inline void vTaskDelete(void*) {}
inline unsigned uxTaskGetStackHighWaterMark(void*) { return 1000; }
''',
    "infra/tasks/task_create.h": '''#pragma once
BaseType_t FirmwareCreateTask(void (*entry)(void*), const char* name, uint32_t stack, void* argument, unsigned priority,
                              void** handle, BaseType_t core, uint32_t caps);
''',
    "infra/storage/settings.h": '''#pragma once
#include <map>
#include <string>
extern std::map<std::string, int> g_nvs;
extern bool g_nvs_full;
extern int g_commits;
class Settings {
public:
    Settings(const std::string& ns, bool = false) : ns_(ns + "/") {}
    int GetInt(const std::string& key, int fallback = 0) { auto it = g_nvs.find(ns_ + key); return it == g_nvs.end() ? fallback : it->second; }
    bool GetBool(const std::string& key, bool fallback = false) { return GetInt(key, fallback) != 0; }
    bool SetInt(const std::string& key, int value) { if (g_nvs_full) return false; g_nvs[ns_ + key] = value; return true; }
    bool SetBool(const std::string& key, bool value) { return SetInt(key, value); }
    bool EraseKey(const std::string& key) { g_nvs.erase(ns_ + key); return true; }
    bool Commit() { ++g_commits; return !g_nvs_full; }
    bool ReadFailed() const { return false; }
private:
    std::string ns_;
};
''',
    "boards/common/bus/i2c/power_i2c.h": '''#pragma once
#include <cstddef>
#include <cstdint>
#include "esp_err.h"
typedef struct { int port; void* device; } power_i2c_t;
esp_err_t power_i2c_probe(const power_i2c_t*, uint8_t address, int timeout);
esp_err_t power_i2c_write_reg(const power_i2c_t*, uint8_t address, uint8_t reg, const uint8_t* data, size_t size, int timeout);
esp_err_t power_i2c_write_read(const power_i2c_t*, uint8_t address, uint8_t reg, uint8_t* data, size_t size, int timeout);
''',
    "esp_check.h": "#pragma once\n#include \"esp_err.h\"\n",
    "config.h": '''#pragma once
#define BOARD_BATTERY_USE_CHIP_SOC 1
#define BOARD_BATTERY_DESIGN_CAPACITY_MAH 2000
#define BOARD_BATTERY_FULL_MV 4300
#define BOARD_BATTERY_FULL_EXIT_MV 4280
#define BOARD_BATTERY_STEP_PERCENT 5
#define BOARD_CX2271_SENSE_MILLIOHM 10
#define BOARD_BATTERY_LINEAR 0
#define BOARD_BATTERY_DISCHARGE_MV {3300, 3481, 3565, 3624, 3663, 3702, 3757, 3828, 3919, 4021, 4211}
#define BOARD_TOUCH_UPGRADE_ON_BOOT 1
#define TOUCH_I2C_ADDR 0x38
''',
    "driver/gpio.h": "#pragma once\n",
    "driver/i2c_master.h": "#pragma once\n",
    "sdkconfig.h": "#pragma once\n",
    "boards/common/bus/i2c/shared_i2c_bus.h": '''#pragma once
#include <cstddef>
#include <cstdint>
#include "esp_err.h"
#define I2C_NUM_1 1
bool shared_i2c_bus_lock(int);
void shared_i2c_bus_unlock();
esp_err_t shared_i2c_bus_transmit_locked(int, uint8_t, const uint8_t*, size_t, int);
esp_err_t shared_i2c_bus_transmit_receive_locked(int, uint8_t, const uint8_t*, size_t, uint8_t*, size_t, int);
esp_err_t shared_i2c_bus_write_reg_locked(int, uint8_t, uint8_t, const uint8_t*, size_t, int);
''',
    "boards/common/display/epdiy/panel/epd_board_adapter.h": "#pragma once\nvoid epd_board_adapter_tp_reset(void);\n",
    "ft6336u_upgrade_protocol.h": '''#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
enum class Ft6336uUpgradeResult { Current, Updated, Failed };
extern Ft6336uUpgradeResult g_upgrade;
extern int g_upgrades;
template <class IO> Ft6336uUpgradeResult Ft6336uUpgradeRun(IO&, const uint8_t*, size_t, int* attempts) { *attempts = 1; ++g_upgrades; return g_upgrade; }
''',
}

GAUGE_TEST = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#include <functional>
#include <thread>
#include <vector>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "infra/storage/settings.h"
#include "infra/tasks/task_create.h"
#include "battery_gauge.h"

std::map<std::string, int> g_nvs;
bool g_nvs_full = false;
int g_commits = 0;
static int64_t g_now = 1000000;
int64_t esp_timer_get_time() { return g_now; }
void vTaskDelay(TickType_t ms) { g_now += int64_t(ms) * 1000; }
static std::vector<std::function<void()>> g_tasks;
static bool g_no_task = false;
BaseType_t FirmwareCreateTask(void (*entry)(void*), const char* name, uint32_t stack, void* argument, unsigned, void**, BaseType_t, uint32_t caps) {
    assert(!std::strcmp(name, "gauge_init") && stack >= 4096 && caps == 0);  // NVS needs an internal stack
    if (g_no_task) return 0;
    g_tasks.push_back([=] { entry(argument); });
    return pdPASS;
}
static void RunTasks() {
    auto tasks = std::move(g_tasks);
    g_tasks.clear();
    for (auto& task : tasks) std::thread(task).join();  // the caller holds no lock of the gauge by now
}

// A BQ27220 as far as the driver sees it. Its set-up is in memory that is lost with the power.
struct Chip {
    uint8_t address = 0x55;
    bool present = true;
    uint16_t design, fcc, soc = 80, mv = 3900, vcharge, window, saved_fcc;
    int16_t ma = -120;
    uint8_t security;  // 3 sealed, 2 unsealed, 1 full access
    bool config, ready = true;
    uint16_t last_command = 0, last_key = 0, pointer = 0;
    uint8_t staged[2] = {};
    int entered = 0, reinits = 0, writes = 0;
    uint8_t cx_state = 0x10;
    Chip() { PowerLost(); }
    void PowerLost() { design = fcc = 3000; vcharge = 4200; window = 50; saved_fcc = 3000; security = 3; config = false; }
    uint16_t& Data(uint16_t at) {
        static uint16_t none = 0;
        return at == 0x929D ? saved_fcc : at == 0x929F ? design : at == 0x91FD ? vcharge : at == 0x92A5 ? window : none;
    }
    uint16_t Word(uint8_t reg) {
        switch (reg) {
        case 0x08: return mv;
        case 0x0A: return 1u << 3;
        case 0x0C: return uint16_t(ma);
        case 0x10: return fcc / 2;
        case 0x12: return fcc;
        case 0x2C: return soc;
        case 0x3A: return (security << 1) | (config ? 1u << 10 : 0) | (ready ? 1u << 5 : 0);
        case 0x3C: return design;
        }
        return 0;
    }
};
static Chip chip;

esp_err_t power_i2c_probe(const power_i2c_t*, uint8_t address, int) { return chip.present && address == chip.address ? ESP_OK : ESP_ERR_NOT_FOUND; }
esp_err_t power_i2c_write_read(const power_i2c_t*, uint8_t address, uint8_t reg, uint8_t* data, size_t size, int) {
    if (!chip.present || address != chip.address) return ESP_FAIL;
    g_now += 2000;
    if (chip.address == 0x18) {  // the other gauge: big endian, 73.242 uV a step
        std::memset(data, 0, size);
        if (reg == 0x00) data[0] = 0x01;
        if (reg == 0x09) data[0] = chip.cx_state;
        if (reg == 0x02) { const unsigned raw = chip.mv * 100000u / 73242u; data[0] = raw >> 8; data[1] = raw; }
        return ESP_OK;
    }
    if (reg == 0x3E) {
        assert(chip.config && size <= 36);
        std::memset(data, 0, size);
        data[0] = chip.pointer; data[1] = chip.pointer >> 8;
        data[2] = chip.Data(chip.pointer) >> 8; data[3] = chip.Data(chip.pointer);
        if (size == 36) { uint8_t sum = 0; data[35] = 36; for (int i = 0; i < 34; ++i) sum += data[i]; data[34] = 0xff - sum; }
        return ESP_OK;
    }
    for (size_t i = 0; i < size; i += 2) { const uint16_t v = chip.Word(reg + i); data[i] = v; if (i + 1 < size) data[i + 1] = v >> 8; }
    return ESP_OK;
}
esp_err_t power_i2c_write_reg(const power_i2c_t*, uint8_t address, uint8_t reg, const uint8_t* data, size_t size, int) {
    if (!chip.present || address != chip.address) return ESP_FAIL;
    ++chip.writes;
    if (chip.address == 0x18) { if (reg == 0x08 && data[0] == 0x06) chip.cx_state = 0x08; return ESP_OK; }
    const uint16_t word = data[0] | (size > 1 ? data[1] << 8 : 0);
    if (reg == 0x00) {
        if (word == 0x3672 && chip.last_command == 0x0414 && chip.security == 3) chip.security = 2;
        if (word == 0xffff && chip.last_command == 0xffff && chip.security == 2) chip.security = 1;
        if (word == 0x0090 && chip.security == 1) { chip.config = true; ++chip.entered; }
        if (word == 0x0091 && chip.config) { chip.config = false; chip.fcc = chip.saved_fcc; ++chip.reinits; }
        if (word == 0x0092) chip.config = false;
        if (word == 0x0030) chip.security = 3;
        chip.last_command = word;
    } else if (reg == 0x3E) {
        assert(chip.config && chip.security == 1);
        chip.pointer = word;
        if (size == 4) { chip.staged[0] = data[2]; chip.staged[1] = data[3]; }
    } else if (reg == 0x60) {
        const uint8_t sum = 0xff - uint8_t(chip.pointer + (chip.pointer >> 8) + chip.staged[0] + chip.staged[1]);
        assert(data[0] == sum && data[1] == 6);
        chip.Data(chip.pointer) = (chip.staged[0] << 8) | chip.staged[1];
    }
    return ESP_OK;
}

static int device = 0;
static const power_i2c_t bus = {1, &device};
struct Boot {  // a new start of the reader: memory is empty, the chip and the settings are as they were
    alignas(BatteryGauge) unsigned char place[sizeof(BatteryGauge)];
    BatteryGauge& gauge;
    Boot() : gauge(*new (place) BatteryGauge()) { g_now = 2000000; g_tasks.clear(); }
    ~Boot() { gauge.~BatteryGauge(); }
};
static bool Level(BatteryGauge& gauge, int want) {
    int level = -1; bool charging, discharging;
    return gauge.GetCachedBatteryLevel(level, charging, discharging) && level == want && !charging && discharging;
}
static bool SetUp() { return chip.design == 2000 && chip.vcharge == 4400 && chip.window == 100 && chip.security == 3 && !chip.config; }

int main() {
    int level; bool charging, discharging;
    uint16_t mv = 0; int16_t ma = 0;
    {   // The first start after the update, with a chip an older version has set up. It still has everything it learned.
        chip.design = 2000; chip.fcc = 1870; chip.vcharge = 4400; chip.window = 100;
        g_nvs = {{"bq27220/fcc_init", 1}};
        Boot boot;
        const int64_t before = g_now;
        boot.gauge.Begin(&bus);
        assert(g_now == before && chip.writes == 0 && g_tasks.size() == 1);  // the start goes on at once
        assert(!boot.gauge.IsReady() && boot.gauge.IsInitializing());
        // Nobody waits for it, and no second task is started.
        assert(!boot.gauge.GetBatteryLevel(level, charging, discharging) && !boot.gauge.ReadVoltageAndCurrent(mv, ma));
        boot.gauge.ResumeFromStandby();
        assert(g_now == before && g_tasks.size() == 1);
        RunTasks();
        assert(boot.gauge.IsReady() && !boot.gauge.IsInitializing() && Level(boot.gauge, 80));  // shown without another sample
        assert(SetUp() && chip.fcc == 1870 && chip.reinits == 0 && chip.entered == 1);
        assert(g_nvs["bq27220/config_ver"] == 1 && g_nvs["bq27220/fcc_init"] == 1 && g_nvs["battery/gauge"] == 0);
        assert(boot.gauge.ReadVoltageAndCurrent(mv, ma) && mv == 3900 && ma == -120);
        assert(!std::strcmp(boot.gauge.GetModelName(), "BQ27220"));
    }
    {   // Every start after that: nothing is written, neither to the chip nor to the flash.
        chip.writes = 0; g_commits = 0;
        Boot boot;
        boot.gauge.Begin(&bus);
        const int64_t before = g_now;
        RunTasks();
        assert(boot.gauge.IsReady() && Level(boot.gauge, 80) && chip.writes == 0 && g_commits == 0);
        std::printf("set up before: known after %d ms of chip time\n", int((g_now - before) / 1000));
        assert(g_now - before < 100000);
        // The chip loses its power while the reader runs: noticed with the next sample and set up again.
        chip.PowerLost();
        g_now += 2000000;
        assert(!boot.gauge.GetBatteryLevel(level, charging, discharging) && !boot.gauge.IsReady());
        assert(!boot.gauge.GetBatteryLevel(level, charging, discharging) && boot.gauge.IsInitializing());
        RunTasks();
        assert(boot.gauge.IsReady() && SetUp() && chip.fcc == 2000 && chip.reinits == 1);
    }
    {   // The battery was cut off meanwhile: the chip is back at its own values, whatever the settings say.
        chip.PowerLost(); chip.reinits = 0;
        Boot boot; boot.gauge.Begin(&bus); RunTasks();
        assert(boot.gauge.IsReady() && SetUp() && chip.fcc == 2000 && chip.reinits == 1 && g_nvs["bq27220/config_ver"] == 1);
    }
    {   // The last start was cut off in the middle of the set-up.
        chip.config = true; chip.security = 1; chip.vcharge = 4200;
        Boot boot; boot.gauge.Begin(&bus); RunTasks();
        assert(boot.gauge.IsReady() && SetUp());
    }
    {   // The result cannot be saved: the level comes from the voltage and the next start sets the chip up again.
        g_nvs.erase("bq27220/config_ver"); g_nvs_full = true;
        Boot boot; g_now = 5000000; boot.gauge.Begin(&bus); RunTasks();
        assert(boot.gauge.IsReady() && !g_nvs.count("bq27220/config_ver"));
        BatteryGauge::Sample sample;
        assert(boot.gauge.GetBatteryLevel(level, charging, discharging, &sample) && !sample.chip_soc && level > 50);
        g_nvs_full = false;
        Boot next; next.gauge.Begin(&bus); RunTasks();
        assert(next.gauge.IsReady() && SetUp() && g_nvs["bq27220/config_ver"] == 1);
    }
    {   // Almost empty: the protection gets voltage and current at once, the set-up waits for the charger.
        chip.PowerLost(); chip.mv = 3050; chip.writes = 0;
        Boot boot; boot.gauge.Begin(&bus); RunTasks();
        assert(boot.gauge.ReadVoltageAndCurrent(mv, ma) && mv == 3050 && chip.writes == 0);
        chip.mv = 3600; g_now += 10000000;
        for (int i = 0; i < 4 && !SetUp(); ++i) { boot.gauge.GetBatteryLevel(level, charging, discharging); RunTasks(); g_now += 11000000; }
        assert(boot.gauge.IsReady() && SetUp());
        chip.mv = 3900;
    }
    {   // Standby and power off: nothing new is started; it goes on after waking.
        Boot boot; boot.gauge.SetInitializationPaused(true);
        boot.gauge.Begin(&bus);
        assert(g_tasks.empty() && !boot.gauge.IsInitializing());
        boot.gauge.SetInitializationPaused(false);
        assert(!boot.gauge.ReadVoltageAndCurrent(mv, ma) && g_tasks.size() == 1);
        RunTasks();
        assert(boot.gauge.ReadVoltageAndCurrent(mv, ma));
    }
    {   // No answer, and no memory for the task: tried again every ten seconds, not at every question.
        chip.present = false;
        Boot boot; boot.gauge.Begin(&bus); RunTasks();
        assert(!boot.gauge.IsReady() && !boot.gauge.IsInitializing());
        assert(!boot.gauge.ReadVoltageAndCurrent(mv, ma) && g_tasks.empty());
        chip.present = true; g_no_task = true; g_now += 10500000;
        assert(!boot.gauge.ReadVoltageAndCurrent(mv, ma) && !boot.gauge.IsInitializing());
        g_no_task = false;
        assert(!boot.gauge.ReadVoltageAndCurrent(mv, ma) && g_tasks.empty());
        g_now += 10500000;
        assert(!boot.gauge.ReadVoltageAndCurrent(mv, ma) && g_tasks.size() == 1);
        RunTasks();
        assert(boot.gauge.ReadVoltageAndCurrent(mv, ma));
        // Lost while running, then back.
        chip.present = false; g_now += 2000000;
        for (int i = 0; i < 6; ++i) assert(!boot.gauge.ReadVoltageAndCurrent(mv, ma));
        assert(!boot.gauge.IsReady() && !boot.gauge.GetCachedBatteryLevel(level, charging, discharging));
        RunTasks();
        chip.present = true; g_now += 11000000;
        assert(!boot.gauge.ReadVoltageAndCurrent(mv, ma)); RunTasks();
        assert(boot.gauge.ReadVoltageAndCurrent(mv, ma));
    }
    {   // The other gauge some readers have, asleep at first; then remembered.
        chip.address = 0x18; chip.cx_state = 0x02;
        Boot boot; g_now = 5000000; boot.gauge.Begin(&bus); RunTasks();
        assert(boot.gauge.IsReady() && !std::strcmp(boot.gauge.GetModelName(), "CX2271") && g_nvs["battery/gauge"] == 1);
        assert(boot.gauge.ReadVoltageAndCurrent(mv, ma) && mv >= 3898 && mv <= 3902);
        assert(boot.gauge.GetBatteryLevel(level, charging, discharging) && level > 50);
        chip.address = 0x55;
        Boot swapped; swapped.gauge.Begin(&bus); RunTasks();
        assert(swapped.gauge.IsReady() && !std::strcmp(swapped.gauge.GetModelName(), "BQ27220") && g_nvs["battery/gauge"] == 0);
    }
    {   // Many readers at once while it starts, under the thread checker's eyes as far as this machine allows.
        Boot boot; boot.gauge.Begin(&bus);
        std::thread init([] { RunTasks(); });
        std::vector<std::thread> readers;
        for (int i = 0; i < 4; ++i) readers.emplace_back([&] { uint16_t v; int16_t a; int l; bool c, d; for (int k = 0; k < 2000; ++k) { boot.gauge.ReadVoltageAndCurrent(v, a); boot.gauge.GetCachedBatteryLevel(l, c, d); } });
        init.join(); for (auto& reader : readers) reader.join();
        assert(boot.gauge.IsReady());
    }
    std::puts("PASS gauge: in the background, set up once, again after lost power, low battery, standby, no answer, other chip");
}
'''

TOUCH_TEST = r'''
#include <cassert>
#include <cstdio>
#include "touch_firmware.h"
#include "ft6336u_upgrade_protocol.h"
#include "freertos/FreeRTOS.h"
#include "boards/common/bus/i2c/shared_i2c_bus.h"
extern "C" { extern const uint8_t start_[] asm("_binary_ft6336u_v04_app_bin_start"); const uint8_t start_[4] = {};
             extern const uint8_t end_[] asm("_binary_ft6336u_v04_app_bin_end"); const uint8_t end_[4] = {}; }
Ft6336uUpgradeResult g_upgrade = Ft6336uUpgradeResult::Current;
int g_upgrades = 0;
static int resets = 0, answers_after = 0, mode_after = 0, locks = 0, held = 0;
static uint8_t id = 0x64, mode = 9;
void vTaskDelay(TickType_t) {}
void epd_board_adapter_tp_reset() { ++resets; mode = 9; }
bool shared_i2c_bus_lock(int) { if (resets <= locks) return false; ++held; return true; }
void shared_i2c_bus_unlock() { --held; }
esp_err_t shared_i2c_bus_transmit_locked(int, uint8_t, const uint8_t*, size_t, int) { return ESP_OK; }
esp_err_t shared_i2c_bus_transmit_receive_locked(int, uint8_t, const uint8_t* reg, size_t, uint8_t* out, size_t, int) {
    if (resets <= answers_after) return ESP_FAIL;
    out[0] = reg[0] == 0xa3 ? id : 0x26;
    return ESP_OK;
}
esp_err_t shared_i2c_bus_write_reg_locked(int, uint8_t, uint8_t reg, const uint8_t* value, size_t, int) {
    if (resets <= mode_after) return ESP_FAIL;
    assert(reg == 0xa4); mode = *value; return ESP_OK;
}
static bool Start(Ft6336uUpgradeResult upgrade, int no_answer, int no_mode, int no_lock, uint8_t chip = 0x64) {
    resets = g_upgrades = 0; g_upgrade = upgrade; answers_after = no_answer; mode_after = no_mode; locks = no_lock; id = chip;
    const bool ok = TouchFirmware_PrepareOnBoot();
    assert(held == 0);
    return ok;
}
int main() {
    using R = Ft6336uUpgradeResult;
    assert(Start(R::Current, 0, 0, 0) && resets == 1 && mode == 0);   // every normal start: one reset
    assert(Start(R::Updated, 0, 0, 0) && resets == 1);
    assert(Start(R::Failed, 0, 0, 0) && resets == 2 && g_upgrades == 1 && mode == 0);  // never written a second time
    assert(Start(R::Failed, 2, 0, 0) && resets == 3);
    assert(!Start(R::Failed, 9, 0, 0) && resets == 3);                // nobody there
    assert(Start(R::Current, 0, 1, 0) && resets == 2 && mode == 0);   // the setting did not arrive
    assert(Start(R::Current, 0, 9, 0) && resets == 3);                // still usable by polling
    assert(Start(R::Current, 0, 0, 1) && resets == 2 && g_upgrades == 0);  // bus busy: no writing of firmware after it
    assert(Start(R::Failed, 0, 0, 0, 0x36) && resets == 2);           // another chip of the family, as before
    std::puts("PASS touch: one reset on a normal start, two more tries, firmware written at most once");
}
'''

with tempfile.TemporaryDirectory(prefix="monoleaf-gauge-") as tmp:
    d = Path(tmp)
    for name, text in STUBS.items():
        (d / name).parent.mkdir(parents=True, exist_ok=True)
        (d / name).write_text(text)
    for path in (GAUGE / "battery_gauge.cc", GAUGE / "battery_gauge.h", GAUGE / "bq27220_soc.cc", TOUCH / "touch_firmware.cc", TOUCH / "touch_firmware.h"):
        text = path.read_text()
        if path.name == "battery_gauge.h":
            text = text.replace("\nprivate:\n", "\npublic:\n", 1)
        (d / path.name).write_text(text)
    (d / "cx").mkdir()
    (d / "boards/common/power/cx25601n").mkdir(parents=True)
    (d / "boards/common/power/cx25601n/cx25601n.h").write_text((ROOT / "boards/common/power/cx25601n/cx25601n.h").read_text())
    (d / "gauge_test.cc").write_text(GAUGE_TEST)
    (d / "touch_test.cc").write_text(TOUCH_TEST)
    flags = ["g++", "-std=gnu++20", "-O1", "-g", "-Wall", "-Wno-unused-variable", "-Wno-multichar", "-pthread", "-I", str(d)]
    checks = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    builds = [
        [*flags, *checks, "gauge_test.cc", "battery_gauge.cc", "bq27220_soc.cc", "-o", "gauge"],
        [*flags, *checks, "touch_test.cc", "touch_firmware.cc", "-o", "touch"],
    ]
    jobs = [subprocess.Popen(build, cwd=d) for build in builds]
    assert all([job.wait() == 0 for job in jobs])
    for name in ("gauge", "touch"):
        subprocess.run([str(d / name)], check=True, timeout=60)

# How the rest of the firmware uses them.
board = (ROOT / "boards/metalio-e-ink4-plus/metalio_e_ink4_plus_board.cc").read_text()
places = [board.index(text) for text in ("TouchFirmware_PrepareOnBoot();", "InitializeNetwork(", "DisplaySetup_ShowStartLeaf();",
                                         "BatteryGauge::GetInstance().Begin(", "DisplaySetup_StartLeafShown();", "touch_input_init();")]
assert places == sorted(places)
assert re.search(r"if \(touch_ready\) \{\s+touch_input_init\(\);", board)
assert "tp_reset" not in (TOUCH / "touch_input.c").read_text()  # no reset once the network is up
power = (ROOT / "sysmgmt/power/power_lifecycle.cc").read_text()
off = power[power.index("static void PowerOffTask("):power.index("power_hw_prepare_power_off();")]
assert off.index("SetInitializationPaused(true)") < off.index("IsInitializing()")  # power stays on until the chip is done
assert "SetInitializationPaused(PowerLifecycleIsStandby());" in power
assert "SetInitializationPaused(standby || PowerLifecycleIsPoweringOff());" in power
assert '"battery_gauge"' in power[power.index("const char* PowerLifecyclePendingStandbyWork() {"):][:200]
charger = (ROOT / "boards/common/power/cx25601n/cx25601n.cc").read_text()
assert "#define CX25601N_UV_SHUTDOWN_MV 3100 " in (ROOT / "boards/common/power/cx25601n/cx25601n.h").read_text()
assert "interval_ms = soon ? 500 : 10000;" in charger and "const bool low_voltage = vbat <= CX25601N_UV_SHUTDOWN_MV;" in charger
assert not any("battery_get_bat_" in p.read_text() for p in (ROOT / "boards").rglob("*.c*"))
print("PASS start order, standby, power off and battery protection around the gauge")
