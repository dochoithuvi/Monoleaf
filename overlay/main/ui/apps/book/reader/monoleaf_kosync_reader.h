#pragma once

/**
 * @file monoleaf_kosync_reader.h
 * @brief Monoleaf: connects the reader to KOReader sync (push on close, offer a jump on open). LVGL thread only.
 */

/** @brief A book finished opening: fetch the synced position and offer to jump if another device is ahead. */
void MonoleafKosyncOnBookOpened();
/** @brief The reader session is about to close: upload the current position. */
void MonoleafKosyncOnBookClosing();
