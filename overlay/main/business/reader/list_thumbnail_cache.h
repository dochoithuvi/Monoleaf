#pragma once
#include "reader_types.h"

enum class ThumbnailFit : uint8_t {
    Contain, // 等比完整显示
    Cover,   // 居中裁切并铺满
};

/** @brief 从限额缓存复制匹配尺寸及文件版本的缩略图，未命中不读取 SD */
bool GetListThumbnail(const char* path, int width, int height, size_t bytes, int64_t mtime, RasterImage& out,
                      ThumbnailFit fit = ThumbnailFit::Contain);

/**
 * @brief Monoleaf: the kept thumbnail of a path whatever its file version, for the first frame of a page on the UI task.
 * Never touches the card and never makes other caches give up memory. The version is returned for a later check.
 */
bool GetListThumbnailNow(const char* path, int width, int height, RasterImage& out, ThumbnailFit fit, size_t& bytes,
                         int64_t& mtime);

/** @brief Monoleaf: whether thumbnails of this total size can be kept at the same time. */
bool ListThumbnailsFit(size_t total_bytes);

/** @brief 查询该文件版本是否已确认没有封面，不将临时读取失败视为无封面 */
bool ListThumbnailUnavailable(const char* path, size_t bytes, int64_t mtime);

/** @brief 缓存缩略图，空图表示已确认无封面；内存不足时淘汰或跳过 */
void CacheListThumbnail(const char* path, int width, int height, size_t bytes, int64_t mtime, const RasterImage& image,
                        ThumbnailFit fit = ThumbnailFit::Contain);

/** @brief 离页、待机或文件变更时释放缩略图预取缓存 */
void ClearListThumbnailCache();
