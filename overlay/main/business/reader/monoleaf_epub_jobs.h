#pragma once

#include "business/reader/book_cover_sidecar.h"

struct MonoleafEpubJobResult {
    bool opened = false;
    bool cover_ready = false;
};

// Open an EPUB once for title/author and, when requested, its cover. The cover is
// decoded at sidecar quality and scaled for the caller; an existing adequate
// sidecar is reused when possible.
MonoleafEpubJobResult MonoleafLoadEpubMetadataAndCover(BookInfo& info, int max_w, int max_h, RasterImage* out);

// Deferred cover-sidecar generation for EPUB books.
bool MonoleafSaveEpubCoverSidecar(const char* book_path);
