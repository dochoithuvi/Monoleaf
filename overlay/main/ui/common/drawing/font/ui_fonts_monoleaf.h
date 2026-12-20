#pragma once

#include <cstdint>
#include <lvgl.h>

/**
 * @brief Return a stable Monoleaf title font view at a supported size.
 * The view prefers the selected system font and retains the built-in font as fallback.
 * Returns nullptr for sizes that are not used by Monoleaf book titles.
 */
const lv_font_t* UiFontForSize(uint16_t size_px, bool emphasis);
