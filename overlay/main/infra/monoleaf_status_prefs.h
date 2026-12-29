#pragma once

/**
 * @file monoleaf_status_prefs.h
 * @brief Monoleaf status bar preferences (NVS namespace "monoleaf"), header-only so any layer may read them.
 */

#include <atomic>
#include <string>

#include "infra/storage/settings.h"

namespace monoleaf_status_detail {
// -1 = not read yet. One instance program-wide (inline variable); read once, then served from memory.
inline std::atomic<int> battery_percent{-1};
inline std::atomic<int> ui_antialias{-1};
inline std::atomic<int> image_dither{-1};
inline std::atomic<int> library_list{-1};
inline std::atomic<int> sleep_screen{-1};
inline constexpr const char* kBatteryPercentKey = "bat_pct";
inline constexpr const char* kUiAntialiasKey = "ui_aa";
inline constexpr const char* kImageDitherKey = "img_dither";
inline constexpr const char* kLibraryListKey = "lib_list";
inline constexpr const char* kSleepScreenKey = "sleep_mode";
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
 * white. Enabled by default; per-pixel refresh routing still uses DU for binary updates.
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
 * Smooth image tones: covers, illustrations, photos and wallpapers are dithered to the panel's 16 grey levels
 * instead of being rounded to the nearest one, so gradients do not band and dark areas keep their detail
 * (see epd_dither.h). Text and UI are never dithered. On by default; read on every image draw, so it is served
 * from memory after the first call.
 */
inline bool MonoleafImageDither() {
    using namespace monoleaf_status_detail;
    int value = image_dither.load(std::memory_order_relaxed);
    if (value < 0) {
        Settings settings("monoleaf");
        value = settings.GetInt(kImageDitherKey, 1) != 0 ? 1 : 0;
        image_dither.store(value, std::memory_order_relaxed);
    }
    return value != 0;
}

inline void MonoleafSetImageDither(bool on) {
    using namespace monoleaf_status_detail;
    image_dither.store(on ? 1 : 0, std::memory_order_relaxed);
    Settings settings("monoleaf", true);
    settings.SetInt(kImageDitherKey, on ? 1 : 0);
}

/** The Library as a plain list of titles and authors instead of covers, in every Home layout. Off by default. */
inline bool MonoleafLibraryList() {
    using namespace monoleaf_status_detail;
    int value = library_list.load(std::memory_order_relaxed);
    if (value < 0) {
        Settings settings("monoleaf");
        value = settings.GetInt(kLibraryListKey, 0) != 0 ? 1 : 0;
        library_list.store(value, std::memory_order_relaxed);
    }
    return value != 0;
}

inline void MonoleafSetLibraryList(bool list) {
    using namespace monoleaf_status_detail;
    library_list.store(list ? 1 : 0, std::memory_order_relaxed);
    Settings settings("monoleaf", true);
    settings.SetInt(kLibraryListKey, list ? 1 : 0);
}

/** What the sleep screen shows. */
enum class MlSleepScreen : int {
    Monoleaf = 0,  // the date and the book that is being read
    Cover = 1,     // the cover of that book, as large as the screen allows
    Picture = 2,   // the picture chosen for sleep; Monoleaf while none is chosen
};

/** Picture until something else is chosen: as before there was a choice, when a picture alone decided. */
inline MlSleepScreen MonoleafSleepScreen() {
    using namespace monoleaf_status_detail;
    int value = sleep_screen.load(std::memory_order_relaxed);
    if (value < 0) {
        Settings settings("monoleaf");
        value = settings.GetInt(kSleepScreenKey, static_cast<int>(MlSleepScreen::Picture));
        if (value < static_cast<int>(MlSleepScreen::Monoleaf) || value > static_cast<int>(MlSleepScreen::Picture)) {
            value = static_cast<int>(MlSleepScreen::Picture);
        }
        sleep_screen.store(value, std::memory_order_relaxed);
    }
    return static_cast<MlSleepScreen>(value);
}

inline void MonoleafSetSleepScreen(MlSleepScreen mode) {
    using namespace monoleaf_status_detail;
    if (MonoleafSleepScreen() == mode) {
        return;
    }
    sleep_screen.store(static_cast<int>(mode), std::memory_order_relaxed);
    Settings settings("monoleaf", true);
    settings.SetInt(kSleepScreenKey, static_cast<int>(mode));
}

/** The dictionary to look words up in: its path below /Dictionaries, without the extension. Empty: the first by name. */
inline std::string MonoleafDictionary() {
    return Settings("monoleaf").GetString("dictionary");
}

inline void MonoleafSetDictionary(const std::string& set) {
    Settings settings("monoleaf", true);
    settings.SetString("dictionary", set);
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

// For display migrations, mark completion only after the values have been
// durably saved. A failed SD/NVS write must not lock in old binary preferences.
inline bool MonoleafDefaultsPending(const char* key) {
    Settings settings("monoleaf");
    return settings.GetInt(key, 0) == 0;
}

inline bool MonoleafMarkDefaultsApplied(const char* key) {
    Settings settings("monoleaf", true);
    return settings.SetInt(key, 1) && settings.Commit();
}

/** One-time correction for upgrades from the binary-UI test build. */
inline void MonoleafRestoreUiQuality() {
    if (!MonoleafDefaultsPending("d153q_uiaa")) {
        return;
    }
    using namespace monoleaf_status_detail;
    ui_antialias.store(1, std::memory_order_relaxed);
    Settings settings("monoleaf", true);
    if (settings.SetInt(kUiAntialiasKey, 1) && settings.Commit()) {
        MonoleafMarkDefaultsApplied("d153q_uiaa");
    }
}
