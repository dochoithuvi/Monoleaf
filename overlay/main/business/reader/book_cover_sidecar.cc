#include <algorithm>
#include <cerrno>
#include <cstring>
#include <new>
#include <string>
#include <utility>
#include <vector>
#include <esp_log.h>
#include <sys/stat.h>
#include <unistd.h>
#include "config.h"
#include "infra/image/image_decode.h"
#include "infra/image/image_geometry.h"
#include "infra/storage/file_write.h"
#include "infra/storage/sd_data_layout.h"
#include "infra/storage/sd_paths.h"
#include "book_cover_sidecar.h"
#include "business/reader/monoleaf_cover_memo.h"
#include "business/reader/monoleaf_cover_tile.h"
#include "book_library.h"
#include "ebook_document.h"
#include "epub_document.h"
#include "reader_image_budget.h"

static constexpr const char* TAG = "BookCoverSidecar";
static constexpr size_t kSidecarMaxFileBytes = 2 * 1024 * 1024;
static constexpr bool kGrayCover = BOARD_DISPLAY_GRAY_LEVELS > 2;

static bool IsUnderBooksDir(const char* path) {
    if (path == nullptr || path[0] == '\0') {
        return false;
    }
    const std::string prefix = std::string(SD_PATH_BOOKS) + "/";
    return std::strncmp(path, prefix.c_str(), prefix.size()) == 0;
}

static bool BuildSidecarPath(const char* book_path, char* out, size_t out_sz, bool gray_only = false) {
    if (book_path == nullptr || out == nullptr || out_sz == 0) {
        return false;
    }
    auto path = SdDataBookPath(book_path, ".a2l8");
    if (path.empty()) {
        return false;
    }
    if (!gray_only && access(path.c_str(), F_OK) != 0) {
        auto legacy = SdDataBookPath(book_path, ".a2i1");
        if (legacy.empty()) {
            return false;
        }
        if (access(legacy.c_str(), F_OK) == 0) {
            path = std::move(legacy);
        }
    }
    if (path.size() + 1 > out_sz) {
        return false;
    }
    std::memcpy(out, path.c_str(), path.size() + 1);
    return true;
}

static bool WriteSidecarBytes(const char* sidecar_path, const std::vector<uint8_t>& bytes) {
    if (sidecar_path == nullptr || bytes.empty() || bytes.size() > kSidecarMaxFileBytes) {
        return false;
    }
    return WriteFileAtomic(sidecar_path, bytes.data(), bytes.size());
}

// 仅当新图像素面积更大时覆盖（只升不降）
static bool ShouldUpgradeSidecar(const char* sidecar_path, int new_w, int new_h) {
    if (std::strstr(sidecar_path, ".a2i1") && access(sidecar_path, F_OK) == 0) {
        return false;
    }
    int old_w = 0;
    int old_h = 0;
    if (!PeekRasterFileSize(sidecar_path, &old_w, &old_h)) {
        return true;
    }
    const uint32_t old_area = static_cast<uint32_t>(old_w) * static_cast<uint32_t>(old_h);
    const uint32_t new_area = static_cast<uint32_t>(new_w) * static_cast<uint32_t>(new_h);
    return new_area > old_area;
}

bool BookCoverSidecarPath(const char* book_path, char* out, size_t out_sz) {
    if (!IsUnderBooksDir(book_path)) {
        return false;
    }
    return BuildSidecarPath(book_path, out, out_sz);
}

bool BookCoverSidecarAdequate(const char* book_path, int need_w, int need_h) {
    char sidecar[SD_FILE_PATH_CAPACITY];
    if (!BookCoverSidecarPath(book_path, sidecar, sizeof(sidecar))) {
        return false;
    }
    int w = 0;
    int h = 0;
    if (!PeekRasterFileSize(sidecar, &w, &h)) {
        return false;
    }
    if (!BookCoverLooksReal(w, h)) {
        return false;
    }
    if (std::strstr(sidecar, ".a2i1")) {
        return !kGrayCover;
    }
    return RasterCoversNeed(w, h, need_w, need_h);
}

