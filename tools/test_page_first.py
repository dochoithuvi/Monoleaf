"""1.7.7: a jump shows the wanted page before the pages of its chapter are counted.

The real reading session (book_session*.cc, the page files, the HTML reader and the line breaking) is compiled on the host
over a made-up EPUB. Every jump is compared with what counting the whole chapter first gives. No device timing claim.
"""
import re
import subprocess
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
ROOT = REPO / "overlay/main"
READER = ROOT / "business/reader"

STUBS = {
    "config.h": "#define BOARD_READER_AA_STRENGTH_DEFAULT 2\n#define BOARD_READER_LINE_SPACING_PERCENT 50\n"
                "#define BOARD_READER_PARA_GAP_DEFAULT 0\n",
    "book_read_error.h": "#pragma once\n#include <cstdint>\nenum class BookReadError : uint8_t { kNone, kFileIo, kInvalidData, "
                         "kUnsupported, kNoMemory, kCacheIo, kCancelled };\n",
    "lvgl.h": r"""#pragma once
#include <cstdint>
#include <cstddef>
using lv_coord_t = int32_t;
struct lv_font_t { int line_height = 40, base_line = 8; int wide = 20; };
struct lv_font_glyph_dsc_t { const lv_font_t* resolved_font = nullptr; uint16_t adv_w = 0, box_w = 0, box_h = 0; int16_t ofs_x = 0, ofs_y = 0; uint32_t cp = 0; };
inline bool lv_font_get_glyph_dsc(const lv_font_t* f, lv_font_glyph_dsc_t* d, uint32_t cp, uint32_t) {
    *d = {}; d->resolved_font = f; d->cp = cp; d->adv_w = f->wide / 2 + cp % 7; d->box_w = cp == ' ' ? 0 : d->adv_w - 1; d->box_h = 20; return true; }
inline uint16_t lv_font_get_glyph_width(const lv_font_t* f, uint32_t cp, uint32_t) { return f->wide / 2 + cp % 7; }
""",
    "esp_heap_caps.h": "#pragma once\n#include <cstdlib>\n#define MALLOC_CAP_SPIRAM 1\n#define MALLOC_CAP_8BIT 2\n"
                       "#define MALLOC_CAP_INTERNAL 4\n#define MALLOC_CAP_DMA 8\n"
                       "inline void* heap_caps_malloc(size_t n,int){return malloc(n);}inline void* heap_caps_calloc(size_t n,size_t s,int){return calloc(n,s);}"
                       "inline void heap_caps_free(void* p){free(p);}"
                       "inline size_t heap_caps_get_free_size(int){return 64<<20;}inline size_t heap_caps_get_largest_free_block(int){return 64<<20;}\n",
    "esp_log.h": "#pragma once\n#define ESP_LOGE(...) ((void)0)\n#define ESP_LOGW(...) ((void)0)\n#define ESP_LOGI(...) ((void)0)\n#define ESP_LOGD(...) ((void)0)\n",
    "esp_timer.h": "#pragma once\n#include <cstdint>\ninline int64_t esp_timer_get_time(){static int64_t t=1;return ++t;}\n",
    "infra/monoleaf_picture_first.h": (ROOT / "infra/monoleaf_picture_first.h").read_text(),
    "freertos/FreeRTOS.h": "#pragma once\n#define pdMS_TO_TICKS(x) (x)\n",
    "freertos/task.h": "#pragma once\n#include <cstdint>\nusing TickType_t=uint32_t;inline void vTaskDelay(int){}inline TickType_t xTaskGetTickCount(){return 0;}\n",
    "ff.h": "#pragma once\n",
    "monoleaf_last_page.h": "#pragma once\n#include <string>\ninline void ForgetLastPage(const std::string&) {}\n"
                            "inline void RemoveLastPage(const std::string&) {}\n",
    "assets/lang_config.h": "#pragma once\n",
    "assets/lang_reader.h": "#pragma once\n" + "".join(
        f'#define LangString_BOOK_{name} "{text}"\n' for name, text in (
            ("CHAPTER_FMT", "Chapter %d"), ("PAGE_FMT", "Page %d"), ("ILLUSTRATION", "[picture]"), ("BLANK", "blank"),
            ("CHAPTER_NO_TEXT", "no text"), ("BOOKMARK_ADD_MEMORY", ""), ("BOOKMARK_IMAGE", ""),
            ("BOOKMARK_IMAGE_SUFFIX", ""), ("BOOKMARK_LAYOUT_BUSY", ""))) +
        "inline const char* LangBookHomeLabel(bool) { return \"\"; }\n",
    "infra/storage/sd_paths.h": "#pragma once\n#define SD_PATH_BOOKS \"/books\"\n#define SD_APP_ROOT \"/nowhere\"\nconstexpr int SD_FILE_PATH_CAPACITY=512;\n",
    "infra/storage/file_write.h": "#pragma once\n#include <string>\ninline bool WriteFileAtomic(const char*,const void*,size_t){return true;}\n",
    "infra/image/image_geometry.h": r"""#pragma once
#include <cstdint>
#include <cstddef>
inline bool ReadImageDimensions(size_t (*)(void*, uint8_t*, size_t), void*, int* w, int* h) { *w = 300; *h = 200; return true; }
inline void FitImageSize(int w, int h, int max_w, int max_h, int* out_w, int* out_h) { *out_w = w < max_w ? w : max_w; *out_h = h < max_h ? h : max_h; }
""",
    "infra/image/image_decode.h": r"""#pragma once
#include <vector>
#include <cstdint>
#include <atomic>
#include <memory>
struct RasterImage { std::vector<uint8_t> pixels; uint16_t width = 0, height = 0; bool empty() const { return pixels.empty(); }
    void Reset() { pixels.clear(); width = height = 0; } void BindDsc() {} };
struct ImageDecodeResult {};
""",
    "infra/diagnostics/firmware_memory.h": r"""#pragma once
#include <cstdint>
#include <cstddef>
#include <mutex>
#include <esp_heap_caps.h>
constexpr size_t kFirmwarePsramReserveBytes = 1 << 20;
inline std::mutex firmware_psram_budget_mutex;
inline bool FirmwarePsramCanAllocate(size_t, size_t = 0) { return true; }
inline void* FirmwareAllocatePsram(size_t n) { return malloc(n); }
inline bool FirmwarePrefetchAllowed() { return true; }
inline uint32_t FirmwareMemoryReclaimGeneration() { return 0; }
inline size_t FirmwarePsramCacheBudget(size_t) { return 1 << 20; }
struct FirmwareCacheReclaimer { FirmwareCacheReclaimer(void (*)(void*), void*) {} };
struct FirmwareMemoryDemand { explicit FirmwareMemoryDemand(size_t, bool = true) {} ~FirmwareMemoryDemand() {} };
""",
    "boards/common/storage/sd_access.h": r"""#pragma once
struct SdAccessPermit { SdAccessPermit() {} };
struct SdAccessDeferredTransaction { explicit operator bool() const { return true; } };
struct SdAccessTransaction { SdAccessTransaction() {} explicit SdAccessTransaction(SdAccessDeferredTransaction&) {} explicit operator bool() const { return true; } };
""",
    "sysmgmt/tasks/task_executor.h": r"""#pragma once
#include <functional>
enum class TaskDomain { Storage, Cleanup };
struct TaskExecutor { static bool Schedule(std::function<void()>, TaskDomain) { return true; } };
""",
    "book_library.h": "#pragma once\n#include <string>\n#include \"reader_types.h\"\n"
                      "inline BookFormat DetectFormatByPath(const char*) { return BookFormat::kEpub; }\ninline void InvalidateBookLibraryCache() {}\n"
                      "inline std::string TitleFromPath(const char*) { return {}; }\n",
    "book_progress_cache.h": "#pragma once\n#include <cstdint>\ntemplate <class... T> void BookProgressCacheUpsert(T&&...) {}\ntemplate <class... T> void BookProgressCacheErase(T&&...) {}\n",
    "book_home_snapshot.h": "#pragma once\ntemplate <class... T> void BookHomeSnapshotUpdateFinishedCount(T&&...) {}\ntemplate <class... T> void BookHomeSnapshotNoteOpenedBook(T&&...) {}\n"
                            "template <class... T> void BookHomeSnapshotAddReadingSeconds(T&&...) {}\ntemplate <class... T> void BookHomeSnapshotRelocateBook(T&&...) {}\ntemplate <class... T> void BookHomeSnapshotRemoveBook(T&&...) {}\n",
    "infra/storage/sd_data_layout.h": r"""#pragma once
#include <cstdint>
#include <string>
enum class SdBookRecordStatus : uint8_t { Missing, Invalid, Ok };
inline constexpr char kSdBookProgressFile[] = "/reading.pos";
inline bool SdDataBookIsNew(const char*) { return false; }
inline bool SdDataPrepareBookRecord(const char*, uint64_t, bool, bool, bool&) { return true; }
inline bool SdDataRecoverMovedBookRecord(const char*, std::string&, bool = false) { return false; }
inline bool SdDataPreserveBookSidecars(const char*) { return true; }
inline bool SdDataDeleteBookData(const char*) { return true; }
inline bool SdDataRelocate(const char*, const char*, bool = false) { return true; }
inline std::string SdDataBookPath(const char*, const char*) { return {}; }
std::string SdDataBookWorkPath(const char* kind, unsigned id);
""",
    "book_toc.h": "#pragma once\n#include <cstdint>\n#include <string>\nstruct TocEntry { std::string title; uint16_t depth = 0; uint32_t first_byte_off = 0; };\n",
    "book_bookmarks.h": r"""#pragma once
#include <cstdint>
#include <string>
#include <vector>
struct BookSourcePosition { uint32_t chapter = 0, block = 0, offset = 0; };
inline bool SourceBefore(const BookSourcePosition& a, const BookSourcePosition& b) {
    if (a.chapter != b.chapter) return a.chapter < b.chapter;
    if (a.block != b.block) return a.block < b.block;
    return a.offset < b.offset;
}
inline bool SourceInPage(const BookSourcePosition& p, const BookSourcePosition& first, const BookSourcePosition& end) {
    return !SourceBefore(p, first) && SourceBefore(p, end);
}
struct BookBookmark { uint32_t id = 0; BookSourcePosition start, end; uint32_t page = 0; int64_t added_at = 0; std::string excerpt; };
struct BookBookmarkStore {
    static constexpr size_t kMaxBookmarks = 256, kMaxExcerptBytes = 768;
    void Load(const std::string&, uint64_t, int64_t, uint32_t, bool) {}
    const std::vector<BookBookmark>& Entries() const { return entries; }
    const std::string& Error() const { return error; }
    bool Add(BookBookmark, std::string&) { return true; }
    bool Remove(const std::vector<uint32_t>&, std::string&) { return true; }
    std::vector<BookBookmark> entries;
    std::string error;
};
""",
    "txt_chapter.h": r"""#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "book_toc.h"
constexpr size_t kMaxTxtChapterTitleBytes = 256;
enum class TxtHeadingKind { kNone, kChapter, kSubtitle };
inline bool IsTxtChapterTitleLine(const std::string&) { return false; }
inline bool SplitChapterHeading(const std::string&, std::string&, std::string&) { return false; }
inline std::string FormatChapterHeadingDisplay(const std::string& title) { return title; }
struct TxtChapterDetector { void BlankLine() {} bool MayStart(uint32_t) const { return false; }
    TxtHeadingKind Classify(const std::string&, bool, uint32_t, bool) { return TxtHeadingKind::kNone; } };
""",
    "text_encoding.h": r"""#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
inline size_t Utf8Next(const uint8_t* p, size_t n, uint32_t* cp) { if (!n) return 0; size_t k = *p < 0x80 ? 1 : *p < 0xE0 ? 2 : *p < 0xF0 ? 3 : 4; if (k > n) return 0; uint32_t c = k == 1 ? *p : *p & (0x7F >> k); for (size_t i = 1; i < k; ++i) c = c << 6 | (p[i] & 63); *cp = c; return k; }
inline size_t Gb18030Next(const uint8_t* p, size_t n, uint32_t* cp) { return Utf8Next(p, n, cp); }
inline bool LooksLikeUtf8(const uint8_t*, size_t) { return true; }
""",
    "zip_reader.h": r"""#pragma once
#include <cstddef>
#include <cstdint>
#include "book_read_error.h"
struct ZipReader { bool IsOpen() const { return true; } bool Open(const char*) { return true; } bool OpenEntryStream(const char*) { return true; }
    size_t EntryStreamRead(uint8_t*, size_t) { return 0; } void CloseEntryStream() {} BookReadError Error() const { return BookReadError::kNone; } };
""",
    "ebook_document.h": r"""#pragma once
#include <string>
#include "html_content.h"
struct EbookDocument {
    bool StreamChapterBlocks(int, const ContentBlockSink&, bool = false) { return false; }
    std::string ChapterTitle(int) const { return {}; }
    BookReadError Error() const { return BookReadError::kInvalidData; }
    int ChapterCount() const { return 0; }
    bool Open(const char*) { return false; }
    void Close() {}
    void DetachSd() {}
    bool ReattachSd() { return true; }
    std::string Title() const { return {}; }
    std::string Author() const { return {}; }
    bool HasPageImages() const { return false; }
    bool HasToc() const { return false; }
    bool ChapterLikelyHasContent(int) const { return false; }
};
""",
    "epub_document.h": r"""#pragma once
#include <atomic>
#include <string>
#include <vector>
#include "html_content.h"
#include "zip_reader.h"
struct EpubTocEntry { std::string title, fragment; int spine_index = -1; uint16_t depth = 0; };
struct EpubDocument {
    std::vector<std::string> files;
    std::vector<EpubTocEntry> toc;
    std::string language = "en";
    int reads = 0;
    bool broken = false;
    bool Open(const char*, bool = true) { return true; }
    void Close() {}
    void DetachSd() {}
    bool ReattachSd() { return true; }
    std::string Title() const { return {}; }
    std::string Author() const { return {}; }
    bool DetectPageImages() { return false; }
    int SpineCount() const { return static_cast<int>(files.size()); }
    const std::vector<EpubTocEntry>& Toc() const { return toc; }
    const std::string& Language() const { return language; }
    BookReadError Error() const { return BookReadError::kInvalidData; }
    bool StreamChapterBlocks(int spine, const ContentBlockSink& sink, const HtmlAnchorSink& anchors = {},
                             const std::atomic<bool>* cancelled = nullptr, bool = false) {
        static const text_styles::Sheets sheets;
        ++reads;
        if (broken) return false;
        const auto& html = files.at(spine);
        HtmlBlockParser parser("OPS", sink, anchors, &sheets);
        for (size_t i = 0; i < html.size(); i += 2048) {
            if ((cancelled && cancelled->load()) ||
                !parser.Feed(reinterpret_cast<const uint8_t*>(html.data()) + i, std::min<size_t>(2048, html.size() - i))) return false;
        }
        return parser.Finish();
    }
};
""",
}

