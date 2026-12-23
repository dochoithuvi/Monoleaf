#pragma once

/**
 * @file monoleaf_font_store.h
 * @brief Monoleaf: fonts offered for download; read from the project's repository, saved to fonts_ttf on the card.
 *
 * Callbacks run on a worker task: post to the UI with ScreenLvAsync.
 */
#include <functional>
#include <string>
#include <vector>

#include "business/reader/monoleaf_font_catalog.h"

struct FontStorePage {
    bool ok = false;
    std::string error;                     ///< one sentence for the user when !ok
    std::vector<ml_fonts::Family> families;
    std::vector<uint8_t> installed;        ///< per family: every file is on the card with the listed size
};

struct FontStoreResult {
    bool ok = false;
    bool cancelled = false;
    std::string error;
};

/** @brief Read the list of fonts. False when the request could not be queued. */
bool FontStoreFetch(std::function<void(FontStorePage)> done);

/**
 * @brief Download the files of a family that the card does not have yet; one family at a time.
 * @param progress permille 0..1000 of the whole family
 */
bool FontStoreInstall(const ml_fonts::Family& family, std::function<void(int permille)> progress,
                      std::function<void(FontStoreResult)> done);

/** @brief Stop reading the list (safe from any task). A download continues. */
void FontStoreCancelFetch();

/** @brief Stop the download; files that are complete stay, the partial one is removed. */
void FontStoreCancelInstall();

/** @brief Whether a family is being downloaded. */
bool FontStoreBusy();
