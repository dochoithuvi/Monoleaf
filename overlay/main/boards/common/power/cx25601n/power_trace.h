#pragma once

#include <algorithm>
#include <cstdint>

/**
 * @file power_trace.h
 * @brief Monoleaf: splits battery samples into time awake and time in light sleep.
 *
 * The RTOS tick stops during light sleep and the microsecond clock does not, so the difference between them is the
 * time slept. Nothing runs during sleep, hence its cost is what the gauge's remaining charge lost across the gap.
 */
namespace power_trace {

inline constexpr int64_t kReportUs = 300LL * 1000000;
inline constexpr int64_t kMinSleepUs = 5LL * 1000000;  // shorter differences are scheduling noise

struct Awake {
    int64_t since_us = 0, until_us = 0;
    int64_t sum_ma = 0;
    int32_t lowest_ma = 0, highest_ma = 0;
    uint32_t samples = 0;
    uint32_t fast_cpu = 0;  // samples taken with the CPU above its idle clock
    uint16_t remaining_mah = 0;
};

struct Sleep {
    int64_t slept_us = 0;
    uint16_t before_mah = 0, after_mah = 0;
};

struct Reports {
    Awake awake;  // samples == 0: nothing to report
    Sleep sleep;  // slept_us == 0: nothing to report
};

class Trace {
public:
    /** @brief One reading on battery. drawn_ma: positive while the battery is being used. */
    Reports Add(int64_t now_us, int64_t tick_us, int32_t drawn_ma, uint16_t remaining_mah, bool fast_cpu) {
        Reports out;
        if (last_us_ != 0) {
            const int64_t slept = (now_us - last_us_) - (tick_us - last_tick_us_);
            if (slept >= kMinSleepUs) {
                out.awake = awake_;
                out.sleep = {slept, last_mah_, remaining_mah};
                awake_ = {};
            }
        }
        last_us_ = now_us;
        last_tick_us_ = tick_us;
        last_mah_ = remaining_mah;
        if (awake_.samples == 0) {
            awake_.since_us = now_us;
            awake_.lowest_ma = awake_.highest_ma = drawn_ma;
        }
        awake_.until_us = now_us;
        awake_.sum_ma += drawn_ma;
        awake_.lowest_ma = std::min(awake_.lowest_ma, drawn_ma);
        awake_.highest_ma = std::max(awake_.highest_ma, drawn_ma);
        awake_.fast_cpu += fast_cpu ? 1 : 0;
        awake_.remaining_mah = remaining_mah;
        ++awake_.samples;
        if (out.awake.samples == 0 && now_us - awake_.since_us >= kReportUs) {
            out.awake = awake_;
            awake_ = {};
        }
        return out;
    }

    /** @brief A charger is attached or the gauge did not answer: what was collected no longer adds up. */
    void Reset() { *this = Trace{}; }

private:
    Awake awake_;
    int64_t last_us_ = 0, last_tick_us_ = 0;
    uint16_t last_mah_ = 0;
};

}  // namespace power_trace
