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
inline std::atomic<bool> whole{false};       // the next frame has everything its page shows
inline std::atomic<uint32_t> frames{0};      // frames given to the panel
inline std::atomic<int64_t> drawn_us{0};     // when the last of them was
inline std::atomic<int32_t> render_us{0};    // how long LVGL needed for it, layout included, and
inline std::atomic<int32_t> copy_us{0};      // how much of that was turning its pixels into the panel's

/** @brief For the time lines of the pages. */
inline int RenderMs() { return static_cast<int>(render_us.load() / 1000); }
inline int CopyMs() { return static_cast<int>(copy_us.load() / 1000); }

/** @brief UI task: wait at most `ms` from now. A hold that is already active is not made longer. */
inline void Begin(uint32_t ms) {
    const int64_t now = esp_timer_get_time();
    if (until_us.load() <= now) until_us.store(now + static_cast<int64_t>(ms) * 1000);
}

/** @brief UI task: draw at the next round. */
inline void End() { until_us.store(0); }

/**
 * @brief UI task: the next frame is complete. The panel then does not wait the 60 ms in which the status updates of a page
 *        that was just opened are merged with its first picture.
 */
inline void SetWhole(bool complete) { whole.store(complete); }
inline bool TakeWhole() { return whole.exchange(false); }

/** @brief UI task: a frame was given to the panel. */
inline void Drawn() {
    drawn_us.store(esp_timer_get_time());
    frames.fetch_add(1);
}

inline bool Active() {
    const int64_t until = until_us.load();
    return until != 0 && esp_timer_get_time() < until;
}

}  // namespace frame_hold
