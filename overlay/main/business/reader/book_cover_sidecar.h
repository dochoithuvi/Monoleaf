#pragma once

#include <atomic>
#include <cstddef>
#include "list_thumbnail_cache.h"

// 封面缓存按书籍相对路径标识保存，灰阶屏优先使用 .a2l8，保留 .a2i1 作为回退。

/** @brief 生成集中封面缓存路径，兼容 A2L8 和 A2I1；失败返回 false。 */
bool BookCoverSidecarPath(const char* book_path, char* out, size_t out_sz);

/** @brief 查询封面缓存的编码和尺寸是否满足当前面板及显示区域要求。 */
bool BookCoverSidecarAdequate(const char* book_path, int need_w, int need_h);

/** @brief 从 EPUB 或 EBOOK 提取并原子保存封面，灰阶屏单独写入 A2L8。 */
bool SaveBookCoverSidecar(const char* book_path);

/** @brief 保存已解码的 L8 封面，仅在尺寸更大时覆盖已有缓存。 */
bool SaveBookCoverSidecarFromL8(const char* book_path, const RasterImage& l8);

/** @brief 删除封面缓存；路径无效或无文件时直接返回。 */
void DeleteBookCoverSidecar(const char* book_path);

/** @brief 按指定布局加载封面，铺满时直接生成目标尺寸的居中裁切图，支持协作取消。 */
bool BookCoverLoader_LoadBookDetailCover(BookInfo& info, int max_w, int max_h, RasterImage& out,
                                        ThumbnailFit fit, const std::atomic<bool>* abort = nullptr);

/**
 * @brief Monoleaf: the saved cover of a book at the size of its frame, with one search on the card. False when there is
 *        none or a new decode of the book could be sharper; BookCoverLoader_LoadBookDetailCover handles these.
 */
bool BookCoverLoadSaved(const char* book_path, int max_w, int max_h, RasterImage& out, ThumbnailFit fit,
                        const std::atomic<bool>* abort = nullptr);

/**
 * @brief Monoleaf: whether a picture of this size can be the cover of a book. Some books name a thin line of their
 *        decoration as their cover; that is no cover.
 */
constexpr bool BookCoverLooksReal(int width, int height) {
    return width > 0 && height > 0 && width <= 5 * height && height <= 5 * width;
}

/** @brief Bring a decoded cover to the size of its frame: whole (Contain) or filling it, cropped evenly (Cover). */
bool BookCoverFitImage(RasterImage& source, int max_w, int max_h, RasterImage& out, ThumbnailFit fit);
