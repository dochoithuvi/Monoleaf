"""Saved covers and wallpapers (A2L8, EBGR, A2I1) are read from the card in blocks: the pixels are those of a seek and a
read per row, the card is asked a few times and not once per row, and errors, short files, short memory and a cancel end
the same way. Compiles the real infra/image/image_overlay.cc with stand-ins for the SDK. Host check only."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
source = (ROOT / "infra/image/image_overlay.cc").read_text()
assert "std::fseek(file.get(), offset" not in source and "MlRowReader rows(" in source

STUBS = r'''
#pragma once
#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <unistd.h>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define pdMS_TO_TICKS(ms) ((ms) / 10)
typedef uint32_t TickType_t;
inline size_t largest_block = SIZE_MAX, free_memory = 32 << 20, blocks = 0;
inline void* heap_caps_malloc(size_t n, int) { if (n > largest_block) return nullptr; ++blocks; return std::malloc(n); }
inline void heap_caps_free(void* p) { if (p) --blocks; std::free(p); }
inline size_t heap_caps_get_free_size(int) { return free_memory; }
inline bool esp_ptr_external_ram(const void*) { return true; }
inline uint32_t ticks = 0;
inline TickType_t xTaskGetTickCount() { return ticks++ / 64; }
inline int delays = 0;
inline void vTaskDelay(TickType_t) { ++delays; }
struct RasterImage {
    std::vector<uint8_t> pixels; int width = 0, height = 0;
    void Reset() { pixels.clear(); width = height = 0; }
    void BindDsc() {}
    bool empty() const { return pixels.empty(); }
};
enum class ImageDecodeError { kNone, kInvalidData, kCancelled, kInvalidArgument, kFileIo, kNoMemory };
using ImageDecodeCancelled = bool (*)(void*);
enum class StorageErrorCode { None, NotFound, Io };
enum class StorageStage { None, Open, Read, Seek };
struct StorageError { StorageErrorCode code = StorageErrorCode::None; StorageStage stage = StorageStage::None; int system_error = 0; };
inline void CaptureStorageError(StorageError* e, StorageStage s, int n) { *e = {StorageErrorCode::Io, s, n}; }
inline void LogStorageError(const char*, const StorageError&) {}
struct FirmwareMemoryDemand { explicit FirmwareMemoryDemand(size_t) {} };
inline constexpr size_t kFirmwarePsramReserveBytes = 1 << 20;
inline bool FitImageSize(int w, int h, int max_w, int max_h, int* out_w, int* out_h) {
    const double scale = std::min({1.0, double(max_w) / w, double(max_h) / h});
    *out_w = std::max(1, int(w * scale)); *out_h = std::max(1, int(h * scale)); return true;
}
inline bool DecodePngFileToL8(const char*, int, int, RasterImage&, ImageDecodeCancelled, void*, std::vector<uint8_t>*,
                              ImageDecodeError*, StorageError*) { return false; }
inline bool DecodeImageFileToL8(const char*, int, int, RasterImage&, ImageDecodeCancelled, void*, ImageDecodeError*,
                                StorageError*) { return false; }
bool DecodeImageFileOverlay(const char*, int, int, RasterImage&, std::vector<uint8_t>&, ImageDecodeCancelled, void*,
                            ImageDecodeError*, StorageError* = nullptr);
inline int reads = 0, seeks = 0, fail_read = -1;
inline size_t part = SIZE_MAX;
inline ssize_t CardRead(int fd, void* to, size_t n) {
    if (reads++ == fail_read) { errno = EIO; return -1; }
    return ::read(fd, to, std::min(n, part));
}
inline off_t CardSeek(int fd, off_t to, int from) { ++seeks; return ::lseek(fd, to, from); }
'''
TEST = r'''
#include "stubs.h"
#include <cassert>
#include <cstring>
#include <string>
static std::vector<uint8_t> Make(const char* magic, int w, int h) {
    std::vector<uint8_t> f(magic, magic + 4);
    const bool bits = !std::strcmp(magic, "A2I1");
    const int stride = bits ? (w + 7) / 8 + 3 : w;
    for (int v : {w, h}) { f.push_back(uint8_t(v)); f.push_back(uint8_t(v >> 8)); }
    if (bits) for (int v : {stride & 255, stride >> 8, 0, 0, 128, 10, 20, 30, 255, 200, 210, 220}) f.push_back(uint8_t(v));
    unsigned x = 7;
    for (int i = 0; i < stride * h; ++i) f.push_back(uint8_t((x = x * 1103515245 + 12345) >> 16));
    return f;
}
// What a seek and a read per row gave.
static void Reference(const std::vector<uint8_t>& f, int ow, int oh, std::vector<uint8_t>& gray, std::vector<uint8_t>& alpha) {
    const bool bits = !std::memcmp(f.data(), "A2I1", 4);
    const int w = f[4] | f[5] << 8, h = f[6] | f[7] << 8, stride = bits ? f[8] | f[9] << 8 : w, offset = bits ? 20 : 8;
    for (int y = 0; y < oh; ++y) for (int x = 0; x < ow; ++x) {
        const uint8_t* row = f.data() + offset + size_t(int64_t(y) * h / oh) * stride;
        const int sx = int64_t(x) * w / ow;
        if (!bits) { gray.push_back(row[sx]); continue; }
        const uint8_t* p = f.data() + 12 + ((row[sx / 8] >> (7 - sx % 8)) & 1) * 4;
        gray.push_back((p[1] * 30 + p[2] * 59 + p[3] * 11) / 100); alpha.push_back(p[0]);
    }
}
static const char* kFile = "image.bin";
static void Write(const std::vector<uint8_t>& f, size_t n) {
    FILE* out = std::fopen(kFile, "wb"); std::fwrite(f.data(), 1, n, out); std::fclose(out);
}
static bool Load(int w, int h, RasterImage& out, std::vector<uint8_t>& alpha, ImageDecodeError& error, StorageError& storage,
                 ImageDecodeCancelled cancelled = nullptr, void* context = nullptr) {
    reads = seeks = delays = 0; storage = {};
    const bool ok = DecodeImageFileOverlay(kFile, w, h, out, alpha, cancelled, context, &error, &storage);
    assert(blocks == 0);
    return ok;
}
int main() {
    RasterImage out; std::vector<uint8_t> alpha; ImageDecodeError error; StorageError storage;
    struct Size { int w, h, max_w, max_h; };
    for (const char* magic : {"A2L8", "EBGR", "A2I1"})
        for (const Size s : {Size{320, 428, 320, 428}, {300, 428, 188, 282}, {540, 960, 540, 960}, {2000, 1500, 300, 300},
                             {31, 7, 500, 500}, {1, 1, 9, 9}, {511, 513, 73, 86}}) {
            const auto file = Make(magic, s.w, s.h); Write(file, file.size());
            for (const size_t limit : {SIZE_MAX, size_t(5000), size_t(1)}) for (const size_t split : {SIZE_MAX, size_t(700)}) {
                largest_block = limit == 1 ? size_t(s.w + 1023) / 512 * 512 : limit; part = split;
                assert(Load(s.max_w, s.max_h, out, alpha, error, storage) && error == ImageDecodeError::kNone);
                std::vector<uint8_t> gray, clear; Reference(file, out.width, out.height, gray, clear);
                assert(out.pixels == gray && alpha == clear);
                if (limit == SIZE_MAX && split == SIZE_MAX) {
                    // Blocks of 64 KB: a cover of 320 x 428 was 428 seeks and at least as many reads.
                    assert(reads <= int(file.size() / (64 * 1024 - 2512)) + 2 && seeks <= reads);
                }
            }
        }
    largest_block = part = SIZE_MAX;
    const auto file = Make("A2L8", 320, 428);
    // Not even one row fits in memory.
    Write(file, file.size()); largest_block = 100;
    assert(!Load(320, 428, out, alpha, error, storage) && error == ImageDecodeError::kNoMemory && out.empty());
    largest_block = SIZE_MAX;
    // The card fails at the first or a later block: reported as a card error, nothing half done is returned.
    for (int at : {0, 1, 2}) {
        fail_read = at;
        assert(!Load(320, 428, out, alpha, error, storage) && error == ImageDecodeError::kFileIo && out.empty());
        assert(storage.stage == StorageStage::Read && storage.system_error == EIO);
    }
    fail_read = -1;
    // A file cut short is not a picture.
    Write(file, file.size() - 1); assert(!Load(320, 428, out, alpha, error, storage) && storage.code == StorageErrorCode::None);
    // Cancelled in the middle.
    Write(file, file.size()); int left = 100;
    assert(!Load(320, 428, out, alpha, error, storage, [](void* n) { return --*static_cast<int*>(n) < 0; }, &left));
    assert(error == ImageDecodeError::kCancelled && out.empty() && reads == 1);
    std::puts("PASS image rows: same pixels, a few reads per picture, errors and cancel as before");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    (tmp / "stubs.h").write_text(STUBS)
    for name in ("esp_heap_caps.h", "esp_memory_utils.h", "freertos/FreeRTOS.h", "freertos/task.h", "infra/image/image_geometry.h",
                 "infra/diagnostics/firmware_memory.h", "image_stream.h", "image_decode.h"):
        (tmp / name).parent.mkdir(parents=True, exist_ok=True)
        (tmp / name).write_text('#pragma once\n#include "stubs.h"\n')
    # The card is counted: every read and seek of the reader goes through the stand-in.
    reader = (ROOT / "infra/image/monoleaf_row_reader.h").read_text()
    assert reader.count(" read(fd_") == 1 and reader.count("lseek(fd_") == 1
    (tmp / "infra/image/monoleaf_row_reader.h").write_text(
        reader.replace(" read(fd_", " CardRead(fd_").replace("lseek(fd_", "CardSeek(fd_"))
    (tmp / "image_overlay.cc").write_text(source)
    (tmp / "t.cc").write_text(TEST)
    subprocess.run(["g++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-Wno-ignored-attributes", "-g", "-fsanitize=address,undefined",
                    "-fno-sanitize-recover=all", f"-I{tmp}", "image_overlay.cc", "t.cc", "-o", "t"], check=True, cwd=tmp)
    subprocess.run(["./t"], check=True, cwd=tmp)
