#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <ft2build.h>
#include FT_ADVANCES_H
#include FT_MODULE_H
#include <freetype/ftoutln.h>
#include <freetype/tttables.h>
#include "ttf_runtime.h"
#include "infra/diagnostics/firmware_memory.h"
#include "infra/tasks/task_create.h"
#include "boards/common/storage/sd_access.h"
#include "ttf_face.h"
#include "monoleaf_letter_file.h"
#include "monoleaf_shaper.h"
#include "business/reader/bengali_letters.h"

static constexpr const char* TAG = "ttf_runtime";
static constexpr size_t kMetricCount = 2048;
static constexpr size_t kAdvanceCount = 65536;               // BMP 码点的准确步进缓存
static constexpr uint16_t kAdvanceUnknown = UINT16_MAX;      // 尚未测量，回退完整字形度量
static constexpr uint16_t kAdvanceMissing = UINT16_MAX - 1;  // 字体缺字，保留 LVGL 回退行为
static constexpr size_t kBitmapCount = 1024;
static constexpr size_t kBitmapBudget = 1024 * 1024;
static constexpr size_t kBitmapMinimum = 384 * 1024;
static constexpr size_t kUiBitmapBudget = 128 * 1024; // 系统字体按字号保留的位图缓存
static constexpr size_t kCacheWays = 4;
static constexpr size_t kPrewarmBatch = 32;
static constexpr uint32_t kWorkerStack = 48 * 1024;
static constexpr int kLettersWorthReading = 10;      // Monoleaf: fewer are drawn sooner than the file with all is read
static constexpr unsigned kLettersWorthKeeping = 8;  // Monoleaf: fewer new ones are drawn again rather than written
static constexpr int64_t kErrorLogIntervalUs = 5 * 1000 * 1000;
static constexpr int64_t kRequestTimeoutUs = 5 * 1000 * 1000;
static constexpr int64_t kSlowFontRequestTimeoutUs = 30 * 1000 * 1000;
// Monoleaf: fallback faces. A cached glyph value carries its face in the top byte (0 = main font), so the metric,
// advance and bitmap caches work unchanged; glyph value 0 still means "no face has this character".
static constexpr size_t kMaxFallbacks = 4;
static constexpr unsigned kFaceShift = 24;
static constexpr uint32_t kFaceGlyphMask = (1u << kFaceShift) - 1;
// Monoleaf 1.9.3: a glyph value with this bit is not a glyph of the face but a Bengali cluster, put together from several.
static constexpr uint32_t kClusterGlyph = 1u << 23;
static constexpr size_t kLayoutTableMost = 512 * 1024;   // GSUB, GPOS or GDEF of a font
static constexpr unsigned kClusterPoints = 4096, kClusterContours = 512;
static constexpr unsigned kClusterWidth = 256, kClusterHeight = 160;  // pixels; a cluster at 80 px is smaller
enum class TtfRuntimeOperation {
    kOpen,     // 打开字体
    kMetrics,  // 查询字形度量
    kAdvance,  // 仅查询分页步进，不加载字形轮廓
    kBitmap,   // 读取字形位图
    kPrewarm,  // 批量预热码点
    kReadLetters,  // Monoleaf: take letters that were drawn earlier from the card
    kClose,    // 关闭字体
    kAddFallback,  // Monoleaf: open a fallback face (file or memory) at the same size
};

struct TtfRuntimeMetric {
    uint32_t codepoint = UINT32_MAX;  // 缓存码点；UINT32_MAX 表示无效
    uint32_t glyph = 0;               // 0 表示源字体缺字
    uint16_t advance = 0;             // 水平步进像素
    uint16_t width = 0, height = 0;   // 栅格化后的字形边界
    int16_t left = 0, bottom = 0;     // 相对基线的偏移
};

struct TtfRuntimeBitmap {
    uint32_t glyph = 0;              // 缓存字形索引
    uint16_t width = 0, height = 0;  // 紧密排列的 A8 位图尺寸
    uint64_t position = 0;           // 环形缓冲中的单调写入位置
};

struct TtfRuntimeRequest {
    TtfRuntimeOperation operation;                 // 同步字体操作
    const char* path = nullptr;                    // 仅打开时使用
    const uint8_t* data = nullptr;                 // Monoleaf: fallback font kept in flash
    size_t data_size = 0;                          // Monoleaf: bytes at data
    int size_px = 0;                               // 目标像素字号
    uint32_t glyph = 0;                            // 度量时为码点，绘制时为字形索引
    TtfRuntimeMetric* metric = nullptr;            // 度量输出
    lv_draw_buf_t* bitmap = nullptr;               // 调用方提供的 A8 缓冲
    const uint32_t* codepoints = nullptr;          // 预热时使用的码点列表
    size_t count = 0;                              // 待预热码点数量
    const std::atomic<bool>* cancelled = nullptr;  // 可中断的页面预热请求
    int error = 0; // 当前请求的原始错误码
    bool ok = false;                               // 操作结果
};

// Queue entries own copied request storage. Flash-backed fallback font data is
// borrowed and must outlive the runtime. The caller and worker each hold a
// reference; state arbitration lets a timed-out caller leave without invalidating
// the worker's request or output buffers.
struct TtfRuntimeQueuedRequest {
    TtfRuntimeRequest request{};
    std::atomic<unsigned> references{1};
    std::atomic<int> state{0};  // 0=waiting, 1=completed, 2=abandoned
    SemaphoreHandle_t done = nullptr;
    std::atomic<bool> cancel_requested{false};
    bool pooled = false;
    std::atomic<bool> in_use{false};
    std::string path_storage;
    std::vector<uint8_t> data_storage;
    std::vector<uint32_t> codepoints_storage;
    TtfRuntimeMetric metric_storage{};
    lv_draw_buf_t bitmap_storage{};
    std::vector<uint8_t> bitmap_data;
};

static void ReleaseQueuedRequest(TtfRuntimeQueuedRequest* queued) {
    if (queued->references.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        if (queued->pooled) {
            queued->in_use.store(false, std::memory_order_release);
        } else {
            if (queued->done) {
                vSemaphoreDelete(queued->done);
            }
            delete queued;
        }
    }
}

// Monoleaf 1.9.3: how one font puts Bengali clusters together. Made when the first cluster is asked for.
struct TtfRuntimeClusters {
    FT_Face face = nullptr;                // the first face with Bengali letters; null: none has them
    uint32_t face_bits = 0;                // of the glyph values
    uint8_t* tables[3] = {};               // GSUB, GPOS, GDEF
    ml_shape::Rules rules;
    uint16_t advances[bengali::kMost];     // by the number of the cluster
    // The cluster that was put together last, until the end of the request.
    uint32_t loaded = 0;
    bool outline_ready = false, rendered = false;
    FT_Outline outline{};
    FT_Bitmap bitmap{};                    // its size also before it is drawn
    int left = 0, top = 0;
};

struct TtfRuntime {
    bool system_ui = false;                                // 系统界面使用较小的可选缓存
    lv_font_t font{};                                       // 提供给正文渲染和 LVGL 的字体
    lv_font_t layout_font{};                                // 仅提供准确步进的分页字体视图
    uint16_t* advances = nullptr;                           // BMP 步进缓存，可选 PSRAM 128 KiB
    FT_Library library = nullptr;                           // 仅字体任务访问
    FT_Face face = nullptr;                                 // 仅字体任务访问
    FT_Face fallbacks[kMaxFallbacks]{};                     // Monoleaf: faces for characters the main font lacks
    size_t fallback_count = 0;                              // Monoleaf: faces in use in fallbacks
    int size_px = 0;                                        // Monoleaf: pixel size, also set on fallback faces
    TtfRuntimeClusters* clusters = nullptr;                 // Monoleaf: Bengali; only the font task makes it
    bool spare = false;                                     // Monoleaf: small caches, until TtfRuntimeAdopt
    bool letters_read = false;                              // Monoleaf: what the card has of them is here
    unsigned letters_drawn = 0;                             // Monoleaf: that the card does not have
    uint32_t loaded_glyph = 0;                              // FreeType 当前已加载的字形
    bool rendered = false;                                  // 当前字形是否已生成位图
    std::atomic<bool> io_failed{false};                     // 本次 FreeType 操作的文件读取状态
    QueueHandle_t queue = nullptr;                          // 同步请求队列
    TtfRuntimeQueuedRequest* request_slots[2] = {nullptr, nullptr};
    TaskHandle_t task = nullptr;                            // 使用独立大栈的字体任务
    std::unique_ptr<FirmwareCacheReclaimer> reclaimer; // 关闭字体前注销回收入口
    std::mutex mutex;                                       // 串行化 UI 和排版任务的请求与缓存访问
    TtfRuntimeMetric* metrics = nullptr;                    // PSRAM 中的有界字形度量缓存
    TtfRuntimeBitmap* bitmaps = nullptr;                    // PSRAM 中的位图缓存索引
    std::atomic<bool> reclaim_pending{false}; // 在持锁工作结束后归还可选位图
    uint8_t* pixels = nullptr;                              // 有容量上限的 A8 环形缓冲
    size_t bitmap_budget = 0;                              // 实际持有的位图缓存容量
    uint8_t metric_next[kMetricCount / kCacheWays]{};       // 每组度量缓存的轮换淘汰位置
    uint8_t bitmap_slot_next[kBitmapCount / kCacheWays]{};  // 每组位图缓存的轮换淘汰位置
    uint64_t bitmap_next = 0;                               // 下一次位图写入的单调位置
    int64_t error_log_us = -kErrorLogIntervalUs;            // 上次错误日志时间
    unsigned suppressed_errors = 0;                         // 当前限频窗口内抑制的错误数量
};

static void* AllocateFontMemory(FT_Memory, long bytes) {
    if (bytes <= 0) {
        return nullptr;
    }
    return FirmwareAllocatePsram(static_cast<size_t>(bytes));
}

