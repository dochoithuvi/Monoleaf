#pragma once

#include <atomic>
#include <cstdint>
#include <esp_log.h>
#include <esp_timer.h>

/**
 * @file monoleaf_frame_hold.h
 * @brief Monoleaf: a page asks the screen to wait a moment for what it is about to show.
 *
 * A panel refresh takes about 0.7 s and nothing else is drawn meanwhile, so a page that is drawn without its covers
 * shows them a whole refresh later. While a hold is active the periodic drawing waits; it always ends by itself, and
 * standby, start-up and full refreshes do not look at it.
 */
namespace frame_hold {

inline std::atomic<int64_t> until_us{0};
inline std::atomic<bool> whole{false};       // the next frame has everything its page shows
inline std::atomic<uint32_t> frames{0};      // frames given to the panel
inline std::atomic<int64_t> drawn_us{0};     // when the last of them was
inline std::atomic<int32_t> render_us{0};    // how long LVGL needed for it, layout included, and
inline std::atomic<int32_t> copy_us{0};      // how much of that was turning its pixels into the panel's
inline std::atomic<int32_t> area_percent{0}; // how much of the screen it changed

/** @brief For the time lines of the pages. */
inline int RenderMs() { return static_cast<int>(render_us.load() / 1000); }
inline int CopyMs() { return static_cast<int>(copy_us.load() / 1000); }
inline int AreaPercent() { return static_cast<int>(area_percent.load()); }

/** @brief UI task: wait at most `ms` from now. A hold that is already active is not made longer. */
inline void Begin(uint32_t ms) {
    const int64_t now = esp_timer_get_time();
    if (until_us.load() <= now) until_us.store(now + static_cast<int64_t>(ms) * 1000);
}

/**
 * @brief UI task: one more change to the page that is waited for: wait at least `ms` from now, but not past `most_us`.
 *        Without a hold this does nothing.
 */
inline void Extend(uint32_t ms, int64_t most_us) {
    const int64_t now = esp_timer_get_time(), until = until_us.load();
    if (until <= now) return;
    const int64_t wanted = now + static_cast<int64_t>(ms) * 1000;
    const int64_t longer = wanted < most_us ? wanted : most_us;
    if (longer > until) until_us.store(longer);
}

/** @brief UI task: a new page waits at most `ms` from now, whatever the page before it was still waiting for. */
inline void Restart(uint32_t ms) { until_us.store(esp_timer_get_time() + static_cast<int64_t>(ms) * 1000); }

/** @brief UI task: draw at the next round. */
inline void End() { until_us.store(0); }

/**
 * @brief UI task: a page that goes away ends the wait it asked for, `own` being until_us after its Begin(). The next page
 *        is there before the old one is deleted, and its wait must stay.
 */
inline void EndOwn(int64_t own) {
    if (own != 0) until_us.compare_exchange_strong(own, 0);
}

/**
 * @brief UI task: the next frame is complete. The panel then does not wait the 60 ms in which the status updates of a page
 *        that was just opened are merged with its first picture.
 */
inline void SetWhole(bool complete) { whole.store(complete); }
inline bool TakeWhole() { return whole.exchange(false); }

// UI task: the part of the screen the frame changes, in its order left, top, right, bottom.
inline int changed[4] = {};
inline bool changed_new = true;
inline int64_t changed_pixels = 0;

/** @brief UI task: one of the areas of the frame that is being drawn. */
inline void AddChanged(int x1, int y1, int x2, int y2) {
    if (changed_new) changed_pixels = 0;
    changed_pixels += static_cast<int64_t>(x2 - x1 + 1) * (y2 - y1 + 1);
    if (changed_new) {
        changed[0] = x1, changed[1] = y1, changed[2] = x2, changed[3] = y2;
        changed_new = false;
        return;
    }
    if (x1 < changed[0]) changed[0] = x1;
    if (y1 < changed[1]) changed[1] = y1;
    if (x2 > changed[2]) changed[2] = x2;
    if (y2 > changed[3]) changed[3] = y2;
}

/**
 * @brief UI task: a page had to wait for the panel, which was still showing the frame before it. Says which one that was,
 *        for a page that is slow only now and then.
 */
inline void LogWait(const char* tag, int64_t waited_us) {
    if (waited_us >= 100000) {
        ESP_LOGI(tag, "perf waited for the panel ms=%d frame=%d,%d-%d,%d drawn_ago=%d", static_cast<int>(waited_us / 1000),
                 changed[0], changed[1], changed[2], changed[3],
                 static_cast<int>((esp_timer_get_time() - drawn_us.load()) / 1000));
    }
}

/** @brief UI task: a frame was given to the panel. */
inline void Drawn() {
    changed_new = true;
    drawn_us.store(esp_timer_get_time());
    frames.fetch_add(1);
}

inline bool Active() {
    const int64_t until = until_us.load();
    return until != 0 && esp_timer_get_time() < until;
}

}  // namespace frame_hold
