#pragma once

/**
 * @file monoleaf_cover_memo.h
 * @brief Monoleaf 1.5.8: what the last full decode of each book's cover gave, kept in the book cache
 *        (SD_PATH_BOOK_CACHE/ml_cover_memo.tsv) so that Home, the library and the shelf do not open the book and
 *        decode its cover again at every start, every return to Home or every library page.
 *        Entries are keyed by the book's path, size and date, so a replaced book is decoded again.
 *        Find/Note calls are for worker tasks that hold an admitted SdAccessTransaction; MlCoverMemoKnownMissing is
 *        for the UI thread and never waits.
 */

#include <cstdint>
#include <string>

struct MlCoverMemoEntry {
    char kind = 0;  // 'f' failed once, 'n' no cover this firmware can read, 's' the book's own cover is w x h (small)
    int w = 0, h = 0;
    bool failed_this_mount = false;  // 'f' recorded since the card was last mounted
};

/** @brief The memo for this version of the book, if any. */
bool MlCoverMemoFind(const std::string& path, uint64_t bytes, int64_t mtime, MlCoverMemoEntry& out);

/** @brief True when decoding the book's cover again cannot give anything new right now. */
bool MlCoverMemoSkipDecode(const MlCoverMemoEntry& entry);

/** @brief True when a saved cover of `have_w` x `have_h` is as sharp as a new decode of this book would be. */
bool MlCoverMemoSavedIsFull(const MlCoverMemoEntry& entry, int have_w, int have_h);

/** @brief A decode at most `max_w` x `max_h` gave `w` x `h`: remember a small cover, forget anything else. */
void MlCoverMemoNoteDecoded(const std::string& path, uint64_t bytes, int64_t mtime, int w, int h, int max_w,
                            int max_h);

/**
 * @brief A decode of the book's cover gave nothing. `definite` (the book names no cover) is remembered at once; any
 *        other failure is skipped until the card is mounted again, and remembered on the second failure. A failure
 *        while memory is short is not remembered.
 */
void MlCoverMemoNoteFailed(const std::string& path, uint64_t bytes, int64_t mtime, bool definite);

/** @brief UI thread: a worker already found that the book has no readable cover. Never waits for the card. */
bool MlCoverMemoKnownMissing(const std::string& path);
