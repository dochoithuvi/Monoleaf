#pragma once
/**
 * @file update_notice.h
 * @brief When the quiet check for a new release may run. No platform code, so tools/test_update_notice.py runs it too.
 */
#include <cstdint>

namespace update_notice {

inline constexpr int64_t kDay = 24 * 60 * 60;
inline constexpr int64_t kSettleUs = 60 * 1000000LL;          // leave the start of the device alone
inline constexpr int64_t kInterruptedUs = 60 * 1000000LL;     // a book was opened meanwhile
inline constexpr int64_t kFailedUs = 60 * 60 * 1000000LL;     // no Internet, or GitHub refused
inline constexpr int64_t kClockSet = 1700000000;              // earlier means that the clock was never set

/** @brief Seconds of the last answer (0: never), the clock, and the two uptimes in microseconds. */
inline bool Due(int64_t last, int64_t clock, int64_t uptime_us, int64_t not_before_us) {
    if (uptime_us < kSettleUs || uptime_us < not_before_us) return false;
    if (clock < kClockSet || last <= 0) return true;  // not_before_us still keeps it to once a day
    return clock < last || clock - last >= kDay;
}

}  // namespace update_notice
