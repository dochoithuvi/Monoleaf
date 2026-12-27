#pragma once

#include <cstdint>

/**
 * @file monoleaf_wake_frame.h
 * @brief Monoleaf: the picture that standby covers.
 *
 * Until the card is mounted and the fonts are open again nothing can be drawn, a third of a second after the wake key, and
 * the panel needs 0.7 s more. The panel therefore gets the page back as it was, as soon as it has power and with the refresh
 * that ends every standby. What is drawn after that only changes what did, such as the clock.
 */

/** @brief UI task, before standby draws its own picture: keep what is in the render buffer. */
void EpdKeepWakeFrame();

/** @brief Any task: a frame that was kept is of no use any more. One the panel has already got is not affected. */
void EpdDropWakeFrame();

/**
 * @brief Any task, once the power and the bus of the panel are back: give it the frame.
 * @param key_us when the key that ended standby was handled, for the log
 * @return false when none is kept
 */
bool EpdShowWakeFrame(int64_t key_us);

/** @brief The panel has got the frame, and nothing that was drawn after it yet. */
bool EpdWakeFrameShown();