PROGRAM = r'''

#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <functional>
#include <iostream>
#include <random>
#include <unistd.h>
#include "book_session.cc"

std::string SdDataBookWorkPath(const char* name, unsigned id) { return std::string(FOLDER) + "/" + name + std::to_string(getpid()) + "-" + std::to_string(id); }
ReaderHyphPatterns ReaderBuiltinHyphPatterns(const char*) { return {}; }
bool BookSession::LoadStructureCache(uint32_t) { return false; }
bool BookSession::SaveStructureCache(uint32_t) const { return true; }
// 1.7.8: the book is not read again when it is opened again (test_kept_book.py).
static std::unique_ptr<KeptBook> kept_book;
KeptBook::KeptBook() : text(ChapterMemoMemory()) {}
void KeepBook(std::unique_ptr<KeptBook> book) { kept_book = std::move(book); }
std::unique_ptr<KeptBook> TakeKeptBook(const std::string& path, uint64_t size, int64_t) {
    return kept_book && kept_book->path == path && kept_book->size == size ? std::move(kept_book) : nullptr;
}

static lv_font_t font, other_font{30, 6, 16};
using Kind = BookSession::NavigationKind;

static std::string Words(std::mt19937& random, int n) {
    static const char* words[] = {"đường ", "reading ", "một ", "<i>nghiêng</i> ", "<b>đậm</b> ", "a ", "“quoted” ", "considerable ", "well-known "};
    std::string out;
    while (n-- > 0) out += words[random() % 9];
    return out;
}
static std::string Chapter(std::mt19937& random, int paragraphs, std::vector<std::string>* names) {
    std::string out = "<html><body><h1>Chương</h1>";
    for (int i = 0; i < paragraphs; ++i) {
        if (random() % 23 == 0) { out += "<img src='p.jpg'/>"; continue; }
        const std::string id = "p" + std::to_string(i);
        if (names && random() % 90 == 0) names->push_back(id);
        out += "<p id='" + id + "'>" + Words(random, i % 37 == 20 ? 900 : 1 + random() % 90) + "</p>";
    }
    return out + "</body></html>";
}

struct Reader {
    BookSession s;
    explicit Reader(BookFormat format) {
        s.open_ = true;
        s.close_progress_queued_ = true;
        s.info_.format = format;
        s.info_.path = std::string(FOLDER) + "/book";
        s.SetFont(&font, &font);
        s.SetViewport(420, 700);
        s.SetLineSpacing(20, 4);
    }
    void Build() {
        s.source_chapter_count_ = s.chapter_count_;
        assert(s.BuildReadingChapters(s.chapter_layout_generation_));
        s.structure_pending_ = false;
        Open(0);
    }
    void Open(int chapter) {
        s.chapter_index_ = chapter;
        s.page_index_ = 0;
        s.navigation_anchor_ = {};
        assert(s.pages_.Open("") && s.PaginateChapter(chapter, s.pages_, s.chapter_layout_generation_) && s.pages_.Finish());
        assert(!s.LiveRelayoutPending() && s.CurrentPageData());
    }
    /** What the reader does with a jump: a cursor on its own task, then the commit. */
    bool Go(Kind kind, int value, bool page_first, const std::atomic<bool>* cancelled = nullptr) {
        auto cursor = s.CreateNavigationCursor(kind, value);
        if (!cursor) return false;
        const bool ok = cursor->PrepareNavigation(kind, value, cancelled, nullptr, page_first);
        return ok && s.CommitNavigation(*cursor);
    }
    bool Mark(const BookSourcePosition& at, bool page_first) {
        s.bookmarks_.entries = {{7, at, at, 0, 0, ""}};
        return Go(Kind::kBookmark, 7, page_first);
    }
    /** The background layout. @return true when only the page number is new. */
    bool Count() {
        assert(s.LiveRelayoutPending() && s.HasCurrentPagePreview());
        const auto anchor = s.CaptureLayoutAnchor();
        assert(s.FinishLiveRelayout(anchor, s.AbortChapterLayout()));
        const bool same = s.PreviewIsCountedPage();
        s.CommitLiveRelayout(anchor);
        assert(!s.LiveRelayoutPending() && !s.live_preview_active_ && s.CurrentPageData());
        return same;
    }
};

static bool Same(const Page& a, const Page& b) {
    if (a.items.size() != b.items.size()) return false;
    for (size_t i = 0; i < a.items.size(); ++i) {
        const auto &x = a.items[i], &y = b.items[i];
        if (x.text != y.text || x.source_chapter != y.source_chapter || x.source_block != y.source_block ||
            x.source_begin != y.source_begin || x.source_end != y.source_end || x.source_progress != y.source_progress ||
            x.kind != y.kind || x.para_indent != y.para_indent || x.styles.size() != y.styles.size()) return false;
    }
    return true;
}
struct Place { int chapter, page; Page shown; int permille; };
static Place Now(const BookSession& s) { return {s.ChapterIndex(), s.CurrentPage(), *s.CurrentPageData(), s.ReadingProgressX10()}; }
static bool Same(const Place& a, const Place& b) {
    return a.chapter == b.chapter && a.page == b.page && a.permille == b.permille && Same(a.shown, b.shown);
}

int exact = 0, guessed = 0, at_once = 0;

/** A jump with the page first ends where counting first ends, and its page holds the wanted place at once. */
static void Compare(Reader& plain, Reader& quick, const std::function<bool(Reader&, bool)>& jump, uint64_t target) {
    const bool moved = jump(plain, false);
    if (!moved) std::fprintf(stderr, "plain jump failed, error %d chapter %d page %d of %d\n", int(plain.s.Error()), plain.s.ChapterIndex(), plain.s.CurrentPage(), plain.s.PageCount());
    assert(moved && !plain.s.LiveRelayoutPending());
    const auto want = Now(plain.s);
    if (target != UINT64_MAX) {  // the last page that starts at the wanted place or before it
        for (size_t i = 0; i < plain.s.pages_.size(); ++i) {
            const auto from = plain.s.pages_[i].items.front().source_progress;
            assert(int(i) == 0 || (from <= target) == (int(i) <= want.page));
        }
    }
    assert(jump(quick, true));
    const auto got = Now(quick.s);
    if (!quick.s.LiveRelayoutPending()) {
        ++at_once;
        assert(Same(want, got));
        return;
    }
    assert(got.chapter == want.chapter && !quick.s.ChapterLayoutFailed());
    BookSourcePosition first, end;
    assert(quick.s.CaptureBookmarkRange(first, end));  // the position can be saved
    const bool counted = Same(want.shown, got.shown);
    if (target != UINT64_MAX) {
        assert(got.shown.items.front().source_progress <= target || got.shown.items.front().source_progress <= want.shown.items.front().source_progress);
        assert(got.shown.items.back().source_progress + 4096 > target);
    }
    // Turning the page needs the pages: nothing is moved meanwhile, and the reader does not take it for the edge of the book.
    assert(quick.s.HasNextPage() && (quick.s.HasPrevPage() || (got.chapter == 0 && got.page == 0)));
    assert(!quick.Go(Kind::kDelta, 1, true) && Same(Now(quick.s), got));
    const bool same = quick.Count();
    const auto after = Now(quick.s);
    assert(after.chapter == want.chapter && quick.s.PageCount() == plain.s.PageCount());
    if (counted) {
        ++exact;
        assert(same && Same(after, want));
    } else {
        ++guessed;
        assert(!same);
        BookSourcePosition counted_first, counted_end;  // the line that was on top is still on the page
        assert(quick.s.CaptureBookmarkRange(counted_first, counted_end) && SourceInPage(first, counted_first, counted_end));
        assert(std::abs(after.page - want.page) <= 1);
        quick.s.page_index_ = want.page;
        assert(Same(Now(quick.s), want));  // and all pages are those of the slow way
    }
}

int main(int, char** arguments) {
    const unsigned part = std::atoi(arguments[1]);  // the parts run next to each other
    if (part > 0) {
        const unsigned seed = part;
        std::mt19937 random(seed);
        Reader plain(BookFormat::kEpub), quick(BookFormat::kEpub);
        std::vector<std::string> files;
        std::vector<EpubTocEntry> toc;
        for (int i = 0; i < 6; ++i) {
            std::vector<std::string> names;
            files.push_back(Chapter(random, i % 3 == 1 ? 12 : 60 + random() % 160, seed % 2 ? &names : nullptr));
            if (i != 4) toc.push_back({"c" + std::to_string(i), "", i, 0});  // file 4 belongs to the entry before it
            for (const auto& name : names) toc.push_back({name, name, i, 1});
        }
        for (auto* reader : {&plain, &quick}) {
            assert(reader->s.OpenEpub("book"));
            reader->s.epub_->files = files;
            reader->s.epub_->toc = toc;
            assert(reader->s.OpenEpub("book") || true);
            reader->s.epub_->files = files;
            reader->s.epub_->toc = toc;
            reader->s.chapter_count_ = 6;
            reader->s.toc_.clear();
            reader->s.epub_toc_positions_.clear();
            for (const auto& entry : toc) {
                reader->s.toc_.push_back({entry.title, entry.depth, 0});
                reader->s.epub_toc_positions_.push_back({uint32_t(entry.spine_index), UINT32_MAX, 0});
            }
            reader->Build();
        }
        // Bookmarks as text: in reading order, each under the name of its chapter; file 4 has none of its own.
        {
            std::vector<BookBookmark> marks;
            for (const auto& [id, chapter, block] : std::vector<std::array<uint32_t, 3>>{{7, 5, 1}, {3, 4, 1}, {9, 0, 1}, {2, 0, 1}}) {
                marks.push_back({id, {chapter, block, 0}, {chapter, block, 1}, id, 1700000000 + id, "text"});
            }
            const auto book = plain.s.DescribeBookmarks(marks);
            assert(book.path == plain.s.info_.path && book.notes.size() == 4);
            const uint32_t ids[] = {2, 9, 3, 7};
            for (int i = 0; i < 4; ++i) assert(book.notes[i].id == ids[i] && book.notes[i].page == ids[i] && book.notes[i].text == "text");
            assert(book.notes[3].chapter == 5 && book.notes[2].chapter == 4 && book.notes[2].added_at == 1700000003);
            if (seed % 2 == 0) assert(book.notes[0].chapter_title == "c0" && book.notes[2].chapter_title == "c3" && book.notes[3].chapter_title == "c5");
            for (const auto& note : book.notes) assert(!note.chapter_title.empty());
        }
        const auto total = quick.s.source_sizes_->back();
        for (int step = 0; step < 16; ++step) {
            const int value = random() % 1001;
            Compare(plain, quick, [&](Reader& r, bool f) { return r.Go(Kind::kProgress, value, f); }, (total - 1) * value / 1000);
            const int entry = random() % toc.size();
            Compare(plain, quick, [&](Reader& r, bool f) { return r.Go(Kind::kToc, entry, f); }, UINT64_MAX);
            // A bookmark: the first line of some page.
            assert(plain.Go(Kind::kProgress, random() % 1001, false));
            BookSourcePosition at, end;
            assert(plain.s.CaptureBookmarkRange(at, end));
            at.offset += random() % 3;
            Compare(plain, quick, [&](Reader& r, bool f) { return r.Mark(at, f); }, UINT64_MAX);
            // Into the next chapter from the last page, and back.
            plain.s.page_index_ = quick.s.page_index_ = plain.s.PageCount() - 1;
            if (plain.s.ChapterIndex() == quick.s.ChapterIndex() && plain.s.ChapterIndex() + 1 < plain.s.ChapterCount()) {
                const auto last = Now(plain.s);
                Compare(plain, quick, [](Reader& r, bool f) { return r.Go(Kind::kDelta, 1, f); }, UINT64_MAX);
                assert(plain.Go(Kind::kDelta, -1, true) && quick.Go(Kind::kDelta, -1, true));
                assert(!quick.s.LiveRelayoutPending() && Same(Now(plain.s), last) && Same(Now(quick.s), last));
            }
        }
        // A second jump does not wait for the pages of the first, wherever that one went.
        for (int step = 0; step < 12; ++step) {
            for (int more = random() % 4; more > 0; --more) assert(quick.Go(Kind::kProgress, random() % 1001, true));
            const int value = random() % 1001, entry = random() % toc.size();
            if (step % 2) Compare(plain, quick, [&](Reader& r, bool f) { return r.Go(Kind::kProgress, value, f); }, UINT64_MAX);
            else Compare(plain, quick, [&](Reader& r, bool f) { return r.Go(Kind::kToc, entry, f); }, UINT64_MAX);
        }
        // Leaving or a chapter that cannot be read: the reader keeps the page it had, and can go on from it.
        assert(quick.Go(Kind::kToc, 0, false));
        const auto before = Now(quick.s);
        std::atomic<bool> stop{true};
        assert(!quick.Go(Kind::kProgress, 900, true, &stop) && Same(Now(quick.s), before) && !quick.s.LiveRelayoutPending());
        quick.s.DropChapterMemos();
        quick.s.epub_->broken = true;
        assert(!quick.Go(Kind::kProgress, 900, true) && Same(Now(quick.s), before) && !quick.s.LiveRelayoutPending());
        quick.s.epub_->broken = false;
        while (!quick.s.LiveRelayoutPending()) assert(quick.Go(Kind::kProgress, random() % 1001, true));
        const auto shown = Now(quick.s);
        quick.s.DropChapterMemos();
        quick.s.epub_->broken = true;
        const auto anchor = quick.s.CaptureLayoutAnchor();
        assert(!quick.s.FinishLiveRelayout(anchor, quick.s.AbortChapterLayout()));
        quick.s.NoteChapterLayout(quick.s.Error() != BookReadError::kCancelled);
        assert(quick.s.ChapterLayoutFailed() && Same(Now(quick.s), shown));
        quick.s.epub_->broken = false;
        quick.s.NoteChapterLayout(false);
        assert(!quick.s.ChapterLayoutFailed());
        quick.Count();
        // A new font before the pages were counted, then a jump before the new ones are.
        while (!quick.s.LiveRelayoutPending()) assert(quick.Go(Kind::kProgress, random() % 1001, true));
        for (auto* reader : {&plain, &quick}) reader->s.SetFont(&other_font, &other_font);
        auto kept = quick.s.CaptureLayoutAnchor();
        assert(quick.s.BeginLiveRelayout(&kept) && quick.s.LiveRelayoutPending());
        plain.Open(0);
        Compare(plain, quick, [](Reader& r, bool f) { return r.Go(Kind::kProgress, 420, f); }, UINT64_MAX);
        while (!quick.s.LiveRelayoutPending()) assert(quick.Go(Kind::kProgress, random() % 1001, true));
        kept = quick.s.CaptureLayoutAnchor();
        assert(quick.s.BeginLiveRelayout(&kept) && quick.Go(Kind::kRefresh, 0, true));
        const auto top = quick.s.CaptureLayoutAnchor();
        assert(top.source_block == kept.source_block && top.source_offset == kept.source_offset);
        quick.Count();
        // Closed and opened again: the same document with the text of the chapter, and the same page of it.
        assert(quick.Go(Kind::kToc, 1, false));
        const auto left = Now(quick.s);
        auto* document = quick.s.epub_.get();
        const int reads = document->reads;
        quick.s.Close();
        assert(!quick.s.epub_ && kept_book && kept_book->epub.get() == document && kept_book->text.Bytes() > 0);
        assert(quick.s.chapter_memos_.Bytes() == 0);
        assert(quick.s.OpenEpub(plain.s.info_.path.c_str()) && quick.s.epub_.get() == document && !kept_book);
        assert(quick.s.chapter_memos_.Bytes() > 0);
        Reader again(BookFormat::kEpub);
        again.s.epub_ = std::move(quick.s.epub_);
        again.s.chapter_memos_.Swap(quick.s.chapter_memos_);
        again.s.SetFont(&other_font, &other_font);
        again.s.chapter_count_ = 6;
        for (const auto& entry : toc) {
            again.s.toc_.push_back({entry.title, entry.depth, 0});
            again.s.epub_toc_positions_.push_back({uint32_t(entry.spine_index), UINT32_MAX, 0});
        }
        again.Build();
        assert(document->broken == false && reads > 0);
        assert(again.Go(Kind::kToc, 1, false) && Same(Now(again.s), left));
        again.s.epub_.reset();
        plain.s.epub_.reset();
        quick.s.epub_.reset();
    }
    else {   // A text file with chapters.
        std::mt19937 random(9);
        Reader plain(BookFormat::kTxt), quick(BookFormat::kTxt);
        std::string text;
        std::vector<uint32_t> starts;
        for (int c = 0; c < 5; ++c) {
            starts.push_back(text.size());
            text += "Chapter " + std::to_string(c) + "\n";
            for (int i = c == 2 ? 5 : 150; i > 0; --i) {
                for (int n = 1 + random() % 70; n > 0; --n) text += n % 5 ? "words " : "đường ";
                text += "\n";
            }
        }
        FILE* file = std::fopen(plain.s.info_.path.c_str(), "wb");
        assert(file && std::fwrite(text.data(), 1, text.size(), file) == text.size() && std::fclose(file) == 0);
        for (auto* reader : {&plain, &quick}) {
            reader->s.info_.file_size = text.size();
            for (auto start : starts) reader->s.toc_.push_back({"c", 0, start});
            reader->Build();
        }
        for (int step = 0; step < 20; ++step) {
            const int value = random() % 1001;
            Compare(plain, quick, [&](Reader& r, bool f) { return r.Go(Kind::kProgress, value, f); }, uint64_t(text.size() - 1) * value / 1000);
            const int entry = random() % 5;
            Compare(plain, quick, [&](Reader& r, bool f) { return r.Go(Kind::kToc, entry, f); }, UINT64_MAX);
        }
    }
    std::cout << exact << " " << guessed << " " << at_once;
}
'''

