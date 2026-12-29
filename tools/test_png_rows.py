"""PNG pictures are unpacked row by row: the grey pixels are those of the PNG specification for every colour type, depth and
row filter, in every mix of them, and damaged files are refused. The loops of a picture have no call for each pixel.
Compiles the real infra/image/image_stream.cc with stand-ins for the SDK. Host check only: it measures no speed."""
from pathlib import Path
import random
import struct
import subprocess
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
source = (ROOT / "infra/image/image_stream.cc").read_text()
cmake = (ROOT / "CMakeLists.txt").read_text()
# Other tasks get the processor by the clock and not by the row: ten rows of 32 are gone in no time, or take a second.
assert "xTaskGetTickCount() - s.rested >= pdMS_TO_TICKS(100)" in source and "(s.row_index & 31)" not in source
assert "std::memcpy(s.prev, s.cur" not in source
# The buffer of the file is declared before the file, so it is freed after the file was closed.
assert source.index("std::unique_ptr<char, decltype(&heap_caps_free)> buffer(") < source.index('file(std::fopen(path, "rb")')
assert "target_compile_options(zlibstatic PRIVATE -O2)" in cmake and cmake.count("Monoleaf") == 3

STUBS = {
    "esp_heap_caps.h": r'''#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
inline size_t blocks = 0;
inline void* heap_caps_aligned_calloc(size_t a, size_t n, size_t s, int) {
    const size_t bytes = (n * s + a - 1) / a * a; void* p = std::aligned_alloc(a, bytes); std::memset(p, 0, bytes); ++blocks; return p; }
inline void* heap_caps_calloc(size_t n, size_t s, int) { ++blocks; return std::calloc(n, s); }
inline void* heap_caps_malloc(size_t s, int) { ++blocks; return std::malloc(s); }
inline void heap_caps_free(void* p) { if (p) --blocks; std::free(p); }
''',
    "esp_log.h": "#pragma once\n#define ESP_LOGW(...) ((void)0)\n#define ESP_LOGE(...) ((void)0)\n#define ESP_LOGI(...) ((void)0)\n",
    "esp_timer.h": "#pragma once\n#include <cstdint>\ninline int64_t esp_timer_get_time() { return 0; }\n",
    "esp_memory_utils.h": "#pragma once\ninline bool esp_ptr_external_ram(const void*) { return true; }\n",
    "freertos/FreeRTOS.h": r'''#pragma once
#include <cstdint>
using TickType_t = uint32_t; using SemaphoreHandle_t = void*; struct StaticSemaphore_t { int x; };
#define pdMS_TO_TICKS(ms) ((ms) / 10)
#define pdTRUE 1
inline TickType_t tick = 0; inline int rests = 0;
inline TickType_t xTaskGetTickCount() { return ++tick; }
inline void vTaskDelay(TickType_t) { ++rests; }
inline SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t* s) { return s; }
inline int xSemaphoreTake(SemaphoreHandle_t, TickType_t) { return pdTRUE; }
inline void xSemaphoreGive(SemaphoreHandle_t) {}
''',
    "freertos/task.h": "#pragma once\n", "freertos/semphr.h": "#pragma once\n",
    "infra/image/jpeg/jpeg_rom.h": "#pragma once\n#define IMAGE_HAS_ROM_JPEG 0\n",
    "infra/image/image_geometry.h": r'''#pragma once
inline bool FitImageSize(int w, int h, int mw, int mh, int* ow, int* oh) {
    if (w <= mw && h <= mh) { *ow = w; *oh = h; return true; }
    if (1LL * w * mh > 1LL * h * mw) { *ow = mw; *oh = h * mw / w; } else { *oh = mh; *ow = w * mh / h; }
    return *ow > 0 && *oh > 0; }
''',
    "infra/diagnostics/firmware_memory.h": r'''#pragma once
#include <cstddef>
#include <mutex>
inline bool FirmwarePsramCanAllocate(size_t, size_t = 0) { return true; }
inline std::mutex firmware_internal_budget_mutex, firmware_psram_budget_mutex;
struct FirmwareMemoryDemand { explicit FirmwareMemoryDemand(size_t) {} ~FirmwareMemoryDemand() {} };
''',
    "infra/image/image_stream.h": r'''#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>
struct RasterImage { std::vector<uint8_t> pixels; uint16_t width = 0, height = 0;
    bool empty() const { return pixels.empty(); } void Reset() { pixels.clear(); width = height = 0; } void BindDsc() {} };
struct StorageError { explicit operator bool() const { return false; } }; enum class StorageStage { Open, Read, Seek };
inline void CaptureStorageError(StorageError*, StorageStage, int) {}
using ImageDecodeCancelled = bool (*)(void*);
enum class ImageDecodeError : uint8_t { kNone, kInvalidData, kUnsupported, kNoMemory, kFileIo, kCancelled, kInvalidArgument, kFailed };
struct ImageDecodeInput { void* context = nullptr; size_t (*read)(void*, uint8_t*, size_t) = nullptr; };
''',
}
MAIN = r'''
#include "infra/image/image_stream.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
bool DecodePngFileToL8(const char*, int, int, RasterImage&, ImageDecodeCancelled, void*, std::vector<uint8_t>*, ImageDecodeError*, StorageError*);
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        RasterImage image, half; ImageDecodeError error{};
        const bool ok = DecodePngFileToL8(argv[i], 0, 0, image, nullptr, nullptr, nullptr, &error, nullptr);
        if (ok != DecodePngFileToL8(argv[i], 20, 20, half, nullptr, nullptr, nullptr, &error, nullptr) || blocks) return 1;
        std::printf("%d %d %d ", ok, image.width, image.height);
        for (auto p : image.pixels) std::printf("%02x", p);
        std::puts("");
    }
    return rests > 0 ? 0 : 2;
}
'''
random.seed(5)
CHANNELS = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}


