#pragma once

#include <atomic>
#include <cstdint>
#include "business/reader/book_cover_sidecar.h"

struct MonoleafEpubJobResult {
    bool opened = false;
    bool cover_ready = false;
};

struct MonoleafEpubCoverOptions {
    const std::atomic<uint32_t>* generation = nullptr;
    uint32_t expected_generation = 0;
    const std::atomic<bool>* abort = nullptr;  // also ends a decode that is running
    bool decode_at_requested_size = false;
    ThumbnailFit fit = ThumbnailFit::Contain;  // Cover: exactly max_w x max_h, cropped evenly
};

// Open an EPUB once for title/author and, when requested, its cover. The cover is
// decoded at sidecar quality and scaled for the caller unless decode_at_requested_size
// is set; an existing adequate sidecar is reused when possible.
MonoleafEpubJobResult MonoleafLoadEpubMetadataAndCover(
    BookInfo& info, int max_w, int max_h, RasterImage* out,
    const MonoleafEpubCoverOptions& options = {});

// Deferred cover-sidecar generation for EPUB books.
bool MonoleafSaveEpubCoverSidecar(const char* book_path);
