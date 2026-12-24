#pragma once

/**
 * @file monoleaf_library.h
 * @brief Monoleaf: "Thư viện" — every book on the card as a numbered list, six per page (option C).
 */
#include <lvgl.h>

/** @brief Screen factory for ScreenNavigateTo. */
lv_obj_t* MonoleafLibrary_Create();

/** @brief The next MonoleafLibrary_Create starts with books (0), authors (1) or collections (2). */
void MonoleafLibrary_OpenList(int filter);

/**
 * @brief One book: "Books  Authors  Collections  Audio" across the page, in the same places on the Library and Audio pages.
 * @param selected drawn bold. @param cb gets the number of the word as user data. @param labels four, or nullptr.
 */
lv_obj_t* MonoleafLibrary_OneBookWords(lv_obj_t* root, int selected, lv_event_cb_t cb, lv_obj_t** labels);
