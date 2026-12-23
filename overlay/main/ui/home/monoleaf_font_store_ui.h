#pragma once

/**
 * @file monoleaf_font_store_ui.h
 * @brief "Get fonts": download reading fonts to the memory card.
 */
#include <lvgl.h>

/** @brief Screen factory for ScreenNavigateTo(); Back returns to the screen that opened it. */
lv_obj_t* MonoleafFontStore_Create();
