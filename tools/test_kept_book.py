"""1.7.8: the last book stays in memory, and the directory of an archive is read in blocks.

monoleaf_kept_book.cc and zip_reader.cc are compiled on the host: who gets the kept book and when, also with a task that
is reading it at that moment, and the directories of made-up archives against the ones Python wrote. No timing claim.
"""
import random
import re
import subprocess
import tempfile
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
ROOT = REPO / "overlay/main"
READER = ROOT / "business/reader"

STUBS = {
    "config.h": "#define BOARD_READER_AA_STRENGTH_DEFAULT 2\n#define BOARD_READER_LINE_SPACING_PERCENT 50\n#define BOARD_READER_PARA_GAP_DEFAULT 0\n",
    "book_read_error.h": "#pragma once\n#include <cstdint>\nenum class BookReadError : uint8_t { kNone, kFileIo, kInvalidData, "
                         "kUnsupported, kNoMemory, kCacheIo, kCancelled };\n",
    "esp_heap_caps.h": "#pragma once\n#include <cstdlib>\n#define MALLOC_CAP_SPIRAM 1\n#define MALLOC_CAP_8BIT 2\n"
                       "inline void* heap_caps_malloc(size_t n,int){return malloc(n);}inline void heap_caps_free(void* p){free(p);}\n",
    "esp_log.h": "#pragma once\n#define ESP_LOGE(...) ((void)0)\n#define ESP_LOGW(...) ((void)0)\n#define ESP_LOGI(...) ((void)0)\n#define ESP_LOGD(...) ((void)0)\n",
    "esp_timer.h": "#pragma once\n#include <cstdint>\ninline int64_t esp_timer_get_time(){return 0;}\n",
    "freertos/FreeRTOS.h": "#pragma once\n",
    "freertos/task.h": "#pragma once\n#include <chrono>\n#include <thread>\ninline void vTaskDelay(int){std::this_thread::sleep_for(std::chrono::milliseconds(1));}\n",
    "infra/image/image_decode.h": "#pragma once\n#include <atomic>\n#include <memory>\nstruct RasterImage {};\nstruct ImageDecodeResult {};\n",
    # Entries are stored here, so nothing is inflated.
    "lvgl.h": "#pragma once\n#include <cstdint>\nusing lv_coord_t = int32_t;\n"
              "struct lv_font_t { int line_height = 40, base_line = 8; };\nstruct lv_font_glyph_dsc_t { int16_t ofs_y = 0; };\n",
    "zlib.h": r"""#pragma once
#include <cstdint>
#include <cstddef>
using uInt = unsigned; using Bytef = unsigned char; using uLong = unsigned long;
struct z_stream { uint8_t *next_in, *next_out; uInt avail_in, avail_out; uLong total_out; void *zalloc, *zfree, *opaque; };
#define Z_NULL 0
#define Z_OK 0
#define Z_STREAM_END 1
#define Z_BUF_ERROR (-5)
#define Z_FINISH 4
#define Z_NO_FLUSH 0
#define MAX_WBITS 15
inline int inflateInit2(z_stream*, int) { return -1; }
inline int inflate(z_stream*, int) { return -1; }
inline int inflateEnd(z_stream*) { return 0; }
inline uLong crc32(uLong crc, const Bytef* p, uInt n) {
    uint32_t c = ~static_cast<uint32_t>(crc);
    while (p && n--) { c ^= *p++; for (int i = 0; i < 8; ++i) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0); }
    return ~c;
}
""",
    "infra/diagnostics/firmware_memory.h": r"""#pragma once
#include <cstddef>
constexpr size_t kFirmwarePsramReserveBytes = 1 << 20;
inline bool memory_left = true;
inline void (*reclaim)(void*) = nullptr;
inline bool FirmwarePsramCanAllocate(size_t, size_t = 0) { return memory_left; }
struct FirmwareCacheReclaimer { FirmwareCacheReclaimer(void (*f)(void*), void*) { reclaim = f; } };
""",
    "boards/common/storage/sd_access.h": r"""#pragma once
#include <atomic>
inline std::atomic<bool> quiescing{false};
inline bool SdAccessIsQuiescing() { return quiescing; }
struct SdAccessTransaction { explicit operator bool() const { return !quiescing; } };
""",
    "book_session.h": "#pragma once\n#include \"monoleaf_chapter_memo.h\"\nchapter_memo::Memory ChapterMemoMemory();\n",
    "epub_document.h": r"""#pragma once
#include <atomic>
#include <chrono>
#include <string>
#include <thread>
inline std::atomic<int> opened{0}, alive{0}, files{0}, readable{1};
struct EpubDocument {
    EpubDocument() { ++alive; }
    ~EpubDocument() { Close(); --alive; }
    bool Open(const char* path) {
        if (!readable) return false;
        ++opened;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        path_ = path; file = true; ++files;
        return true;
    }
    void Close() { DetachSd(); path_.clear(); }
    bool IsOpen() const { return !path_.empty(); }
    void DetachSd() { if (file) { file = false; --files; } }
    bool ReattachSd() { if (!IsOpen() || !readable) return false; if (!file) { file = true; ++files; } return true; }
    void PrepareToRead() { prepared = true; }
    size_t Items() const { return items; }
    bool prepared = false, file = false;
    size_t items = 10;
    std::string path_;
};
""",
}

