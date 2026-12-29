#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <vector>
#include <esp_log.h>
#include <esp_timer.h>
#include "boards/common/storage/sd_access.h"
#include "sysmgmt/tasks/task_executor.h"
#include "business/reader/list_thumbnail_cache.h"
#include "business/reader/monoleaf_cover_tile.h"
#include "business/reader/monoleaf_picture_copy.h"
#include "business/reader/reader.h"
#include "ui/apps/wallpaper/wallpaper_list.h"
#include "ui/apps/wallpaper/wallpaper_screen_priv.h"
#include "ui/apps/wallpaper/thumbs/wallpaper_thumb_priority.h"
#include "ui/common/drawing/adapter/monoleaf_frame_hold.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"

struct WallpaperThumbsThumbWorkItem {
    int index = -1;                         // 文件列表索引
    char path[SD_FILE_PATH_CAPACITY] = {};  // 图片文件路径
    int64_t mtime = 0;                      // 文件版本
    size_t bytes = 0;                       // 列表收集的文件长度
    uint64_t cost = 0;                      // 解码成本，零表示已从缓存提交
};

struct WallpaperThumbsThumbFillWork : ScreenUiCompletion {
    uint32_t seq = 0;  // 缩略图任务批次，用于取消旧任务
    uint32_t epoch = 0;
    uint32_t generation = 0;                           // 页面生命周期代数
    int decode_w = 0;                                  // 解码目标宽度
    int decode_h = 0;                                  // 解码目标高度
    std::vector<WallpaperThumbsThumbWorkItem> items;   // 当前批次待解码项目
    StorageError storage_error; // 文件访问错误
    ImageDecodeError error = ImageDecodeError::kNone;  // 批次中断原因，向未完成项目反馈
};

// Monoleaf: a page waits at most this long for the pictures that are ready, so that they are in its first frame. The ones
// that have to be decoded come later, one by one.
static constexpr uint32_t kThumbsHoldMs = 500;
static int64_t s_thumbs_hold = 0;  // UI task: frame_hold::until_us of that wait
static std::atomic<uint32_t> s_thumb_seq{0};
static std::atomic<WallpaperThumbsThumbFillWork*> s_thumb_posted{nullptr};

struct WallpaperThumbsThumbOneMsg : ScreenUiCompletion {
    uint32_t seq = 0;
    uint32_t epoch = 0;
    uint32_t generation = 0;                           // 页面生命周期代数
    int index = -1;                                    // 文件列表索引
    char path[SD_FILE_PATH_CAPACITY] = {};             // 图片文件路径
    std::unique_ptr<RasterImage> img;                  // 交由 UI 接收的解码结果
    StorageError storage_error; // 文件访问错误
    ImageDecodeError error = ImageDecodeError::kNone;  // 本次缩略图解码错误
};

static void ApplyThumbOne(ScreenUiCompletion* completion) {
    std::unique_ptr<WallpaperThumbsThumbOneMsg> msg(static_cast<WallpaperThumbsThumbOneMsg*>(completion));
    const bool alive = Wallpaper_State().screen_alive && msg->epoch == Wallpaper_State().epoch &&
                       !Wallpaper_State().decode_paused.load() &&
                       msg->generation == Wallpaper_State().decode_generation.load() && msg->seq == s_thumb_seq.load();
    const int per_page = Wallpaper_State().list.list_per_page;
    const int start = 0;
    const bool slot_ok =
        alive && msg->img != nullptr && msg->index >= 0 && msg->index >= start - per_page &&
        msg->index < start + 2 * per_page && msg->index < static_cast<int>(Wallpaper_State().list.thumbs.size()) &&
        msg->index < static_cast<int>(Wallpaper_State().list.files.size()) &&
        std::strcmp(Wallpaper_State().list.files[static_cast<size_t>(msg->index)].path, msg->path) == 0;
    if (!slot_ok) {
        return;
    }
    // 在途结果也遵守当前页及相邻页的缓存范围。
    Wallpaper_State().list.thumbs[static_cast<size_t>(msg->index)] = std::move(msg->img);
    Wallpaper_State().list.files[static_cast<size_t>(msg->index)].thumb_error = msg->error;
    Wallpaper_State().list.files[static_cast<size_t>(msg->index)].thumb_storage_error = msg->storage_error;
    if (Wallpaper_State().mode == UiMode::kList) {
        // Monoleaf: with the page that is still waiting to be drawn it is part of the page, not a detail added to it.
        PaintCellThumb(msg->index, s_thumbs_hold == 0 || !frame_hold::Active());
    }
}

