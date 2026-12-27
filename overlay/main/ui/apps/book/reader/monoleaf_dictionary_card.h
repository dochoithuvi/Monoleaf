#pragma once

/**
 * @file monoleaf_dictionary_card.h
 * @brief Monoleaf: hold a word of the page for 0.6 s to see what the dictionary on the card says about it. UI task only.
 *
 * Without a StarDict set in /Dictionaries nothing here does anything: a held finger acts as it always did.
 */
#include <lvgl.h>

/** @brief Look for a dictionary on the Storage worker; each time a book is opened and after another set was chosen. */
void DictionaryLookForFiles();

/** @brief Watch the reading area for a held finger. */
void DictionaryAttachHold(lv_obj_t* content);
void DictionaryDetachHold(lv_obj_t* content);

/** @brief The touch that ends now was held on a word: it must not turn the page as well. */
bool DictionaryTookTouch();

/** @brief Close the card and drop an answer that is still on its way. */
void CloseDictionaryCard();

/** @brief A card is open, or its word is being looked up. */
bool DictionaryCardActive();