KEPT = r'''
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>
#include <sys/stat.h>
#include "monoleaf_kept_book.h"
#include "infra/diagnostics/firmware_memory.h"
#include "boards/common/storage/sd_access.h"

chapter_memo::Memory ChapterMemoMemory() { return {[](size_t n) { return malloc(n); }, [](void* p) { free(p); }}; }

static std::unique_ptr<KeptBook> Book(const std::string& path, uint64_t size, int64_t mtime, size_t items = 10) {
    auto book = std::make_unique<KeptBook>();
    book->path = path; book->size = size; book->mtime = mtime;
    book->epub = std::make_unique<EpubDocument>();
    assert(book->epub->Open(path.c_str()));
    book->epub->items = items;
    return book;
}

int main(int, char** arg) {
    const std::string a = arg[1], b = arg[2];
    struct stat info{};
    assert(stat(a.c_str(), &info) == 0);
    const uint64_t size = info.st_size;
    const int64_t mtime = info.st_mtime;

    // A closed book is there again, with its file closed in between, and only once.
    assert(!TakeKeptBook(a, size, mtime) && !IsKeptBook(a) && !IsKeptBook(""));
    KeepBook(Book(a, size, mtime));
    assert(IsKeptBook(a) && !IsKeptBook(b) && files == 0 && alive == 1);
    auto book = TakeKeptBook(a, size, mtime);
    assert(book && book->epub->IsOpen() && files == 1 && !IsKeptBook(a));
    assert(!TakeKeptBook(a, size, mtime));
    // A changed file is read again, and another book takes the memory back.
    KeepBook(std::move(book));
    assert(!TakeKeptBook(a, size + 1, mtime) && alive == 0);
    KeepBook(Book(a, size, mtime));
    assert(!TakeKeptBook(a, size, mtime + 1) && alive == 0);
    KeepBook(Book(a, size, mtime));
    assert(!TakeKeptBook(b, size, mtime) && alive == 0);
    KeepBook(Book(a, size, mtime));
    readable = 0;  // the card does not answer
    assert(!TakeKeptBook(a, size, mtime) && alive == 0);
    readable = 1;
    // One at a time, not too large, not when memory is short, and gone when it is asked for.
    KeepBook(Book(a, size, mtime));
    KeepBook(Book(b, size, mtime));
    assert(alive == 1 && IsKeptBook(b) && !IsKeptBook(a));
    KeepBook(Book(a, size, mtime, 100000));
    assert(alive == 1 && IsKeptBook(b));
    memory_left = false;
    KeepBook(Book(a, size, mtime));
    assert(alive == 1 && IsKeptBook(b));
    memory_left = true;
    KeepBook(nullptr);
    reclaim(nullptr);
    assert(alive == 0 && !IsKeptBook(b) && files == 0);

    // Made ready by Home: read once, not while the card is about to go, and nothing is kept of a book that cannot be read.
    quiescing = true;
    PrepareKeptBook(a);
    quiescing = false;
    PrepareKeptBook(a + "-missing");
    readable = 0;
    PrepareKeptBook(a);
    readable = 1;
    assert(alive == 0 && !IsKeptBook(a));
    int before = opened;
    PrepareKeptBook(a);
    PrepareKeptBook(a);
    assert(opened == before + 1 && IsKeptBook(a) && files == 0);
    book = TakeKeptBook(a, size, mtime);
    assert(book && book->epub->prepared && files == 1);
    book.reset();

    // A finger is faster: this book is waited for and read once, another one is not waited for.
    for (int round = 0; round < 20; ++round) {
        before = opened;
        std::thread home([&] { PrepareKeptBook(a); });
        while (!IsKeptBook(a)) std::this_thread::yield();
        if (round % 2) {
            book = TakeKeptBook(a, size, mtime);
            assert(book && book->epub->prepared && opened == before + 1);
        } else {
            assert(!TakeKeptBook(b, size, mtime));
        }
        home.join();
        assert(!IsKeptBook(a) && !TakeKeptBook(a, size, mtime));
        book.reset();
        assert(alive == 0 && files == 0);
    }

    // The text of the chapter goes along, and memos change hands without a copy.
    auto kept = std::make_unique<KeptBook>();
    const chapter_memo::Memory memory = ChapterMemoMemory();
    chapter_memo::Memos mine{memory};
    mine.Swap(kept->text);
    assert(mine.Bytes() == 0 && kept->text.Bytes() == 0);
    puts("kept book ok");
}
'''

