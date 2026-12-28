#pragma once

#include <cstdint>
#include <lvgl.h>

/**
 * @brief Return a stable Monoleaf title font view at a supported size.
 * The view prefers the selected system font and retains the built-in font as fallback.
 * Returns nullptr for sizes that are not used by Monoleaf book titles.
 */
const lv_font_t* UiFontForSize(uint16_t size_px, bool emphasis);

/**
 * @brief Looks up the letters of the interface in the sizes its pages use, so that the first page after a start finds them
 *        in memory (monoleaf_glyph_lookup.h). Not for the UI task.
 */
void UiFontWarmLetters();
