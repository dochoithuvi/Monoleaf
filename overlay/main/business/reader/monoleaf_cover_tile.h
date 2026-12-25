#pragma once

/**
 * @file monoleaf_cover_tile.h
 * @brief Monoleaf: a Library cover saved on the card at the size of its tile (SD_PATH_BOOK_CACHE/tiles).
 *
 * The saved cover of a book is larger than a Library tile: it had to be found through several folders, read whole and
 * scaled again after every start and every sleep, about 0.3 s for each book. A tile is read as it is shown. There is one
 * for each book, for the Library layout it was last made for. It can always be made again: a missing, damaged or outdated
 * one is simply not used. For worker tasks that hold an admitted SdAccessTransaction.
 */

#include <cstdint>
#include <string>
#include "business/reader/list_thumbnail_cache.h"

struct MlCoverTileKey {
    std::string path;
    uint64_t bytes;  // of the book, with its date: a replaced book has no tile yet
    int64_t mtime;
    int width, height;  // of the tile; the picture is smaller with ThumbnailFit::Contain
    ThumbnailFit fit;
};

bool MlCoverTileLoad(const MlCoverTileKey& key, RasterImage& out);
/** @brief Whether MlCoverTileLoad would find one, without reading the picture. */
bool MlCoverTileExists(const MlCoverTileKey& key);
bool MlCoverTileSave(const MlCoverTileKey& key, const RasterImage& image);
/** @brief The saved cover it was made from has changed or is gone. */
void MlCoverTileRemove(const std::string& path);