ZIP = r'''
#undef NDEBUG
#include <cassert>
#include <iostream>
#include <vector>
#include "zip_reader.h"

int main(int count, char** arg) {
    for (int i = 1; i < count; ++i) {
        ZipReader zip;
        const bool ok = zip.Open(arg[i]);
        std::cout << "archive " << (ok ? zip.entries_.size() : 0) << "\n";
        if (!ok) continue;
        zip.DetachFile();
        assert(zip.IsOpen() && zip.ReattachFile());
        for (const auto& [name, entry] : zip.entries_) {
            std::vector<uint8_t> data(entry.uncomp_size + 1);
            size_t got = 0, n = 0;
            assert(zip.OpenEntryStream(name.c_str()));
            while ((n = zip.EntryStreamRead(data.data() + got, data.size() - got)) != 0) got += n;
            assert(!zip.EntryStreamError() && got == entry.uncomp_size);
            zip.CloseEntryStream();
            std::cout << name << "\t" << entry.crc << "\t" << got << "\n";
        }
    }
}
'''


def compile_test(d, name, program, sources, *flags):
    (d / f"{name}.cc").write_text(program)
    return subprocess.Popen(["g++", "-std=c++20", "-O1", "-g1", "-w", *flags, "-fno-sanitize-recover=all", "-I", str(d),
                             str(d / f"{name}.cc"), *(str(d / s) for s in sources), "-o", str(d / name), "-pthread"])