SOURCES = ("monoleaf_kept_book.h", "book_session.h", "book_session.cc", "book_session_nav.cc", "book_disk_cache.h", "book_disk_cache.cc",
           "html_content.h", "html_content.cc", "reader_types.h", "monoleaf_word_hints.h", "monoleaf_text_styles.h", "monoleaf_chapter_memo.h", "monoleaf_bookmark_notes.h",
           "monoleaf_glyph_memo.h", "vertical_text.h", "bengali_letters.h", "reader_letters.h", "text_spacing.h", "hyphenation.h", "hyphenation_store.cc")

with tempfile.TemporaryDirectory(prefix="monoleaf-page-first-") as directory:
    d = Path(directory)
    for name, text in STUBS.items():
        path = d / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
    for name in SOURCES:
        (d / name).write_text((READER / name).read_text())
    header = (d / "book_session.h").read_text()
    (d / "book_session.h").write_text(re.sub(r"^private:$", "public:", header, flags=re.M))
    (d / "test.cc").write_text(f'#define FOLDER "{d}"\n' + PROGRAM)
    flags = ["g++", "-std=c++20", "-O2", "-g1", "-w", "-fsanitize=address,undefined", "-fno-sanitize=nonnull-attribute",
             "-fno-sanitize-recover=all", "-I", str(d)]
    parts = ("test", "book_session_nav", "book_disk_cache", "html_content", "hyphenation_store")
    jobs = [subprocess.Popen([*flags, "-c", str(d / f"{part}.cc"), "-o", str(d / f"{part}.o")]) for part in parts]
    assert all([job.wait() == 0 for job in jobs])
    subprocess.run([*flags, *(str(d / f"{part}.o") for part in parts), "-o", str(d / "test")], check=True)
    runs = [subprocess.Popen([str(d / "test"), str(part)], stdout=subprocess.PIPE, text=True) for part in range(5)]
    outputs = [run.communicate()[0] for run in runs]
    assert all(run.returncode == 0 for run in runs)