bool SaveBookCoverSidecar(const char* book_path) {
    if (book_path == nullptr || book_path[0] == '\0') {
        return false;
    }
    if (!IsUnderBooksDir(book_path)) {
        ESP_LOGD(TAG, "sidecar skipped reason=outside_books_root");
        return false;
    }

    const BookFormat fmt = DetectFormatByPath(book_path);
    if (fmt != BookFormat::kEbook && fmt != BookFormat::kEpub) {
        return false;
    }

    struct stat st{};
    if (stat(book_path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
        ESP_LOGW(TAG, "sidecar skipped reason=unavailable_book");
        return false;
    }

    // 已有权威档足够则跳过 Open，加快二次进入
    if (BookCoverSidecarAdequate(book_path, kCoverSidecarTargetW, kCoverSidecarTargetH)) {
        ESP_LOGD(TAG, "sidecar retained reason=adequate");
        return true;
    }

    RasterImage l8;
    if (fmt == BookFormat::kEbook) {
        std::vector<uint8_t> bytes;
        if (!EbookDocument::PeekCoverImageBytes(book_path, bytes)) {
            if constexpr (!kGrayCover) {
                DeleteBookCoverSidecar(book_path);
            }
            ESP_LOGW(TAG, "sidecar cover extraction failed format=ebook");
            return false;
        }
        if (!kGrayCover && ValidateA2i1Bytes(bytes.data(), bytes.size())) {
            char sidecar[SD_FILE_PATH_CAPACITY];
            if (!BuildSidecarPath(book_path, sidecar, sizeof(sidecar))) {
                return false;
            }
            if (access(sidecar, F_OK) == 0) {
                return true;
            }
            const auto mono = SdDataBookPath(book_path, ".a2i1");
            if (mono.empty() || !WriteSidecarBytes(mono.c_str(), bytes)) {
                ESP_LOGW(TAG, "sidecar write failed format=a2i1 bytes=%u", static_cast<unsigned>(bytes.size()));
                return false;
            }
            return true;
        }
        if (!DecodeImageToL8(bytes.data(), bytes.size(), kCoverSidecarTargetW, kCoverSidecarTargetH, l8) || l8.empty()) {
            ESP_LOGW(TAG, "sidecar decode failed bytes=%u", static_cast<unsigned>(bytes.size()));
            return false;
        }
    } else {
        EpubDocument doc;
        if (!doc.Open(book_path, false)) {
            ESP_LOGW(TAG, "sidecar skipped reason=epub_open_failed");
            return false;
        }
        const bool ok = doc.DecodeCoverImageToL8(kCoverSidecarTargetW, kCoverSidecarTargetH, l8);
        doc.Close();
        if (!ok || l8.empty()) {
            if constexpr (!kGrayCover) {
                DeleteBookCoverSidecar(book_path);
            }
            ESP_LOGW(TAG, "sidecar cover extraction failed format=epub");
            return false;
        }
    }
    return SaveBookCoverSidecarFromL8(book_path, l8);
}

bool SaveBookCoverSidecarFromL8(const char* book_path, const RasterImage& l8) {
    if (book_path == nullptr || book_path[0] == '\0' || l8.empty() || !BookCoverLooksReal(l8.width, l8.height)) {
        return false;
    }
    if (!IsUnderBooksDir(book_path)) {
        return false;
    }
    char sidecar[SD_FILE_PATH_CAPACITY];
    // 灰阶封面单独写入 A2L8，旧 A2I1 仍可在提取或写入失败时使用。
    if (!BuildSidecarPath(book_path, sidecar, sizeof(sidecar), kGrayCover)) {
        return false;
    }
    if (!ShouldUpgradeSidecar(sidecar, l8.width, l8.height)) {
        ESP_LOGD(TAG, "sidecar retained width=%u height=%u", l8.width, l8.height);
        return true;
    }
    std::vector<uint8_t> file_bytes;
    if (!EncodeL8ToA2l8(l8, file_bytes) || !ValidateA2l8Bytes(file_bytes.data(), file_bytes.size())) {
        ESP_LOGW(TAG, "sidecar encode failed width=%u height=%u", l8.width, l8.height);
        return false;
    }
    if (!WriteSidecarBytes(sidecar, file_bytes)) {
        ESP_LOGW(TAG, "sidecar write failed bytes=%u", static_cast<unsigned>(file_bytes.size()));
        return false;
    }
    MlCoverTileRemove(book_path);  // made from the cover before
    ESP_LOGD(TAG, "sidecar saved bytes=%u width=%u height=%u", static_cast<unsigned>(file_bytes.size()), l8.width,
             l8.height);
    return true;
}

void DeleteBookCoverSidecar(const char* book_path) {
    char sidecar[SD_FILE_PATH_CAPACITY];
    if (!BookCoverSidecarPath(book_path, sidecar, sizeof(sidecar))) {
        return;
    }
    const auto remove_cover = [](const std::string& path) {
        if (unlink(path.c_str()) != 0 && errno != ENOENT) {
            ESP_LOGW(TAG, "operation=remove_cover stage=sidecar errno=%d", errno);
        }
        if (unlink((path + ".tmp").c_str()) != 0 && errno != ENOENT) {
            ESP_LOGW(TAG, "operation=remove_cover stage=temporary errno=%d", errno);
        }
    };
    remove_cover(sidecar);
    MlCoverTileRemove(book_path);
    // 灰阶屏升级过的书籍可能同时有两份缓存，云端替换整本书时一并作废。
    if (kGrayCover && !std::strstr(sidecar, ".a2i1")) {
        const auto legacy = SdDataBookPath(book_path, ".a2i1");
        if (!legacy.empty()) {
            remove_cover(legacy);
        }
    }
}

static bool CoverLoadCancelled(void* context) {
    const auto* abort = static_cast<const std::atomic<bool>*>(context);
    return abort && abort->load();
}

static bool LoadCoverFromDocument(BookInfo& info, RasterImage& auth_out, bool& unavailable,
                                   const std::atomic<bool>* abort) {
    unavailable = info.format == BookFormat::kTxt;
    auth_out.Reset();
    if (info.format == BookFormat::kEpub) {
        EpubDocument doc;
        if (!doc.Open(info.path.c_str(), false) || (abort && abort->load())) {
            return false;
        }
        if (!doc.Title().empty()) {
            info.title = doc.Title();
        }
        if (!doc.Author().empty()) {
            info.author = doc.Author();
        }
        if (doc.CoverHref().empty()) {
            unavailable = true;
            doc.Close();
            return false;
        }
        const bool ok = doc.DecodeCoverImageToL8(kCoverSidecarTargetW, kCoverSidecarTargetH, auth_out, abort);
        if (!ok) {
            auth_out.Reset();
            unavailable = doc.CoverHref().empty();  // what it names is no cover
        }
        doc.Close();
        return ok;
    }

    if (info.format == BookFormat::kEbook) {
        EbookDocument doc;
        if (!doc.Open(info.path.c_str()) || (abort && abort->load())) {
            return false;
        }
        if (!doc.Title().empty()) {
            info.title = doc.Title();
        }
        if (!doc.Author().empty()) {
            info.author = doc.Author();
        }
        std::vector<uint8_t> bytes;
        const bool ok =
            doc.LoadCoverBytes(bytes) && !bytes.empty() && !(abort && abort->load()) &&
            DecodeImageToL8(bytes.data(), bytes.size(), kCoverSidecarTargetW, kCoverSidecarTargetH, auth_out,
                            CoverLoadCancelled, const_cast<std::atomic<bool>*>(abort)) &&
            BookCoverLooksReal(auth_out.width, auth_out.height);
        if (!ok) {
            auth_out.Reset();
        }
        doc.Close();
        return ok;
    }

    return false;
}

static bool HasGrayPixels(const RasterImage& image) {
    return std::any_of(image.pixels.begin(), image.pixels.end(),
                       [](uint8_t value) { return value != 0 && value != 255; });
}

static bool FitBookCover(RasterImage& source, int max_w, int max_h, RasterImage& out,
                         ThumbnailFit fit, const std::atomic<bool>* abort) try {
    const bool fill = fit == ThumbnailFit::Cover;
    const bool binary = kGrayCover && !HasGrayPixels(source);
    if (!fill && !binary) {
        if ((source.width <= max_w && source.height <= max_h) || !ScaleRasterToFit(source, max_w, max_h, out)) {
            out = std::move(source);
        }
        return !out.empty();
    }

    int width = max_w;
    int height = max_h;
    if (!fill && !FitImageSize(source.width, source.height, max_w, max_h, &width, &height)) {
        return false;
    }
    if (!binary && source.width == width && source.height == height) {
        out = std::move(source);
        return true;
    }

    // 铺满时两轴采用相同的源像素步长，以图像中心为原点，保留裁切边界的分数权重。
    int step_x = source.width;
    int step_y = source.height;
    int dx = 2 * width;
    int dy = 2 * height;
    if (fill) {
        if (source.width * height <= source.height * width) {
            step_y = step_x;
            dy = dx;
        } else {
            step_x = step_y;
            dx = dy;
        }
    }
    // 缩小时按覆盖面积加权。放大时灰阶图按相邻像素插值，二值图至少覆盖两个像素以平滑抖点。
    const int half_w = std::max(step_x, binary ? dx : dx / 2);
    const int half_h = std::max(step_y, binary ? dy : dy / 2);
    out.pixels.resize(size_t(width) * height);
    // Monoleaf: the weights of a column are the same in every row, and a source row counts for up to a few rows of the
    // picture. Both are worked out once; the sums, and so the pixels, are those of adding up each pixel by itself.
    struct Column { int first, count; unsigned span; };
    std::vector<Column> columns(width);
    std::vector<uint32_t> weights;
    for (int x = 0; x < width; ++x) {
        const int cx = source.width * (dx / 2) + (2 * x + 1 - width) * step_x;
        const int left = std::max(0, cx - half_w);
        const int right = std::min(source.width * dx, cx + half_w);
        columns[x] = {left / dx, 0, static_cast<unsigned>(right - left)};
        for (int sx = left / dx; sx * dx < right; ++sx) {
            weights.push_back(std::min(right, (sx + 1) * dx) - std::max(left, sx * dx));
            ++columns[x].count;
        }
    }
    std::vector<uint32_t> last_row(width), sums(width);
    int last_sy = -1;
    for (int y = 0; y < height; ++y) {
        if (abort && abort->load()) {
            out.Reset();
            return false;
        }
        const int cy = source.height * (dy / 2) + (2 * y + 1 - height) * step_y;
        const int top = std::max(0, cy - half_h);
        const int bottom = std::min(source.height * dy, cy + half_h);
        std::fill(sums.begin(), sums.end(), 0);
        for (int sy = top / dy; sy * dy < bottom; ++sy) {
            const unsigned rows = std::min(bottom, (sy + 1) * dy) - std::max(top, sy * dy);
            if (sy != last_sy) {
                const auto* row = source.pixels.data() + size_t(sy) * source.width;
                const uint32_t* weight = weights.data();
                for (int x = 0; x < width; ++x) {
                    uint32_t row_sum = 0;
                    const auto* pixel = row + columns[x].first;
                    for (int n = columns[x].count; n > 0; --n) row_sum += *pixel++ * *weight++;
                    last_row[x] = row_sum;
                }
                last_sy = sy;
            }
            for (int x = 0; x < width; ++x) sums[x] += last_row[x] * rows;
        }
        for (int x = 0; x < width; ++x) {
            const unsigned area = columns[x].span * static_cast<unsigned>(bottom - top);
            out.pixels[size_t(y) * width + x] = (sums[x] + area / 2) / area;
        }
    }
    out.width = width;
    out.height = height;
    out.BindDsc();
    return true;
} catch (const std::bad_alloc&) {
    ESP_LOGW(TAG, "operation=scale_cover result=no_memory fallback=placeholder");
    out.Reset();
    return false;
}

bool BookCoverFitImage(RasterImage& source, int max_w, int max_h, RasterImage& out, ThumbnailFit fit) {
    return max_w > 0 && max_h > 0 && !source.empty() && FitBookCover(source, max_w, max_h, out, fit, nullptr);
}

// 达到旁路尺寸上限或原图为二值时，重新提取无法提高分辨率。
static bool SavedCoverIsEnough(const RasterImage& source, int max_w, int max_h, ThumbnailFit fit) {
    const bool enough = fit == ThumbnailFit::Cover ? source.width >= max_w && source.height >= max_h
                                                   : RasterCoversNeed(source.width, source.height, max_w, max_h);
    return enough || source.width >= kCoverSidecarTargetW || source.height >= kCoverSidecarTargetH ||
           !HasGrayPixels(source);
}

bool BookCoverLoadSaved(const char* book_path, int max_w, int max_h, RasterImage& out, ThumbnailFit fit,
                        const std::atomic<bool>* abort) {
    out.Reset();
    char sidecar[SD_FILE_PATH_CAPACITY];
    RasterImage source;
    return kGrayCover && max_w > 0 && max_h > 0 && IsUnderBooksDir(book_path) &&
           BuildSidecarPath(book_path, sidecar, sizeof(sidecar), true) && access(sidecar, R_OK) == 0 &&
           DecodeImageFileToL8(sidecar, kCoverSidecarTargetW, kCoverSidecarTargetH, source, CoverLoadCancelled,
                               const_cast<std::atomic<bool>*>(abort)) &&
           !source.empty() && BookCoverLooksReal(source.width, source.height) && SavedCoverIsEnough(source, max_w, max_h, fit) &&
           FitBookCover(source, max_w, max_h, out, fit, abort) && !out.empty();
}

bool BookCoverLoader_LoadBookDetailCover(BookInfo& info, int max_w, int max_h, RasterImage& out,
                                        ThumbnailFit fit, const std::atomic<bool>* abort) {
    out.Reset();
    if (max_w <= 0 || max_h <= 0 || info.path.empty() || (abort && abort->load())) {
        return false;
    }
    if (ListThumbnailUnavailable(info.path.c_str(), info.file_size, info.mtime)) {
        return false;
    }

    // 文件解码中途失败时可能已分配部分像素，不能将其作为完整封面回退。
    const auto decode = [abort](const char* path, int width, int height, RasterImage& image) {
        if (DecodeImageFileToL8(path, width, height, image, CoverLoadCancelled,
                                const_cast<std::atomic<bool>*>(abort)) && !image.empty()) {
            return true;
        }
        image.Reset();
        return false;
    };
    char sidecar[SD_FILE_PATH_CAPACITY];
    const bool in_library = IsUnderBooksDir(info.path.c_str());
    RasterImage source;
    if constexpr (kGrayCover) {
        if (in_library && BuildSidecarPath(info.path.c_str(), sidecar, sizeof(sidecar), true) &&
            access(sidecar, R_OK) == 0 &&
            decode(sidecar, kCoverSidecarTargetW, kCoverSidecarTargetH, source)) {
            if (!BookCoverLooksReal(source.width, source.height)) {
                source.Reset();
                DeleteBookCoverSidecar(info.path.c_str());  // saved by a version that took a line for a cover
            } else if (SavedCoverIsEnough(source, max_w, max_h, fit)) {
                return FitBookCover(source, max_w, max_h, out, fit, abort);
            }
        }
    } else if (BookCoverSidecarAdequate(info.path.c_str(), max_w, max_h) &&
               BookCoverSidecarPath(info.path.c_str(), sidecar, sizeof(sidecar)) &&
               decode(sidecar, max_w, max_h, out)) {
        return true;
    }
    if (abort && abort->load()) {
        return false;
    }

    // 旁路仅保存完整封面。提取失败或原书封面更小时，仍从已有旁路生成目标尺寸。
    // Monoleaf 1.5.8: do not open the book again for a cover it does not have (or that failed in this mount), nor
    // for a small cover whose saved copy is already at the book's own size. Library pages asked for an unsupported
    // cover about every 18 s, and small covers were decoded again on every page.
    MlCoverMemoEntry memo;
    const bool remembered = MlCoverMemoFind(info.path, info.file_size, info.mtime, memo);
    const bool skip_document = remembered && (MlCoverMemoSkipDecode(memo) ||
                                              (!source.empty() && MlCoverMemoSavedIsFull(memo, source.width,
                                                                                         source.height)));
    RasterImage auth;
    bool unavailable = remembered && MlCoverMemoSkipDecode(memo) && source.empty();
    const bool loaded = !skip_document && LoadCoverFromDocument(info, auth, unavailable, abort);
    if (abort && abort->load()) {
        return false;
    }
    if (!skip_document && info.format != BookFormat::kTxt) {
        if (loaded && !auth.empty()) {
            MlCoverMemoNoteDecoded(info.path, info.file_size, info.mtime, auth.width, auth.height,
                                   kCoverSidecarTargetW, kCoverSidecarTargetH);
        } else if (info.format == BookFormat::kEpub || info.format == BookFormat::kEbook) {
            MlCoverMemoNoteFailed(info.path, info.file_size, info.mtime, unavailable);
        }
    }
    if (loaded && !auth.empty() && auth.pixels.size() > source.pixels.size()) {
        SaveBookCoverSidecarFromL8(info.path.c_str(), auth);
        source = std::move(auth);
    }
    if (kGrayCover && source.empty() && in_library) {
        const auto legacy = SdDataBookPath(info.path.c_str(), ".a2i1");
        if (!legacy.empty() && access(legacy.c_str(), R_OK) == 0) {
            decode(legacy.c_str(), kCoverSidecarTargetW, kCoverSidecarTargetH, source);
        }
    }
    if (!source.empty()) {
        return FitBookCover(source, max_w, max_h, out, fit, abort);
    }
    if (unavailable && !(abort && abort->load())) {
        CacheListThumbnail(info.path.c_str(), max_w, max_h, info.file_size, info.mtime, out, fit);
        ESP_LOGD(TAG, "book has no embedded cover format=%u", static_cast<unsigned>(info.format));
    }
    return false;
}