with tempfile.TemporaryDirectory(prefix="monoleaf-kept-") as directory:
    d = Path(directory)
    for name, text in STUBS.items():
        (d / name).parent.mkdir(parents=True, exist_ok=True)
        (d / name).write_text(text)
    for name in ("monoleaf_kept_book.h", "monoleaf_kept_book.cc", "monoleaf_chapter_memo.h", "html_content.h", "reader_types.h",
                 "monoleaf_text_styles.h", "zip_reader.cc"):
        (d / name).write_text((READER / name).read_text())
    (d / "zip_reader.h").write_text(r"""#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include <zlib.h>
#include "book_read_error.h"
class ZipReader {  // zip_reader.h comes with the firmware this one is laid over
public:
    ~ZipReader() { Close(); }
    bool Open(const char*); void Close(); void DetachFile(); bool ReattachFile();
    bool IsOpen() const { return cd_loaded_ && !path_.empty(); }
    bool ReadEntry(const char*, std::vector<uint8_t>&, size_t = 8 << 20); bool GetUncompressedSize(const char*, size_t*);
    bool OpenEntryStream(const char*); size_t EntryStreamRead(uint8_t*, size_t); void CloseEntryStream();
    bool EntryStreamError() const { return stream_error_; }
    struct Entry { uint16_t flags = 0, method = 0; uint32_t crc = 0, comp_size = 0, uncomp_size = 0, local_header_off = 0; };
    bool LoadCentralDirectory(); bool FindEntry(const char*, Entry*); bool InflateEntry(const Entry&, std::vector<uint8_t>&, size_t);
    bool SeekEntryPayload(const Entry&, uint32_t*); void ReleaseStreamLock(); size_t ValidateStreamChunk(const uint8_t*, size_t);
    BookReadError error_ = BookReadError::kInvalidData;
    FILE* fp_ = nullptr;
    std::string path_;
    std::unordered_map<std::string, Entry> entries_;
    bool cd_loaded_ = false;
    std::mutex io_mutex_;
    bool stream_holding_mutex_ = false, stream_open_ = false, stream_eof_ = false, stream_error_ = false, stream_store_ = false;
    uint32_t stream_comp_remain_ = 0, stream_uncomp_size_ = 0, stream_expected_crc_ = 0, stream_crc_ = 0;
    uint64_t stream_total_ = 0;
    z_stream stream_z_{};
    bool stream_z_init_ = false;
    uint8_t* stream_inbuf_ = nullptr;
    size_t stream_inbuf_cap_ = 0, stream_inbuf_len_ = 0, stream_inbuf_pos_ = 0;
};
""")

    compiles = [compile_test(d, "kept", KEPT, ["monoleaf_kept_book.cc"], "-fsanitize=thread"),
                compile_test(d, "kept_memory", KEPT, ["monoleaf_kept_book.cc"], "-fsanitize=address,undefined"),
                compile_test(d, "zip", ZIP, ["zip_reader.cc"], "-fsanitize=address,undefined")]

    # Directories of every size around the 64 KB that are read to find them, with comments, extra fields and folders.
    rng = random.Random(178)
    archives = []
    for count, comment in ((1, 0), (3, 65535), (40, 0), (200, 17), (900, 0), (950, 3000), (3000, 0), (3000, 65000)):
        path = d / f"{count}-{comment}.epub"
        with zipfile.ZipFile(path, "w") as archive:
            for i in range(count):
                if i % 50 == 7:
                    archive.writestr(f"folder{i}/", b"")
                info = zipfile.ZipInfo(f"OPS/chương-{i:04}{'x' * rng.randrange(60)}.xhtml", (2025, 1, 1, 0, 0, 0))
                info.comment = bytes(rng.randrange(1, 256) for _ in range(rng.choice((0, 0, 5, 300))))
                info.extra = b"\xfe\xca" + (n := rng.choice((0, 4, 90))).to_bytes(2, "little") + bytes(n)
                archive.writestr(info, bytes(rng.randrange(256) for _ in range(rng.randrange(40))))
            archive.comment = bytes(comment)
        archives.append(path)
    whole = archives[4].read_bytes()
    broken = [d / f"broken{i}" for i in range(4)]
    end = whole.rindex(b"PK\x05\x06")
    broken[0].write_bytes(whole[:end])                                                  # no end of the directory
    broken[1].write_bytes(whole[:end + 16] + b"\xf0\xff\xff\x7f" + whole[end + 20:])   # the directory is said to be elsewhere
    broken[2].write_bytes(b"PK")
    broken[3].write_bytes(b"")

    assert all([job.wait() == 0 for job in compiles])
    (d / "a.epub").write_bytes(b"book")
    (d / "b.epub").write_bytes(b"other")
    for name in ("kept", "kept_memory"):
        subprocess.run([str(d / name), str(d / "a.epub"), str(d / "b.epub")], check=True, stdout=subprocess.DEVNULL)
    out = subprocess.run([str(d / "zip"), *map(str, archives + broken)], check=True, stdout=subprocess.PIPE).stdout.decode()
    found = [part.splitlines() for part in out.split("archive ")[1:]]
    assert len(found) == len(archives) + len(broken)
    for path, lines in zip(archives, found):
        entries = [f"{e.filename}\t{e.CRC}\t{e.file_size}" for e in zipfile.ZipFile(path).infolist() if not e.is_dir()]
        assert int(lines[0]) == len(entries) and sorted(lines[1:]) == sorted(entries), path.name
    assert all(lines == ["0"] for lines in found[len(archives):])


