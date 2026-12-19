#include "ui/home/monoleaf_status_prefs.h"

#include <atomic>

#include "infra/storage/settings.h"

namespace {
// -1 = not read yet. Read once from NVS, then served from memory (the status bar asks often).
std::atomic<int> s_battery_percent{-1};
constexpr const char* kKey = "bat_pct";
}  // namespace

bool MonoleafShowBatteryPercent() {
    int value = s_battery_percent.load(std::memory_order_relaxed);
    if (value < 0) {
        Settings settings("monoleaf");
        value = settings.GetInt(kKey, 0) != 0 ? 1 : 0;
        s_battery_percent.store(value, std::memory_order_relaxed);
    }
    return value != 0;
}

void MonoleafSetShowBatteryPercent(bool show) {
    s_battery_percent.store(show ? 1 : 0, std::memory_order_relaxed);
    Settings settings("monoleaf", true);
    settings.SetInt(kKey, show ? 1 : 0);
}
