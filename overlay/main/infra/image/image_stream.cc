// xtensa-g++：本文件在 -Os 下可能 ICE（cfgcleanup try_forward_edges）
#pragma GCC optimize("O1")

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_memory_utils.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <zlib.h>
#include "jpeg/jpeg_rom.h"
#include "image_stream.h"
#include "infra/diagnostics/firmware_memory.h"
#include "image_geometry.h"
#include "image_resample.h"

static constexpr const char* TAG = "ImgStream";
static constexpr size_t kChunkIo = 8 * 1024;
static constexpr size_t kMaxPngOutput = 1024 * 1024;  // 缩放后 L8 最大字节数

struct ImageStreamPngWorkspace {
    uint8_t io[kChunkIo];                    // 压缩输入块
    uint8_t palette[256 * 4];                // RGBA 调色板
    alignas(16) uint8_t inflate[64 * 1024];  // zlib 状态及 32 KiB 窗口的固定内存池
    size_t used = 0;                         // zlib 内存池游标
};

static constexpr size_t kPngWorkspaceBytes = sizeof(ImageStreamPngWorkspace);  // 固定解压工作区，像素行另按实际宽度分配
static StaticSemaphore_t s_png_mutex_storage;

static SemaphoreHandle_t PngMutex() {
    static SemaphoreHandle_t mutex = xSemaphoreCreateMutexStatic(&s_png_mutex_storage);
    return mutex;
}

struct ImageStreamPngLock {
    SemaphoreHandle_t mutex;  // 当前请求独占的工作区锁

    ~ImageStreamPngLock() {
        xSemaphoreGive(mutex);
    }
};

static voidpf PngZalloc(voidpf opaque, uInt count, uInt size) {
    auto* work = static_cast<ImageStreamPngWorkspace*>(opaque);
    if (size != 0 && count > sizeof(work->inflate) / size) {
        return nullptr;
    }
    const size_t bytes = static_cast<size_t>(count) * size;
    const size_t offset = (work->used + 15) & ~size_t(15);
    if (offset > sizeof(work->inflate) || bytes > sizeof(work->inflate) - offset) {
        return nullptr;
    }
    void* ptr = work->inflate + offset;
    std::memset(ptr, 0, bytes);
    work->used = offset + bytes;
    return ptr;
}

static void PngZfree(voidpf, voidpf) {
    // 单次 inflate 生命周期结束后整体释放固定工作区。
}

static bool AllocRasterL8(RasterImage& out, int w, int h) {
    out.Reset();
    if (w <= 0 || h <= 0) {
        return false;
    }
    const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    try {
        out.pixels.assign(n, 0xFF);
    } catch (const std::bad_alloc&) {
        return false;
    }
    if (out.pixels.size() != n) {
        out.Reset();
        return false;
    }
    out.width = static_cast<uint16_t>(w);
    out.height = static_cast<uint16_t>(h);
    out.BindDsc();
    return true;
}

static uint32_t RdBe32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

#if IMAGE_HAS_ROM_JPEG

struct ImageStreamJpegCtx {
    ImageDecodeInput input{};  // 借用文件或外部流，不持有业务读取器
    FILE* file = nullptr;      // 文件入口保留原有内存预算、输出尺寸与 I/O 错误处理
    RasterImage* out = nullptr;
    ImageDecodeCancelled cancelled = nullptr;  // 文件调用方取消条件
    void* user = nullptr;                      // 取消条件上下文
    ImageDecodeError* error = nullptr;         // 文件调用方错误输出
    int src_w = 0;
    int src_h = 0;
    int scale = 0;
    int dec_w = 0;
    int dec_h = 0;
    int out_w = 0;
    int out_h = 0;
    // Monoleaf: area-averaged output. tjpgd hands over one MCU at a time, so the grey pixels of the current MCU row
    // are collected in `band` and go through the scaler when the next MCU row starts.
    ImageAreaScaler scaler;
    uint8_t* band = nullptr;  // dec_w x kJpegBandRows grey values; null keeps the previous nearest sampling
    int band_top = -1;        // first decoded row held in band
    int band_rows = 0;        // decoded rows held in band
};

static constexpr int kJpegBandRows = 16;  // tallest MCU tjpgd produces (2x2 blocks of 8 rows), before its own scaling

static void JpegFlushBand(ImageStreamJpegCtx& ctx) {
    for (int row = 0; row < ctx.band_rows; ++row) {
        ctx.scaler.Push(ctx.band + size_t(row) * ctx.dec_w,
                        ctx.out->pixels.data() + size_t(ctx.scaler.rows_out()) * ctx.out_w);
    }
    ctx.band_rows = 0;
}

static bool JpegCancelled(const ImageStreamJpegCtx& ctx) {
    return ctx.cancelled && ctx.cancelled(ctx.user);
}

static UINT JpegInFunc(JDEC* jd, BYTE* buff, UINT nbyte) {
    auto* ctx = static_cast<ImageStreamJpegCtx*>(jd->device);
    if (ctx == nullptr || JpegCancelled(*ctx) || !ctx->input.read) {
        return 0;
    }
    const size_t count = ctx->input.read(ctx->input.context, buff, nbyte);
    return count <= nbyte ? static_cast<UINT>(count) : 0;
}

