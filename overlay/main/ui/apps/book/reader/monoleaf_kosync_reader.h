#pragma once

/**
 * @file monoleaf_kosync_reader.h
 * @brief Monoleaf: connects the reader to KOReader sync (push on close, automatically pull on open). LVGL thread only.
 */

/** @brief A book finished opening: fetch and apply the remote position if the user has not navigated yet. */
void MonoleafKosyncOnBookOpened();
/** @brief The reader session is about to close: upload the current position. */
void MonoleafKosyncOnBookClosing();

/** @brief Track accepted reader navigation to guard against late pull results. */
void MonoleafKosyncOnReaderNavigation();

/** @brief An open, untouched book may retry one offline pull when the network is ready. LVGL lock required. */
void MonoleafKosyncOnNetworkReady();
