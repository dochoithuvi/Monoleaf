"""Pictures of the wallpaper folder kept on the card at the size of the panel (monoleaf_picture_copy.cc), and how a picture
or a cover fills the sleep screen. Compiles the real file against stand-ins for the card, the decoder and the scaler, and
writes real files into a temporary folder. Host check only: says nothing about the time on a reader."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
SOURCE = (ROOT / "business/reader/monoleaf_picture_copy.cc").read_text()
HEADER = (ROOT / "business/reader/monoleaf_picture_copy.h").read_text()


def between(text, first, last):
    start = text.index(first)
    return text[start:text.index(last, start)]


# The places that use it.
standby = (ROOT / "ui/apps/standby/standby_wallpaper.cc").read_text()
load = between(standby, "bool UiDecodeSleepPicture(", "\n}\n")
assert load.index("DecodeImageFileOverlay") < load.index("MlPictureLoad"), "the overlay picture keeps its own way"
assert load.index("MlFitToScreen") < load.index("DecodeImageFileToL8(path, width, height, out)"), \
    "a failure of the copy or of the fill falls back to the decode of 1.8.7"
task = between(standby, "static void LoadTask(void* arg)", "\n}\n")
assert task.index("SdAccessPermit permit;") < task.index("UiDecodeSleepPicture("), \
    "the sleep screen reads the card while it is put away"
preview = (ROOT / "ui/apps/wallpaper/preview/wallpaper_preview.cc").read_text()
task = between(preview, "static void LoadPreviewTask(void* arg)", "\n}\n")
assert "MlPictureLoad(work->path, whole, Wallpaper_DecodeCancelled, &token" in task
assert "DecodeImageFileToL8" not in task
schedule = between(preview, "void ScheduleLoadPreview(int index)", "\n}\n")
assert schedule.index("s_wanted.store(") < schedule.index("TaskExecutor::Schedule"), "a neighbour gives way first"
applied = between(preview, "static void ApplyPreviewResult(", "\n}\n")
assert applied.rstrip().endswith("PrepareNeighbours(msg->index);"), "neighbours only after the picture is shown"
assert "CancelNeighbours();" in between(preview, "void ClosePreview() {", "\n}\n")
thumbs = (ROOT / "ui/apps/wallpaper/thumbs/wallpaper_thumbs.cc").read_text()
run = between(thumbs, "static void RunThumbWork(", "\nstatic void ThumbFillTask")
assert run.index("MlPictureCopyLoad(key, whole)") < run.index("DecodeImageFileToL8(item.path, work->decode_w, work->decode_h")
assert "MlPictureLoad(" not in run, "the small pictures of the page do not wait for the large copies"
fill = between(thumbs, "void ScheduleThumbFill() try {", "\n} catch")
assert fill.count("SchedulePagePictures();") == 3
active = (ROOT / "business/wallpaper/wallpaper_active.cc").read_text()
assert "MlPictureCopyRemove(std::string(SD_PATH_WALLPAPER) + \"/\" + filename);" in between(
    active, "void Wallpaper_ClearActiveIfMatches(", "\n}\n"), "a deleted picture takes its copy with it"
home = (ROOT / "ui/home/home_minimal.cc").read_text()
cover = between(home, "bool HomeMinimal_AttachSleepCover(", "\n}\n")
assert cover.index("MlFillsFrame(image->width,image->height,max_w,max_h)") < cover.index("MlFitToScreen(*image")
assert "if(!filled&&!AttachHeroImage(parent,image,max_w,max_h,true))return false;" in cover, "else whole, as in 1.8.7"
assert "max_w=kMlPictureCopyW;max_h=kMlPictureCopyH;" in between(home, "static void RequestHero(", "TaskExecutor::Schedule")
assert "kMlPictureCopyW = 862;" in HEADER and "kMlPictureCopyH = 1216;" in HEADER
assert 862 * 1216 <= 1024 * 1024, "within kMaxPngOutput of image_stream.cc"
stream = (ROOT / "infra/image/image_stream.cc").read_text()
assert "kMaxPngOutput = 1024 * 1024;" in stream

STUBS = {
    "esp_log.h": "#pragma once\n#include <cstdio>\n#define ESP_LOGI(t, ...) do { if (0) std::printf(__VA_ARGS__); } while (0)\n"
                 "#define ESP_LOGW(t, ...) do { if (0) std::printf(__VA_ARGS__); } while (0)\n",
    "esp_timer.h": "#pragma once\n#include <cstdint>\ninline int64_t esp_timer_get_time() { return 0; }\n",
    "boards/common/storage/sd_access.h": r'''#pragma once
inline bool g_quiescing = false, g_refuse = false; inline int g_transactions = 0;
inline bool SdAccessIsQuiescing() { return g_quiescing; }
struct SdAccessTransaction { bool ok; SdAccessTransaction() : ok(!g_refuse) { ++g_transactions; }
    explicit operator bool() const { return ok; } };
''',
    "infra/storage/sd_paths.h": "#pragma once\n#define SD_PATH_BOOK_CACHE CACHE_ROOT\n",
    "infra/storage/storage_error.h": "#pragma once\nstruct StorageError { int code = 0; explicit operator bool() const { return code; } };\n",
    "business/reader/reader_types.h": '#pragma once\n#include "infra/image/image_decode.h"\n',
    "business/reader/list_thumbnail_cache.h": "#pragma once\nenum class ThumbnailFit : unsigned char { Contain, Cover };\n",
    "business/reader/book_cover_sidecar.h": r'''#pragma once
#include "business/reader/list_thumbnail_cache.h"
#include "infra/image/image_decode.h"
inline int g_fills = 0;
// Fills the frame, cut evenly, as the real one does (pixel values are not what is tested here).
inline bool BookCoverFitImage(RasterImage& source, int w, int h, RasterImage& out, ThumbnailFit fit) {
    if (fit != ThumbnailFit::Cover || source.empty()) return false;
    ++g_fills; out.pixels.assign(size_t(w) * h, source.pixels[0]); out.width = w; out.height = h; return true;
}
''',
    "infra/image/image_decode.h": r'''#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
#include "infra/storage/storage_error.h"
#include <algorithm>
struct RasterImage {
    std::vector<uint8_t> pixels; uint16_t width = 0, height = 0;
    bool empty() const { return pixels.empty() || !width || !height; }
    void Reset() { pixels.clear(); width = height = 0; }
    void BindDsc() {}
};
using ImageDecodeCancelled = bool (*)(void*);
enum class ImageDecodeError : uint8_t { kNone, kInvalidData, kUnsupported, kNoMemory, kFileIo, kCancelled, kInvalidArgument, kFailed };
inline int g_decodes = 0, g_w = 811, g_h = 1216; inline int g_box_w = 0, g_box_h = 0;
inline bool DecodeImageFileToL8(const char*, int max_w, int max_h, RasterImage& out, ImageDecodeCancelled cancelled = nullptr,
                                void* context = nullptr, ImageDecodeError* error = nullptr, StorageError* = nullptr) {
    ++g_decodes; g_box_w = max_w; g_box_h = max_h;
    if (cancelled && cancelled(context)) { if (error) *error = ImageDecodeError::kCancelled; return false; }
    out.width = g_w; out.height = g_h; out.pixels.resize(size_t(g_w) * g_h);
    for (size_t i = 0; i < out.pixels.size(); ++i) out.pixels[i] = uint8_t(i * 7 + g_decodes);
    return true;
}
inline int g_scales = 0;
inline bool ScaleRasterToFit(const RasterImage& src, int max_w, int max_h, RasterImage& out) {
    ++g_scales; double s = std::min(double(max_w) / src.width, double(max_h) / src.height);
    if (s > 1) s = 1;
    out.width = uint16_t(src.width * s); out.height = uint16_t(src.height * s);
    out.pixels.assign(size_t(out.width) * out.height, 1); return true;
}
#include <algorithm>
''',
}

TEST = r'''
#include "business/reader/monoleaf_picture_copy.h"
#include "boards/common/storage/sd_access.h"
#include "business/reader/book_cover_sidecar.h"
#include <cassert>
#include <cstdio>
#include <string>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
static std::string g_pictures;
static int Count(const char* dir) {
    int n = 0; DIR* d = opendir(dir); if (!d) return 0;
    while (auto* e = readdir(d)) n += std::string(e->d_name).find(".MLP") != std::string::npos;
    closedir(d); return n;
}
static std::string Picture(const std::string& name, const std::string& bytes) {
    const auto path = g_pictures + "/" + name; FILE* f = fopen(path.c_str(), "wb"); fwrite(bytes.data(), 1, bytes.size(), f);
    fclose(f); return path;
}
static bool g_cancel = false;
static bool Cancel(void*) { return g_cancel; }
int main() {
    g_pictures = std::string(CACHE_ROOT) + "/../wallpaper"; mkdir(g_pictures.c_str(), 0775);
    const std::string folder = std::string(CACHE_ROOT) + "/pictures";
    // What fills the panel of 684 x 1216 and what stays whole.
    assert(MlFillsFrame(684, 1216, 684, 1216) && MlFillsFrame(811, 1216, 684, 1216));   // 9:16, 2:3 (7.8 %)
    assert(MlFillsFrame(760, 1216, 684, 1216) && MlFillsFrame(912, 1216, 684, 1216));   // 5:8, 3:4 (12.5 %)
    assert(!MlFillsFrame(862, 862, 684, 1216) && !MlFillsFrame(1216, 912, 684, 1216));  // square, landscape
    assert(!MlFillsFrame(300, 1216, 684, 1216));                                        // much too narrow
    assert(!MlFillsFrame(0, 10, 684, 1216));

    // First look decodes at the size of the copy and keeps it; the second reads it.
    const auto a = Picture("a.png", std::string(2000, 'a'));
    RasterImage first, second; bool copy = true;
    assert(MlPictureLoad(a.c_str(), first, nullptr, nullptr, nullptr, nullptr, &copy) && !copy && g_decodes == 1);
    assert(g_box_w == 862 && g_box_h == 1216);
    assert(MlPictureLoad(a.c_str(), second, nullptr, nullptr, nullptr, nullptr, &copy) && copy && g_decodes == 1);
    assert(second.width == first.width && second.height == first.height && second.pixels == first.pixels);
    assert(Count(folder.c_str()) == 1);
    MlPictureKey key; assert(MlPictureKeyOf(a.c_str(), key) && MlPictureCopyExists(key));
    assert(MlPictureMakeCopy(a.c_str()) && g_decodes == 1);

    // A replaced picture (other length) is not taken from the old copy.
    Picture("a.png", std::string(2100, 'b'));
    assert(MlPictureLoad(a.c_str(), second, nullptr, nullptr, nullptr, nullptr, &copy) && !copy && g_decodes == 2);
    assert(MlPictureLoad(a.c_str(), second, nullptr, nullptr, nullptr, nullptr, &copy) && copy && g_decodes == 2);

    // A copy cut short or damaged is decoded again.
    char file[512]; DIR* d = opendir(folder.c_str()); std::string name;
    while (auto* e = readdir(d)) if (std::string(e->d_name).find(".MLP") != std::string::npos) name = e->d_name;
    closedir(d); std::snprintf(file, sizeof(file), "%s/%s", folder.c_str(), name.c_str());
    struct stat st{}; stat(file, &st); assert(truncate(file, st.st_size - 10) == 0);
    assert(MlPictureLoad(a.c_str(), second, nullptr, nullptr, nullptr, nullptr, &copy) && !copy && g_decodes == 3);
    { FILE* f = fopen(file, "r+b"); fseek(f, 1000, SEEK_SET); int c = fgetc(f); fseek(f, 1000, SEEK_SET); fputc(c ^ 0x55, f); fclose(f); }
    assert(MlPictureLoad(a.c_str(), second, nullptr, nullptr, nullptr, nullptr, &copy) && !copy && g_decodes == 4);
    assert(MlPictureLoad(a.c_str(), second, nullptr, nullptr, nullptr, nullptr, &copy) && copy && g_decodes == 4);

    // Cancelled: nothing is kept. A card being put away keeps nothing either, and the picture still comes.
    const auto b = Picture("b.png", std::string(3000, 'c'));
    g_cancel = true; ImageDecodeError error = ImageDecodeError::kNone;
    assert(!MlPictureLoad(b.c_str(), second, Cancel, nullptr, &error) && error == ImageDecodeError::kCancelled);
    g_cancel = false; assert(MlPictureKeyOf(b.c_str(), key) && !MlPictureCopyExists(key));
    g_quiescing = true;
    assert(MlPictureLoad(b.c_str(), second, nullptr, nullptr, nullptr, nullptr, &copy) && !copy && !second.empty());
    assert(!MlPictureCopyExists(key));
    g_quiescing = false;
    // A full card (no folder can be written): the picture still comes, without a copy.
    chmod(folder.c_str(), 0555);
    if (access(folder.c_str(), W_OK) != 0) {  // not as root
        assert(MlPictureLoad(b.c_str(), second, nullptr, nullptr, nullptr, nullptr, &copy) && !copy && !second.empty());
        assert(!MlPictureCopyExists(key));
    }
    chmod(folder.c_str(), 0775);
    // The sleep screen's task reads while the card is put away (it holds a permit); a refused card gives no copy.
    assert(MlPictureLoad(b.c_str(), second) && MlPictureCopyExists(key));
    g_quiescing = true; int decodes = g_decodes;
    assert(MlPictureLoad(b.c_str(), second, nullptr, nullptr, nullptr, nullptr, &copy) && copy && g_decodes == decodes);
    g_quiescing = false; g_refuse = true;
    assert(!MlPictureCopyLoad(key, second));
    g_refuse = false;

    // Deleted pictures take their copy with them; never more than kMlPictureCopyMax copies.
    MlPictureCopyRemove(b); assert(!MlPictureCopyExists(key));
    for (int i = 0; i < kMlPictureCopyMax + 8; ++i) {
        const auto p = Picture("p" + std::to_string(i) + ".png", std::string(100 + i, 'x'));
        assert(MlPictureMakeCopy(p.c_str()));
    }
    assert(Count(folder.c_str()) <= kMlPictureCopyMax);

    // The sleep screen: a 2:3 picture fills it, a square one stays whole, one of the panel's own size is copied.
    RasterImage source, out;
    source.width = 811; source.height = 1216; source.pixels.assign(811 * 1216, 9);
    assert(MlFitToScreen(source, 684, 1216, out) && out.width == 684 && out.height == 1216 && g_fills == 1);
    assert(source.pixels.size() == 811u * 1216 && source.width == 811);  // the source is untouched
    source.width = 862; source.height = 862; source.pixels.assign(862 * 862, 9);
    assert(MlFitToScreen(source, 684, 1216, out) && out.width == 684 && out.height == 684 && g_fills == 1);
    source.width = 600; source.height = 600; source.pixels.assign(600 * 600, 9);
    const int scales = g_scales;
    assert(MlFitToScreen(source, 684, 1216, out) && out.width == 600 && g_scales == scales);  // not enlarged
    source.width = 684; source.height = 1216; source.pixels.assign(684 * 1216, 5);
    assert(MlFitToScreen(source, 684, 1216, out) && out.pixels == source.pixels && g_fills == 1);
    std::puts("PASS picture copies: kept, used, refused when stale, cut short, damaged, cancelled; limited; fill rules");
}
'''

with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    for name, text in STUBS.items():
        path = tmp / "inc" / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
    (tmp / "inc/business/reader/monoleaf_picture_copy.h").write_text(HEADER)
    (tmp / "copy.cc").write_text(SOURCE)
    (tmp / "test.cc").write_text(TEST)
    cache = tmp / "card/cache"
    cache.mkdir(parents=True)
    exe = tmp / "test"
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-Wno-ignored-attributes", f"-I{tmp/'inc'}",
                    f'-DCACHE_ROOT="{cache}"', str(tmp / "copy.cc"), str(tmp / "test.cc"), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