static void ApplyThumbBatch(ScreenUiCompletion* completion) {
    std::unique_ptr<WallpaperThumbsThumbFillWork> work(static_cast<WallpaperThumbsThumbFillWork*>(completion));
    auto& state = Wallpaper_State();
    if (work->error == ImageDecodeError::kNone || !state.screen_alive.load() || state.decode_paused.load() ||
        work->epoch != state.epoch.load() || work->generation != state.decode_generation.load() ||
        work->seq != s_thumb_seq.load()) {
        return;
    }
    for (const auto& item : work->items) {
        if (item.index < 0 || item.index >= static_cast<int>(state.list.thumbs.size()) ||
            item.index >= static_cast<int>(state.list.files.size()) ||
            state.list.thumbs[static_cast<size_t>(item.index)] != nullptr ||
            std::strcmp(state.list.files[static_cast<size_t>(item.index)].path, item.path) != 0) {
            continue;
        }
        state.list.files[static_cast<size_t>(item.index)].thumb_error = work->error;
        state.list.files[static_cast<size_t>(item.index)].thumb_storage_error =
            work->error == ImageDecodeError::kNoMemory ? StorageError{} : work->storage_error;
        if (state.mode == UiMode::kList) {
            PaintCellThumb(item.index);
        }
    }
}

static WallpaperThumbsThumbOneMsg* MakeThumbResult(WallpaperThumbsThumbFillWork& work,
                                                   const WallpaperThumbsThumbWorkItem& item,
                                                   std::unique_ptr<RasterImage> image,
                                                   ImageDecodeError error = ImageDecodeError::kNone,
                                                   const StorageError& storage_error = {}) {
    auto* msg = new (std::nothrow) WallpaperThumbsThumbOneMsg{};
    if (!msg) {
        work.error = ImageDecodeError::kNoMemory;
        ESP_LOGE(TAG, "thumbnail completion allocation failed: index=%d", item.index);
        return nullptr;
    }
    msg->apply = ApplyThumbOne;
    msg->seq = work.seq;
    msg->epoch = work.epoch;
    msg->generation = work.generation;
    msg->index = item.index;
    std::snprintf(msg->path, sizeof(msg->path), "%s", item.path);
    msg->img = std::move(image);
    msg->error = error;
    msg->storage_error = storage_error;
    return msg;
}

static bool PostThumbResult(WallpaperThumbsThumbFillWork& work, const WallpaperThumbsThumbWorkItem& item,
                            std::unique_ptr<RasterImage> image, ImageDecodeError error,
                            const StorageError& storage_error) {
    auto* msg = MakeThumbResult(work, item, std::move(image), error, storage_error);
    if (!msg) {
        return false;
    }
    ScreenCompleteWork(msg);
    return true;
}

// The pictures that did not have to be decoded, all at once: the UI task takes one completion in a round.
struct WallpaperThumbsReadyMsg : ScreenUiCompletion {
    std::vector<std::unique_ptr<WallpaperThumbsThumbOneMsg>> pictures;
    uint32_t seq = 0;
    bool all = false;  // nothing is left to decode
};

static void ApplyThumbsReady(ScreenUiCompletion* completion) {
    std::unique_ptr<WallpaperThumbsReadyMsg> msg(static_cast<WallpaperThumbsReadyMsg*>(completion));
    if (msg->seq != s_thumb_seq.load()) {
        return;
    }
    for (auto& picture : msg->pictures) {
        ApplyThumbOne(picture.release());
    }
    if (msg->all && s_thumbs_hold != 0 && frame_hold::Active()) {
        frame_hold::SetWhole(true);
    }
    frame_hold::EndOwn(s_thumbs_hold);
    s_thumbs_hold = 0;
}

