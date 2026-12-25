#pragma once
/**
 * @file monoleaf_book_ready.h
 * @brief Monoleaf: while Home is shown, the book on it and the reading font are made ready for a tap.
 *
 * A book that was just left is still in memory (monoleaf_kept_book.h), and so is its font. After a start, and after the
 * card was mounted again, both are read here once, in the background.
 */
#include <string>

/**
 * @brief UI task, now and then while Home has nothing else to load.
 * @return true while it is at work; other things that can wait should do so
 */
bool MonoleafBookGetReady(const std::string& path);

/** @brief The background task is running and may have files of the card open. */
bool MonoleafBookGettingReady();
