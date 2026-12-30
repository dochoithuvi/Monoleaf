#pragma once

/**
 * @file monoleaf_font_fallback.h
 * @brief Monoleaf 1.5.2: automatic fallback fonts for the reader. Characters the chosen reading font lacks are
 *        drawn with another font, without changing Reader → Font:
 *          - Thai: a font with Thai on the microSD card, else the built-in Noto Serif Thai;
 *          - Japanese: a font with kana and kanji on the microSD card (no Japanese font fits in the firmware);
 *          - Bengali (1.9.3): a font with Bengali letters on the microSD card;
 *          - Latin and Vietnamese: Readerly R, for a reading font that has none (for example a Thai-only font).
 *        Fonts are looked for in metalio/e-ink/fonts_ttf (.ttf/.otf; fonts copied elsewhere on the card are moved
 *        there by the book import).
 */
#include <cstddef>
#include <cstdint>

struct TtfRuntime;

/** @brief Noto Serif Thai Regular, Thai block only, kept in the application image (monoleaf_thai_font.cc). */
extern const uint8_t* const kMlThaiFallbackFont;
extern const size_t kMlThaiFallbackFontSize;

/**
 * @brief Add the fallback fonts a freshly opened reading font needs. Call before the font is published to the
 *        reader. Reads only the font tables it needs from the card; results are kept per file until it changes.
 * @param font         reading font from TtfRuntimeOpen
 * @param primary_path full path of that font file
 * @param spare        1.7.7: a font made ready next to the reading font: a new choice is saved, but the fonts on the card
 *                     are not looked through again for it a few seconds later
 * @return number of fallback fonts added
 */
int MlAttachReaderFallbacks(TtfRuntime* font, const char* primary_path, bool spare = false);

/**
 * @brief Monoleaf 1.5.8: choose the fallbacks for a reading font on the storage worker and keep the choice in
 *        SD_PATH_BOOK_CACHE, so that MlAttachReaderFallbacks on the UI thread only stats the reading font.
 *        Safe from any task; does nothing for a bitmap (.ef) font.
 * @param primary_path full path of the reading font file
 */
void MlPrewarmReaderFallbacks(const char* primary_path);

/** @brief Monoleaf 1.7.6: fonts were added to or deleted from the card: list them again when they are needed next. */
void MlForgetFontListing();

/** @brief Monoleaf 1.7.8: changes when a font that is opened now may get other fallbacks than one that is kept. */
unsigned MlReaderFallbackChoice();

/**
 * @brief Monoleaf 1.7.8: a reading font is used again without being opened: looks after its fallbacks in the way
 *        MlAttachReaderFallbacks does after a book was opened.
 */
void MlCheckReaderFallbacks(const char* primary_path);

/** @brief Monoleaf 1.7.8: the card is mounted again after sleep: MlPrewarmReaderFallbacks need not look through it again. */
void MlCardBackAfterSleep();