// Monoleaf: a picture of a megabyte or more takes a second or two to decode, and the thumbnails in memory are given up with
// every visit. The finished one is kept on the card like a Library cover and read back as it is shown.
static MlCoverTileKey ThumbTile(const WallpaperThumbsThumbFillWork& work, const WallpaperThumbsThumbWorkItem& item) {
    return {item.path, item.bytes, item.mtime, work.decode_w, work.decode_h, ThumbnailFit::Contain};
}

static bool ReadThumbTile(const WallpaperThumbsThumbFillWork& work, const WallpaperThumbsThumbWorkItem& item,
                          RasterImage& image) {
    SdAccessTransaction transaction;
    if (!transaction || !MlCoverTileLoad(ThumbTile(work, item), image)) {
        return false;
    }
    CacheListThumbnail(item.path, work.decode_w, work.decode_h, item.bytes, item.mtime, image);
    return true;
}

// From the picture itself and not from the cache in memory. That one takes nothing while another task holds the right to fill
// caches, and the directory reader holds it for as long as a page is decoded: it reads the next pages at the lowest priority.
static bool SaveThumbTile(const WallpaperThumbsThumbFillWork& work, const WallpaperThumbsThumbWorkItem& item,
                          const RasterImage& image) {
    SdAccessTransaction transaction;
    return transaction && !SdAccessIsQuiescing() && MlCoverTileSave(ThumbTile(work, item), image);
}

static RasterImage CopyForTile(const RasterImage& image) try {
    return image;
} catch (const std::bad_alloc&) {
    return {};
}

static void RunThumbWork(WallpaperThumbsThumbFillWork* work) {
    const int64_t started = esp_timer_get_time();
    int kept = 0, saved = 0, decoded = 0, stored = 0;
    struct CancelContext {
        WallpaperThumbsThumbFillWork* work;  // 缩略图批次
        WallpaperDecodeToken token;          // 页面解码生命周期
    };

    CancelContext cancel{work, {work->epoch, work->generation}};
    auto cancelled = [](void* p) {
        auto* ctx = static_cast<CancelContext*>(p);
        return s_thumb_seq.load() != ctx->work->seq || Wallpaper_DecodeCancelled(&ctx->token);
    };
    auto ready = std::make_unique<WallpaperThumbsReadyMsg>();
    ready->pictures.reserve(work->items.size());
    for (auto& item : work->items) {
        if (cancelled(&cancel)) {
            return;
        }
        auto image = std::make_unique<RasterImage>();
        const bool in_memory =
            GetListThumbnail(item.path, work->decode_w, work->decode_h, item.bytes, item.mtime, *image) &&
            !image->empty();
        if (in_memory || ReadThumbTile(*work, item, *image)) {
            ++(in_memory ? kept : saved);
            ready->pictures.emplace_back(MakeThumbResult(*work, item, std::move(image)));
            if (!ready->pictures.back()) {
                return;
            }
        } else {
            item.cost = 1;
        }
    }
    const int missing = static_cast<int>(work->items.size()) - kept - saved;
    ready->apply = ApplyThumbsReady;
    ready->seq = work->seq;
    ready->all = missing == 0;
    ScreenCompleteWork(ready.release());
    ESP_LOGI(TAG, "perf thumbs items=%d memory=%d saved=%d missing=%d ms=%d", static_cast<int>(work->items.size()), kept,
             saved, missing, static_cast<int>((esp_timer_get_time() - started) / 1000));
    if (missing == 0) {
        return;
    }
    for (auto& item : work->items) {
        if (cancelled(&cancel)) {
            return;
        }
        if (item.cost != 0) {
            item.cost = std::max<uint64_t>(1, Wallpaper_EstimateThumbCost(item.path, item.bytes, cancelled, &cancel));
        }
    }
    std::sort(work->items.begin(), work->items.end(),
              [](const WallpaperThumbsThumbWorkItem& a, const WallpaperThumbsThumbWorkItem& b) {
                  return a.cost != b.cost ? a.cost < b.cost : a.index < b.index;
              });
    for (const auto& item : work->items) {
        if (cancelled(&cancel)) {
            return;
        }
        if (item.cost == 0) {
            continue;
        }
        auto img = std::make_unique<RasterImage>();
        StorageError storage_error; // 文件访问错误
        ImageDecodeError error = ImageDecodeError::kNone;
        bool ok = false;
        if (MlPictureDecodedWhole(item.path)) {
            // Monoleaf: a PNG is unpacked whole even for its small picture. It is kept at the size of the panel as well,
            // for the single picture and the sleep screen.
            RasterImage whole;
            if (MlPictureLoad(item.path, whole, cancelled, &cancel, &error, &storage_error)) {
                if (whole.width <= work->decode_w && whole.height <= work->decode_h) {
                    *img = std::move(whole);
                } else if (!ScaleRasterToFit(whole, work->decode_w, work->decode_h, *img)) {
                    img->Reset();
                    error = ImageDecodeError::kNoMemory;
                }
            }
            ok = !img->empty();
        } else {
            ok = DecodeImageFileToL8(item.path, work->decode_w, work->decode_h, *img, cancelled, &cancel, &error,
                                     &storage_error) &&
                 !img->empty();
        }
        if (cancelled(&cancel)) {
            if (ok) {
                SaveThumbTile(*work, item, *img);  // the page was left just now; the work is done
            }
            return;
        }
        const RasterImage copy = ok ? CopyForTile(*img) : RasterImage{};
        if (!ok) {
            img->Reset();
        } else {
            CacheListThumbnail(item.path, work->decode_w, work->decode_h, item.bytes, item.mtime, *img);
        }
        if (storage_error && !work->storage_error) {
            work->storage_error = storage_error;
            LogStorageError(TAG, storage_error);
        }
        if (!PostThumbResult(*work, item, std::move(img), error, storage_error)) {
            return;
        }
        if (ok) {
            ++decoded;
            stored += !copy.empty() && SaveThumbTile(*work, item, copy);
        }
    }
    ESP_LOGI(TAG, "perf thumbs decoded=%d of=%d stored=%d ms=%d", decoded, missing, stored,
             static_cast<int>((esp_timer_get_time() - started) / 1000));
}

