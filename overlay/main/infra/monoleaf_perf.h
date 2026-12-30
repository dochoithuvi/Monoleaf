#pragma once
// Monoleaf 1.5.8 trace: low-cost timing counters for the UI thread, reader page work and panel updates.
// Recording is a few relaxed atomics, safe from any task (never from an ISR). One summary is printed at
// most every 30 s, only when something was recorded, so the runtime log stays readable.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <utility>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>

namespace mlperf {

enum class Stat : unsigned {
    UiLockWait,       // LvAdapterEpdiy::Tick waiting for the display lock
    UiRound,          // one Tick round under the lock (input, pending work, LVGL timers)
    UiTimers,         // lv_timer_handler (layout + render) inside a round
    UiCallbackWait,   // ScreenLvAsync message: queued -> started
    UiCallbackRun,    // ScreenLvAsync message run time
    UiCompletionRun,  // ScreenCompleteWork apply time (book open result, reader runtime poll)
    PageQueue,        // reader page: navigation requested -> preparation task started
    PageWork,         // reader page: navigation + raster in the worker
    PageTotal,        // reader page: requested -> published on the UI thread
    EpdGuardWait,     // Draw waiting for the UI render guard and the flash gate
    EpdPowerUp,       // panel rails on (only when they were off)
    EpdScan,          // waveform scan, including recovery
    EpdFeed,          // of the scan: the feeders of both cores computing, added up (at most twice the scan)
    EpdPowerDown,     // panel rails off
    EpdTotal,         // whole Draw
    TapBook,          // from a tap to the finished picture: a book is opened
    TapText,          // another font, size or spacing, until the text is there
    TapSheet,         // the reading menu, or another tab or page of it
    TapSettings,      // Settings, or a page of it
    TapLibrary,       // the Library, or another page of it
    TapWord,          // the dictionary, from the end of the hold
    TapWake,          // from the wake key to the first picture after standby
    kCount
};

// Samples above this many milliseconds are counted as "slow" in the summary.
inline constexpr uint32_t kSlowMs[static_cast<unsigned>(Stat::kCount)] = {
    20, 100, 100, 200, 20, 20, 50, 300, 500, 50, 50, 1000, 1000, 50, 1500, 1000, 1000, 1000, 1000, 1000, 1000, 1000};

inline constexpr const char* kNames[static_cast<unsigned>(Stat::kCount)] = {
    "lock_wait", "round", "lv_timers", "cb_wait", "cb_run", "completion", "queue", "work", "total",
    "guard_wait", "power_up", "scan", "feed", "power_down", "draw", "book", "text", "sheet", "settings", "library", "word", "wake"};

struct Bucket {
    std::atomic<uint32_t> n{0};
    std::atomic<uint32_t> sum_ms{0};
    std::atomic<uint32_t> max_ms{0};
    std::atomic<uint32_t> slow{0};
};

inline Bucket g_buckets[static_cast<unsigned>(Stat::kCount)];
inline std::atomic<int64_t> g_window_start_us{0};
inline std::atomic<uint32_t> g_refreshes{0};  // panel updates since the last battery line
inline std::atomic<int64_t> g_wake_us{0};     // when the key that ended standby was handled

// Monoleaf 1.7.8: what the slowest reader page of the window was made of. A slow page also has a line of its own, but the
// lines of several slow ones in a row are left out. UI thread only, like the summary.
struct SlowestPage {
    int64_t at_us = 0, total_us = 0, queue_us = 0, navigation_us = 0, raster_us = 0, fonts_us = 0;
    int kind = 0, stage = 0;
    unsigned font_reads = 0;
    const char* wait = "none";  // a literal
};
inline SlowestPage g_slowest_page;

inline void RecordPage(const SlowestPage& page) {
    if (page.total_us > g_slowest_page.total_us) {
        g_slowest_page = page;
    }
}

inline void Record(Stat stat, int64_t duration_us) {
    if (duration_us < 0) {
        return;
    }
    const auto index = static_cast<unsigned>(stat);
    if (index >= static_cast<unsigned>(Stat::kCount)) {
        return;
    }
    const uint32_t ms = static_cast<uint32_t>(duration_us > int64_t(UINT32_MAX) * 1000 ? UINT32_MAX
                                                                                      : (duration_us + 500) / 1000);
    auto& bucket = g_buckets[index];
    bucket.n.fetch_add(1, std::memory_order_relaxed);
    bucket.sum_ms.fetch_add(ms, std::memory_order_relaxed);
    uint32_t seen = bucket.max_ms.load(std::memory_order_relaxed);
    while (ms > seen && !bucket.max_ms.compare_exchange_weak(seen, ms, std::memory_order_relaxed)) {
    }
    if (ms > kSlowMs[index]) {
        bucket.slow.fetch_add(1, std::memory_order_relaxed);
    }
}

// Appends "name n/avg/max/slow" for each stat in [first, last] that has samples. Returns false if none had any.
inline bool FormatGroup(char* out, size_t capacity, Stat first, Stat last, uint32_t* slow_total = nullptr) {
    size_t used = 0;
    bool any = false;
    out[0] = '\0';
    for (unsigned i = static_cast<unsigned>(first); i <= static_cast<unsigned>(last); ++i) {
        auto& bucket = g_buckets[i];
        const uint32_t n = bucket.n.exchange(0, std::memory_order_relaxed);
        const uint32_t sum = bucket.sum_ms.exchange(0, std::memory_order_relaxed);
        const uint32_t max = bucket.max_ms.exchange(0, std::memory_order_relaxed);
        const uint32_t slow = bucket.slow.exchange(0, std::memory_order_relaxed);
        if (slow_total) {
            *slow_total += slow;
        }
        if (n == 0 || used >= capacity) {
            continue;
        }
        any = true;
        const int written = std::snprintf(out + used, capacity - used, "%s%s=%u/%u/%u/%u", used ? " " : "",
                                          kNames[i], static_cast<unsigned>(n), static_cast<unsigned>(sum / n),
                                          static_cast<unsigned>(max), static_cast<unsigned>(slow));
        if (written > 0) {
            used += static_cast<size_t>(written);
        }
    }
    return any;
}

// 1.5.8 release: one summary every 5 minutes (was 30 s on the trace build), to keep the card log small.
inline constexpr int64_t kWindowUs = 300LL * 1000 * 1000;

// True when a summary is due (cheap; lets the caller take the panel render guard only when needed).
inline bool ReportDue() {
    const int64_t start = g_window_start_us.load(std::memory_order_relaxed);
    return start == 0 || esp_timer_get_time() - start >= kWindowUs;
}

// Call from one task only (the LVGL tick). Prints at most once per 30 s, and only after activity.
// Never while the panel is scanning: walking the heaps and writing the log then starved the LCD line feed
// (1.5.8 test build: "line buffer underrun" -> clear + GC16, seen as a double flash). The report waits for idle.
inline void ReportIfDue(bool panel_busy) {
    const int64_t now = esp_timer_get_time();
    int64_t start = g_window_start_us.load(std::memory_order_relaxed);
    if (start == 0) {
        g_window_start_us.store(now, std::memory_order_relaxed);
        return;
    }
    if (now - start < kWindowUs || panel_busy) {
        return;
    }
    g_window_start_us.store(now, std::memory_order_relaxed);
    char ui[256], page[160], epd[256], taps[256];
    uint32_t ui_slow = 0;
    const bool has_ui = FormatGroup(ui, sizeof(ui), Stat::UiLockWait, Stat::UiCompletionRun, &ui_slow);
    const bool has_page = FormatGroup(page, sizeof(page), Stat::PageQueue, Stat::PageTotal);
    const bool has_epd = FormatGroup(epd, sizeof(epd), Stat::EpdGuardWait, Stat::EpdTotal);
    const bool has_taps = FormatGroup(taps, sizeof(taps), Stat::TapBook, Stat::TapWake);
    // Idle UI rounds alone are not worth a line; report when pages or panel work happened, or the UI was slow.
    if (!has_page && !has_epd && !has_taps && ui_slow == 0) {
        return;
    }
    const unsigned window_s = static_cast<unsigned>((now - start) / 1000000);
    ESP_LOGI("MlPerf", "window=%us fields=n/avg_ms/max_ms/slow", window_s);
    if (has_ui) {
        ESP_LOGI("MlPerf", "ui %s", ui);
    }
    if (has_page) {
        ESP_LOGI("MlPerf", "page %s", page);
        const auto slowest = std::exchange(g_slowest_page, {});
        if (slowest.total_us > 0) {
            const auto ms = [](int64_t us) { return static_cast<int>(us / 1000); };
            ESP_LOGI("MlPerf",
                     "slowest page total=%dms kind=%d queue=%d navigation=%d raster=%d fonts=%u/%d wait=%s stage=%d ago=%ds",
                     ms(slowest.total_us), slowest.kind, ms(slowest.queue_us), ms(slowest.navigation_us),
                     ms(slowest.raster_us), slowest.font_reads, ms(slowest.fonts_us), slowest.wait, slowest.stage,
                     static_cast<int>((now - slowest.at_us) / 1000000));
        }
    }
    if (has_epd) {
        ESP_LOGI("MlPerf", "epd %s", epd);
    }
    if (has_taps) {
        ESP_LOGI("MlPerf", "tap to picture %s", taps);  // slow: more than a second
    }
    // Only the small internal heaps are walked for a largest block; PSRAM reports free/min, as the system monitor.
    ESP_LOGI("MlPerf", "mem dma free=%uK min=%uK largest=%uK internal free=%uK psram free=%uK min=%uK",
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL) / 1024),
             static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL) / 1024),
             static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL) / 1024),
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024),
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
             static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM) / 1024));
}

}  // namespace mlperf
