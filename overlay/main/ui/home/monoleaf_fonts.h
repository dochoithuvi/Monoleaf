#pragma once

/**
 * @file monoleaf_fonts.h
 * @brief Monoleaf: Be Vietnam Pro fonts — UI font lookup and the reading fonts bundled in font_data.
 */
#include <lvgl.h>

/** @brief Text styles of the Monoleaf screens (sizes in panel pixels, see tools/build_font_data.py). */
enum class MlText {
    Caps,       // 23 px bold — small upper-case labels ("ĐANG ĐỌC")
    Meta,       // 25 px — secondary lines
    MetaBold,   // 25 px bold
    Body,       // 30 px — normal text
    BodyBold,   // 30 px bold
    Title,      // 34 px bold — list titles, buttons
    Key,        // 34 px — keyboard keys
    Hero,       // 42 px bold — book title on the home card
    HeroLight,  // 42 px — large regular text
    Page,       // 56 px bold — page titles ("THƯ VIỆN")
    Huge,       // 200 px bold digits — standby date
};

/** @brief Font for a Monoleaf text style; falls back to the stock UI fonts on an old font_data partition. */
const lv_font_t* MlFont(MlText style);

/** @brief true when font_data holds the Monoleaf (Be Vietnam Pro) fontpack. */
bool MlFontsBundled();

/**
 * @brief Copy the reading fonts stored in font_data (Be Vietnam Pro .ef and .ttf) to the SD card if missing,
 *        and switch the reader from the old default font to Be Vietnam Pro once. Storage task only.
 * @return number of files written
 */
int MlInstallBundledFonts();
