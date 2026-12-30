#pragma once
/**
 * @file monoleaf_step_pace.h
 * @brief Monoleaf: when a tap on - or + is laid out: at once, or a moment later together with the next taps.
 *
 * A picture that is on its way keeps the panel for 0.7 s. One tap is seen soonest when its work starts at once. With two
 * quick ones the picture of the first is then under way when the second comes, which has to wait for the panel. So a finger
 * that was quick the last time gets the moment again. No LVGL or SDK here: tools/test_step_pace.py runs it on the host.
 */
#include <cstdint>

class StepPace {
public:
    static constexpr uint32_t kNowMs = 1, kStepMs = 90;
    static constexpr int64_t kQuickUs = 300 * 1000;   // the second of two taps that belong together
    static constexpr int64_t kApartUs = 1000 * 1000;  // the picture of the tap before was looked at

    /**
     * @brief A tap at `now_us`.
     * @param under_way the change before it is not on the panel yet: nothing new can be shown before that
     * @return how long to wait for another one, in ms
     */
    uint32_t Tap(int64_t now_us, bool under_way) {
        const int64_t since = last_us_ ? now_us - last_us_ : kApartUs;
        last_us_ = now_us;
        if (since >= kApartUs) {
            quick_ = quick_ && taps_ > 1;  // a single tap in between: no longer in a hurry
            taps_ = 1;
        } else {
            ++taps_;
            quick_ = quick_ || since <= kQuickUs;
        }
        return under_way || quick_ ? kStepMs : kNowMs;
    }

private:
    int64_t last_us_ = 0;
    int taps_ = 0;
    bool quick_ = false;
};
