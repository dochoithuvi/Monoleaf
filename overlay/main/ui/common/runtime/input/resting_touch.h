#pragma once

#include <cstdint>
#include <cstdlib>

/**
 * @file resting_touch.h
 * @brief Monoleaf: tells a finger in use from a contact that only rests on the glass.
 *
 * Every pressed sample counted as input, so a thumb on the edge or a case touching the panel kept the CPU at its
 * reading clock and light sleep away for as long as it stayed. A contact that has not moved for kRestUs is still
 * delivered as a touch, but no longer counts as somebody using the device.
 */
class RestingTouch {
public:
    static constexpr int64_t kRestUs = 15LL * 1000000;  // far beyond any long press
    static constexpr int kMovePx = 16;                  // sensor jitter of a still finger stays below this

    /** @return true while this pressed sample counts as user activity. */
    bool Pressed(int x, int y, int64_t now_us) {
        if (!down_ || std::abs(x - x_) > kMovePx || std::abs(y - y_) > kMovePx) {
            down_ = true;
            x_ = x;
            y_ = y;
            since_us_ = now_us;
        }
        return now_us - since_us_ < kRestUs;
    }

    void Released() { down_ = false; }

private:
    bool down_ = false;
    int x_ = 0, y_ = 0;
    int64_t since_us_ = 0;
};