static UINT JpegOutFunc(JDEC* jd, void* bitmap, JRECT* rect) {
    auto* ctx = static_cast<ImageStreamJpegCtx*>(jd->device);
    if (ctx == nullptr || ctx->out == nullptr || ctx->out->empty() || ctx->dec_w <= 0 || ctx->dec_h <= 0 ||
        JpegCancelled(*ctx)) {
        return 0;
    }
    const BYTE* src = static_cast<const BYTE*>(bitmap);
    const int rw = rect->right - rect->left + 1;
    if (ctx->band) {
        const int rows = std::min(rect->bottom - rect->top + 1, kJpegBandRows);
        const int columns = std::min<int>(rw, ctx->dec_w - rect->left);
        if (rect->top != ctx->band_top) {
            JpegFlushBand(*ctx);
            ctx->band_top = rect->top;
            ctx->band_rows = std::max(0, rows);
            std::memset(ctx->band, 0xFF, size_t(ctx->band_rows) * ctx->dec_w);
        }
        for (int y = 0; y < std::min(rows, ctx->band_rows); ++y) {
            const BYTE* pixel = src + size_t(y) * rw * 3;
            uint8_t* target = ctx->band + size_t(y) * ctx->dec_w + rect->left;
            for (int x = 0; x < columns; ++x, pixel += 3) {
                target[x] = static_cast<uint8_t>((pixel[0] * 30 + pixel[1] * 59 + pixel[2] * 11) / 100);
            }
        }
        return 1;
    }
    if (ctx->file) {
        const int top = (int64_t(rect->top) * ctx->out_h + ctx->dec_h - 1) / ctx->dec_h;
        const int bottom =
            std::min<int64_t>(ctx->out_h, ((int64_t(rect->bottom) + 1) * ctx->out_h + ctx->dec_h - 1) / ctx->dec_h);
        const int left = (int64_t(rect->left) * ctx->out_w + ctx->dec_w - 1) / ctx->dec_w;
        const int right =
            std::min<int64_t>(ctx->out_w, ((int64_t(rect->right) + 1) * ctx->out_w + ctx->dec_w - 1) / ctx->dec_w);
        for (int y = top; y < bottom; ++y) {
            const int sy = int64_t(y) * ctx->dec_h / ctx->out_h - rect->top;
            for (int x = left; x < right; ++x) {
                const int sx = int64_t(x) * ctx->dec_w / ctx->out_w - rect->left;
                const BYTE* pixel = src + (size_t(sy) * rw + sx) * 3;
                const uint8_t gray = (pixel[0] * 30 + pixel[1] * 59 + pixel[2] * 11) / 100;
                ctx->out->pixels[size_t(y) * ctx->out_w + x] = gray;
            }
        }
        return 1;
    }
    // 保留源像素正向映射的最终覆盖结果，只采样每个目标位置的最后一个源像素。
    const int top = int64_t(rect->top) * ctx->out_h / ctx->dec_h;
    const int bottom = (int64_t(rect->bottom) + 1) * ctx->out_h / ctx->dec_h;
    const int left = int64_t(rect->left) * ctx->out_w / ctx->dec_w;
    const int right = (int64_t(rect->right) + 1) * ctx->out_w / ctx->dec_w;
    const int x_step = ctx->dec_w / ctx->out_w;
    const int x_remainder_step = ctx->dec_w % ctx->out_w;
    const int64_t first_x = (int64_t(left) + 1) * ctx->dec_w - 1;
    for (int y = top; y < bottom; ++y) {
        const int sy = ((int64_t(y) + 1) * ctx->dec_h - 1) / ctx->out_h - rect->top;
        int sx = first_x / ctx->out_w - rect->left;
        int remainder = first_x % ctx->out_w;
        const BYTE* row = src + size_t(sy) * rw * 3;
        uint8_t* target = ctx->out->pixels.data() + size_t(y) * ctx->out_w;
        for (int x = left; x < right; ++x) {
            const BYTE* pixel = row + size_t(sx) * 3;
            target[x] = (pixel[0] * 30 + pixel[1] * 59 + pixel[2] * 11) / 100;
            sx += x_step;
            remainder += x_remainder_step;
            if (remainder >= ctx->out_w) {
                remainder -= ctx->out_w;
                ++sx;
            }
        }
    }
    return 1;
}