static void ThumbFillTask() {
    for (;;) {
        std::unique_ptr<WallpaperThumbsThumbFillWork> work(s_thumb_posted.exchange(nullptr, std::memory_order_acq_rel));
        if (work == nullptr) {
            Wallpaper_State().workers.thumb_busy.store(false, std::memory_order_release);
            if (s_thumb_posted.load(std::memory_order_acquire) != nullptr &&
                !Wallpaper_State().workers.thumb_busy.exchange(true, std::memory_order_acq_rel)) {
                continue;
            }
            return;
        }
        try {
            RunThumbWork(work.get());
        } catch (const std::bad_alloc&) {
            work->error = ImageDecodeError::kNoMemory;
            ESP_LOGE(TAG, "thumbnail batch failed: no memory");
        }
        ScreenCompleteWork(work.release());
    }
}

// Monoleaf: once the small pictures of a page are there, each picture of the page is decoded once at the size of the panel
// and kept on the card, one after the other, so that opening one, and the sleep screen, find it there. Another page,
// opening a picture, leaving the page or the card being put away stop it; what was kept stays.
struct PagePictures {
    uint32_t seq = 0;
    uint32_t epoch = 0;
    std::vector<std::string> paths;
};
static bool PagePicturesCancelled(void* context) {
    const auto& work = *static_cast<const PagePictures*>(context);
    auto& state = Wallpaper_State();
    return s_thumb_seq.load() != work.seq || SdAccessIsQuiescing() || !state.screen_alive.load() ||
           state.decode_paused.load() || work.epoch != state.epoch.load();
}
static void SchedulePagePictures() try {
    auto& state = Wallpaper_State();
    auto work = std::make_shared<PagePictures>();
    work->seq = s_thumb_seq.load();
    work->epoch = state.epoch.load();
    const int end = std::min(state.list.list_per_page, static_cast<int>(state.list.files.size()));
    for (int i = 0; i < end; ++i) {
        work->paths.emplace_back(state.list.files[static_cast<size_t>(i)].path);
    }
    if (work->paths.empty()) {
        return;
    }
    TaskExecutor::Schedule(
        [work] {
            const int64_t started = esp_timer_get_time();
            int kept = 0;
            for (const auto& path : work->paths) {
                if (PagePicturesCancelled(work.get())) {
                    break;
                }
                kept += MlPictureMakeCopy(path.c_str(), PagePicturesCancelled, work.get()) ? 1 : 0;
            }
            ESP_LOGI(TAG, "perf pictures kept=%d of=%u ms=%d", kept, static_cast<unsigned>(work->paths.size()),
                     static_cast<int>((esp_timer_get_time() - started) / 1000));
        },
        TaskDomain::Image);
} catch (const std::bad_alloc&) {
}