def body(text, start):
    return text.split(start, 1)[1].split("\n}\n", 1)[0]


# The reader: what is kept is taken before the file is opened, and goes back when an open book is closed.
session = (READER / "book_session.cc").read_text()
opening = body(session, "bool BookSession::OpenEpub(const char* path) {")
assert opening.index("TakeKeptBook(path, info_.file_size, info_.mtime)") < opening.index("epub_->Open(path)")
closing = body(session, "void BookSession::Close() {")
assert closing.index("KeepForReopening();") < closing.index("DropChapterMemos();") < closing.index("epub_->Close();")
assert closing.index("if (open_ && epub_) {") < closing.index("KeepForReopening();")
# The reading font: kept under the choice of fallbacks it was opened with, looked at again when it is taken.
fonts = (ROOT / "ui/apps/book/book_font_runtime.cc").read_text()
take = body(fonts, "static TtfRuntime* TakeReadyFont(const char* file, int size) {")
assert "s_ready_choice.load() != MlReaderFallbackChoice() || !TtfRuntimeIsCurrent(font)" in take
assert "MlCheckReaderFallbacks(path);" in take
keep = body(fonts, "static void KeepFontForNextBook(TtfRuntime* font) {")
assert "s_ready_choice.store(s_ttf_name.fallbacks);" in keep
assert "SdAccessTransaction transaction(*access);" in keep and "Visit(key, TtfRuntimePark)" in keep
leave = body(fonts, "void ReleaseBookFontForLeave() {")
assert leave.index("CloseFonts(CloseFontLater);") < leave.index("KeepFontForNextBook(font);")
for name in ("void ReleaseSpareBookFonts() {", "void ReleaseBookFont(bool cancel_prepared) {"):
    assert "s_ready_fonts.Drop(TtfRuntimeClose);" in body(fonts, name)  # deleting fonts, standby
load = body(fonts, "static void LoadFont(void* data) {")
assert "job.initial ? TakeReadyFont(job.file, job.size) : TakeSpareFont(job.file, job.size)" in load
# Home: its own covers first, then the book, then the Library. Standby waits for the task.
home = (ROOT / "ui/home/home_minimal.cc").read_text()
assert re.search(r"!s_recent_pending_mask\.load\(\)&&\s+!MonoleafBookGetReady\(s\.path\)\)MonoleafLibrary_GetReady\(\);", home)
standby = (ROOT / "ui/apps/book/book_vk.cc").read_text()
assert "MonoleafBookGettingReady()" in body(standby, "void BookScreen::PollStandbyWork() {").split("return;", 1)[0]
# "Opening" is only skipped for a book that comes from memory, and not for long.
worker = (ROOT / "ui/apps/book/reader/book_open_worker.cc").read_text()
assert "IsKeptBook(" in body(worker, "void QueueReaderOpen() {").split("s_open_queued = true;", 1)[0]
failed = body(worker, "static void AsyncOpenDone(void* user_data) {")
assert failed.index('ShowLayoutPicture("failed");') < failed.index("Book_ShowMessage(")
# Pauses while a book is read depend on the time that went by, not on the size of the book.
epub = (READER / "epub_document.cc").read_text()
assert epub.count("vTaskDelay(") == 1 and "vTaskDelay(1);" in body(epub, "static void LetOthersRun(int64_t& since_us) {")
print("the last book and its font are kept, archives are read in blocks: ok")
