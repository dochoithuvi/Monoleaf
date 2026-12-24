#pragma once

#include <cstdint>
#include <vector>

/**
 * @file monoleaf_cover_page.h
 * @brief Monoleaf: the order in which the covers of one Library page are loaded and handed to the screen.
 *
 * Every hand-over is a panel refresh of about half a second, so covers are collected: first those that load quickly,
 * all together, then those whose book has to be opened. While the first picture of the page still waits for its covers
 * (monoleaf_frame_hold.h) a hand-over costs no refresh, so each cover is handed over as it comes.
 * Without LVGL, so tools/test_library_covers.py runs it.
 */
namespace cover_page {

enum class Step {
    Stop,     // the page is gone, or the card is not available
    Nothing,  // no cover to show
    Ready,    // collected, waiting for flush()
    Later,    // needs the book opened; only answered when that was not allowed
};

inline constexpr int64_t kFlushUs = 700LL * 1000;  // longer than one refresh takes

/**
 * @brief Load `count` covers. load(index, may_open_book) answers a Step, flush() shows what was collected, held() tells
 *        whether the first picture still waits, and quick_done() is called once, when only books to open are left or none.
 * @return false when stopped.
 */
template <class Load, class Flush, class Clock, class Held, class QuickDone>
bool Run(int count, Load load, Flush flush, Clock now_us, Held held, QuickDone quick_done) {
    std::vector<int> slow;
    int64_t flushed_us = now_us();
    bool waiting = false;
    const auto show = [&] {
        if (waiting) {
            flush();
            flushed_us = now_us();
            waiting = false;
        }
    };
    const auto stop = [&] {
        show();  // standby or a missing card: the page is still there; a page that is gone ignores it
        return false;
    };
    for (int i = 0; i < count; ++i) {
        const Step step = load(i, false);
        if (step == Step::Stop) {
            stop();
            quick_done();
            return false;
        }
        if (step == Step::Later) slow.push_back(i);
        if (step == Step::Ready) waiting = true;
        if (held() || now_us() - flushed_us >= kFlushUs) show();
    }
    show();  // before the first book is opened: that takes a second or two
    quick_done();
    for (const int i : slow) {
        const Step step = load(i, true);
        if (step == Step::Stop) return stop();
        if (step == Step::Ready) waiting = true;
        if (now_us() - flushed_us >= kFlushUs) show();
    }
    show();
    return true;
}

}  // namespace cover_page