void CancelThumbFill() {
    s_thumb_seq.fetch_add(1, std::memory_order_acq_rel);
    auto* old = s_thumb_posted.exchange(nullptr, std::memory_order_acq_rel);
    delete old;
    frame_hold::EndOwn(s_thumbs_hold);
    s_thumbs_hold = 0;
}

void ScheduleThumbFill() try {
    if (Wallpaper_State().decode_paused.load() || Wallpaper_State().list.loading) {
        return;
    }
    if (!Wallpaper_State().screen_alive || Wallpaper_State().list.files.empty()) {
        CancelThumbFill();
        return;
    }
    if (Wallpaper_State().mode != UiMode::kList) {
        return;
    }
    Wallpaper_ClampListPage();
    const int start = 0;
    const int end =
        std::min(start + Wallpaper_State().list.list_per_page, static_cast<int>(Wallpaper_State().list.files.size()));
    auto work = std::make_unique<WallpaperThumbsThumbFillWork>();
    work->apply = ApplyThumbBatch;
    work->epoch = Wallpaper_State().epoch;
    work->generation = Wallpaper_State().decode_generation.load();
    work->decode_w = FrameInner(Wallpaper_State().list.grid_cell_w, kGridFrameBorder);
    work->decode_h = FrameInner(Wallpaper_State().list.grid_cover_h, kGridFrameBorder);
    work->items.reserve(static_cast<size_t>(end - start));
    for (int i = start; i < end; ++i) {
        if (i >= static_cast<int>(Wallpaper_State().list.thumbs.size())) {
            break;
        }
        if (Wallpaper_State().list.thumbs[static_cast<size_t>(i)] != nullptr) {
            continue;
        }
        WallpaperThumbsThumbWorkItem item;
        item.index = i;
        item.bytes = Wallpaper_State().list.files[static_cast<size_t>(i)].size_bytes;
        item.mtime = Wallpaper_State().list.files[i].mtime;
        std::snprintf(item.path, sizeof(item.path), "%s", Wallpaper_State().list.files[static_cast<size_t>(i)].path);
        work->items.push_back(item);
    }
    if (work->items.empty()) {
        CancelThumbFill();
        SchedulePagePictures();
        return;
    }
    work->seq = s_thumb_seq.fetch_add(1, std::memory_order_acq_rel) + 1;
    auto* old = s_thumb_posted.exchange(work.release(), std::memory_order_acq_rel);
    delete old;
    frame_hold::Begin(kThumbsHoldMs);
    s_thumbs_hold = frame_hold::until_us.load();
    if (Wallpaper_State().workers.thumb_busy.exchange(true, std::memory_order_acq_rel)) {
        SchedulePagePictures();  // after the batch that is running: the queue is served in turn
        return;
    }
    if (TaskExecutor::Schedule(ThumbFillTask, TaskDomain::Image)) {
        SchedulePagePictures();
    } else {
        auto* leftover = s_thumb_posted.exchange(nullptr, std::memory_order_acq_rel);
        if (leftover != nullptr) {
            leftover->error = ImageDecodeError::kFailed;
            leftover->storage_error = {StorageErrorCode::Rejected, StorageStage::Submit};
            ScreenCompleteWork(leftover);
        }
        Wallpaper_State().workers.thumb_busy.store(false, std::memory_order_release);
    }
} catch (const std::bad_alloc&) {
    CancelThumbFill();
    ESP_LOGE(TAG, "thumbnail scheduling allocation failed");
    auto& state = Wallpaper_State();
    for (size_t i = 0; i < state.list.files.size() && i < state.list.thumbs.size(); ++i) {
        if (state.list.thumbs[i] == nullptr) {
            state.list.files[i].thumb_error = ImageDecodeError::kNoMemory;
            state.list.files[i].thumb_storage_error = {};
            PaintCellThumb(static_cast<int>(i));
        }
    }
}
