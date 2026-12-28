#pragma once
/**
 * @file monoleaf_kept_book.h
 * @brief Monoleaf: what the reader needs of the last book before it can show a page, kept in memory while it is closed.
 *
 * Most of the time between a tap on a book and its page went into reading the directory, the contents and the style sheets
 * of the file again, and the chapter up to the place that is read. The last book leaves these here when it is closed, and
 * Home has them read for the book it shows. No file stays open behind them, and they are only used for a file of the same
 * size and time. One book is held, and it is let go when memory is asked for.
 */
#include <cstdint>
#include <memory>
#include <string>
#include "epub_document.h"
#include "monoleaf_chapter_memo.h"

struct KeptBook {
    std::string path;
    uint64_t size = 0;  // of the file when it was read
    int64_t mtime = 0;
    std::unique_ptr<EpubDocument> epub;
    chapter_memo::Memos text;  // of the chapter that was read last

    KeptBook();
};

/** @brief A book is closed: it takes the place of the one that was kept. Too large a book is not kept. */
void KeepBook(std::unique_ptr<KeptBook> book);

/**
 * @brief The book at `path` is opened. Whatever is kept leaves its place, and is given back if it is this book.
 * @note Waits while just this book is being read by PrepareKeptBook(). The archive is open again when it is returned.
 */
std::unique_ptr<KeptBook> TakeKeptBook(const std::string& path, uint64_t size, int64_t mtime);

/** @brief Whether this book will open from memory. Does not look at the card, so the file may have changed. */
bool IsKeptBook(const std::string& path);

/** @brief Background task: reads the book at `path`, unless it is kept already. */
void PrepareKeptBook(const std::string& path);
