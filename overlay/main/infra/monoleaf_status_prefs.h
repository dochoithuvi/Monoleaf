#pragma once

/**
 * @file monoleaf_status_prefs.h
 * @brief Monoleaf status bar preferences (NVS namespace "monoleaf"), header-only so any layer may read them.
 */

#include <atomic>

#include "infra/storage/settings.h"

namespace monoleaf_status_detail {
// -1 = not read yet. One instance program-wide (inline variable); read once, then served from memory.
inline std::atomic<int> battery_percent{-1};
inline constexpr const char* kBatteryPercentKey = "bat_pct";
}  // namespace monoleaf_status_detail

/** Battery percentage next to the battery icon. Off by default: less to look at while reading. */
inline bool MonoleafShowBatteryPercent() {
    using namespace monoleaf_status_detail;
    int value = battery_percent.load(std::memory_order_relaxed);
    if (value < 0) {
        Settings settings("monoleaf");
        value = settings.GetInt(kBatteryPercentKey, 0) != 0 ? 1 : 0;
        battery_percent.store(value, std::memory_order_relaxed);
    }
    return value != 0;
}

inline void MonoleafSetShowBatteryPercent(bool show) {
    using namespace monoleaf_status_detail;
    battery_percent.store(show ? 1 : 0, std::memory_order_relaxed);
    Settings settings("monoleaf", true);
    settings.SetInt(kBatteryPercentKey, show ? 1 : 0);
}
