#pragma once

/**
 * @file monoleaf_font_store.h
 * @brief Monoleaf: fonts and dictionaries offered for download; read from the project's repository and saved to the
 * card, fonts to fonts_ttf and dictionaries to /Dictionaries.
 *
 * Callbacks run on a worker task: post to the UI with ScreenLvAsync.
 */
#include <functional>
#include <string>
#include <vector>

#include "business/reader/monoleaf_font_catalog.h"

using ml_fonts::Shelf;

/** @brief The folder of the StarDict sets, downloaded or copied by hand. */
const char* DictionaryFolder();

struct FontStorePage {
    bool ok = false;
    std::string error;                     ///< one sentence for the user when !ok
    std::vector<ml_fonts::Family> families;
    std::vector<uint8_t> installed;        ///< per family: every file is on the card with the listed size
    std::string used;                      ///< dictionaries: the set that words are looked up in, as Family::set
    bool offline = false;                  ///< dictionaries: only the sets on the card, the list could not be read
};

struct FontStoreResult {
    bool ok = false;
    bool cancelled = false;
    std::string error;
};

/**
 * @brief Read the list. The sets on the card that are not in it follow it: those copied by hand can be chosen too.
 * False when the request could not be queued.
 * @param chosen dictionaries: the set the owner chose, empty for the first one by name
 */
bool FontStoreFetch(Shelf shelf, const std::string& chosen, std::function<void(FontStorePage)> done);

/**
 * @brief Download the files of a family that the card does not have yet; one family at a time, of either shelf.
 * @param progress permille 0..1000 of the whole family
 */
bool FontStoreInstall(Shelf shelf, const ml_fonts::Family& family, std::function<void(int permille)> progress,
                      std::function<void(FontStoreResult)> done);

/** @brief Stop reading the list (safe from any task). A download continues. */
void FontStoreCancelFetch();

/** @brief Stop the download; files that are complete stay, the partial one is removed. */
void FontStoreCancelInstall();

/** @brief Whether a family is being downloaded. */
bool FontStoreBusy();
