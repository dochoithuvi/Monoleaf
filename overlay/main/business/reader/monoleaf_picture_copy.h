#pragma once

/**
 * @file monoleaf_picture_copy.h
 * @brief Monoleaf: a picture of the wallpaper folder, decoded once and kept on the card at about the size of the panel
 *        (SD_PATH_BOOK_CACHE/pictures).
 *
 * The page of pictures, a single picture and the sleep screen each decoded the original file again: 1.1 to 1.7 s for a
 * PNG of the size of the panel. The kept copy is read in a fraction of that. It can always be made again: a copy that is
 * missing, cut short, damaged or of an older version of the file is not used, and the original is decoded as before.
 * At most kMlPictureCopyMax copies are kept; the oldest go first. Nothing here changes the picture itself.
 * For worker tasks; the functions that touch the card take their own SdAccessTransaction.
 */

#include <cstdint>
#include <string>
#include "business/reader/reader_types.h"
#include "infra/image/image_decode.h"

/** Within this box, whole: 862 x 1216 holds a 2:3 picture at the height of the panel, and stays under the 1 MB that the
 *  PNG decoder gives at most. */
constexpr int kMlPictureCopyW = 862;
constexpr int kMlPictureCopyH = 1216;
constexpr int kMlPictureCopyMax = 30;

struct MlPictureKey {
    std::string path;
    uint64_t bytes = 0;  // of the file, with its date: a replaced picture has no copy yet
    int64_t mtime = 0;
};

/** @brief The key of a file on the card; false when it is not there. */
bool MlPictureKeyOf(const char* path, MlPictureKey& key);

/** @brief The kept copy of this version of the file. Also for the sleep screen's task, which holds an SdAccessPermit. */
bool MlPictureCopyLoad(const MlPictureKey& key, RasterImage& out);
/** @brief Whether MlPictureCopyLoad would find one, without reading the pixels. */
bool MlPictureCopyExists(const MlPictureKey& key);
/** @brief Keep a copy; the oldest go when there are more than kMlPictureCopyMax. Not on a card that is being put away. */
bool MlPictureCopySave(const MlPictureKey& key, const RasterImage& image);
/** @brief The picture was deleted. */
void MlPictureCopyRemove(const std::string& path);

/**
 * @brief The picture at the size of the copy: the kept copy, or the original decoded and then kept.
 * @param from_copy set to whether the copy was used
 */
bool MlPictureLoad(const char* path, RasterImage& out, ImageDecodeCancelled cancelled = nullptr, void* context = nullptr,
                   ImageDecodeError* error = nullptr, StorageError* storage_error = nullptr, bool* from_copy = nullptr);

/** @brief Only make the copy, when there is none yet. True when one is there afterwards. */
bool MlPictureMakeCopy(const char* path, ImageDecodeCancelled cancelled = nullptr, void* context = nullptr);

/** @brief Whether decoding this file for a small picture would cost as much as decoding it whole (PNG). */
bool MlPictureDecodedWhole(const char* path);

/** @brief At most this much is cut from each side to fill the panel; a picture of another shape is shown whole. */
constexpr int kMlFillMaxCutPermille = 130;

/** @brief Does a picture of w x h fill a frame of max_w x max_h without losing more than kMlFillMaxCutPermille a side? */
bool MlFillsFrame(int w, int h, int max_w, int max_h);

/**
 * @brief For a screen of its own: the picture fills the frame, cut evenly, when MlFillsFrame; else it is whole and at most
 *        as large as the frame. `source` is not changed.
 * @return false when nothing could be made (memory)
 */
bool MlFitToScreen(const RasterImage& source, int max_w, int max_h, RasterImage& out);
