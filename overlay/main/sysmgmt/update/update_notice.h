#pragma once
/**
 * @file update_notice.h
 * @brief When the quiet check for a new release may run. No platform code, so tools/test_update_notice.py runs it too.
 */
#include <cstdint>
#include <ctime>

namespace update_notice {

inline constexpr int64_t kDay = 24 * 60 * 60;
inline constexpr int64_t kSettleUs = 60 * 1000000LL;          // leave the start of the device alone
inline constexpr int64_t kInterruptedUs = 60 * 1000000LL;     // a book was opened meanwhile
inline constexpr int64_t kFailedUs = 60 * 60 * 1000000LL;     // no Internet, or GitHub refused
inline constexpr int64_t kClockSet = 1700000000;              // earlier means that the clock was never set

/** @brief The local calendar day of a clock value; 0 when the clock was never set. */
inline int64_t DayOf(int64_t clock) {
    const std::time_t value = static_cast<std::time_t>(clock);
    std::tm local{};
    if (clock < kClockSet || !localtime_r(&value, &local)) return 0;
    return (local.tm_year + 1900) * 1000LL + local.tm_yday;
}

/** @brief Once a calendar day, the first time it can: `last` and `today` are DayOf values, the uptimes microseconds. */
inline bool Due(int64_t last, int64_t today, int64_t uptime_us, int64_t not_before_us) {
    if (uptime_us < kSettleUs || uptime_us < not_before_us) return false;
    return today == 0 || last != today;  // without a clock not_before_us alone keeps it to once a day
}

}  // namespace update_notice
