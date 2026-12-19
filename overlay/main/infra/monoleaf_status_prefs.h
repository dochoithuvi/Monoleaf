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
inline std::atomic<int> ui_antialias{-1};
inline constexpr const char* kBatteryPercentKey = "bat_pct";
inline constexpr const char* kUiAntialiasKey = "ui_aa";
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

/**
 * Sharp UI text: menus, lists and panels keep their anti-aliased grey edges instead of being cut to pure black and
 * white. On by default since 1.5.0; off gives the stock black/white UI, whose updates refresh faster (DU).
 * Read on every draw task, so it is served from memory after the first call.
 */
inline bool MonoleafUiAntialias() {
    using namespace monoleaf_status_detail;
    int value = ui_antialias.load(std::memory_order_relaxed);
    if (value < 0) {
        Settings settings("monoleaf");
        value = settings.GetInt(kUiAntialiasKey, 1) != 0 ? 1 : 0;
        ui_antialias.store(value, std::memory_order_relaxed);
    }
    return value != 0;
}

inline void MonoleafSetUiAntialias(bool on) {
    using namespace monoleaf_status_detail;
    ui_antialias.store(on ? 1 : 0, std::memory_order_relaxed);
    Settings settings("monoleaf", true);
    settings.SetInt(kUiAntialiasKey, on ? 1 : 0);
}

/**
 * True exactly once per device for each key: lets a release move an existing install to new defaults one time
 * (for example the 1.5.0 display defaults), after which the user's own choice is kept.
 */
inline bool MonoleafFirstRun(const char* key) {
    Settings settings("monoleaf", true);
    if (settings.GetInt(key, 0) != 0) {
        return false;
    }
    settings.SetInt(key, 1);
    return true;
}
