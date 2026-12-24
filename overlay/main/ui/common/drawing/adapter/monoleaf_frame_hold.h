#pragma once

#include <atomic>
#include <cstdint>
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

/** @brief UI task: wait at most `ms` from now. A hold that is already active is not made longer. */
inline void Begin(uint32_t ms) {
    const int64_t now = esp_timer_get_time();
    if (until_us.load() <= now) until_us.store(now + static_cast<int64_t>(ms) * 1000);
}

/** @brief UI task: draw at the next round. */
inline void End() { until_us.store(0); }

inline bool Active() {
    const int64_t until = until_us.load();
    return until != 0 && esp_timer_get_time() < until;
}

}  // namespace frame_hold