static bool DecodeJpegInput(ImageStreamJpegCtx& ctx, int max_w, int max_h, RasterImage& out) {
    constexpr size_t kPool = 32768;
    constexpr size_t kInternalPoolThreshold = kPool + kPool / 2; // 申请前内部空闲量须超过工作区的 1.5 倍
    constexpr size_t kMemoryReserve = kFirmwarePsramReserveBytes;  // 文件解码保留的 PSRAM
    constexpr size_t kOutputLimit = 8 * 1024 * 1024;    // 文件解码的工作区与结果上限
    if (ctx.file && heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) < kMemoryReserve) {
        if (ctx.error) {
            *ctx.error = ImageDecodeError::kNoMemory;
        }
        return false;
    }
    void* pool = nullptr;
    {
        std::lock_guard<std::mutex> lock(firmware_internal_budget_mutex);
        if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) > kInternalPoolThreshold) {
            pool = heap_caps_malloc(kPool, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        }
    }
    if (!pool) {
        pool = heap_caps_malloc(kPool, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (pool == nullptr) {
        if (ctx.error) {
            *ctx.error = ImageDecodeError::kNoMemory;
        }
        ESP_LOGE(TAG, "decode=stream jpeg pool alloc fail");
        return false;
    }

    JDEC jdec{};
    JRESULT jr = jd_prepare(&jdec, JpegInFunc, pool, kPool, &ctx);
    if (jr != JDR_OK) {
        if (ctx.error) {
            *ctx.error = JpegCancelled(ctx)                   ? ImageDecodeError::kCancelled
                         : ctx.file && std::ferror(ctx.file)  ? ImageDecodeError::kFileIo
                         : (jr == JDR_MEM1 || jr == JDR_MEM2) ? ImageDecodeError::kNoMemory
                         : jr == JDR_FMT3                     ? ImageDecodeError::kUnsupported
                                                              : ImageDecodeError::kInvalidData;
        }
        ESP_LOGW(TAG, "decode=stream jpeg prepare err=%d%s", static_cast<int>(jr),
                 jr == JDR_FMT3 ? " (unsupported, e.g. progressive)" : "");
        heap_caps_free(pool);
        return false;
    }
    if (JpegCancelled(ctx)) {
        if (ctx.error) {
            *ctx.error = ImageDecodeError::kCancelled;
        }
        heap_caps_free(pool);
        out.Reset();
        return false;
    }

    ctx.src_w = static_cast<int>(jdec.width);
    ctx.src_h = static_cast<int>(jdec.height);

    // 先算目标拟合框，再选仍能盖住该框的最大 tjpgd scale（避免 1/8 解得比槽位还小）
    int fit_w = 0;
    int fit_h = 0;
    if (max_w == 0 && max_h == 0) {
        max_w = ctx.src_w;
        max_h = ctx.src_h;
    }
    if (!FitImageSize(ctx.src_w, ctx.src_h, max_w, max_h, &fit_w, &fit_h)) {
        heap_caps_free(pool);
        return false;
    }
    int scale = 0;
    for (int s = 0; s <= 3; ++s) {
        const int ow = std::max(1, ctx.src_w >> s);
        const int oh = std::max(1, ctx.src_h >> s);
        if (ow >= fit_w && oh >= fit_h) {
            scale = s;
        } else {
            break;
        }
    }
    ctx.scale = scale;
    ctx.dec_w = std::max(1, ctx.src_w >> scale);
    ctx.dec_h = std::max(1, ctx.src_h >> scale);
    FitImageSize(ctx.dec_w, ctx.dec_h, max_w, max_h, &ctx.out_w, &ctx.out_h);
    if (ctx.file) {
        ctx.out_w = fit_w;
        ctx.out_h = fit_h;
    }
    if (ctx.file) {
        const size_t bytes = size_t(ctx.out_w) * ctx.out_h;
        const size_t free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (free < kMemoryReserve || bytes > free - kMemoryReserve || bytes > kOutputLimit - kPool) {
            if (ctx.error) {
                *ctx.error = ImageDecodeError::kNoMemory;
            }
            heap_caps_free(pool);
            return false;
        }
    }
    if (!AllocRasterL8(out, ctx.out_w, ctx.out_h)) {
        if (ctx.error) {
            *ctx.error = ImageDecodeError::kNoMemory;
        }
        heap_caps_free(pool);
        return false;
    }
    ctx.out = &out;
    if (ctx.file && out.pixels.size() > 4096 && !esp_ptr_external_ram(out.pixels.data())) {
        if (ctx.error) {
            *ctx.error = ImageDecodeError::kNoMemory;
        }
        heap_caps_free(pool);
        out.Reset();
        return false;
    }

    // Monoleaf: tjpgd only halves, quarters or eighths (averaging as it goes); the remaining step down to the
    // target used to pick one pixel per destination pixel. It is now an area average too. Without the band
    // buffer the previous sampling is kept.
    std::unique_ptr<uint8_t, decltype(&heap_caps_free)> band(nullptr, heap_caps_free);
    if (ctx.out_w != ctx.dec_w || ctx.out_h != ctx.dec_h) {
        std::lock_guard<std::mutex> lock(firmware_psram_budget_mutex);
        const size_t band_bytes = size_t(ctx.dec_w) * kJpegBandRows;
        if (FirmwarePsramCanAllocate(band_bytes, size_t(ctx.out_w) * 6)) {
            band.reset(static_cast<uint8_t*>(heap_caps_malloc(band_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
            if (band && ctx.scaler.Begin(ctx.dec_w, ctx.dec_h, ctx.out_w, ctx.out_h)) {
                ctx.band = band.get();
            } else {
                band.reset();
            }
        }
    }

    ESP_LOGI(TAG, "decode=stream jpeg %dx%d scale=1/%d -> %dx%d%s", ctx.src_w, ctx.src_h, 1 << scale, ctx.out_w,
             ctx.out_h, ctx.band ? " area" : "");
    jr = jd_decomp(&jdec, JpegOutFunc, static_cast<BYTE>(scale));
    if (jr == JDR_OK && ctx.band) {
        JpegFlushBand(ctx);
    }
    ctx.band = nullptr;
    heap_caps_free(pool);
    if (jr != JDR_OK) {
        if (ctx.error) {
            *ctx.error = JpegCancelled(ctx)                  ? ImageDecodeError::kCancelled
                         : ctx.file && std::ferror(ctx.file) ? ImageDecodeError::kFileIo
                                                             : ImageDecodeError::kInvalidData;
        }
        ESP_LOGW(TAG, "decode=stream jpeg decomp err=%d", static_cast<int>(jr));
        out.Reset();
        return false;
    }
    out.BindDsc();
    if (ctx.error) {
        *ctx.error = ImageDecodeError::kNone;
    }
    return true;
}

#endif

struct ImageStreamPngStream {
    uint32_t width = 0;
    uint32_t height = 0;
    uint8_t color_type = 0;
    uint8_t bit_depth = 8;                     // 原始通道位深
    ImageDecodeCancelled cancelled = nullptr;  // 文件或内存调用方取消条件
    void* cancel_context = nullptr;            // 取消条件状态
    ImageStreamPngWorkspace* work = nullptr;   // 借用独占的固定工作区
    bool z_end = false;                        // 已完整校验 zlib 流尾
    int bpp = 0;
    int row_bytes = 0;

    z_stream z{};
    bool z_init = false;
    uint8_t* prev = nullptr;
    uint8_t* cur = nullptr;
    uint8_t* pal = nullptr;                 // 索引色 PLTE，每项 RGBA
    int pal_n = 0;                          // 调色板有效项数
    uint16_t transparent[3] = {};           // tRNS 透明色键，按灰度或 RGB 通道保存
    bool has_transparent = false;           // 是否存在灰度或 RGB 透明色键
    std::vector<uint8_t>* alpha = nullptr;  // 叠加模式的透明度输出
    ImageDecodeError* error = nullptr;      // 调用方接收的失败原因
    uint32_t row_index = 0;
    size_t row_fill = 0;
    int64_t read_us = 0, inflate_us = 0, rows_us = 0;  // where the time of a picture went, for the log
    TickType_t rested = 0;  // when other tasks last had the processor
    // Monoleaf: area-averaged output. Every source row is converted to grey and pushed through the scaler.
    ImageAreaScaler scaler;
    uint8_t* gray = nullptr;  // one source row as grey over white (width bytes); null keeps nearest sampling
};

static void PngStreamFree(ImageStreamPngStream& s) {
    if (s.z_init) {
        inflateEnd(&s.z);
        s.z_init = false;
    }
    s.prev = s.cur = s.pal = s.gray = nullptr;
}

MONOLEAF_PIXEL_INLINE static inline unsigned Paeth(int a, int b, int c) {
    const int up = b - c, left = a - c, both = up + left;
    const int pa = up < 0 ? -up : up, pb = left < 0 ? -left : left, pc = both < 0 ? -both : both;
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

// Monoleaf: each channel is followed by itself, so that its left and upper left values stay in registers. A wallpaper has
// some 3 MB of these bytes. This file is compiled for size (see the top), the loops below are not.
MONOLEAF_RESAMPLE_OPTIMIZE_O3 static bool PngUnfilterRow(uint8_t* row, const uint8_t* prev, int row_bytes, int bpp,
                                                         uint8_t filter) {
    uint8_t* const data = row + 1;
    const int n = row_bytes;
    switch (filter) {
        case 0:
            return true;
        case 1:
            for (int i = bpp; i < n; ++i) {
                data[i] = static_cast<uint8_t>(data[i] + data[i - bpp]);
            }
            return true;
        case 2:
            if (prev) {
                for (int i = 0; i < n; ++i) {
                    data[i] = static_cast<uint8_t>(data[i] + prev[i]);
                }
            }
            return true;
        case 3:
            for (int channel = 0; channel < bpp; ++channel) {
                unsigned left = 0;
                for (int i = channel; i < n; i += bpp) {
                    const unsigned up = prev ? prev[i] : 0;
                    left = (data[i] + ((left + up) >> 1)) & 255;
                    data[i] = static_cast<uint8_t>(left);
                }
            }
            return true;
        case 4:
            for (int channel = 0; channel < bpp; ++channel) {
                unsigned left = 0, up_left = 0;
                for (int i = channel; i < n; i += bpp) {
                    const unsigned up = prev ? prev[i] : 0;
                    left = (data[i] + Paeth(static_cast<int>(left), static_cast<int>(up), static_cast<int>(up_left))) & 255;
                    up_left = up;
                    data[i] = static_cast<uint8_t>(left);
                }
            }
            return true;
        default:
            return false;
    }
}

static bool PngCancelled(const ImageStreamPngStream& s) {
    return s.cancelled != nullptr && s.cancelled(s.cancel_context);
}

// Monoleaf: one whole source row as grey composited over white, for the area-averaged scaler. The arithmetic per
// pixel is the same as in SamplePngRowToL8 below; the colour type is tested once per row instead of once per pixel.
MONOLEAF_RESAMPLE_OPTIMIZE_O3 static bool PngRowToGray(const ImageStreamPngStream& s, const uint8_t* p, uint8_t* gray) {
    const int width = static_cast<int>(s.width);
    const auto over_white = [](unsigned value, unsigned alpha) MONOLEAF_PIXEL_INLINE {
        return static_cast<uint8_t>(alpha == 255 ? value : (value * alpha + 255 * (255 - alpha) + 127) / 255);
    };
    if (s.color_type == 3) {
        if (s.pal == nullptr) {
            return false;
        }
        for (int x = 0; x < width; ++x) {
            const unsigned index = p[x];
            if (index >= unsigned(s.pal_n)) {
                return false;
            }
            const uint8_t* color = s.pal + index * 4;
            gray[x] = over_white((color[0] * 30 + color[1] * 59 + color[2] * 11) / 100, color[3]);
        }
        return true;
    }
    if (s.bit_depth == 8) {
        switch (s.color_type) {
            case 0:
                for (int x = 0; x < width; ++x) {
                    gray[x] = s.has_transparent && p[x] == s.transparent[0] ? 255 : p[x];
                }
                return true;
            case 4:
                for (int x = 0; x < width; ++x, p += 2) {
                    gray[x] = over_white(p[0], p[1]);
                }
                return true;
            case 2:
                for (int x = 0; x < width; ++x, p += 3) {
                    const bool clear = s.has_transparent && p[0] == s.transparent[0] && p[1] == s.transparent[1] &&
                                       p[2] == s.transparent[2];
                    gray[x] = clear ? 255 : static_cast<uint8_t>((p[0] * 30 + p[1] * 59 + p[2] * 11) / 100);
                }
                return true;
            default:
                for (int x = 0; x < width; ++x, p += 4) {
                    gray[x] = over_white((p[0] * 30 + p[1] * 59 + p[2] * 11) / 100, p[3]);
                }
                return true;
        }
    }
    // 16 bits per channel: reduced to 8 bits exactly as the sampled path does.
    const int channels = s.bpp / 2;
    for (int x = 0; x < width; ++x, p += s.bpp) {
        const auto raw = [p](int channel) MONOLEAF_PIXEL_INLINE { return (unsigned(p[channel * 2]) << 8) | p[channel * 2 + 1]; };
        const auto sample = [&raw](int channel) MONOLEAF_PIXEL_INLINE { return (raw(channel) + 128) / 257; };
        unsigned value, alpha = 255;
        if (channels <= 2) {
            value = sample(0);
            if (channels == 2) {
                alpha = sample(1);
            } else if (s.has_transparent && raw(0) == s.transparent[0]) {
                alpha = 0;
            }
        } else {
            value = (sample(0) * 30 + sample(1) * 59 + sample(2) * 11) / 100;
            if (channels == 4) {
                alpha = sample(3);
            } else if (s.has_transparent && raw(0) == s.transparent[0] && raw(1) == s.transparent[1] &&
                       raw(2) == s.transparent[2]) {
                alpha = 0;
            }
        }
        gray[x] = over_white(value, alpha);
    }
    return true;
}

static bool SamplePngRowToL8(ImageStreamPngStream& s, const uint8_t* row_data, int src_y, RasterImage& out) {
    if (s.gray) {
        if (!PngRowToGray(s, row_data, s.gray)) {
            return false;
        }
        s.scaler.Push(s.gray, out.pixels.data() + size_t(s.scaler.rows_out()) * out.width);
        return true;
    }
    // 最近邻只选定一条源行，避免高度增加时反复覆盖同一目标行。
    const int dy = static_cast<int>((int64_t(src_y) * out.height + s.height - 1) / s.height);
    if (dy >= out.height || int64_t(dy) * s.height / out.height != src_y) {
        return true;
    }
    const int step = s.bit_depth / 8;
    for (int dx = 0; dx < out.width; ++dx) {
        const int sx = int64_t(dx) * s.width / out.width;
        const uint8_t* p = row_data + sx * s.bpp;
        const auto raw = [p, step](int channel) -> unsigned {
            const auto* value = p + channel * step;
            return step == 2 ? (unsigned(value[0]) << 8) | value[1] : value[0];
        };
        const auto sample = [&raw, step](int channel) -> unsigned {
            return step == 2 ? (raw(channel) + 128) / 257 : raw(channel);
        };
        unsigned gray = 128, alpha = 255;
        if (s.color_type == 3) {
            const unsigned index = p[0];
            if (s.pal == nullptr || index >= unsigned(s.pal_n)) {
                return false;
            }
            const uint8_t* color = s.pal + index * 4;
            gray = (color[0] * 30 + color[1] * 59 + color[2] * 11) / 100;
            alpha = color[3];
        } else if (s.color_type == 0 || s.color_type == 4) {
            gray = sample(0);
            if (s.color_type == 0 && s.has_transparent && raw(0) == s.transparent[0]) {
                alpha = 0;
            }
            if (s.color_type == 4) {
                alpha = sample(1);
            }
        } else {
            gray = (sample(0) * 30 + sample(1) * 59 + sample(2) * 11) / 100;
            if (s.color_type == 2 && s.has_transparent && raw(0) == s.transparent[0] && raw(1) == s.transparent[1] &&
                raw(2) == s.transparent[2]) {
                alpha = 0;
            }
            if (s.color_type == 6) {
                alpha = sample(3);
            }
        }
        const size_t index = size_t(dy) * out.width + dx;
        const uint8_t value = s.alpha ? gray : (gray * alpha + 255 * (255 - alpha) + 127) / 255;
        out.pixels[index] = value;
        if (s.alpha && !s.alpha->empty()) {
            (*s.alpha)[index] = alpha;
        }
    }
    return true;
}

static bool PngEmitFullRows(ImageStreamPngStream& s, RasterImage& out) {
    const size_t need = static_cast<size_t>(s.row_bytes) + 1;
    while (s.row_fill >= need && s.row_index < s.height) {
        const uint8_t filter = s.cur[0];
        if (!PngUnfilterRow(s.cur, s.row_index == 0 ? nullptr : s.prev, s.row_bytes, s.bpp, filter)) {
            ESP_LOGW(TAG, "decode=stream png bad filter %u", filter);
            return false;
        }
        if (!SamplePngRowToL8(s, s.cur + 1, static_cast<int>(s.row_index), out)) {
            return false;
        }
        // The row that is done becomes the one before; its place is behind its filter byte.
        uint8_t* const next = s.prev - 1;
        s.prev = s.cur + 1;
        s.cur = next;
        s.row_index++;
        s.row_fill = 0;
    }
    return true;
}

static bool PngFeed(ImageStreamPngStream& s, const uint8_t* data, size_t len, bool finish, RasterImage& out) {
    if (!s.z_init) {
        s.z = {};
        s.z.zalloc = PngZalloc;
        s.z.zfree = PngZfree;
        s.z.opaque = s.work;
        const int status = inflateInit(&s.z);
        if (status != Z_OK) {
            if (s.error) {
                *s.error = status == Z_MEM_ERROR ? ImageDecodeError::kNoMemory : ImageDecodeError::kFailed;
            }
            return false;
        }
        s.z_init = true;
    }

    size_t in_off = 0;
    for (;;) {
        if (PngCancelled(s)) {
            return false;
        }
        if (s.z_end) {
            return in_off == len;
        }
        uint8_t excess;
        const bool rows_done = s.row_index >= s.height;
        const size_t capacity = rows_done ? 1 : (size_t(s.row_bytes) + 1 - s.row_fill);
        const size_t in_left = (data != nullptr && in_off < len) ? (len - in_off) : 0;
        s.z.next_in = (in_left > 0) ? const_cast<Bytef*>(data + in_off) : nullptr;
        s.z.avail_in = static_cast<uInt>(in_left);
        s.z.next_out = rows_done ? &excess : s.cur + s.row_fill;
        s.z.avail_out = static_cast<uInt>(capacity);
        const int64_t before = esp_timer_get_time();
        const int zret = inflate(&s.z, finish ? Z_FINISH : Z_NO_FLUSH);
        const int64_t unpacked = esp_timer_get_time();
        s.inflate_us += unpacked - before;
        const size_t took = in_left - s.z.avail_in;
        in_off += took;
        const size_t got = capacity - s.z.avail_out;
        if (rows_done && got != 0) {
            return false;
        }
        s.row_fill += got;

        if (zret != Z_OK && zret != Z_STREAM_END && zret != Z_BUF_ERROR) {
            if (s.error) {
                *s.error = zret == Z_MEM_ERROR ? ImageDecodeError::kNoMemory : ImageDecodeError::kInvalidData;
            }
            ESP_LOGW(TAG, "decode=stream png inflate err=%d", zret);
            return false;
        }
        if (!PngEmitFullRows(s, out)) {
            return false;
        }
        s.rows_us += esp_timer_get_time() - unpacked;
        if (zret == Z_STREAM_END) {
            s.z_end = true;
            return s.row_index == s.height && s.row_fill == 0 && in_off == len;
        }
        // Monoleaf: every 32 rows, and again for each part of such a row, was a tenth to a third of a second for a picture.
        if (xTaskGetTickCount() - s.rested >= pdMS_TO_TICKS(100)) {
            vTaskDelay(1);
            s.rested = xTaskGetTickCount();
        }
        if (in_off >= len && (!finish || got == 0)) {
            break;
        }
        if (got == 0 && took == 0) {
            return false;
        }
    }
    return true;
}

using ImageStreamPngReadFn = bool (*)(void* ctx, uint8_t* dst, size_t n);
using ImageStreamPngSkipFn = bool (*)(void* ctx, size_t n);

struct ImageStreamPngMem {
    const uint8_t* p = nullptr;  // PNG 输入数据
    size_t n = 0;                // 输入数据总字节数
    size_t off = 0;              // 当前读取偏移
};

static bool MemPngRead(void* ctx, uint8_t* dst, size_t n) {
    auto* m = static_cast<ImageStreamPngMem*>(ctx);
    if (m->off > m->n || n > m->n - m->off) {
        return false;
    }
    if (n > 0) {
        std::memcpy(dst, m->p + m->off, n);
    }
    m->off += n;
    return true;
}

static bool MemPngSkip(void* ctx, size_t n) {
    auto* m = static_cast<ImageStreamPngMem*>(ctx);
    if (m->off > m->n || n > m->n - m->off) {
        return false;
    }
    m->off += n;
    return true;
}

struct ImageStreamPngFile {
    FILE* file;                      // 当前输入文件
    StorageError* storage_error;      // 首次 I/O 失败的输出
    ImageDecodeCancelled cancelled;  // 调用方取消条件
    void* context;                   // 调用方状态
};

static bool FilePngRead(void* context, uint8_t* dst, size_t n) {
    auto* input = static_cast<ImageStreamPngFile*>(context);
    if (input->cancelled && input->cancelled(input->context)) {
        return false;
    }
    const auto count = std::fread(dst, 1, n, input->file);
    if (count != n && std::ferror(input->file)) {
        CaptureStorageError(input->storage_error, StorageStage::Read, errno);
    }
    return count == n;
}

static bool FilePngSkip(void* context, size_t n) {
    uint8_t buffer[256];
    while (n != 0) {
        const size_t count = std::min(n, sizeof(buffer));
        if (!FilePngRead(context, buffer, count)) {
            return false;
        }
        n -= count;
    }
    return true;
}

// 按行解压并缩放，仅保留当前行和上一行，避免分配完整 RGBA 图像。
static bool DecodePngRows(ImageStreamPngReadFn read, ImageStreamPngSkipFn skip, void* ctx, int max_w, int max_h,
                          RasterImage& out, ImageDecodeCancelled cancelled = nullptr, void* cancel_context = nullptr,
                          std::vector<uint8_t>* alpha = nullptr, ImageDecodeError* error = nullptr) {
    out.Reset();
    if (error) {
        *error = ImageDecodeError::kInvalidData;
    }
    const bool original_size = max_w == 0 && max_h == 0;
    FirmwareMemoryDemand demand(kPngWorkspaceBytes);
    std::vector<uint8_t>().swap(out.pixels);
    ImageStreamPngStream s{};
    s.alpha = alpha;
    s.error = error;
    if (alpha) {
        alpha->clear();
    }
    s.cancelled = cancelled;
    s.cancel_context = cancel_context;
    SemaphoreHandle_t mutex = PngMutex();
    if (mutex == nullptr) {
        if (error) {
            *error = ImageDecodeError::kNoMemory;
        }
        return false;
    }
    while (xSemaphoreTake(mutex, pdMS_TO_TICKS(20)) != pdTRUE) {
        if (PngCancelled(s)) {
            if (error) {
                *error = ImageDecodeError::kCancelled;
            }
            return false;
        }
    }
    ImageStreamPngLock lock{mutex};
    std::unique_ptr<ImageStreamPngWorkspace, decltype(&heap_caps_free)> work(nullptr, heap_caps_free);
    {
        std::lock_guard<std::mutex> budget_lock(firmware_psram_budget_mutex);
        if (FirmwarePsramCanAllocate(kPngWorkspaceBytes)) {
            work.reset(static_cast<ImageStreamPngWorkspace*>(
                heap_caps_aligned_calloc(16, 1, kPngWorkspaceBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
        }
    }
    if (!work || PngCancelled(s)) {
        if (error) {
            *error = PngCancelled(s) ? ImageDecodeError::kCancelled : ImageDecodeError::kNoMemory;
        }
        return false;
    }
    s.work = work.get();
    std::unique_ptr<uint8_t, decltype(&heap_caps_free)> row_buffer(nullptr, heap_caps_free);

    std::unique_ptr<uint8_t, decltype(&heap_caps_free)> gray_row(nullptr, heap_caps_free);
    uint8_t sig[8];
    if (!read(ctx, sig, 8) || std::memcmp(sig, "\x89PNG\r\n\x1a\n", 8) != 0) {
        ESP_LOGW(TAG, "decode=stream png bad signature");
        return false;
    }

    uint8_t* io = work->io;

    const auto skip_bytes = [&](size_t bytes) {
        while (bytes != 0) {
            if (PngCancelled(s)) {
                return false;
            }
            const size_t count = std::min(bytes, kChunkIo);
            if (!skip(ctx, count)) {
                return false;
            }
            bytes -= count;
        }
        return true;
    };
    size_t packed = 0;
    bool got_ihdr = false;
    bool done = false;
    bool ok = true;

    while (ok && !done) {
        if (PngCancelled(s)) {
            ok = false;
            break;
        }
        uint8_t hdr[8];
        if (!read(ctx, hdr, 8)) {
            ok = false;
            break;
        }
        const uint32_t len = RdBe32(hdr);
        if (len > INT_MAX || (!got_ihdr && std::memcmp(hdr + 4, "IHDR", 4) != 0)) {
            ok = false;
            break;
        }
        const char type[5] = {static_cast<char>(hdr[4]), static_cast<char>(hdr[5]), static_cast<char>(hdr[6]),
                              static_cast<char>(hdr[7]), 0};

        if (std::strcmp(type, "IHDR") == 0) {
            if (got_ihdr || len != 13 || !read(ctx, io, 13) || !skip_bytes(4)) {
                ok = false;
                break;
            }
            s.width = RdBe32(io);
            s.height = RdBe32(io + 4);
            s.bit_depth = io[8];
            s.color_type = io[9];
            const uint8_t interlace = io[12];
            if (interlace != 0 || io[10] != 0 || io[11] != 0) {
                if (error) {
                    *error = ImageDecodeError::kUnsupported;
                }
                ESP_LOGW(TAG, "decode=stream png interlaced unsupported");
                ok = false;
                break;
            }
            if ((s.bit_depth != 8 && s.bit_depth != 16) || (s.color_type == 3 && s.bit_depth != 8)) {
                if (error) {
                    *error = ImageDecodeError::kUnsupported;
                }
                ESP_LOGW(TAG, "decode=stream png bit_depth=%u unsupported", s.bit_depth);
                ok = false;
                break;
            }
            switch (s.color_type) {
                case 0:
                    s.bpp = 1;
                    break;
                case 2:
                    s.bpp = 3;
                    break;
                case 3:
                    s.bpp = 1;
                    break;
                case 4:
                    s.bpp = 2;
                    break;
                case 6:
                    s.bpp = 4;
                    break;
                default:
                    if (error) {
                        *error = ImageDecodeError::kUnsupported;
                    }
                    ESP_LOGW(TAG, "decode=stream png color_type=%u", s.color_type);
                    ok = false;
                    break;
            }
            if (!ok) {
                break;
            }
            s.bpp *= s.bit_depth / 8;
            const size_t row_bytes = static_cast<size_t>(s.width) * static_cast<size_t>(s.bpp);
            if (s.width == 0 || s.width > UINT16_MAX || s.height == 0 || s.height > INT_MAX) {
                if (error) {
                    *error = ImageDecodeError::kUnsupported;
                }
                ESP_LOGW(TAG, "decode=stream png size reject %ux%u row=%u", static_cast<unsigned>(s.width),
                         static_cast<unsigned>(s.height), static_cast<unsigned>(row_bytes));
                ok = false;
                break;
            }
            s.row_bytes = static_cast<int>(row_bytes);
            int dst_w = 0;
            int dst_h = 0;
            FitImageSize(static_cast<int>(s.width), static_cast<int>(s.height),
                         original_size ? static_cast<int>(s.width) : max_w,
                         original_size ? static_cast<int>(s.height) : max_h, &dst_w, &dst_h);
            const size_t output_bytes = size_t(dst_w) * dst_h;
            const bool size_rejected = dst_w <= 0 || dst_h <= 0 || dst_w > UINT16_MAX || dst_h > UINT16_MAX ||
                                       (!original_size && output_bytes > kMaxPngOutput);
            const size_t row_storage_bytes = (row_bytes + 1) * 2;
            const size_t planes = alpha ? 2 : 1;
            if (size_rejected || output_bytes > (SIZE_MAX - row_storage_bytes) / planes) {
                if (error) {
                    *error = ImageDecodeError::kUnsupported;
                }
                ok = false;
                break;
            }
            const size_t needed = row_storage_bytes + output_bytes * planes;
            FirmwareMemoryDemand pixels_demand(needed);
            std::lock_guard<std::mutex> budget_lock(firmware_psram_budget_mutex);
            if (!FirmwarePsramCanAllocate(needed)) {
                if (error) {
                    *error = ImageDecodeError::kNoMemory;
                }
                ok = false;
                break;
            }
            row_buffer.reset(
                static_cast<uint8_t*>(heap_caps_malloc(row_storage_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
            if (!row_buffer) {
                if (error) {
                    *error = ImageDecodeError::kNoMemory;
                }
                ok = false;
                break;
            }
            s.prev = row_buffer.get() + 1;
            s.cur = row_buffer.get() + row_bytes + 1;
            std::memset(s.prev, 0, row_bytes);

            if (!AllocRasterL8(out, dst_w, dst_h) ||
                (output_bytes > 4096 && !esp_ptr_external_ram(out.pixels.data()))) {
                if (error) {
                    *error = ImageDecodeError::kNoMemory;
                }
                ESP_LOGW(TAG, "decode=stream png output reject %dx%d bytes=%u", dst_w, dst_h, unsigned(output_bytes));
                ok = false;
                break;
            }
            got_ihdr = true;
            s.rested = xTaskGetTickCount();
            // Monoleaf: shrunk pictures are averaged. Overlays keep their separate alpha plane and the sampled
            // path, as does anything the scaler cannot take (too tall, or no working memory).
            if (!alpha && (dst_w != static_cast<int>(s.width) || dst_h != static_cast<int>(s.height)) &&
                s.height <= UINT16_MAX && FirmwarePsramCanAllocate(s.width, size_t(dst_w) * 6)) {
                // Keep optional scratch separate so allocation failure still permits sampled decoding.
                gray_row.reset(static_cast<uint8_t*>(heap_caps_malloc(s.width, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
                if (gray_row && s.scaler.Begin(static_cast<int>(s.width), static_cast<int>(s.height), dst_w, dst_h)) {
                    s.gray = gray_row.get();
                } else {
                    gray_row.reset();
                }
            }
            if (alpha && (s.color_type == 4 || s.color_type == 6)) {
                alpha->assign(output_bytes, 255);
            }
            ESP_LOGI(TAG, "decode=stream png %ux%u type=%u depth=%u work=%u -> %dx%d", unsigned(s.width),
                     unsigned(s.height), s.color_type, s.bit_depth, unsigned(kPngWorkspaceBytes), dst_w, dst_h);
        } else if (std::strcmp(type, "PLTE") == 0) {
            if (s.z_init || len == 0 || (len % 3) != 0 || len > 256 * 3 || len > kChunkIo || !read(ctx, io, len) ||
                !skip_bytes(4)) {
                ok = false;
                break;
            }
            if (s.pal == nullptr) {
                s.pal = work->palette;
            }
            s.pal_n = static_cast<int>(len / 3);
            for (int i = 0; i < s.pal_n; ++i) {
                s.pal[i * 4 + 0] = io[i * 3 + 0];
                s.pal[i * 4 + 1] = io[i * 3 + 1];
                s.pal[i * 4 + 2] = io[i * 3 + 2];
                s.pal[i * 4 + 3] = 255;
            }
        } else if (std::strcmp(type, "tRNS") == 0) {
            if (s.z_init) {
                ok = false;
                break;
            }
            if (alpha && got_ihdr) {
                FirmwareMemoryDemand alpha_demand(out.pixels.size());
                std::lock_guard<std::mutex> budget_lock(firmware_psram_budget_mutex);
                if (alpha->capacity() < out.pixels.size() &&
                    !FirmwarePsramCanAllocate(out.pixels.size())) {
                    if (error) {
                        *error = ImageDecodeError::kNoMemory;
                    }
                    ok = false;
                    break;
                }
                alpha->assign(out.pixels.size(), 255);
            }
            if (s.color_type == 0 || s.color_type == 2) {
                const unsigned channels = s.color_type == 0 ? 1 : 3;
                if (len != channels * 2 || !read(ctx, io, len) || !skip_bytes(4)) {
                    ok = false;
                    break;
                }
                for (unsigned i = 0; i < channels; ++i) {
                    s.transparent[i] = static_cast<uint16_t>((static_cast<unsigned>(io[i * 2]) << 8) | io[i * 2 + 1]);
                }
                s.has_transparent = true;
            } else if (s.color_type == 3 && s.pal != nullptr && len > 0 && len <= static_cast<uint32_t>(s.pal_n) &&
                       len <= kChunkIo) {
                if (!read(ctx, io, len) || !skip_bytes(4)) {
                    ok = false;
                    break;
                }
                for (uint32_t i = 0; i < len; ++i) {
                    s.pal[i * 4 + 3] = io[i];
                }
            } else if (!skip_bytes(static_cast<size_t>(len) + 4)) {
                ok = false;
                break;
            }
        } else if (std::strcmp(type, "IDAT") == 0) {
            if (!got_ihdr || (s.color_type == 3 && s.pal_n <= 0)) {
                ok = false;
                break;
            }
            uint32_t left = len;
            while (left > 0) {
                if (PngCancelled(s)) {
                    ok = false;
                    break;
                }
                const size_t n = left > kChunkIo ? kChunkIo : left;
                const int64_t asked = esp_timer_get_time();
                const bool got_input = read(ctx, io, n);
                s.read_us += esp_timer_get_time() - asked;
                packed += n;
                if (!got_input) {
                    ok = false;
                    break;
                }
                if (!PngFeed(s, io, n, false, out)) {
                    ok = false;
                    break;
                }
                left -= static_cast<uint32_t>(n);
            }
            if (!ok || !skip_bytes(4)) {
                ok = false;
                break;
            }
        } else if (std::strcmp(type, "IEND") == 0) {
            if (len != 0 || !skip_bytes(4)) {
                ok = false;
                break;
            }
            if (got_ihdr && !s.z_end) {
                ok = PngFeed(s, nullptr, 0, true, out);
            }
            done = true;
        } else if (!skip_bytes(static_cast<size_t>(len) + 4)) {
            ok = false;
            break;
        }
    }

    const uint32_t rows = s.row_index;
    const uint32_t h = s.height;
    if (done) {
        ESP_LOGI(TAG, "perf png kb=%u read=%dms inflate=%dms rows=%dms", unsigned(packed / 1024),
                 int(s.read_us / 1000), int(s.inflate_us / 1000), int(s.rows_us / 1000));
    }
    PngStreamFree(s);

    if (!ok || !done || !got_ihdr || !s.z_end || PngCancelled(s) || out.empty() || rows != h) {
        if (error && PngCancelled(s)) {
            *error = ImageDecodeError::kCancelled;
        }
        if (alpha) {
            alpha->clear();
        }
        if (ok && got_ihdr && rows < h) {
            ESP_LOGW(TAG, "decode=stream png incomplete rows %u/%u", static_cast<unsigned>(rows),
                     static_cast<unsigned>(h));
        }
        out.Reset();
        std::vector<uint8_t>().swap(out.pixels);
        return false;
    }
    out.BindDsc();
    if (error) {
        *error = ImageDecodeError::kNone;
    }
    return true;
}

static bool InputPngRead(void* context, uint8_t* bytes, size_t size) {
    const auto& input = *static_cast<const ImageDecodeInput*>(context);
    size_t consumed = 0;
    while (consumed < size) {
        const size_t got = input.read(input.context, bytes + consumed, size - consumed);
        if (got == 0 || got > size - consumed) {
            return false;
        }
        consumed += got;
    }
    return true;
}

static bool InputPngSkip(void* context, size_t size) {
    const auto& input = *static_cast<const ImageDecodeInput*>(context);
    while (size != 0) {
        const size_t got = input.read(input.context, nullptr, size);
        if (got == 0 || got > size) {
            return false;
        }
        size -= got;
    }
    return true;
}

static bool DecodeJpegSource(const ImageDecodeInput& input, FILE* file, int max_w, int max_h, RasterImage& out,
                             ImageDecodeCancelled cancelled, void* context, ImageDecodeError* error) {
    out.Reset();
    if (error) {
        *error = ImageDecodeError::kInvalidArgument;
    }
    if (!input.read || !((max_w == 0 && max_h == 0) || (max_w > 0 && max_h > 0))) {
        return false;
    }
    if (cancelled && cancelled(context)) {
        if (error) {
            *error = ImageDecodeError::kCancelled;
        }
        return false;
    }
    #if IMAGE_HAS_ROM_JPEG
    ImageStreamJpegCtx ctx{};
    ctx.input = input;
    ctx.file = file;
    ctx.cancelled = cancelled;
    ctx.user = context;
    ctx.error = error;
    return DecodeJpegInput(ctx, max_w, max_h, out);
    #else
    (void)file;
    if (error) {
        *error = ImageDecodeError::kUnsupported;
    }
    return false;
    #endif
}

bool DecodeJpegStreamToL8(const ImageDecodeInput& input, int max_w, int max_h, RasterImage& out,
                          ImageDecodeCancelled cancelled, void* context, ImageDecodeError* error) {
    return DecodeJpegSource(input, nullptr, max_w, max_h, out, cancelled, context, error);
}

bool DecodePngStreamToL8(const ImageDecodeInput& input, int max_w, int max_h, RasterImage& out,
                         ImageDecodeCancelled cancelled, void* context, ImageDecodeError* error) {
    if (!input.read || !((max_w == 0 && max_h == 0) || (max_w > 0 && max_h > 0))) {
        out.Reset();
        if (error) {
            *error = ImageDecodeError::kInvalidArgument;
        }
        return false;
    }
    auto borrowed = input;
    return DecodePngRows(InputPngRead, InputPngSkip, &borrowed, max_w, max_h, out, cancelled, context, nullptr, error);
}

struct ImageStreamJpegFile {
    FILE* file;
    StorageError* storage_error;
};

static size_t ReadJpegFile(void* context, uint8_t* bytes, size_t size) {
    auto* input = static_cast<ImageStreamJpegFile*>(context);
    if (!bytes) {
        if (std::fseek(input->file, size, SEEK_CUR) == 0) {
            return size;
        }
        CaptureStorageError(input->storage_error, StorageStage::Seek, errno);
        return 0;
    }
    const auto count = std::fread(bytes, 1, size, input->file);
    if (count != size && std::ferror(input->file)) {
        CaptureStorageError(input->storage_error, StorageStage::Read, errno);
    }
    return count;
}

bool DecodeJpegFileToL8(FILE* input, int max_w, int max_h, RasterImage& out, ImageDecodeCancelled cancelled,
                        void* context, ImageDecodeError* error, StorageError* storage_error) {
    if (storage_error) {
        *storage_error = {};
    }
    if (!input) {
        out.Reset();
        if (error) {
            *error = ImageDecodeError::kInvalidArgument;
        }
        return false;
    }
    ImageStreamJpegFile source{input, storage_error};
    const bool ok = DecodeJpegSource({&source, ReadJpegFile}, input, max_w, max_h, out, cancelled, context, error);
    if (!ok && storage_error && *storage_error && error && !(cancelled && cancelled(context))) {
        *error = ImageDecodeError::kFileIo;
    }
    return ok;
}

bool DecodePngMemoryToL8(const uint8_t* data, size_t len, int max_w, int max_h, RasterImage& out,
                         ImageDecodeCancelled cancelled, void* context, ImageDecodeError* error) {
    if (data == nullptr || len < 8 || ((max_w != 0 || max_h != 0) && (max_w <= 0 || max_h <= 0))) {
        out.Reset();
        if (error) {
            *error = ImageDecodeError::kInvalidArgument;
        }
        return false;
    }
    ImageStreamPngMem mem{data, len, 0};
    return DecodePngRows(MemPngRead, MemPngSkip, &mem, max_w, max_h, out, cancelled, context, nullptr, error);
}

bool DecodePngFileToL8(const char* path, int max_w, int max_h, RasterImage& out, ImageDecodeCancelled cancelled,
                       void* context, std::vector<uint8_t>* alpha, ImageDecodeError* error, StorageError* storage_error) try {
    if (storage_error) {
        *storage_error = {};
    }
    out.Reset();
    if (alpha) {
        alpha->clear();
    }
    if (path == nullptr || ((max_w != 0 || max_h != 0) && (max_w <= 0 || max_h <= 0)) ||
        (cancelled && cancelled(context))) {
        if (error) {
            *error =
                cancelled && cancelled(context) ? ImageDecodeError::kCancelled : ImageDecodeError::kInvalidArgument;
        }
        return false;
    }
    constexpr size_t kPngFileBuffer = 32 * 1024;
    std::unique_ptr<char, decltype(&heap_caps_free)> buffer(
        FirmwarePsramCanAllocate(kPngFileBuffer, kPngWorkspaceBytes)
            ? static_cast<char*>(heap_caps_aligned_calloc(64, 1, kPngFileBuffer, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT))
            : nullptr,
        heap_caps_free);
    std::unique_ptr<FILE, decltype(&std::fclose)> file(std::fopen(path, "rb"), std::fclose);
    if (!file) {
        CaptureStorageError(storage_error, StorageStage::Open, errno);
        if (error) {
            *error = ImageDecodeError::kFileIo;
        }
        return false;
    }
    // Monoleaf: the card is asked for 32 KB at a time. Without the memory for it the C library keeps its own small buffer.
    // Freed after the file is closed.
    if (buffer) {
        std::setvbuf(file.get(), buffer.get(), _IOFBF, kPngFileBuffer);
    }
    ImageStreamPngFile input{file.get(), storage_error, cancelled, context};
    const bool ok =
        DecodePngRows(FilePngRead, FilePngSkip, &input, max_w, max_h, out, cancelled, context, alpha, error);
    if (!ok && error) {
        if (cancelled && cancelled(context)) {
            *error = ImageDecodeError::kCancelled;
        } else if (std::ferror(file.get())) {
            *error = ImageDecodeError::kFileIo;
        }
    }
    return ok;
} catch (const std::bad_alloc&) {
    out.Reset();
    if (alpha) {
        alpha->clear();
    }
    if (error) {
        *error = ImageDecodeError::kNoMemory;
    }
    return false;
}