def paeth(a, b, c):
    p = a + b - c
    return min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]


def picture(width, height, depth, kind, filters, clear=None, palette=None):
    """A PNG and the grey values that it stands for over white."""
    n = CHANNELS[kind]
    step, top = n * depth // 8, 65535 if depth == 16 else 255
    data, grey, before = bytearray(), bytearray(), bytes(width * step)
    over = lambda value, alpha: (value * alpha + 255 * (255 - alpha) + 127) // 255
    eight = lambda v: (v + 128) // 257 if depth == 16 else v
    for y in range(height):
        row = bytearray()
        for x in range(width):
            raw = [random.randrange(len(palette))] if palette else [random.randrange(top + 1) for _ in range(n)]
            if clear and random.random() < .2:
                raw = list(clear)
            for v in raw:
                row += struct.pack(">H" if depth == 16 else "B", v)
            if palette:
                r, g, b, alpha = palette[raw[0]]
                grey.append(over((r * 30 + g * 59 + b * 11) // 100, alpha))
                continue
            v = [eight(c) for c in raw]
            alpha = v[-1] if kind in (4, 6) else 0 if clear and raw == list(clear) else 255
            grey.append(over(v[0] if n < 3 else (v[0] * 30 + v[1] * 59 + v[2] * 11) // 100, alpha))
        f = random.choice(filters)
        data.append(f)
        for i, value in enumerate(row):
            a, b, c = row[i - step] if i >= step else 0, before[i], before[i - step] if i >= step else 0
            data.append((value - (0, a, b, (a + b) // 2, paeth(a, b, c), 0)[f]) & 255)
        before = bytes(row)
    chunk = lambda name, body: struct.pack(">I", len(body)) + name + body + struct.pack(">I", zlib.crc32(name + body))
    packed = zlib.compress(bytes(data))
    out = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, depth, kind, 0, 0, 0))
    if palette:
        out += chunk(b"PLTE", b"".join(bytes(c[:3]) for c in palette)) + chunk(b"tRNS", bytes(c[3] for c in palette))
    elif clear:
        out += chunk(b"tRNS", b"".join(struct.pack(">H", v) for v in clear))
    for at in range(0, len(packed), 3000):
        out += chunk(b"IDAT", packed[at:at + 3000])
    return out + chunk(b"IEND", b""), bytes(grey)


cases = []
for kind, depth in ((0, 8), (0, 16), (2, 8), (2, 16), (4, 8), (4, 16), (6, 8), (6, 16)):
    for filters in ([0], [1], [2], [3], [4], range(5)):
        cases.append(picture(61, 37, depth, kind, filters))
    cases.append(picture(1, 1, depth, kind, [4]))
    cases.append((picture(30, 30, depth, kind, [5])[0], None))        # a filter that does not exist
    cases.append((picture(60, 60, depth, kind, range(5))[0][:-900], None))  # cut short
cases.append(picture(40, 40, 8, 0, range(5), clear=[32]))
cases.append(picture(40, 40, 16, 2, range(5), clear=[1, 700, 65535]))
cases.append(picture(70, 40, 8, 3, range(5), palette=[tuple(random.randrange(256) for _ in range(4)) for _ in range(90)]))

with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    for name, text in STUBS.items():
        path = tmp / "stubs" / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
    (tmp / "infra/image").mkdir(parents=True)
    (tmp / "infra/image/image_stream.cc").write_text(source)  # beside no other header: the stand-ins are found
    (tmp / "main.cc").write_text(MAIN)
    include = ["-I", tmp / "stubs", "-I", tmp / "stubs/infra/image", "-I", ROOT, "-I", ROOT / "infra/image"]
    build = ["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-Wno-ignored-attributes", *include]
    unit = tmp / "infra/image/image_stream.cc"
    subprocess.run([*build, "-Os", "-fno-stack-protector", "-c", unit, "-o", tmp / "device.o"], check=True)
    code = subprocess.run(["objdump", "-drC", tmp / "device.o"], check=True, capture_output=True, text=True).stdout
    for part in code.split("\n\n"):
        if "PngUnfilterRow(" in part[:120] or "PngRowToGray(" in part[:120] or "::Divide(" in part[:120]:
            assert "call" not in part, part[:120]
    assert "PngUnfilterRow(" in code
    subprocess.run([*build, "-O1", "-g", "-fsanitize=address,undefined", unit, tmp / "main.cc", "-lz", "-o", tmp / "run"], check=True)
    names = []
    for i, (data, _) in enumerate(cases):
        names.append(tmp / f"{i}.png")
        names[-1].write_bytes(data)
    lines = subprocess.run([tmp / "run", *names], check=True, capture_output=True, text=True).stdout.splitlines()
assert len(lines) == len(cases)
for i, (line, (_, grey)) in enumerate(zip(lines, cases)):
    ok, _, _, *pixels = line.split()
    assert ok == ("0" if grey is None else "1"), i
    assert grey is None or bytes.fromhex(pixels[0]) == grey, i
print(f"PASS PNG rows: {len(cases)} pictures, every pixel as the specification says")