static void FreeFontMemory(FT_Memory, void* memory) {
    heap_caps_free(memory);
}

static void* ReallocateFontMemory(FT_Memory, long previous_bytes, long bytes, void* memory) {
    if (bytes <= 0) {
        heap_caps_free(memory);
        return nullptr;
    }
    FirmwareMemoryDemand demand(bytes > previous_bytes ? static_cast<size_t>(bytes) : 0);
    std::lock_guard<std::mutex> lock(firmware_psram_budget_mutex);
    if (bytes > previous_bytes && !FirmwarePsramCanAllocate(static_cast<size_t>(bytes))) {
        return nullptr;
    }
    return heap_caps_realloc(memory, static_cast<size_t>(bytes), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static FT_MemoryRec_ s_font_memory = {nullptr, AllocateFontMemory, FreeFontMemory, ReallocateFontMemory};

static void ReportError(TtfRuntime& font, const char* operation, FT_Error error, uint32_t glyph = 0) {
    if (SdAccessIsQuiescing()) {
        return;
    }
    const int64_t now = esp_timer_get_time();
    if (now - font.error_log_us < kErrorLogIntervalUs) {
        ++font.suppressed_errors;
        return;
    }
    ESP_LOGW(TAG, "%s failed error=0x%x glyph=%lu suppressed=%u", operation, static_cast<unsigned>(error),
             static_cast<unsigned long>(glyph), font.suppressed_errors);
    font.error_log_us = now;
    font.suppressed_errors = 0;
}

static size_t CacheIndex(uint32_t key, size_t count) {
    const uint32_t hash = key * 2654435761u;
    return ((static_cast<uint64_t>(hash) * (count / kCacheWays)) >> 32) * kCacheWays;
}

// Monoleaf: face that holds a cached glyph value, and the face's own glyph index.
static FT_Face GlyphFace(const TtfRuntime& font, uint32_t glyph) {
    const uint32_t face = glyph >> kFaceShift;
    return face == 0 ? font.face : face <= font.fallback_count ? font.fallbacks[face - 1] : nullptr;
}

static FT_UInt GlyphIndex(uint32_t glyph) {
    return glyph & kFaceGlyphMask;
}

static bool IsClusterGlyph(uint32_t glyph) {
    return (glyph & kClusterGlyph) != 0;
}

static void ReleaseClusterDrawing(TtfRuntime& font) {
    auto* clusters = font.clusters;
    if (!clusters) {
        return;
    }
    if (clusters->outline.points) {
        FT_Outline_Done(font.library, &clusters->outline);
        clusters->outline = {};
    }
    heap_caps_free(clusters->bitmap.buffer);
    clusters->bitmap = {};
    clusters->loaded = 0;
    clusters->outline_ready = clusters->rendered = false;
}

static void DeleteClusters(TtfRuntimeClusters* clusters) {
    for (auto* table : clusters->tables) {
        heap_caps_free(table);
    }
    clusters->~TtfRuntimeClusters();
    heap_caps_free(clusters);
}

static void ReleaseClusters(TtfRuntime& font) {
    ReleaseClusterDrawing(font);
    if (font.clusters) {
        DeleteClusters(font.clusters);
        font.clusters = nullptr;
    }
}

static ml_shape::Table LoadLayoutTable(FT_Face face, FT_ULong tag, uint8_t*& data) {
    FT_ULong size = 0;
    if (FT_Load_Sfnt_Table(face, tag, 0, nullptr, &size) != 0 || size < 8 || size > kLayoutTableMost) {
        return {};
    }
    data = static_cast<uint8_t*>(FirmwareAllocatePsram(size));
    if (!data || FT_Load_Sfnt_Table(face, tag, 0, data, &size) != 0) {
        heap_caps_free(data);
        data = nullptr;
        return {};
    }
    return {data, size};
}

// Finds the face for Bengali and reads its rules. Null when there is no memory, or the card could not be read.
static TtfRuntimeClusters* Clusters(TtfRuntime& font) {
    if (font.clusters) {
        return font.clusters;
    }
    void* memory = FirmwareAllocatePsram(sizeof(TtfRuntimeClusters));
    if (!memory) {
        return nullptr;
    }
    auto* clusters = new (memory) TtfRuntimeClusters;
    std::fill_n(clusters->advances, bengali::kMost, kAdvanceUnknown);
    font.io_failed.store(false);
    for (size_t i = 0; i <= font.fallback_count && !clusters->face; ++i) {
        const FT_Face face = i == 0 ? font.face : font.fallbacks[i - 1];
        if (FT_Get_Char_Index(face, 0x0995) != 0) {
            clusters->face = face;
            clusters->face_bits = static_cast<uint32_t>(i) << kFaceShift;
        }
    }
    if (clusters->face && !font.io_failed.load()) {
        ml_shape::Source source;
        source.context = clusters->face;
        source.glyph_of = [](void* face, uint32_t cp) -> uint32_t { return FT_Get_Char_Index(static_cast<FT_Face>(face), cp); };
        source.advance_of = [](void* face, uint32_t glyph) -> int {
            FT_Fixed advance = 0;
            return FT_Get_Advance(static_cast<FT_Face>(face), glyph, FT_LOAD_NO_SCALE, &advance) == 0 ? static_cast<int>(advance) : 0;
        };
        source.gsub = LoadLayoutTable(clusters->face, FT_MAKE_TAG('G', 'S', 'U', 'B'), clusters->tables[0]);
        source.gpos = LoadLayoutTable(clusters->face, FT_MAKE_TAG('G', 'P', 'O', 'S'), clusters->tables[1]);
        source.gdef = LoadLayoutTable(clusters->face, FT_MAKE_TAG('G', 'D', 'E', 'F'), clusters->tables[2]);
        clusters->rules.Prepare(source);
        ESP_LOGI(TAG, "operation=bengali face=%u gsub=%u gpos=%u", static_cast<unsigned>(clusters->face_bits >> kFaceShift),
                 static_cast<unsigned>(source.gsub.size), static_cast<unsigned>(source.gpos.size));
    }
    if (font.io_failed.load()) {  // asked again with the next letter
        DeleteClusters(clusters);
        return nullptr;
    }
    font.clusters = clusters;
    return clusters;
}

static bool ShapeCluster(TtfRuntime& font, uint32_t glyph, ml_shape::Shaped& shaped) {
    auto* clusters = Clusters(font);
    std::array<uint32_t, bengali::kLongest> letters;
    bool word_start = false;
    const size_t count = bengali::Characters(bengali::kFirst + (glyph & (kClusterGlyph - 1)), letters, &word_start);
    return clusters && clusters->face && count != 0 &&
           clusters->rules.Shape(letters.data(), count, word_start, shaped) && !font.io_failed.load();
}

static uint16_t ClusterAdvance(const TtfRuntime& font, const ml_shape::Shaped& shaped) {
    const FT_Face face = font.clusters->face;
    const long pixels = (FT_MulFix(shaped.advance, face->size->metrics.x_scale) + 32) >> 6;
    return static_cast<uint16_t>(std::clamp<long>(pixels, 0, kAdvanceMissing - 1));
}

// Puts the outlines of a cluster into one, each where the font wants it. Its size and place are known then.
static bool LoadCluster(TtfRuntime& font, uint32_t glyph) {
    auto* clusters = Clusters(font);
    if (clusters && clusters->outline_ready && clusters->loaded == glyph) {
        return true;
    }
    ml_shape::Shaped shaped;
    if (!clusters || !ShapeCluster(font, glyph, shaped)) {
        return false;
    }
    if (!clusters->outline.points && FT_Outline_New(font.library, kClusterPoints, kClusterContours, &clusters->outline) != 0) {
        clusters->outline = {};
        ReportError(font, "cluster outline", FT_Err_Out_Of_Memory, glyph);
        return false;
    }
    auto& outline = clusters->outline;
    clusters->loaded = glyph;
    clusters->outline_ready = clusters->rendered = false;
    font.loaded_glyph = 0;  // the slot of the face is used for the parts
    unsigned points = 0, contours = 0;
    const FT_Face face = clusters->face;
    for (size_t i = 0; i < shaped.count; ++i) {
        const auto& part = shaped.glyphs[i];
        const FT_Error error = FT_Load_Glyph(face, part.glyph, FT_LOAD_NO_BITMAP | FT_LOAD_TARGET_NORMAL);
        if (error != 0 || font.io_failed.load()) {
            ReportError(font, "load cluster", error ? error : FT_Err_Invalid_Stream_Read, glyph);
            return false;
        }
        if (face->glyph->format != FT_GLYPH_FORMAT_OUTLINE) {
            return false;
        }
        const auto& source = face->glyph->outline;
        const unsigned add_points = source.n_points, add_contours = source.n_contours;
        if (points + add_points > kClusterPoints || contours + add_contours > kClusterContours) {
            break;
        }
        const FT_Pos dx = FT_MulFix(part.x, face->size->metrics.x_scale);
        const FT_Pos dy = (FT_MulFix(part.y, face->size->metrics.y_scale) + 32) & ~63;  // hinted rows stay on the pixels
        for (unsigned p = 0; p < add_points; ++p) {
            outline.points[points + p] = {source.points[p].x + dx, source.points[p].y + dy};
            outline.tags[points + p] = source.tags[p];
        }
        for (unsigned c = 0; c < add_contours; ++c) {
            outline.contours[contours + c] = static_cast<std::remove_reference_t<decltype(outline.contours[0])>>(source.contours[c] + points);
        }
        outline.flags = (source.flags & ~FT_OUTLINE_OWNER) | FT_OUTLINE_OWNER;
        points += add_points;
        contours += add_contours;
    }
    using Count = decltype(outline.n_points);
    outline.n_points = static_cast<Count>(points);
    outline.n_contours = static_cast<decltype(outline.n_contours)>(contours);
    FT_BBox box{};
    if (points != 0) {
        FT_Outline_Get_CBox(&outline, &box);
    }
    box.xMin &= ~63;
    box.yMin &= ~63;
    box.xMax = (box.xMax + 63) & ~63;
    box.yMax = (box.yMax + 63) & ~63;
    clusters->bitmap.width = static_cast<unsigned>(std::clamp<FT_Pos>((box.xMax - box.xMin) >> 6, 0, kClusterWidth));
    clusters->bitmap.rows = static_cast<unsigned>(std::clamp<FT_Pos>((box.yMax - box.yMin) >> 6, 0, kClusterHeight));
    clusters->left = static_cast<int>(box.xMin >> 6);
    clusters->top = static_cast<int>(box.yMin >> 6) + static_cast<int>(clusters->bitmap.rows);
    FT_Outline_Translate(&outline, -box.xMin, -box.yMin);
    clusters->outline_ready = true;
    return true;
}

static bool RenderCluster(TtfRuntime& font, uint32_t glyph) {
    if (!LoadCluster(font, glyph)) {
        return false;
    }
    auto& clusters = *font.clusters;
    if (clusters.rendered) {
        return true;
    }
    auto& bitmap = clusters.bitmap;
    if (!bitmap.buffer) {
        bitmap.buffer = static_cast<uint8_t*>(FirmwareAllocatePsram(kClusterWidth * kClusterHeight));
        if (!bitmap.buffer) {
            ReportError(font, "cluster bitmap", FT_Err_Out_Of_Memory, glyph);
            return false;
        }
    }
    bitmap.pitch = static_cast<int>(bitmap.width);
    bitmap.num_grays = 256;
    bitmap.pixel_mode = FT_PIXEL_MODE_GRAY;
    std::memset(bitmap.buffer, 0, static_cast<size_t>(bitmap.width) * bitmap.rows);
    if (bitmap.width != 0 && bitmap.rows != 0) {
        if (const FT_Error error = FT_Outline_Get_Bitmap(font.library, &clusters.outline, &bitmap)) {
            ReportError(font, "render cluster", error, glyph);
            return false;
        }
    }
    clusters.rendered = true;
    return true;
}

// The font has none of the letters of a cluster. It counts as missing then, like a character the font lacks.
static bool IsEmptyCluster(TtfRuntime& font, uint32_t glyph) {
    ml_shape::Shaped shaped;
    return IsClusterGlyph(glyph) && font.clusters && !font.io_failed.load() && !ShapeCluster(font, glyph, shaped) &&
           !font.io_failed.load();
}

// Monoleaf: the main font first, then each fallback in order; 0 when no face has the character.
static uint32_t FindGlyph(TtfRuntime& font, uint32_t codepoint) {
    if (bengali::IsCluster(codepoint)) {
        const auto* clusters = Clusters(font);
        if (!clusters) {
            font.io_failed.store(true);  // not known yet, rather than missing
            return 0;
        }
        return clusters->face ? clusters->face_bits | kClusterGlyph | (codepoint - bengali::kFirst) : 0;
    }
    const FT_UInt glyph = FT_Get_Char_Index(font.face, codepoint);
    if (glyph != 0 || font.io_failed.load()) {
        return glyph;
    }
    for (size_t i = 0; i < font.fallback_count; ++i) {
        const FT_UInt fallback = FT_Get_Char_Index(font.fallbacks[i], codepoint);
        if (font.io_failed.load()) {
            return 0;
        }
        if (fallback != 0 && fallback <= kFaceGlyphMask) {
            return static_cast<uint32_t>(i + 1) << kFaceShift | fallback;
        }
    }
    return 0;
}

static bool LoadGlyph(TtfRuntime& font, uint32_t glyph, bool render) {
    font.io_failed.store(false);
    if (IsClusterGlyph(glyph)) {
        return render ? RenderCluster(font, glyph) : LoadCluster(font, glyph);
    }
    FT_Error error = 0;
    const FT_Face face = GlyphFace(font, glyph);
    if (face == nullptr) {
        return false;
    }
    if (font.loaded_glyph != glyph) {
        font.loaded_glyph = 0;
        font.rendered = false;
        // 绘制所需的轮廓与边界；分页步进优先从字体度量表读取。
        error = FT_Load_Glyph(face, GlyphIndex(glyph), FT_LOAD_BITMAP_METRICS_ONLY | FT_LOAD_TARGET_NORMAL);
        if (error == 0 && !font.io_failed.load()) {
            font.loaded_glyph = glyph;
        }
    }
    if (error == 0 && !font.io_failed.load() && render && !font.rendered) {
        // 位图字体的 metrics-only 加载不持有像素，需重新读取该字形。
        if (face->glyph->format == FT_GLYPH_FORMAT_BITMAP) {
            error = FT_Load_Glyph(face, GlyphIndex(glyph), FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL);
        } else {
            error = FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL);
        }
        font.rendered = error == 0 && !font.io_failed.load();
    }
    if (font.io_failed.load()) {
        error = FT_Err_Invalid_Stream_Read;
    }
    if (error != 0) {
        font.loaded_glyph = 0;
        font.rendered = false;
        ReportError(font, render ? "render glyph" : "load metrics", error, glyph);
        return false;
    }
    return true;
}

static TtfRuntimeMetric* FindMetric(TtfRuntime& font, uint32_t codepoint) {
    const size_t base = CacheIndex(codepoint, kMetricCount);
    for (size_t i = 0; i < kCacheWays; ++i) {
        auto& metric = font.metrics[base + i];
        if (metric.codepoint == codepoint) {
            return &metric;
        }
    }
    return nullptr;
}

static void CacheAdvance(TtfRuntime& font, const TtfRuntimeMetric& metric) {
    if (bengali::IsCluster(metric.codepoint) && font.clusters) {
        font.clusters->advances[metric.codepoint - bengali::kFirst] = metric.glyph == 0 ? kAdvanceMissing : metric.advance;
        return;
    }
    if (!font.advances || metric.codepoint >= kAdvanceCount) {
        return;
    }
    if (metric.glyph == 0) {
        font.advances[metric.codepoint] = kAdvanceMissing;
    } else if (metric.advance < kAdvanceMissing) {
        font.advances[metric.codepoint] = metric.advance;
    }
}

static bool FastAdvance(TtfRuntime& font, uint32_t glyph, uint16_t& advance) {
    if (IsClusterGlyph(glyph)) {
        ml_shape::Shaped shaped;
        if (!ShapeCluster(font, glyph, shaped)) {
            return false;
        }
        advance = ClusterAdvance(font, shaped);
        return true;
    }
    FT_Fixed value = 0;
    const FT_Face face = GlyphFace(font, glyph);
    if (face == nullptr ||
        FT_Get_Advance(face, GlyphIndex(glyph), FT_LOAD_NO_HINTING | FT_ADVANCE_FLAG_FAST_ONLY, &value) != 0 ||
        font.io_failed.load()) {
        return false;
    }
    advance = std::clamp<int64_t>((static_cast<int64_t>(value) + 0x8000) >> 16, 0, kAdvanceMissing - 1);
    return true;
}

static TtfRuntimeMetric& StoreMetric(TtfRuntime& font, const TtfRuntimeMetric& value) {
    const size_t base = CacheIndex(value.codepoint, kMetricCount);
    size_t slot = base + font.metric_next[base / kCacheWays]++ % kCacheWays;
    for (size_t i = 0; i < kCacheWays; ++i) {
        if (font.metrics[base + i].codepoint == UINT32_MAX) {
            slot = base + i;
            break;
        }
    }
    auto& metric = font.metrics[slot];
    metric = value;
    CacheAdvance(font, value);
    return metric;
}

// `known` is the glyph of the character, when it was looked up already.
static TtfRuntimeMetric* LoadMetric(TtfRuntime& font, uint32_t codepoint, uint32_t known = 0) {
    if (auto* cached = FindMetric(font, codepoint)) {
        return cached;
    }
    font.io_failed.store(false);
    const auto glyph = known != 0 ? known : FindGlyph(font, codepoint);
    if (font.io_failed.load()) {
        ReportError(font, "lookup character", FT_Err_Invalid_Stream_Read);
        return nullptr;
    }
    TtfRuntimeMetric value{};
    value.codepoint = codepoint;
    const bool loaded = glyph != 0 && LoadGlyph(font, glyph, false);
    value.glyph = !loaded && IsEmptyCluster(font, glyph) ? 0 : glyph;
    if (value.glyph != 0) {
        if (!loaded) {
            return nullptr;
        }
        const bool cluster = IsClusterGlyph(glyph);
        const auto slot = GlyphFace(font, glyph)->glyph;
        const auto& bitmap = cluster ? font.clusters->bitmap : slot->bitmap;
        const int left = cluster ? font.clusters->left : slot->bitmap_left;
        const int top = cluster ? font.clusters->top : slot->bitmap_top;
        if (bitmap.width > UINT16_MAX || bitmap.rows > UINT16_MAX) {
            ReportError(font, "glyph bounds", FT_Err_Invalid_Pixel_Size, glyph);
            return nullptr;
        }
        value.advance = cluster ? 0 : std::clamp<long>((slot->advance.x + 32) >> 6, 0, UINT16_MAX);
        uint16_t advance = 0;
        if (font.advances && codepoint < kAdvanceCount && font.advances[codepoint] < kAdvanceMissing) {
            value.advance = font.advances[codepoint];
        } else if (FastAdvance(font, glyph, advance)) {
            value.advance = advance;
        }
        if (font.io_failed.load()) {
            return nullptr;
        }
        value.width = bitmap.width;
        value.height = bitmap.rows;
        value.left = left;
        value.bottom = top - static_cast<int>(bitmap.rows);
    }
    return &StoreMetric(font, value);
}

static bool LoadAdvance(TtfRuntime& font, uint32_t codepoint, TtfRuntimeMetric& metric) {
    if (const auto* cached = FindMetric(font, codepoint)) {
        metric = *cached;
        return true;
    }
    font.io_failed.store(false);
    metric.codepoint = codepoint;
    metric.glyph = FindGlyph(font, codepoint);
    if (font.io_failed.load()) {
        return false;
    }
    if (metric.glyph == 0 || FastAdvance(font, metric.glyph, metric.advance)) {
        CacheAdvance(font, metric);
        return true;
    }
    if (font.io_failed.load()) {
        return false;
    }
    const auto* full = LoadMetric(font, codepoint);
    if (!full) {
        return false;
    }
    metric = *full;
    return true;
}

static const TtfRuntimeBitmap* FindBitmap(TtfRuntime& font, uint32_t glyph) {
    if (glyph == 0 || !font.pixels) {
        return nullptr;
    }
    const size_t base = CacheIndex(glyph, kBitmapCount);
    for (size_t i = 0; i < kCacheWays; ++i) {
        const auto& bitmap = font.bitmaps[base + i];
        if (bitmap.glyph == glyph && font.bitmap_next - bitmap.position <= font.bitmap_budget) {
            return &bitmap;
        }
    }
    return nullptr;
}

static bool CopyBitmap(TtfRuntime& font, uint32_t glyph, const uint8_t* pixels, uint32_t width, uint32_t height,
                       lv_draw_buf_t& output) {
    const uint32_t stride =
        output.header.stride ? output.header.stride : lv_draw_buf_width_to_stride(width, LV_COLOR_FORMAT_A8);
    const size_t bytes = static_cast<size_t>(stride) * height;
    if (stride < width || bytes > output.data_size) {
        char operation[112];
        std::snprintf(operation, sizeof(operation), "bitmap buffer %ux%u stride=%lu capacity=%lu",
                      static_cast<unsigned>(width), static_cast<unsigned>(height), static_cast<unsigned long>(stride),
                      static_cast<unsigned long>(output.data_size));
        ReportError(font, operation, FT_Err_Array_Too_Large, glyph);
        return false;
    }
    std::memset(output.data, 0, bytes);
    for (uint32_t y = 0; y < height; ++y) {
        std::memcpy(output.data + y * stride, pixels + y * width, width);
    }
    output.header.w = width;
    output.header.h = height;
    output.header.stride = stride;
    output.header.cf = LV_COLOR_FORMAT_A8;
    return true;
}

static void AllocateAdvances(TtfRuntime& font);
static bool ResizeBitmaps(TtfRuntime& font, size_t budget);

static void ReleaseRuntimeBitmaps(TtfRuntime& font) {
    if (!font.pixels) {
        return;
    }
    heap_caps_free(font.pixels);
    font.pixels = nullptr;
    font.bitmap_budget = 0;
    font.bitmap_next = 0;
    std::fill_n(font.bitmaps, kBitmapCount, TtfRuntimeBitmap{});
}

static void ReclaimRuntimeFont(void* context) {
    auto& font = *static_cast<TtfRuntime*>(context);
    font.reclaim_pending.store(true);
    std::unique_lock<std::mutex> lock(font.mutex, std::try_to_lock);
    if (lock.owns_lock() && font.reclaim_pending.exchange(false)) {
        ReleaseRuntimeBitmaps(font);
    }
}

static void CopyFontBitmapRows(const FT_Bitmap& source, uint8_t* destination, size_t stride) {
    for (unsigned y = 0; y < source.rows; ++y) {
        const auto* row = source.pitch >= 0 ? source.buffer + y * source.pitch
                                            : source.buffer + (source.rows - 1 - y) * -source.pitch;
        auto* target = destination + y * stride;
        if (source.pixel_mode == FT_PIXEL_MODE_GRAY) {
            std::memcpy(target, row, source.width);
        } else {
            for (unsigned x = 0; x < source.width; ++x) {
                target[x] = (row[x / 8] & (0x80 >> (x % 8))) ? 255 : 0;
            }
        }
    }
}

static void AllocateBitmaps(TtfRuntime& font) {
    if (!font.pixels && font.reclaimer) {
        const size_t budget = font.system_ui ? kUiBitmapBudget : kBitmapMinimum;
        FirmwarePrefetchScope cache(budget);
        if (cache.Valid()) {
            std::lock_guard<std::mutex> budget_lock(firmware_psram_budget_mutex);
            font.pixels = FirmwarePsramCanAllocate(budget)
                ? static_cast<uint8_t*>(heap_caps_malloc(budget, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)) : nullptr;
            if (font.pixels) {
                font.bitmap_budget = budget;
            }
        }
    }
}

// A place in the cache for the picture of a glyph, which the caller draws; null when it is too large.
static uint8_t* ReserveBitmap(TtfRuntime& font, uint32_t glyph, unsigned width, unsigned rows) {
    const size_t bytes = static_cast<size_t>(width) * rows;
    if (bytes > font.bitmap_budget && font.bitmap_budget < kBitmapMinimum && !font.system_ui) {
        ResizeBitmaps(font, kBitmapMinimum);  // it was made as small as the letters it had
    }
    if (bytes > font.bitmap_budget || width > UINT16_MAX || rows > UINT16_MAX) {
        ReportError(font, "bitmap bounds", FT_Err_Invalid_Pixel_Size, glyph);
        return nullptr;
    }
    const size_t offset = font.bitmap_next % font.bitmap_budget;
    if (offset + bytes > font.bitmap_budget) {
        font.bitmap_next += font.bitmap_budget - offset;
    }
    const size_t base = CacheIndex(glyph, kBitmapCount);
    size_t slot = base + font.bitmap_slot_next[base / kCacheWays]++ % kCacheWays;
    for (size_t i = 0; i < kCacheWays; ++i) {
        const auto& entry = font.bitmaps[base + i];
        if (entry.glyph == 0 || font.bitmap_next - entry.position > font.bitmap_budget) {
            slot = base + i;
            break;
        }
    }
    font.bitmaps[slot] = {glyph, static_cast<uint16_t>(width), static_cast<uint16_t>(rows), font.bitmap_next};
    auto* destination = font.pixels + font.bitmap_next % font.bitmap_budget;
    font.bitmap_next += bytes;
    return destination;
}

static bool RenderBitmap(TtfRuntime& font, uint32_t glyph, lv_draw_buf_t* output) {
    AllocateBitmaps(font);
    if (!font.pixels && !output) {
        return true;
    }
    if (const auto* cached = FindBitmap(font, glyph)) {
        return !output || CopyBitmap(font, glyph, font.pixels + cached->position % font.bitmap_budget, cached->width,
                                     cached->height, *output);
    }
    if (!LoadGlyph(font, glyph, true)) {
        return false;
    }
    const auto& source = IsClusterGlyph(glyph) ? font.clusters->bitmap : GlyphFace(font, glyph)->glyph->bitmap;
    if (source.pixel_mode != FT_PIXEL_MODE_GRAY && source.pixel_mode != FT_PIXEL_MODE_MONO) {
        ReportError(font, "pixel format", FT_Err_Unimplemented_Feature, glyph);
        return false;
    }
    const size_t bytes = static_cast<size_t>(source.width) * source.rows;
    if (bytes == 0) {
        return true;
    }
    if (!font.pixels) {
        const uint32_t stride = output->header.stride ? output->header.stride
                                                      : lv_draw_buf_width_to_stride(source.width, LV_COLOR_FORMAT_A8);
        if (stride < source.width || size_t(stride) * source.rows > output->data_size) {
            ReportError(font, "uncached bitmap bounds", FT_Err_Array_Too_Large, glyph);
            return false;
        }
        std::memset(output->data, 0, size_t(stride) * source.rows);
        CopyFontBitmapRows(source, output->data, stride);
        output->header.w = source.width;
        output->header.h = source.rows;
        output->header.stride = stride;
        output->header.cf = LV_COLOR_FORMAT_A8;
        return true;
    }
    auto* destination = ReserveBitmap(font, glyph, source.width, source.rows);
    if (!destination) {
        return false;
    }
    CopyFontBitmapRows(source, destination, source.width);
    return !output || CopyBitmap(font, glyph, destination, source.width, source.rows, *output);
}

// Most fonts that were made from a variable one mark every letter: its lines may cross. FreeType draws such a letter four times as
// large each way and takes the average. This gives the same pixels, but adds up what is inside a pixel at once.
struct CrossedPicture {
    uint8_t* last_row;  // the lowest one, where y is 0
    size_t width;
};

static void AddCrossedSpans(int y, int count, const FT_Span* spans, void* context) {
    const auto& picture = *static_cast<const CrossedPicture*>(context);
    uint8_t* row = picture.last_row - static_cast<size_t>(y / 4) * picture.width;
    for (; count > 0; --count, ++spans) {
        const unsigned cover = (spans->coverage + 8u) / 16;
        const auto add = [&](size_t pixel, unsigned parts) {
            const unsigned sum = row[pixel] + cover * parts;  // at most 256, which stays 255
            row[pixel] = static_cast<uint8_t>(sum - (sum >> 8));
        };
        unsigned x = static_cast<unsigned>(spans->x);
        const unsigned end = x + spans->len;
        while (x < end) {
            const unsigned stop = std::min(end, (x / 4 + 1) * 4);
            add(x / 4, stop - x);
            x = stop;
        }
    }
}

static FT_Error DrawOutline(FT_Library library, FT_Outline& outline, uint8_t* pixels, unsigned width, unsigned rows) {
    std::memset(pixels, 0, static_cast<size_t>(width) * rows);
    if ((outline.flags & FT_OUTLINE_OVERLAP) == 0) {
        FT_Bitmap bitmap{};
        bitmap.width = width;
        bitmap.rows = rows;
        bitmap.pitch = static_cast<int>(width);
        bitmap.buffer = pixels;
        bitmap.num_grays = 256;
        bitmap.pixel_mode = FT_PIXEL_MODE_GRAY;
        return FT_Outline_Get_Bitmap(library, &outline, &bitmap);
    }
    for (int i = 0; i < outline.n_points; ++i) {
        outline.points[i].x *= 4;
        outline.points[i].y *= 4;
    }
    CrossedPicture picture{pixels + static_cast<size_t>(rows - 1) * width, width};
    FT_Raster_Params params{};
    params.flags = FT_RASTER_FLAG_AA | FT_RASTER_FLAG_DIRECT | FT_RASTER_FLAG_CLIP;
    params.gray_spans = AddCrossedSpans;
    params.user = &picture;
    params.clip_box.xMax = static_cast<FT_Pos>(width) * 4;
    params.clip_box.yMax = static_cast<FT_Pos>(rows) * 4;
    return FT_Outline_Render(library, &outline, &params);
}

// Monoleaf 1.9.4: the letters of a page, one kind of work after the other for all of them: look up, load, draw.
//
// The code runs from flash through an instruction cache of 16 KB. Loading a letter and drawing it need more than that, so with
// one letter after the other nearly all of the time went into reading the same code again.
class LetterBatch {
public:
    LetterBatch(TtfRuntime& font, const TtfRuntimeRequest& request) : font_(font), request_(request) {
        points_.reserve(kPoints);
        tags_.reserve(kPoints);
        contours_.reserve(256);
        letters_.reserve(request.count);
        glyphs_.assign(request.count, 0);
    }

    bool Run() {
        AllocateBitmaps(font_);
        for (size_t i = 0; i < request_.count; ++i) {
            if (!Continue()) {
                return false;
            }
            TtfRuntimeMetric metric{};
            if (LoadAdvance(font_, request_.codepoints[i], metric)) {
                glyphs_[i] = metric.glyph;
            }  // otherwise the next step finds out why
        }
        for (size_t i = 0; i < request_.count; ++i) {
            if (!Continue() || !Load(request_.codepoints[i], glyphs_[i])) {
                return false;
            }
        }
        return Draw();
    }

private:
    static constexpr size_t kPoints = 2048;  // of the letters that wait to be drawn
    struct Letter {
        uint32_t glyph;
        unsigned width, rows;
        size_t point, contour, points, contours;
        int flags;
    };

    bool Continue() {
        if (SdAccessIsQuiescing() || (request_.cancelled && request_.cancelled->load())) {
            return false;
        }
        if (esp_timer_get_time() - yielded_us_ >= 20000) {
            vTaskDelay(1);
            yielded_us_ = esp_timer_get_time();
        }
        return true;
    }

    bool Load(uint32_t codepoint, uint32_t known) {
        const auto* metric = LoadMetric(font_, codepoint, known);
        if (!metric) {
            return false;
        }
        const uint32_t glyph = metric->glyph;
        if (glyph == 0 || !font_.pixels || FindBitmap(font_, glyph)) {
            return true;
        }
        if (IsClusterGlyph(glyph)) {
            return RenderBitmap(font_, glyph, nullptr);
        }
        if (!LoadGlyph(font_, glyph, false)) {
            return false;
        }
        font_.letters_drawn += letter_file::IsKept(codepoint) ? 1 : 0;
        const auto* slot = GlyphFace(font_, glyph)->glyph;
        const size_t width = slot->bitmap.width, rows = slot->bitmap.rows;
        const auto& outline = slot->outline;
        const size_t points = outline.n_points, contours = outline.n_contours;
        if (slot->format != FT_GLYPH_FORMAT_OUTLINE || points > kPoints || font_.rendered) {
            return RenderBitmap(font_, glyph, nullptr);
        }
        if (width == 0 || rows == 0 || std::any_of(letters_.begin(), letters_.end(), [&](const Letter& letter) {
                return letter.glyph == glyph;
            })) {
            return true;
        }
        if (points_.size() + points > kPoints && !Draw()) {
            return false;
        }
        letters_.push_back({glyph, static_cast<unsigned>(width), static_cast<unsigned>(rows), points_.size(), contours_.size(),
                            points, contours, static_cast<int>(outline.flags & ~FT_OUTLINE_OWNER)});
        // The place FreeType gives the picture: whole pixels, its lower left corner at 0,0.
        const FT_Pos left = FT_Pos{slot->bitmap_left} * 64, bottom = (FT_Pos{slot->bitmap_top} - static_cast<FT_Pos>(rows)) * 64;
        for (size_t i = 0; i < points; ++i) {
            points_.push_back({outline.points[i].x - left, outline.points[i].y - bottom});
        }
        tags_.insert(tags_.end(), outline.tags, outline.tags + points);
        contours_.insert(contours_.end(), outline.contours, outline.contours + contours);
        return true;
    }

    FT_Outline OutlineOf(const Letter& letter) {
        FT_Outline outline{};
        outline.n_points = static_cast<decltype(outline.n_points)>(letter.points);
        outline.n_contours = static_cast<decltype(outline.n_contours)>(letter.contours);
        outline.points = points_.data() + letter.point;
        outline.tags = tags_.data() + letter.point;
        outline.contours = contours_.data() + letter.contour;
        outline.flags = letter.flags;
        return outline;
    }

    bool Draw() {
        for (const auto& letter : letters_) {
            if (!Continue()) {
                return false;
            }
            auto* pixels = ReserveBitmap(font_, letter.glyph, letter.width, letter.rows);
            if (!pixels) {
                return false;
            }
            auto outline = OutlineOf(letter);
            if (const FT_Error error = DrawOutline(font_.library, outline, pixels, letter.width, letter.rows)) {
                const size_t base = CacheIndex(letter.glyph, kBitmapCount);
                for (size_t i = 0; i < kCacheWays; ++i) {
                    if (font_.bitmaps[base + i].glyph == letter.glyph) {
                        font_.bitmaps[base + i] = {};
                    }
                }
                ReportError(font_, "render glyph", error, letter.glyph);
                return false;
            }
        }
        letters_.clear();
        points_.clear();
        tags_.clear();
        contours_.clear();
        return true;
    }

    TtfRuntime& font_;
    const TtfRuntimeRequest& request_;
    int64_t yielded_us_ = esp_timer_get_time();
    std::vector<uint32_t> glyphs_;
    std::vector<Letter> letters_;
    std::vector<FT_Vector> points_;
    std::vector<std::remove_pointer_t<decltype(FT_Outline::tags)>> tags_;
    std::vector<std::remove_pointer_t<decltype(FT_Outline::contours)>> contours_;
};

// Takes the letters that were drawn earlier from the card: all of them for a font that is read with, and for a spare one only
// those that are asked for, as it has to stay small. A fallback font is only asked when one of these letters comes from it.
static void ReadLetters(TtfRuntime& font, const TtfRuntimeRequest& request) {
    const int64_t started_us = esp_timer_get_time();
    std::vector<uint32_t> wanted(request.codepoints, request.codepoints + request.count);
    std::sort(wanted.begin(), wanted.end());
    AllocateBitmaps(font);
    size_t taken = 0, bytes = 0;
    unsigned files = 0, faces = 1;  // a bit for each face to ask
    for (size_t face = 0; font.pixels && face <= font.fallback_count; ++face) {
        if (face == 1) {
            for (const uint32_t cp : wanted) {
                if (letter_file::IsKept(cp) && !FindMetric(font, cp)) {
                    font.io_failed.store(false);
                    faces |= 1u << (FindGlyph(font, cp) >> kFaceShift);
                }
            }
        }
        TtfFaceFile source;
        if ((faces & 1u << face) == 0 || !TtfFaceFileOf(GlyphFace(font, static_cast<uint32_t>(face) << kFaceShift), source)) {
            continue;
        }
        if (SdAccessIsQuiescing() || (request.cancelled && request.cancelled->load())) {
            break;
        }
        const auto file = letter_file::Read({source.path, source.size, source.modified, font.size_px});
        if (!file) {
            continue;
        }
        ++files;
        for (const auto& letter : file->Letters()) {
            if (letter.glyph == 0 || letter.glyph >= kClusterGlyph || !letter_file::IsKept(letter.codepoint) ||
                (font.spare && !std::binary_search(wanted.begin(), wanted.end(), letter.codepoint))) {
                continue;
            }
            const uint32_t glyph = static_cast<uint32_t>(face) << kFaceShift | letter.glyph;
            const size_t size = static_cast<size_t>(letter.width) * letter.height;
            if (bytes + size > font.bitmap_budget) {
                break;  // it would take the place of the first ones
            }
            if (const auto* metric = FindMetric(font, letter.codepoint)) {
                if (metric->glyph != glyph) {
                    continue;
                }
            } else {
                font.io_failed.store(false);
                if (face != 0 && FindGlyph(font, letter.codepoint) != glyph) {
                    continue;  // here another font has this letter
                }
                TtfRuntimeMetric value{};
                value.codepoint = letter.codepoint;
                value.glyph = glyph;
                value.advance = letter.advance;
                value.width = letter.width;
                value.height = letter.height;
                value.left = letter.left;
                value.bottom = letter.bottom;
                StoreMetric(font, value);
            }
            if (size != 0 && !FindBitmap(font, glyph)) {
                auto* pixels = ReserveBitmap(font, glyph, letter.width, letter.height);
                if (!pixels) {
                    break;
                }
                std::memcpy(pixels, letter.picture, size);
                bytes += size;
            }
            ++taken;
        }
    }
    ESP_LOGI(TAG, "operation=read_letters px=%d files=%u letters=%u/%u bytes=%u ms=%d", font.size_px, files,
             static_cast<unsigned>(taken), static_cast<unsigned>(request.count), static_cast<unsigned>(bytes),
             static_cast<int>((esp_timer_get_time() - started_us) / 1000));
}

static bool Execute(TtfRuntime& font, TtfRuntimeRequest& request) {
    if (request.operation == TtfRuntimeOperation::kClose) {
        ReleaseClusters(font);
        for (size_t i = 0; i < font.fallback_count; ++i) {
            FT_Done_Face(font.fallbacks[i]);
            font.fallbacks[i] = nullptr;
        }
        font.fallback_count = 0;
        if (font.face) {
            FT_Done_Face(font.face);
        }
        if (font.library) {
            FT_Done_Library(font.library);
        }
        font.face = nullptr;
        font.library = nullptr;
        return true;
    }
    // 已打开字体的度量查询须完成开书收尾，不能因待机而退化为缺字宽度。
    if (SdAccessIsQuiescing() && request.operation != TtfRuntimeOperation::kMetrics &&
        request.operation != TtfRuntimeOperation::kAdvance) {
        return false;
    }
    if (request.operation == TtfRuntimeOperation::kOpen) {
        FT_Error error = FT_New_Library(&s_font_memory, &font.library);
        if (error != 0) {
            font.library = nullptr;
            request.error = error;
            ReportError(font, "initialize FreeType", error);
            return false;
        }
        FT_Add_Default_Modules(font.library);
        if (!TtfOpenFace(font.library, request.path, &font.face, &font.io_failed, &error, font.system_ui)) {
            request.error = error;
            ReportError(font, "open font", error);
            return false;
        }
        error = FT_Set_Pixel_Sizes(font.face, 0, request.size_px);
        if (error != 0) {
            request.error = error;
            ReportError(font, "set size", error);
            return false;
        }
        font.size_px = request.size_px;
        const int ascender = font.face->size->metrics.ascender >> 6;
        const int descender = std::max<int>(0, -(font.face->size->metrics.descender >> 6));
        font.font.line_height = std::max(1, ascender + descender);
        font.font.base_line = descender;
        font.font.underline_position = -2;
        font.font.underline_thickness = 1;
        return true;
    }
    if (request.operation == TtfRuntimeOperation::kAddFallback) {
        if (!font.face || font.fallback_count >= kMaxFallbacks) {
            return false;
        }
        FT_Face face = nullptr;
        FT_Error error = 0;
        font.io_failed.store(false);
        if (request.data) {
            error = FT_New_Memory_Face(font.library, request.data, static_cast<FT_Long>(request.data_size), 0, &face);
        } else if (!TtfOpenFace(font.library, request.path, &face, &font.io_failed, &error, font.system_ui)) {
            face = nullptr;
            error = error ? error : FT_Err_Cannot_Open_Resource;
        }
        if (error == 0 && face) {
            error = FT_Set_Pixel_Sizes(face, 0, font.size_px);
        }
        if (error != 0 || !face || font.io_failed.load()) {
            if (face) {
                FT_Done_Face(face);
            }
            request.error = error ? error : FT_Err_Invalid_Stream_Read;
            ReportError(font, "open fallback", request.error);
            return false;
        }
        font.fallbacks[font.fallback_count++] = face;
        font.letters_read = false;
        ReleaseClusters(font);  // the new face may be the one with Bengali letters
        // Characters cached as missing may now come from this face.
        std::fill_n(font.metrics, kMetricCount, TtfRuntimeMetric{});
        if (font.advances) {
            std::memset(font.advances, 0xFF, kAdvanceCount * sizeof(uint16_t));
        }
        return true;
    }
    const bool glyph_request =
        request.operation == TtfRuntimeOperation::kMetrics || request.operation == TtfRuntimeOperation::kBitmap;
    TtfFaceGlyphReadScope read_scope(font.system_ui && glyph_request ? font.face : nullptr);
    if (request.operation == TtfRuntimeOperation::kMetrics) {
        const auto* metric = LoadMetric(font, request.glyph);
        if (!metric) {
            return false;
        }
        *request.metric = *metric;
        return true;
    }
    if (request.operation == TtfRuntimeOperation::kAdvance) {
        return LoadAdvance(font, request.glyph, *request.metric);
    }
    if (request.operation == TtfRuntimeOperation::kReadLetters) {
        ReadLetters(font, request);
        return true;
    }
    if (request.operation == TtfRuntimeOperation::kPrewarm) {
        try {
            return LetterBatch(font, request).Run();
        } catch (const std::bad_alloc&) {
            // No memory for the batch: one letter after the other, as below.
        }
        int64_t yielded_us = esp_timer_get_time();
        for (size_t i = 0; i < request.count; ++i) {
            if ((SdAccessIsQuiescing()) || (request.cancelled && request.cancelled->load())) {
                return false;
            }
            const auto* metric = LoadMetric(font, request.codepoints[i]);
            if (!metric) {
                return false;
            }
            if (metric->glyph != 0 && !RenderBitmap(font, metric->glyph, nullptr)) {
                return false;
            }
            if (esp_timer_get_time() - yielded_us >= 20000) {
                vTaskDelay(1);
                yielded_us = esp_timer_get_time();
            }
        }
        return true;
    }
    return RenderBitmap(font, request.glyph, request.bitmap);
}

static void Worker(void* context) {
    auto& font = *static_cast<TtfRuntime*>(context);
    TtfRuntimeQueuedRequest* queued = nullptr;
    while (xQueueReceive(font.queue, &queued, portMAX_DELAY) == pdTRUE) {
        try {
            queued->request.ok = Execute(font, queued->request);
            ReleaseClusterDrawing(font);
        } catch (const std::bad_alloc&) {
            queued->request.ok = false;
            queued->request.error = FT_Err_Out_Of_Memory;
        } catch (...) {
            queued->request.ok = false;
            queued->request.error = FT_Err_Invalid_Argument;
        }
        int expected = 0;
        if (queued->state.compare_exchange_strong(expected, 1)) {
            xSemaphoreGive(queued->done);
            ReleaseQueuedRequest(queued);  // worker reference
        } else {
            ReleaseQueuedRequest(queued);  // abandoned caller reference
            ReleaseQueuedRequest(queued);  // worker reference
        }
    }
    vTaskDeleteWithCaps(nullptr);
}

static TtfRuntimeQueuedRequest* AcquireQueuedRequest(TtfRuntime& font) {
    for (auto* slot : font.request_slots) {
        if (!slot) {
            continue;
        }
        bool expected = false;
        if (slot->in_use.compare_exchange_strong(expected, true)) {
            slot->state.store(0);
            slot->cancel_requested.store(false);
            slot->references.store(1);
            while (xSemaphoreTake(slot->done, 0) == pdTRUE) {
            }
            return slot;
        }
    }
    return new (std::nothrow) TtfRuntimeQueuedRequest;
}

static bool Send(TtfRuntime& font, TtfRuntimeRequest& request, bool wait_forever = false) {
    auto* queued = AcquireQueuedRequest(font);
    if (!queued) {
        ReportError(font, "request allocation", FT_Err_Out_Of_Memory);
        return false;
    }
    if (!queued->pooled) {
        queued->done = xSemaphoreCreateBinary();
        if (!queued->done) {
            ReleaseQueuedRequest(queued);
            ReportError(font, "request semaphore", FT_Err_Out_Of_Memory);
            return false;
        }
    }
    try {
        queued->request = request;
        if (request.path) {
            queued->path_storage = request.path;
            queued->request.path = queued->path_storage.c_str();
        }
        // kAddFallback uses flash-backed data whose lifetime is the face lifetime.
        // FT_New_Memory_Face keeps the original pointer, so do not copy it here.
        if (request.data && request.data_size &&
            request.operation != TtfRuntimeOperation::kAddFallback) {
            queued->data_storage.assign(request.data, request.data + request.data_size);
            queued->request.data = queued->data_storage.data();
            queued->request.data_size = queued->data_storage.size();
        }
        if (request.codepoints && request.count) {
            queued->codepoints_storage.assign(request.codepoints, request.codepoints + request.count);
            queued->request.codepoints = queued->codepoints_storage.data();
            queued->request.count = queued->codepoints_storage.size();
        }
        if (request.metric) {
            queued->request.metric = &queued->metric_storage;
        }
        if (request.bitmap) {
            queued->bitmap_storage = *request.bitmap;
            queued->bitmap_data.resize(request.bitmap->data_size);
            queued->bitmap_storage.data = queued->bitmap_data.data();
            queued->request.bitmap = &queued->bitmap_storage;
        }
        queued->request.cancelled = &queued->cancel_requested;
    } catch (const std::bad_alloc&) {
        ReleaseQueuedRequest(queued);
        ReportError(font, "request allocation", FT_Err_Out_Of_Memory);
        return false;
    } catch (...) {
        ReleaseQueuedRequest(queued);
        ReportError(font, "request copy", FT_Err_Invalid_Argument);
        return false;
    }

    queued->references.store(2);  // caller and worker
    auto* pointer = queued;
    const TickType_t queue_wait = wait_forever ? portMAX_DELAY : pdMS_TO_TICKS(1000);
    if (xQueueSend(font.queue, &pointer, queue_wait) != pdTRUE) {
        queued->references.store(1);
        ReleaseQueuedRequest(queued);
        ReportError(font, "worker queue", FT_Err_Invalid_Argument);
        return false;
    }

    const int64_t started_us = esp_timer_get_time();
    const bool extended_font_request =
        request.operation == TtfRuntimeOperation::kOpen ||
        request.operation == TtfRuntimeOperation::kAddFallback;
    const int64_t timeout_us = extended_font_request ? kSlowFontRequestTimeoutUs : kRequestTimeoutUs;
    for (;;) {
        if (request.cancelled && request.cancelled->load()) {
            queued->cancel_requested.store(true);
        }
        const TickType_t wait = wait_forever ? portMAX_DELAY : pdMS_TO_TICKS(20);
        if (xSemaphoreTake(queued->done, wait) == pdTRUE) {
            break;
        }
        if (!wait_forever && esp_timer_get_time() - started_us >= timeout_us) {
            queued->cancel_requested.store(true);
            int expected = 0;
            if (queued->state.compare_exchange_strong(expected, 2)) {
                ReportError(font, "worker synchronization", FT_Err_Invalid_Argument);
                return false;  // the worker releases both references
            }
            // Completion won the race; collect its result before releasing our reference.
            if (xSemaphoreTake(queued->done, portMAX_DELAY) == pdTRUE) {
                break;
            }
        }
    }

    request.ok = queued->request.ok;
    request.error = queued->request.error;
    if (request.metric && queued->request.metric) {
        *request.metric = queued->metric_storage;
    }
    if (request.bitmap && queued->request.bitmap) {
        auto* output = request.bitmap;
        auto* source = &queued->bitmap_storage;
        const size_t bytes = std::min<size_t>(output->data_size, source->data_size);
        if (output->data && source->data && bytes) {
            std::memcpy(output->data, source->data, bytes);
        }
        auto* data = output->data;
        const size_t data_size = output->data_size;
        *output = *source;
        output->data = data;
        output->data_size = data_size;
    }
    ReleaseQueuedRequest(queued);  // caller reference
    if (font.reclaim_pending.exchange(false)) {
        ReleaseRuntimeBitmaps(font);
    }
    return request.ok;
}

static bool GetMetrics(const lv_font_t* lv_font, lv_font_glyph_dsc_t* output, uint32_t codepoint, uint32_t /*next*/) {
    auto& font = *static_cast<TtfRuntime*>(const_cast<void*>(lv_font->dsc));
    const bool tab = codepoint == '\t';
    if (tab) {
        codepoint = ' ';
    }
    std::lock_guard<std::mutex> lock(font.mutex);
    TtfRuntimeMetric value{};
    const TtfRuntimeMetric* metric = FindMetric(font, codepoint);
    if (!metric) {
        TtfRuntimeRequest request{TtfRuntimeOperation::kMetrics};
        request.glyph = codepoint;
        request.metric = &value;
        if (!Send(font, request)) {
            return false;
        }
        metric = &value;
    }
    if (metric->glyph == 0) {
        return false;
    }
    *output = {};
    output->adv_w = metric->advance;
    if (tab) {
        output->adv_w = std::min<unsigned>(UINT16_MAX, output->adv_w * 2u);
    }
    output->box_w = metric->width;
    output->box_h = metric->height;
    output->ofs_x = metric->left;
    output->ofs_y = metric->bottom;
    output->format = LV_FONT_GLYPH_FORMAT_A8;
    output->gid.index = metric->glyph;
    return true;
}

static bool GetLayoutMetrics(const lv_font_t* lv_font, lv_font_glyph_dsc_t* output, uint32_t codepoint, uint32_t next) {
    auto& font = *static_cast<TtfRuntime*>(const_cast<void*>(lv_font->dsc));
    const bool tab = codepoint == '\t';
    const uint32_t key = tab ? ' ' : codepoint;
    const bool cluster = bengali::IsCluster(key);
    if (cluster || (font.advances && key < kAdvanceCount)) {
        std::lock_guard<std::mutex> lock(font.mutex);
        uint16_t advance = cluster ? font.clusters ? font.clusters->advances[key - bengali::kFirst] : kAdvanceUnknown
                                   : font.advances[key];
        if (advance == kAdvanceUnknown) {
            TtfRuntimeMetric metric{};
            TtfRuntimeRequest request{TtfRuntimeOperation::kAdvance};
            request.glyph = key;
            request.metric = &metric;
            if (!Send(font, request)) {
                return false;
            }
            advance = metric.glyph == 0 ? kAdvanceMissing : metric.advance;
        }
        if (advance == kAdvanceMissing) {
            return false;
        }
        if (advance != kAdvanceUnknown) {
            *output = {};
            output->adv_w = tab ? std::min<unsigned>(UINT16_MAX, advance * 2u) : advance;
            output->format = LV_FONT_GLYPH_FORMAT_A8;
            return true;
        }
    }
    return GetMetrics(lv_font, output, codepoint, next);
}

static const void* GetBitmap(lv_font_glyph_dsc_t* dsc, lv_draw_buf_t* output) {
    if (!output || !output->data || dsc->req_raw_bitmap || dsc->box_w == 0 || dsc->box_h == 0) {
        return nullptr;
    }
    auto& font = *static_cast<TtfRuntime*>(const_cast<void*>(dsc->resolved_font->dsc));
    std::lock_guard<std::mutex> lock(font.mutex);
    bool ok = false;
    if (const auto* cached = FindBitmap(font, dsc->gid.index)) {
        ok = CopyBitmap(font, dsc->gid.index, font.pixels + cached->position % font.bitmap_budget, cached->width,
                        cached->height, *output);
    } else {
        TtfRuntimeRequest request{TtfRuntimeOperation::kBitmap};
        request.glyph = dsc->gid.index;
        request.bitmap = output;
        ok = Send(font, request);
    }
    if (!ok) {
        return nullptr;
    }
    lv_draw_buf_flush_cache(output, nullptr);
    return output;
}

TtfRuntime* TtfRuntimeOpen(const char* path, int size_px, TtfRuntimeUse use, int* error) {
    if (error) {
        *error = FT_Err_Out_Of_Memory;
    }
    if (!path || size_px < 20 || size_px > 80) {
        if (error) {
            *error = FT_Err_Invalid_Argument;
        }
        return nullptr;
    }
    const bool system_ui = use == TtfRuntimeUse::SystemUi;
    const size_t working_bytes = sizeof(TtfRuntime) + kMetricCount * sizeof(TtfRuntimeMetric) +
                                 kBitmapCount * sizeof(TtfRuntimeBitmap) + kWorkerStack;
    FirmwareMemoryDemand demand(working_bytes + 512 * 1024);
    if (!FirmwarePsramCanAllocate(working_bytes)) {
        ESP_LOGW(TAG, "operation=open result=memory_reserve");
        return nullptr;
    }
    void* memory = FirmwareAllocatePsram(sizeof(TtfRuntime));
    auto* font = memory ? new (memory) TtfRuntime : nullptr;
    if (!font) {
        ESP_LOGE(TAG, "font context allocation failed size=%d", size_px);
        return nullptr;
    }
    font->system_ui = system_ui;
    font->spare = use == TtfRuntimeUse::ReaderSpare;
    font->metrics = static_cast<TtfRuntimeMetric*>(
        FirmwareAllocatePsram(kMetricCount * sizeof(TtfRuntimeMetric)));
    font->bitmaps = static_cast<TtfRuntimeBitmap*>(
        FirmwareAllocatePsram(kBitmapCount * sizeof(TtfRuntimeBitmap)));
    font->queue = xQueueCreate(1, sizeof(TtfRuntimeRequest*));
    if (!font->metrics || !font->bitmaps || !font->queue) {
        ESP_LOGE(TAG, "font metrics or synchronization allocation failed size=%d", size_px);
        TtfRuntimeClose(font);
        return nullptr;
    }
    std::fill_n(font->metrics, kMetricCount, TtfRuntimeMetric{});
    std::fill_n(font->bitmaps, kBitmapCount, TtfRuntimeBitmap{});
    for (auto& slot : font->request_slots) {
        slot = new (std::nothrow) TtfRuntimeQueuedRequest;
        if (!slot) {
            continue;
        }
        slot->pooled = true;
        slot->done = xSemaphoreCreateBinary();
        if (!slot->done) {
            delete slot;
            slot = nullptr;
        }
    }
    // FreeType 栅格化统一放在独立 PSRAM 栈，避免增加 UI 和所有排版任务的栈。
    if (FirmwareCreateTask(Worker, system_ui ? "ui_ttf" : "book_ttf", kWorkerStack, font, tskIDLE_PRIORITY + 2, &font->task, 0,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        ESP_LOGE(TAG, "font worker creation failed stack=%lu", static_cast<unsigned long>(kWorkerStack));
        TtfRuntimeClose(font);
        return nullptr;
    }
    TtfRuntimeRequest request{TtfRuntimeOperation::kOpen};
    request.path = path;
    request.size_px = size_px;
    if (!Send(*font, request)) {
        if (error) {
            *error = request.error ? request.error : -1;
        }
        if (!SdAccessIsQuiescing()) {
            ESP_LOGW(TAG, "font load failed size=%d", size_px);
        }
        TtfRuntimeClose(font);
        return nullptr;
    }
    {
        std::lock_guard<std::mutex> budget_lock(firmware_psram_budget_mutex);
        font->bitmap_budget = system_ui ? kUiBitmapBudget : kBitmapMinimum;
        if (use == TtfRuntimeUse::Reader && FirmwarePsramCanAllocate(kBitmapBudget)) {
            font->bitmap_budget = kBitmapBudget;
        }
        if (FirmwarePsramCanAllocate(font->bitmap_budget)) {
            font->pixels = static_cast<uint8_t*>(
                heap_caps_malloc(font->bitmap_budget, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        }
        if (!font->pixels) {
            font->bitmap_budget = 0;
        }
    }
    if (use == TtfRuntimeUse::Reader) {
        AllocateAdvances(*font);
    }
    if (error) {
        *error = 0;
    }
    font->font.dsc = font;
    font->font.get_glyph_dsc = GetMetrics;
    font->font.get_glyph_bitmap = GetBitmap;
    font->layout_font = font->font;
    font->layout_font.get_glyph_dsc = GetLayoutMetrics;
    font->layout_font.get_glyph_bitmap = nullptr;
    font->reclaimer.reset(new (std::nothrow) FirmwareCacheReclaimer(ReclaimRuntimeFont, font));
    if (!font->reclaimer) {
        ReleaseRuntimeBitmaps(*font);
        ESP_LOGD(TAG, "operation=open stage=register_cache result=no_memory");
    }
    return font;
}

void TtfRuntimeClose(TtfRuntime* font) {
    if (!font) {
        return;
    }
    font->reclaimer.reset();
    if (font->task) {
        TtfRuntimeRequest request{TtfRuntimeOperation::kClose};
        if (!Send(*font, request, true)) {
            // The worker may still own a request. Retain the context instead of
            // freeing it from under that worker.
            ESP_LOGE(TAG, "font close request failed; retaining worker context");
            return;
        }
        vTaskDeleteWithCaps(font->task);
        font->task = nullptr;
    }
    if (font->queue) {
        vQueueDelete(font->queue);
    }
    for (auto* slot : font->request_slots) {
        if (slot) {
            if (slot->done) {
                vSemaphoreDelete(slot->done);
            }
            delete slot;
        }
    }
    heap_caps_free(font->advances);
    heap_caps_free(font->metrics);
    heap_caps_free(font->bitmaps);
    heap_caps_free(font->pixels);
    font->~TtfRuntime();
    heap_caps_free(font);
}

const lv_font_t* TtfRuntimeFont(const TtfRuntime* font) {
    return font ? &font->font : nullptr;
}

const lv_font_t* TtfRuntimeLayoutFont(const TtfRuntime* font) {
    return font ? (font->advances ? &font->layout_font : &font->font) : nullptr;
}

// Moves the letters that are there to a buffer of `budget` bytes, which has room for all of them. The font is locked.
static bool ResizeBitmaps(TtfRuntime& font, size_t budget) {
    uint8_t* pixels = nullptr;
    {
        std::lock_guard<std::mutex> budget_lock(firmware_psram_budget_mutex);
        if (FirmwarePsramCanAllocate(budget)) {
            pixels = static_cast<uint8_t*>(heap_caps_malloc(budget, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        }
    }
    if (!pixels) {
        return false;
    }
    uint64_t next = 0;
    for (size_t i = 0; i < kBitmapCount; ++i) {
        auto& bitmap = font.bitmaps[i];
        const size_t bytes = static_cast<size_t>(bitmap.width) * bitmap.height;
        if (bitmap.glyph == 0 || font.bitmap_next - bitmap.position > font.bitmap_budget || next + bytes > budget) {
            bitmap = {};
            continue;
        }
        std::memcpy(pixels + next, font.pixels + bitmap.position % font.bitmap_budget, bytes);
        bitmap.position = next;
        next += bytes;
    }
    heap_caps_free(font.pixels);
    font.pixels = pixels;
    font.bitmap_budget = budget;
    font.bitmap_next = next;
    return true;
}

static void AllocateAdvances(TtfRuntime& font) {
    if (font.advances || font.system_ui) {
        return;
    }
    {
        std::lock_guard<std::mutex> budget_lock(firmware_psram_budget_mutex);
        if (FirmwarePsramCanAllocate(kAdvanceCount * sizeof(uint16_t))) {
            font.advances = static_cast<uint16_t*>(
                heap_caps_malloc(kAdvanceCount * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        }
    }
    if (font.advances) {
        std::memset(font.advances, 0xFF, kAdvanceCount * sizeof(uint16_t));
    }
}

void TtfRuntimeAdopt(TtfRuntime* font) {
    if (!font || font->system_ui) {
        return;
    }
    std::lock_guard<std::mutex> lock(font->mutex);
    if (std::exchange(font->spare, false)) {
        font->letters_read = false;  // it took only those of one page
    }
    if (!font->advances) {
        AllocateAdvances(*font);
        for (size_t i = 0; font->advances && i < kMetricCount; ++i) {
            const auto& metric = font->metrics[i];
            if (metric.codepoint < kAdvanceCount) {
                font->advances[metric.codepoint] = metric.glyph == 0 ? kAdvanceMissing : metric.advance;
            }
        }
    }
    if (!font->pixels || font->bitmap_budget >= kBitmapBudget) {
        return;  // full already, or given back: then the next letter that is drawn takes a cache again
    }
    if (ResizeBitmaps(*font, kBitmapBudget) || font->bitmap_budget >= kBitmapMinimum ||
        ResizeBitmaps(*font, kBitmapMinimum)) {
        return;
    }
    ReleaseRuntimeBitmaps(*font);  // what a spare font has is too little to read with
}

void TtfRuntimeTrim(TtfRuntime* font) {
    static constexpr size_t kStep = 16 * 1024;
    if (!font || font->system_ui) {
        return;
    }
    std::lock_guard<std::mutex> lock(font->mutex);
    heap_caps_free(std::exchange(font->advances, nullptr));
    if (!font->pixels) {
        return;
    }
    size_t used = 0;
    for (size_t i = 0; i < kBitmapCount; ++i) {
        const auto& bitmap = font->bitmaps[i];
        if (bitmap.glyph != 0 && font->bitmap_next - bitmap.position <= font->bitmap_budget) {
            used += static_cast<size_t>(bitmap.width) * bitmap.height;
        }
    }
    // Never more than a spare font has while its letters are drawn: a book that was read for long left it more of them.
    const size_t budget = std::min(kBitmapMinimum, (used / kStep + 1) * kStep);
    if (budget < font->bitmap_budget) {
        ResizeBitmaps(*font, budget);
    }
}

void TtfRuntimeKeepLetters(TtfRuntime* font) {
    if (!font || font->system_ui) {
        return;
    }
    std::lock_guard<std::mutex> lock(font->mutex);
    if (font->letters_drawn < kLettersWorthKeeping || !font->pixels) {
        return;
    }
    bool kept = true;
    try {
        for (size_t face = 0; face <= font->fallback_count; ++face) {
            TtfFaceFile source;
            if (!TtfFaceFileOf(GlyphFace(*font, static_cast<uint32_t>(face) << kFaceShift), source)) {
                continue;
            }
            std::vector<letter_file::Letter> letters;
            for (size_t i = 0; i < kMetricCount; ++i) {
                const auto& metric = font->metrics[i];
                if (metric.codepoint == UINT32_MAX || metric.glyph == 0 || metric.glyph >> kFaceShift != face ||
                    IsClusterGlyph(metric.glyph) || !letter_file::IsKept(metric.codepoint)) {
                    continue;
                }
                const uint8_t* picture = nullptr;
                if (metric.width != 0 && metric.height != 0) {
                    const auto* bitmap = FindBitmap(*font, metric.glyph);
                    if (!bitmap || bitmap->width != metric.width || bitmap->height != metric.height) {
                        continue;  // measured but not drawn
                    }
                    picture = font->pixels + bitmap->position % font->bitmap_budget;
                }
                letters.push_back({metric.codepoint, GlyphIndex(metric.glyph), metric.advance, metric.width, metric.height,
                                   metric.left, metric.bottom, picture});
            }
            if (!letters.empty()) {
                const letter_file::Font name{source.path, source.size, source.modified, font->size_px};
                kept = letter_file::Keep(name, letter_file::File::Make(name, letters)) && kept;
            }
        }
    } catch (const std::bad_alloc&) {
        return;
    }
    if (kept) {
        font->letters_drawn = 0;
    }
}

bool TtfRuntimePark(TtfRuntime* font) {
    if (!font) {
        return true;
    }
    std::lock_guard<std::mutex> lock(font->mutex);
    bool closed = TtfParkFace(font->face);
    for (size_t i = 0; i < font->fallback_count; ++i) {
        closed = TtfParkFace(font->fallbacks[i]) && closed;
    }
    return closed;
}

bool TtfRuntimeIsCurrent(TtfRuntime* font) {
    if (!font) {
        return false;
    }
    std::lock_guard<std::mutex> lock(font->mutex);
    bool current = TtfFaceIsCurrent(font->face);
    for (size_t i = 0; current && i < font->fallback_count; ++i) {
        current = TtfFaceIsCurrent(font->fallbacks[i]);
    }
    return current;
}

static bool AddFallback(TtfRuntime* font, const char* path, const uint8_t* data, size_t size) {
    if (!font || (!path && (!data || size == 0))) {
        return false;
    }
    std::lock_guard<std::mutex> lock(font->mutex);
    TtfRuntimeRequest request{TtfRuntimeOperation::kAddFallback};
    request.path = path;
    request.data = data;
    request.data_size = size;
    return Send(*font, request);
}

bool TtfRuntimeAddFallback(TtfRuntime* font, const char* path) {
    return path && AddFallback(font, path, nullptr, 0);
}

bool TtfRuntimeAddFallbackMemory(TtfRuntime* font, const uint8_t* data, size_t size) {
    return AddFallback(font, nullptr, data, size);
}

size_t TtfRuntimeMaxFallbacks() {
    return kMaxFallbacks;
}

bool TtfRuntimePrewarm(TtfRuntime* font,const uint32_t* codepoints, size_t count, const std::atomic<bool>* cancelled) {
    if (!font || (!codepoints && count != 0)) {
        return false;
    }
    const auto missing = [font](uint32_t codepoint) {
        const auto* metric = FindMetric(*font, codepoint);
        return !metric || (metric->glyph != 0 && metric->width != 0 && metric->height != 0 && !FindBitmap(*font, metric->glyph));
    };
    if (!font->system_ui) {
        std::lock_guard<std::mutex> lock(font->mutex);
        if (!font->letters_read && !(cancelled && cancelled->load()) &&
            std::count_if(codepoints, codepoints + count, [&](uint32_t codepoint) {
                return letter_file::IsKept(codepoint) && missing(codepoint);
            }) >= kLettersWorthReading) {
            TtfRuntimeRequest request{TtfRuntimeOperation::kReadLetters};
            request.codepoints = codepoints;
            request.count = count;
            request.cancelled = cancelled;
            font->letters_read = Send(*font, request) && !(cancelled && cancelled->load());
        }
    }
    for (size_t begin = 0; begin < count; begin += kPrewarmBatch) {
        std::lock_guard<std::mutex> lock(font->mutex);
        if ((SdAccessIsQuiescing()) || (cancelled && cancelled->load())) {
            return false;
        }
        const size_t batch = std::min(kPrewarmBatch, count - begin);
        bool ready = true;
        for (size_t i = 0; i < batch; ++i) {
            if (missing(codepoints[begin + i])) {
                ready = false;
                break;
            }
        }
        if (ready) {
            continue;
        }
        TtfRuntimeRequest request{TtfRuntimeOperation::kPrewarm};
        request.codepoints = codepoints + begin;
        request.count = batch;
        request.cancelled = cancelled;
        if (!Send(*font, request)) {
            return false;
        }
    }
    return true;
}
