#include "monoleaf_epub_jobs.h"

#include <utility>
#include <esp_log.h>
#include <esp_timer.h>
#include "epub_document.h"
#include "infra/image/image_decode.h"
#include "infra/storage/sd_paths.h"
#include "reader_image_budget.h"

static constexpr const char* TAG = "MonoleafEpubJobs";

namespace {
bool EpubCoverGenerationChanged(const MonoleafEpubCoverOptions& options) {
    return (options.abort && options.abort->load()) ||
           (options.generation && options.generation->load() != options.expected_generation);
}
}  // namespace

MonoleafEpubJobResult MonoleafLoadEpubMetadataAndCover(
    BookInfo& info, int max_w, int max_h, RasterImage* out,
    const MonoleafEpubCoverOptions& options) {
    MonoleafEpubJobResult result;
    struct TimingGuard {
        const MonoleafEpubJobResult* result;
        int64_t started_us = esp_timer_get_time();
        ~TimingGuard() {
            const int64_t duration_us = esp_timer_get_time() - started_us;
            if (duration_us >= 100000) {
                ESP_LOGW(TAG, "operation=epub_job opened=%d cover=%d duration_ms=%lld", result->opened ? 1 : 0,
                         result->cover_ready ? 1 : 0, static_cast<long long>(duration_us / 1000));
            }
        }
    } timing_guard{&result};

    if (info.path.empty() || max_w <= 0 || max_h <= 0) {
        return result;
    }
    if (out) {
        out->Reset();
    }

    EpubDocument doc;
    if (!doc.Open(info.path.c_str(), false)) {
        return result;
    }
    result.opened = true;
    if (!doc.Title().empty()) {
        info.title = doc.Title();
    }
    info.author = doc.Author();

    if (out) {
        const bool fill = options.fit == ThumbnailFit::Cover;
        char sidecar[SD_FILE_PATH_CAPACITY];
        RasterImage saved;
        if (BookCoverSidecarAdequate(info.path.c_str(), max_w, max_h) &&
            BookCoverSidecarPath(info.path.c_str(), sidecar, sizeof(sidecar)) &&
            (fill ? DecodeImageFileToL8(sidecar, kCoverSidecarTargetW, kCoverSidecarTargetH, saved) &&
                        BookCoverFitImage(saved, max_w, max_h, *out, options.fit)
                  : DecodeImageFileToL8(sidecar, max_w, max_h, *out)) &&
            !out->empty()) {
            doc.Close();
            if (EpubCoverGenerationChanged(options)) {
                out->Reset();
                return result;
            }
            result.cover_ready = true;
            return result;
        }
        out->Reset();

        RasterImage auth;
        const int decode_w = options.decode_at_requested_size ? max_w : kCoverSidecarTargetW;
        const int decode_h = options.decode_at_requested_size ? max_h : kCoverSidecarTargetH;
        const bool decoded = doc.DecodeCoverImageToL8(decode_w, decode_h, auth, options.abort);
        doc.Close();
        if (!decoded || auth.empty()) {
            return result;
        }
        if (EpubCoverGenerationChanged(options)) {
            out->Reset();
            return result;
        }
        SaveBookCoverSidecarFromL8(info.path.c_str(), auth);
        if (fill) {
            if (!BookCoverFitImage(auth, max_w, max_h, *out, options.fit)) {
                out->Reset();
            }
        } else if (options.decode_at_requested_size) {
            *out = std::move(auth);
        } else if (!ScaleRasterToFit(auth, max_w, max_h, *out)) {
            out->Reset();
        }
        out->BindDsc();
        result.cover_ready = !out->empty();
    } else {
        doc.Close();
    }
    return result;
}

bool MonoleafSaveEpubCoverSidecar(const char* book_path) {
    if (!book_path || !book_path[0]) {
        return false;
    }
    BookInfo info;
    info.path = book_path;
    info.format = BookFormat::kEpub;
    RasterImage cover;
    const auto result = MonoleafLoadEpubMetadataAndCover(info, kCoverSidecarTargetW, kCoverSidecarTargetH, &cover);
    return result.cover_ready;
}
