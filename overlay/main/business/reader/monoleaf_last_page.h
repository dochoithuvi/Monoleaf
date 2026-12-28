#pragma once
/**
 * @file monoleaf_last_page.h
 * @brief Monoleaf: the page a book was left on is kept as a picture, and opening the book shows it at once.
 *
 * Until the page of a book is read, laid out and drawn again more than a second has passed, 0.7 s of it for the panel alone.
 * So the page that was seen last is shown first, and the real one is prepared behind it. It looks the same, and then there is
 * nothing left to draw.
 *
 * A picture is only used for the file, the position and the settings it was drawn with. One is held in memory, of the book
 * that was closed last or that Home shows. The others are on the card (SD_PATH_BOOK_CACHE/pages), one for each book in a
 * fixed number of small files. All of them can be lost at any time: the book then opens as it did without them.
 */
#include <cstdint>
#include <memory>
#include <string>
#include "business/reader/book_bookmarks.h"
#include "infra/image/raster_image.h"

struct LastPage {
    std::string path;   // of the book,
    uint64_t size = 0;  // and its file when the page was drawn
    int64_t mtime = 0;
    uint64_t look = 0;  // the settings the page was drawn with, as one number
    BookSourcePosition at;  // where the page begins: the position that is saved for the book
    std::string title, percent, pages;  // what stood around the text; empty when it was not known
    RasterImage picture;
};

/** @brief UI task: a book is closed while this page is on the screen. SaveLastPage() has to follow. */
void KeepLastPage(std::unique_ptr<LastPage> page);

/** @brief Background task with a stack for the card: packs the page that was kept and writes it. */
void SaveLastPage();

/** @brief UI task: the page of this book if it is in memory and was drawn with this look. The card is not asked. */
std::unique_ptr<LastPage> FindLastPage(const std::string& path, uint64_t look);

/** @brief Background task: the page from the card, if the book is still the same and was not moved on since. */
std::unique_ptr<LastPage> LoadLastPage(const std::string& path, uint64_t look);

/** @brief Background task: Home shows this book. Its page is read into memory. */
void PrepareLastPage(const std::string& path);

/** @brief The book does not open on this page any more. */
void ForgetLastPage(const std::string& path);

/** @brief Background task: the book is deleted, and so is its page on the card. */
void RemoveLastPage(const std::string& path);
