"""Pictures of the wallpaper page: a finished thumbnail is kept on the card and read back, so only new or replaced pictures
are decoded; the ones that are ready arrive together and before the page is drawn, the others one by one after it; a page
that was left gets nothing. Compiles the real wallpaper_thumbs.cc with stand-ins. Host check only."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
listing = (ROOT / "ui/apps/wallpaper/wallpaper_list.cc").read_text()
meta = listing[listing.index("static void WallpaperDirectoryMetadata("):listing.index("static void WallpaperDirectoryTick(")]
assert "Decode" not in meta, "the page on the screen does not wait for pictures of the next one"
tick = listing[listing.index("static void WallpaperDirectoryTick("):listing.index("static void RequestWallpaperDirectory(bool refresh) {")]
assert tick.index("EndPageHold();") < tick.index("RebuildListPage();", tick.index("EndPageHold();"))
request = listing[listing.index("static void RequestWallpaperDirectory(bool refresh) {"):listing.index("static lv_obj_t* FindCell(")]
assert request.index("CancelThumbFill();") < request.index("frame_hold::Begin(kPageHoldMs);")
assert "EndPageHold();" in listing[listing.index("void CancelWallpaperDirectory() {"):][:600]

STUB = r'''#pragma once
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>
#define SD_FILE_PATH_CAPACITY 256
#define TAG "t"
#define ESP_LOGI(tag, ...) ((void)(tag), std::printf(__VA_ARGS__), std::puts(""))
#define ESP_LOGE(tag, ...) ((void)0)
inline int64_t now_us = 1000;
inline int64_t esp_timer_get_time() { return now_us; }
struct RasterImage { std::vector<uint8_t> pixels; int width = 0, height = 0;
    bool empty() const { return pixels.empty(); } void Reset() { pixels.clear(); } };
enum class StorageErrorCode { None, Rejected }; enum class StorageStage { None, Submit };
struct StorageError { StorageErrorCode code{}; StorageStage stage{}; explicit operator bool() const { return code != StorageErrorCode::None; } };
inline void LogStorageError(const char*, const StorageError&) {}
enum class ImageDecodeError { kNone, kNoMemory, kFailed };
enum class UiMode { kList, kPreview };
struct FileEntry { std::string p; const char* path = nullptr; int64_t mtime = 0; size_t size_bytes = 0; ImageDecodeError thumb_error{}; StorageError thumb_storage_error; };
struct WallpaperUiState {
    std::atomic<bool> screen_alive{true}, decode_paused{false}; std::atomic<uint32_t> epoch{1}, decode_generation{1}; UiMode mode = UiMode::kList;
    struct { bool loading = false; int list_per_page = 9, grid_cell_w = 104, grid_cover_h = 154; std::vector<FileEntry> files; std::vector<std::unique_ptr<RasterImage>> thumbs; } list;
    struct { std::atomic<bool> thumb_busy{false}; } workers;
};
inline WallpaperUiState& Wallpaper_State() { static WallpaperUiState s; return s; }
struct WallpaperDecodeToken { uint32_t epoch, generation; };
inline bool Wallpaper_DecodeCancelled(void* c) { auto* t = static_cast<WallpaperDecodeToken*>(c); auto& s = Wallpaper_State(); return !s.screen_alive || t->epoch != s.epoch || t->generation != s.decode_generation; }
inline void Wallpaper_ClampListPage() {}
constexpr int kGridFrameBorder = 2;
inline int FrameInner(int v, int b) { return v - 2 * b; }
inline std::vector<std::pair<int, bool>> painted;
inline void PaintCellThumb(int i, bool details = false) { painted.push_back({i, details}); }
void CancelThumbFill(); void ScheduleThumbFill();
enum class ThumbnailFit { Contain, Cover };
using Images = std::map<std::string, RasterImage>;
inline Images memory, card; inline int decodes = 0, tile_open = 0; inline bool card_ready = true, memory_takes = true; inline std::function<void()> on_decode;
inline std::string Id(const std::string& p, size_t b, int64_t m, int w, int h) { return p + "|" + std::to_string(b) + "|" + std::to_string(m) + "|" + std::to_string(w) + "x" + std::to_string(h); }
inline bool Get(Images& from, const std::string& id, RasterImage& out) { const auto it = from.find(id); if (it == from.end()) return false; out = it->second; return true; }
inline bool GetListThumbnail(const char* p, int w, int h, size_t b, int64_t m, RasterImage& out) { return Get(memory, Id(p, b, m, w, h), out); }
inline void CacheListThumbnail(const char* p, int w, int h, size_t b, int64_t m, const RasterImage& i) { if (memory_takes) memory[Id(p, b, m, w, h)] = i; }
struct SdAccessTransaction { SdAccessTransaction() { tile_open += card_ready; } ~SdAccessTransaction() { tile_open -= card_ready; } explicit operator bool() const { return card_ready; } };
inline bool SdAccessIsQuiescing() { return false; }
struct MlCoverTileKey { std::string path; uint64_t bytes; int64_t mtime; int width, height; ThumbnailFit fit; };
inline bool MlCoverTileLoad(const MlCoverTileKey& k, RasterImage& out) { if (tile_open != 1) std::abort(); return Get(card, Id(k.path, k.bytes, k.mtime, k.width, k.height), out); }
inline bool MlCoverTileSave(const MlCoverTileKey& k, const RasterImage& i) { if (tile_open != 1) std::abort(); card[Id(k.path, k.bytes, k.mtime, k.width, k.height)] = i; return true; }
inline uint64_t Wallpaper_EstimateThumbCost(const char*, size_t b, bool (*)(void*), void*) { return b; }
inline bool DecodeImageFileToL8(const char* path, int w, int h, RasterImage& out, bool (*)(void*), void*, ImageDecodeError* e, StorageError*) {
    if (tile_open) std::abort();  // the card is not kept from others for a second
    ++decodes; if (on_decode) on_decode();
    if (std::string(path) == "/bad") { *e = ImageDecodeError::kFailed; return false; }
    out.width = w; out.height = h; out.pixels.assign(size_t(w) * h, uint8_t(path[1])); return true; }
// 1.8.9: a small picture comes from the kept copy when there is one; each picture of the page is kept after the small ones.
inline int whole_loads = 0; inline std::string kept_copy; inline std::vector<std::string> made; inline std::function<void(bool (*)(void*), void*)> on_make;
struct MlPictureKey { std::string path; };
inline bool MlPictureKeyOf(const char* path, MlPictureKey& key) { key.path = path; return true; }
inline bool MlPictureCopyLoad(const MlPictureKey& key, RasterImage& out) {
    if (tile_open) std::abort();
    if (key.path != kept_copy) return false;
    const auto& path = key.path; ++whole_loads; out.width = 862; out.height = 1216; out.pixels.assign(size_t(862) * 1216, uint8_t(path[1])); return true; }
inline bool ScaleRasterToFit(const RasterImage& src, int w, int h, RasterImage& out) {
    out.width = w; out.height = h; out.pixels.assign(size_t(w) * h, src.pixels[0]); return true; }
inline bool MlPictureMakeCopy(const char* path, bool (*cancelled)(void*), void* context) {
    if (on_make) { on_make(cancelled, context); }
    if (cancelled && cancelled(context)) return false;
    made.push_back(path); return true; }
struct ScreenUiCompletion { ScreenUiCompletion* next = nullptr; void (*apply)(ScreenUiCompletion*) = nullptr; };
inline std::vector<ScreenUiCompletion*> done;
inline void ScreenCompleteWork(ScreenUiCompletion* c, bool = false) { done.push_back(c); }
enum class TaskDomain { Image };
struct TaskExecutor { static inline std::vector<std::function<void()>> tasks; static bool Schedule(std::function<void()> f, TaskDomain) { tasks.push_back(f); return true; } };
'''
TEST = r'''
#include "stub.h"
#include "ui/common/drawing/adapter/monoleaf_frame_hold.h"
#include <cassert>
static void Files(std::vector<std::string> names) {
    auto& l = Wallpaper_State().list; l.files.clear(); l.thumbs.clear();
    for (auto& n : names) { FileEntry f; f.p = n; f.mtime = 7; f.size_bytes = 1000 - l.files.size(); l.files.push_back(f); }
    for (auto& f : l.files) f.path = f.p.c_str();
    l.thumbs.resize(names.size()); painted.clear();
}
static void Worker() { auto t = std::move(TaskExecutor::tasks); TaskExecutor::tasks.clear(); for (auto& f : t) f(); }
static bool Step() { if (done.empty()) return false; auto* c = done.front(); done.erase(done.begin()); c->apply(c); return true; }
int main() {
    auto& s = Wallpaper_State();
    // First visit: the page is drawn without waiting for the decoder, the pictures follow as details.
    Files({"/a", "/b", "/bad"});
    ScheduleThumbFill(); assert(frame_hold::Active());
    Worker(); assert(decodes == 3 && card.size() == 2);
    assert(Step() && !frame_hold::Active() && painted.empty());
    while (Step()) {}
    assert(painted.size() == 3 && painted[0].second && s.list.thumbs[0] && s.list.thumbs[2]->empty());
    assert(s.list.files[2].thumb_error == ImageDecodeError::kFailed && !s.workers.thumb_busy);
    // The next visit, with nothing in memory: read from the card, all of them in one step and as part of the page.
    memory.clear(); Files({"/a", "/b"}); ScheduleThumbFill(); Worker();
    assert(decodes == 3 && frame_hold::Active() && Step() && painted.size() == 2 && !painted[0].second && !frame_hold::Active());
    assert(frame_hold::TakeWhole() && s.list.thumbs[1]->pixels[0] == 'b' && memory.size() == 2);
    while (Step()) {}
    // The cache in memory takes nothing while the directory reader prepares the next pages. The card has them all the same.
    memory_takes = false; memory.clear(); card.clear(); decodes = 0;
    Files({"/a", "/b"}); ScheduleThumbFill(); Worker(); while (Step()) {}
    assert(decodes == 2 && memory.empty() && card.size() == 2);
    Files({"/a", "/b"}); ScheduleThumbFill(); Worker(); assert(decodes == 2 && Step() && painted.size() == 2 && frame_hold::TakeWhole());
    while (Step()) {}
    memory_takes = true; decodes = 3;
    // One is new and one was replaced: those two are decoded, the third is there at once.
    memory.clear(); Files({"/c", "/a", "/b"}); s.list.files[2].size_bytes = 5; s.list.files[1].size_bytes = 1000;
    ScheduleThumbFill(); Worker();
    assert(decodes == 5 && Step() && painted.size() == 1 && painted[0].first == 1 && !frame_hold::TakeWhole());
    while (Step()) {}
    assert(painted.size() == 3);
    // Too slow for the first frame: it is drawn without them, and they are details again.
    memory.clear(); Files({"/a"}); ScheduleThumbFill(); Worker(); now_us += 600000; assert(!frame_hold::Active());
    Step(); assert(painted.size() == 1 && painted[0].second && !frame_hold::TakeWhole()); while (Step()) {}
    // The page was left: nothing is shown, its wait ends, that of the page after it stays.
    memory.clear(); Files({"/a"}); ScheduleThumbFill(); Worker(); CancelThumbFill(); assert(!frame_hold::Active());
    frame_hold::Begin(300); while (Step()) {}
    assert(painted.empty() && !s.list.thumbs[0] && frame_hold::Active()); frame_hold::End();
    // Left while a picture is decoded: the rest is not decoded and nothing is shown. This one was finished, so it is kept.
    memory.clear(); const auto kept = card.size(); decodes = 0; Files({"/x", "/y"}); on_decode = [&] { s.decode_generation.fetch_add(1); };
    ScheduleThumbFill(); Worker(); while (Step()) {}
    assert(decodes == 1 && card.size() == kept + 1 && painted.empty()); on_decode = nullptr;
    // No access to the card for the small file: decoded as before, not kept.
    card_ready = false; Files({"/a"}); ScheduleThumbFill(); Worker(); while (Step()) {}
    assert(s.list.thumbs[0] && card.size() == kept + 1);
    // 1.8.9: a picture with a kept copy is made small from that, another is decoded small; then every picture of the page is
    // kept for the single picture and the sleep screen. Another page, or a picture that is opened, ends that at once.
    card_ready = true; memory.clear(); card.clear(); decodes = 0; whole_loads = 0; made.clear(); kept_copy = "/p.png";
    Files({"/p.png", "/j.jpg"}); ScheduleThumbFill(); Worker(); while (Step()) {}
    assert(whole_loads == 1 && decodes == 1 && s.list.thumbs[0] && s.list.thumbs[0]->width == FrameInner(104, 2));
    assert(s.list.thumbs[0]->pixels[0] == 'p' && card.size() == 2);
    assert((made == std::vector<std::string>{"/p.png", "/j.jpg"}));
    made.clear(); Files({"/p.png", "/j.jpg"}); ScheduleThumbFill(); CancelThumbFill(); Worker(); while (Step()) {}
    assert(made.empty());  // the page was left before its turn
    int checks = 0;
    on_make = [&](bool (*cancelled)(void*), void* context) {
        assert(!cancelled(context));
        s.decode_paused = true; assert(cancelled(context)); s.decode_paused = false;  // asleep
        s.epoch.fetch_add(1); assert(cancelled(context)); s.epoch.fetch_sub(1);       // the page was closed
        ++checks; };
    made.clear(); Files({"/p.png"}); ScheduleThumbFill(); Worker(); while (Step()) {}
    assert(made.size() == 1 && checks == 1); on_make = nullptr;
    std::puts("PASS wallpaper thumbnails: decoded once, then read from the card and in the first frame");
}
'''
headers = ["esp_log.h", "esp_timer.h", "boards/common/storage/sd_access.h", "sysmgmt/tasks/task_executor.h",
           "business/reader/list_thumbnail_cache.h", "business/reader/monoleaf_cover_tile.h", "business/reader/reader.h",
           "business/reader/monoleaf_picture_copy.h",
           "ui/apps/wallpaper/wallpaper_list.h", "ui/apps/wallpaper/wallpaper_screen_priv.h",
           "ui/apps/wallpaper/thumbs/wallpaper_thumb_priority.h", "ui/common/runtime/lvgl/ui_dispatch.h"]
with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    (tmp / "stub.h").write_text(STUB)
    for name in headers:
        path = tmp / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text('#pragma once\n#include "stub.h"\n')
    (tmp / "test.cc").write_text(TEST)
    unit = tmp / "thumbs.cc"
    unit.write_text((ROOT / "ui/apps/wallpaper/thumbs/wallpaper_thumbs.cc").read_text())
    subprocess.run(["g++", "-std=c++17", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-I", tmp, "-I", ROOT,
                    unit, tmp / "test.cc", "-o", tmp / "run"], check=True)
    out = subprocess.run([tmp / "run"], check=True, capture_output=True, text=True).stdout.splitlines()
print(out[-1])
