// Monoleaf 1.5.8: remembered cover decode results (business/reader/monoleaf_cover_memo.cc), with host stubs.
#include <cassert>
#include <cstdio>
#include <string>
#include "business/reader/monoleaf_cover_memo.h"
#include "esp_heap_caps.h"

static unsigned g_mount = 1;
static size_t g_psram = 8u << 20;
unsigned SdAccessMountGeneration() { return g_mount; }
size_t heap_caps_get_largest_free_block(uint32_t) { return g_psram; }

int main(int argc, char** argv) {
    assert(argc == 2);
    const std::string phase = argv[1];
    const std::string gif = "/sdcard/metalio/e-ink/books/gif-cover.epub";
    const std::string small = "/sdcard/metalio/e-ink/books/small-cover.epub";
    const std::string none = "/sdcard/metalio/e-ink/books/no-cover.epub";
    MlCoverMemoEntry e;
    if (phase == "first") {
        // An unsupported cover fails once: skipped for the rest of this mount, not yet for good.
        assert(!MlCoverMemoFind(gif, 1000, 50, e));
        MlCoverMemoNoteFailed(gif, 1000, 50, false);
        assert(MlCoverMemoFind(gif, 1000, 50, e) && e.kind == 'f' && MlCoverMemoSkipDecode(e));
        assert(MlCoverMemoKnownMissing(gif));
        // A book that names no cover is remembered at once.
        MlCoverMemoNoteFailed(none, 2000, 60, true);
        assert(MlCoverMemoFind(none, 2000, 60, e) && e.kind == 'n' && MlCoverMemoSkipDecode(e));
        // A failure while memory is short is not remembered.
        g_psram = 1u << 20;
        MlCoverMemoNoteFailed("/sdcard/oom.epub", 10, 1, false);
        assert(!MlCoverMemoFind("/sdcard/oom.epub", 10, 1, e));
        g_psram = 8u << 20;
        // A small cover: its saved copy at full size is enough, a smaller one is not.
        MlCoverMemoNoteDecoded(small, 3000, 70, 300, 450, 416, 592);
        assert(MlCoverMemoFind(small, 3000, 70, e) && e.kind == 's' && !MlCoverMemoSkipDecode(e));
        assert(MlCoverMemoSavedIsFull(e, 300, 450) && !MlCoverMemoSavedIsFull(e, 200, 300));
        // A decode that filled the frame is not "small"; a frame-sized decode forgets nothing else.
        MlCoverMemoNoteDecoded("/sdcard/big.epub", 9, 9, 416, 592, 416, 592);
        assert(!MlCoverMemoFind("/sdcard/big.epub", 9, 9, e));
        // A replaced book (other size or date) is decoded again.
        assert(!MlCoverMemoFind(gif, 1001, 50, e) && !MlCoverMemoFind(gif, 1000, 51, e));
    } else if (phase == "remount") {
        // Next start: the once-failed cover is tried once more, and a second failure makes it permanent.
        g_mount = 2;
        assert(!MlCoverMemoKnownMissing(gif));  // not matched to the file in this mount yet
        assert(MlCoverMemoFind(gif, 1000, 50, e) && e.kind == 'f' && !MlCoverMemoSkipDecode(e));
        MlCoverMemoNoteFailed(gif, 1000, 50, false);
        assert(MlCoverMemoFind(gif, 1000, 50, e) && e.kind == 'n' && MlCoverMemoSkipDecode(e));
        assert(MlCoverMemoFind(none, 2000, 60, e) && e.kind == 'n');
        assert(MlCoverMemoFind(small, 3000, 70, e) && e.kind == 's' && e.w == 300 && e.h == 450);
        assert(MlCoverMemoKnownMissing(gif) && MlCoverMemoKnownMissing(none) && !MlCoverMemoKnownMissing(small));
    } else {
        return 2;
    }
    std::printf("cover memo phase %s ok\n", phase.c_str());
    return 0;
}
