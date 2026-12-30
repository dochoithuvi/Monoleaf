#pragma once

#include <atomic>
#include <cstdint>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

/**
 * @file monoleaf_picture_first.h
 * @brief Monoleaf: what is saved for the reader waits until the page that was asked for can be seen.
 *
 * Writing a setting stops both cores while the flash is busy. The font that was chosen, the place in the book and the
 * reading time were saved just while the text of that same choice was laid out and drawn, which then took about twice as
 * long (log of the 1.9.3 trial). Nothing is lost by saving them a moment later. Every wait has an end of its own, so a
 * picture that never comes delays nothing for longer than that.
 */
namespace picture_first {

inline constexpr uint32_t kDrawMs = 600;    // the text is there and only has to be drawn
inline constexpr uint32_t kPanelMs = 1200;  // the panel shows it; a picture before it may have to end first
inline constexpr uint32_t kMostMs = 1500;   // one wait, however many taps follow each other

inline std::atomic<int64_t> coming_until_us{0};  // the page is being made or drawn
inline std::atomic<int64_t> seen_until_us{0};    // the panel has it, and is not done

/** @brief UI task: a page of text comes within `ms`. */
inline void Coming(uint32_t ms) { coming_until_us.store(esp_timer_get_time() + static_cast<int64_t>(ms) * 1000); }

/** @brief UI task: a frame is about to be given to the panel. */
inline void Given() {
    const int64_t now = esp_timer_get_time();
    if (coming_until_us.load() > now) {
        seen_until_us.store(now + static_cast<int64_t>(kPanelMs) * 1000);
    }
    coming_until_us.store(0);
}

/** @brief Panel task: the last frame it was given is on the panel. */
inline void Seen() { seen_until_us.store(0); }

/** @brief UI task: the book is closed, or the reader goes to sleep. */
inline void Cancel() {
    coming_until_us.store(0);
    seen_until_us.store(0);
}

inline bool Drawing() { return coming_until_us.load() > esp_timer_get_time(); }
inline bool Showing() { return Drawing() || seen_until_us.load() > esp_timer_get_time(); }

/** @brief Storage task, before it writes to the card. Holds nothing meanwhile. Returns how long it was, in us. */
template <class Pending>
int64_t Wait(Pending pending) {
    const int64_t from = esp_timer_get_time();
    while (pending() && esp_timer_get_time() - from < static_cast<int64_t>(kMostMs) * 1000) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return esp_timer_get_time() - from;
}
inline int64_t WaitDrawn() { return Wait(Drawing); }
/** @brief Storage task, before it writes a setting: the panel cannot begin while the flash is being written either. */
inline int64_t WaitSeen() { return Wait(Showing); }

}  // namespace picture_first
