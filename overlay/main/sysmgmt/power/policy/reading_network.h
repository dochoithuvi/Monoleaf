#pragma once

#include <cstdint>

/**
 * @file reading_network.h
 * @brief Monoleaf: how long Wi-Fi may stay on while a book is open and nothing uses it. Plain logic, no device calls.
 *
 * Everywhere else Wi-Fi stops a while after the last touch. In a book every page turn is a touch, so Wi-Fi and the
 * fast processor clock that goes with it stayed on for as long as someone read. While a book is open the time counts
 * from when it was opened, and is short once a request has ended. Whatever needs the network starts it again.
 */
class ReadingNetwork {
public:
    /** After a request: enough for the next one in line, and for the clock to be set over a new connection. */
    static constexpr int64_t kAfterUseUs = 5LL * 1000 * 1000;

    void BookOpened(int64_t now_us, int64_t grace_us) { until_us_ = Mark(now_us + grace_us); }
    void BookClosed() { until_us_ = 0; }
    /** The last network request ended, whatever came of it. */
    void NetworkReleased(int64_t now_us) {
        if (BookOpen()) until_us_ = Mark(now_us + kAfterUseUs);
    }
    bool BookOpen() const { return until_us_ != 0; }
    /** Only with a book open. */
    bool MayStayOn(int64_t now_us) const { return now_us < until_us_; }

private:
    static int64_t Mark(int64_t us) { return us != 0 ? us : 1; }  // 0 means no book is open
    int64_t until_us_ = 0;
};
