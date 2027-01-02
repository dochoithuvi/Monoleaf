#pragma once

/**
 * @file monoleaf_library.h
 * @brief Monoleaf: "Thư viện" — every book on the card as a numbered list, six per page (option C).
 */
#include <cstddef>
#include <string>
#include <lvgl.h>

/** @brief Screen factory for ScreenNavigateTo. */
lv_obj_t* MonoleafLibrary_Create();

/**
 * @brief UI task, about once a second while Home is what is shown and its own covers are done: puts the covers of the
 *        Library's first page in memory, so that it opens with them, then makes the covers and titles that books on the
 *        card do not have yet, a book at a time. Does nothing when all is ready.
 */
void MonoleafLibrary_GetReady();
/** @brief UI task: Home is left, a book is opening or the device goes to sleep. Ends the work of GetReady(). */
void MonoleafLibrary_StopGettingReady();
void MonoleafLibrary_MakeRoomForBook();  // the same, and a long list leaves the memory

/** @brief The next MonoleafLibrary_Create starts with books (0), authors (1) or collections (2). */
void MonoleafLibrary_OpenList(int filter);

/**
 * @brief One book: "Books  Authors  Collections  Audio" across the page, in the same places on the Library and Audio pages.
 * @param selected drawn bold. @param cb gets the number of the word as user data. @param labels four, or nullptr.
 */
lv_obj_t* MonoleafLibrary_OneBookWords(lv_obj_t* root, int selected, lv_event_cb_t cb, lv_obj_t** labels);

/**
 * @brief The title and author of a book as the Library knows them, from memory only; false when they are not known (yet).
 *        Any task; never waits for the card. A replaced file keeps the old ones until the Library or the reader sees it.
 */
bool MonoleafLibrary_KnownBook(const std::string& path, std::string& title, std::string& author);
/** @brief The same for a worker that holds the card and knows the size of the file; reads the saved names when needed. */
bool MonoleafLibrary_ReadKnownBook(const std::string& path, size_t size, std::string& title, std::string& author);
/** @brief UI task: an open book gave its title and author. They are written to the card only when they are new. */
void MonoleafLibrary_NoteBook(const std::string& path, const std::string& title, const std::string& author);
