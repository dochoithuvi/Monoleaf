#pragma once

/**
 * @file monoleaf_kosync_reader.h
 * @brief Monoleaf: connects the reader to KOReader sync. LVGL thread only.
 *
 * Open: fetch the synced position and jump there by itself when another device read further (a short note says so).
 * Reading: upload the position in the background every few minutes when it changed, so the other device is close
 * even when Monoleaf goes to standby or switches off without leaving the book. Close: upload the position.
 */

/** @brief A book finished opening: fetch the synced position and jump if another device is ahead. */
void MonoleafKosyncOnBookOpened();
/** @brief The reader session is about to close: upload the current position. */
void MonoleafKosyncOnBookClosing();
/** @brief The device is switching off with a book open: upload the position if the network is already up. */
void MonoleafKosyncOnPowerOff();
