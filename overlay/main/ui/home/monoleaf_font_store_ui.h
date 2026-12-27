#pragma once

/**
 * @file monoleaf_font_store_ui.h
 * @brief "Get fonts" and "Dictionaries": download them to the memory card.
 */
#include <lvgl.h>

/** @brief Screen factories for ScreenNavigateTo(); Back returns to the screen that opened them. */
lv_obj_t* MonoleafFontStore_Create();
lv_obj_t* MonoleafDictionaryStore_Create();
