#pragma once

/**
 * @file monoleaf_kosync_reader.h
 * @brief Monoleaf: connects the reader to KOReader sync (automatically pull on open; push while reading, on close and at power-off). LVGL thread only.
 */

/** @brief A book finished opening: fetch and apply the remote position if the user has not navigated yet. */
void MonoleafKosyncOnBookOpened();
/** @brief The reader session is about to close: upload the current position. */
void MonoleafKosyncOnBookClosing();
/** @brief Switching off with a book open: upload the position only if the network is connected right now. */
void MonoleafKosyncOnPowerOff();

/** @brief A bookmark of the open book was added or removed: send it with the next upload, when that is set up. */
void MonoleafKosyncOnBookmarksChanged();

/** @brief Track accepted reader navigation to guard against late pull results. */
void MonoleafKosyncOnReaderNavigation();

/** @brief An open, untouched book may retry one offline pull when the network is ready. LVGL lock required. */
void MonoleafKosyncOnNetworkReady();