exact, guessed, at_once = (sum(column) for column in zip(*(map(int, output.split()) for output in outputs)))
assert exact > 60 and guessed > 60 and at_once > 30

nav = (ROOT / "ui/apps/book/book_nav.cc").read_text()


def body(text, start):
    return text.split(start, 1)[1].split("\n}\n", 1)[0]


# Only a page the reader waits for may come before its chapter is counted: a page prepared ahead needs all of them.
job = (READER / "reader_page_job.cc").read_text()
assert re.search(r"PrepareNavigation\(result\.kind, result\.value, &cancelled, work->loading_chapter,\s+!result\.prefetch\)", job)
# A turn is kept until the pages are counted and does not stop the counting. A jump does. A failure ends the wait.
request = body(nav, "bool RequestReaderNavigation(BookNavKind kind, int value) {")
assert "!st.reader.session->HasCurrentPagePreview()) ||" in request.split("return true;", 1)[0]
assert "!waits_for_structure && !from_preview && !waits_for_pages" in request
poll = body(nav, "void PollReaderPageWork() {")
assert poll.index("!st.reader.session->ChapterLayoutFailed() && st.reader.session->IsOpen()") < poll.index("StartLayoutWorker();")
assert re.search(r"if \(waits_for_pages && st\.reader\.session->ChapterLayoutFailed\(\)\) \{\s+pending = false;", poll)
# The counted page is the one on the screen: only the footer changes, the page is not drawn again.
done = body((ROOT / "ui/apps/book/reader/book_layout_worker.cc").read_text(), "static void OnLayoutDone(")
assert done.index("PreviewIsCountedPage()") < done.index("CommitLiveRelayout(")
assert re.search(r"\} else if \(shown\) \{\s+UpdateReadFooter\(\);", done)
assert "NoteChapterLayout(st.reader.session->Error() != BookReadError::kCancelled);" in done
print(f"{exact + guessed + at_once} jumps: {exact} showed the counted page first, {guessed} a page around the place, "
      f"{at_once} were counted at once; all ended on the same page")
