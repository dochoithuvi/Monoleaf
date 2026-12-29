/**
 * @file monoleaf_picture_copy.cc
 * @brief Monoleaf: pictures decoded once and kept on the card (see monoleaf_picture_copy.h).
 */
#include "business/reader/monoleaf_picture_copy.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <vector>
#include <dirent.h>
#include <fcntl.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <esp_log.h>
#include <esp_timer.h>
#include "boards/common/storage/sd_access.h"
#include "business/reader/book_cover_sidecar.h"
#include "business/reader/list_thumbnail_cache.h"
#include "infra/storage/sd_paths.h"

namespace {

constexpr const char* kTag = "MlPicture";
constexpr const char* kFolder = SD_PATH_BOOK_CACHE "/pictures";
constexpr uint32_t kMagic = 0x31504C4D;  // "MLP1"

// After the pixels, as in a Library tile: a copy cut short has no trailer and is not used.
struct Trailer {
    uint32_t magic;
    uint32_t sum;
    uint64_t path_hash, bytes;
    int64_t mtime;
    uint16_t box_w, box_h, width, height;
    uint32_t reserved[2];
};
static_assert(sizeof(Trailer) == 48);

uint64_t PathHash(const std::string& path) {
    uint64_t hash = 14695981039346656037ull;
    for (const unsigned char c : path) hash = (hash ^ c) * 1099511628211ull;
    return hash;
}

struct Place {
    char file[sizeof(SD_PATH_BOOK_CACHE) + 40];
    explicit Place(uint64_t hash) {
        std::snprintf(file, sizeof(file), "%s/%08lX%08lX.MLP", kFolder, static_cast<unsigned long>(hash >> 32),
                      static_cast<unsigned long>(hash & 0xffffffffu));
    }
};

uint32_t Sum(const uint8_t* pixels, size_t size) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < size; ++i) {
        a += pixels[i];
        b += a;
    }
    return b ^ (a << 16);
}

struct File {
    int fd;
    explicit File(const char* path) : fd(open(path, O_RDONLY)) {}
    ~File() {
        if (fd >= 0) close(fd);
    }
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    bool Read(void* to, size_t bytes) const {
        auto* at = static_cast<uint8_t*>(to);
        while (bytes > 0) {
            const auto got = read(fd, at, bytes);
            if (got <= 0) return false;
            at += got;
            bytes -= static_cast<size_t>(got);
        }
        return true;
    }
};

bool Matches(const Trailer& t, const MlPictureKey& key, uint64_t hash, size_t pixels) {
    return t.magic == kMagic && t.path_hash == hash && t.bytes == key.bytes && t.mtime == key.mtime &&
           t.box_w == kMlPictureCopyW && t.box_h == kMlPictureCopyH && t.width > 0 && t.height > 0 &&
           t.width <= kMlPictureCopyW && t.height <= kMlPictureCopyH && size_t(t.width) * t.height == pixels;
}

size_t PixelBytes(const File& file) {
    struct stat info{};
    if (file.fd < 0 || fstat(file.fd, &info) != 0 || info.st_size <= static_cast<off_t>(sizeof(Trailer))) return 0;
    const size_t pixels = static_cast<size_t>(info.st_size) - sizeof(Trailer);
    return pixels <= size_t(kMlPictureCopyW) * kMlPictureCopyH ? pixels : 0;
}

// The oldest copies go, so that the folder never holds more than kMlPictureCopyMax. Never the one just written: the card
// keeps the time of a file to two seconds, so several can look as old as it.
void Prune(const char* kept) try {
    std::unique_ptr<DIR, decltype(&closedir)> dir(opendir(kFolder), &closedir);
    if (!dir) return;
    struct Entry {
        std::string path;
        time_t mtime;
    };
    std::vector<Entry> entries;
    for (unsigned names = 0; names < 512; ++names) {
        const auto* entry = readdir(dir.get());
        if (!entry) break;
        const size_t length = std::strlen(entry->d_name);
        if (length < 4 || strcasecmp(entry->d_name + length - 4, ".MLP") != 0) continue;
        std::string path = std::string(kFolder) + "/" + entry->d_name;
        struct stat info{};
        if (strcasecmp(path.c_str(), kept) == 0) continue;
        if (stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode)) entries.push_back({std::move(path), info.st_mtime});
    }
    dir.reset();
    if (entries.size() < static_cast<size_t>(kMlPictureCopyMax)) return;
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.mtime < b.mtime; });
    for (size_t i = 0; i + kMlPictureCopyMax <= entries.size(); ++i) unlink(entries[i].path.c_str());
} catch (const std::bad_alloc&) {
}

bool EndsWith(const char* text, const char* end) {
    const size_t a = std::strlen(text), b = std::strlen(end);
    return a >= b && strcasecmp(text + a - b, end) == 0;
}

}  // namespace

bool MlPictureKeyOf(const char* path, MlPictureKey& key) try {
    struct stat info{};
    if (!path || stat(path, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size <= 0) return false;
    key.path = path;
    key.bytes = static_cast<uint64_t>(info.st_size);
    key.mtime = static_cast<int64_t>(info.st_mtime);
    return true;
} catch (const std::bad_alloc&) {
    return false;
}

bool MlPictureCopyLoad(const MlPictureKey& key, RasterImage& out) try {
    out.Reset();
    // While the card is put away for sleep only a task with an SdAccessPermit gets in: the sleep screen's own.
    SdAccessTransaction transaction;
    if (!transaction) return false;
    const uint64_t hash = PathHash(key.path);
    const File file(Place(hash).file);
    const size_t pixels = PixelBytes(file);
    if (!pixels) return false;
    out.pixels.resize(pixels);
    Trailer trailer{};
    if (!file.Read(out.pixels.data(), pixels) || !file.Read(&trailer, sizeof(trailer)) ||
        !Matches(trailer, key, hash, pixels) || trailer.sum != Sum(out.pixels.data(), pixels)) {
        out.Reset();
        return false;
    }
    out.width = trailer.width;
    out.height = trailer.height;
    out.BindDsc();
    return true;
} catch (const std::bad_alloc&) {
    out.Reset();
    return false;
}

bool MlPictureCopyExists(const MlPictureKey& key) {
    SdAccessTransaction transaction;
    if (!transaction) return false;
    const uint64_t hash = PathHash(key.path);
    const File file(Place(hash).file);
    const size_t pixels = PixelBytes(file);
    Trailer trailer{};
    return pixels && lseek(file.fd, static_cast<off_t>(pixels), SEEK_SET) == static_cast<off_t>(pixels) &&
           file.Read(&trailer, sizeof(trailer)) && Matches(trailer, key, hash, pixels);
}

bool MlPictureCopySave(const MlPictureKey& key, const RasterImage& image) {
    if (image.empty() || image.width > kMlPictureCopyW || image.height > kMlPictureCopyH ||
        image.pixels.size() != size_t(image.width) * image.height) {
        return false;
    }
    SdAccessTransaction transaction;
    if (!transaction || SdAccessIsQuiescing()) return false;
    const uint64_t hash = PathHash(key.path);
    const Place place(hash);
    FILE* file = std::fopen(place.file, "wb");
    if (!file) {
        mkdir(SD_PATH_BOOK_CACHE, 0775);
        mkdir(kFolder, 0775);
        file = std::fopen(place.file, "wb");
    }
    if (!file) {
        ESP_LOGW(kTag, "operation=save stage=open errno=%d", errno);
        return false;
    }
    Trailer trailer{};
    trailer.magic = kMagic;
    trailer.sum = Sum(image.pixels.data(), image.pixels.size());
    trailer.path_hash = hash;
    trailer.bytes = key.bytes;
    trailer.mtime = key.mtime;
    trailer.box_w = kMlPictureCopyW;
    trailer.box_h = kMlPictureCopyH;
    trailer.width = image.width;
    trailer.height = image.height;
    bool ok = std::fwrite(image.pixels.data(), 1, image.pixels.size(), file) == image.pixels.size() &&
              std::fwrite(&trailer, 1, sizeof(trailer), file) == sizeof(trailer);
    ok = std::fclose(file) == 0 && ok;
    if (!ok) {
        // A full card, for example: no copy, and the original is decoded as before.
        ESP_LOGW(kTag, "operation=save stage=write errno=%d", errno);
        unlink(place.file);
        return false;
    }
    Prune(place.file);
    return true;
}

void MlPictureCopyRemove(const std::string& path) {
    SdAccessTransaction transaction;
    if (transaction) unlink(Place(PathHash(path)).file);
}

bool MlPictureLoad(const char* path, RasterImage& out, ImageDecodeCancelled cancelled, void* context,
                   ImageDecodeError* error, StorageError* storage_error, bool* from_copy) {
    if (from_copy) *from_copy = false;
    if (error) *error = ImageDecodeError::kNone;
    const int64_t started = esp_timer_get_time();
    MlPictureKey key;
    const bool known = MlPictureKeyOf(path, key);
    if (known && MlPictureCopyLoad(key, out)) {
        if (from_copy) *from_copy = true;
        ESP_LOGI(kTag, "perf picture copy=1 %ux%u ms=%d", static_cast<unsigned>(out.width), static_cast<unsigned>(out.height),
                 static_cast<int>((esp_timer_get_time() - started) / 1000));
        return true;
    }
    if (!DecodeImageFileToL8(path, kMlPictureCopyW, kMlPictureCopyH, out, cancelled, context, error, storage_error) ||
        out.empty()) {
        out.Reset();
        return false;
    }
    const int decoded_ms = static_cast<int>((esp_timer_get_time() - started) / 1000);
    // The file is looked at again: a picture that was replaced while it was decoded gets no copy under the old key.
    MlPictureKey after;
    const bool kept = known && !(cancelled && cancelled(context)) && MlPictureKeyOf(path, after) &&
                      after.bytes == key.bytes && after.mtime == key.mtime && MlPictureCopySave(key, out);
    ESP_LOGI(kTag, "perf picture copy=0 %ux%u decode=%d kept=%d ms=%d", static_cast<unsigned>(out.width),
             static_cast<unsigned>(out.height), decoded_ms, kept ? 1 : 0,
             static_cast<int>((esp_timer_get_time() - started) / 1000));
    return true;
}

bool MlPictureMakeCopy(const char* path, ImageDecodeCancelled cancelled, void* context) try {
    MlPictureKey key;
    if (!MlPictureKeyOf(path, key)) return false;
    if (MlPictureCopyExists(key)) return true;
    RasterImage image;
    bool from_copy = false;
    return MlPictureLoad(path, image, cancelled, context, nullptr, nullptr, &from_copy) &&
           (from_copy || MlPictureCopyExists(key));
} catch (const std::bad_alloc&) {
    return false;
}

bool MlPictureDecodedWhole(const char* path) { return path && EndsWith(path, ".png"); }

bool MlFillsFrame(int w, int h, int max_w, int max_h) {
    if (w <= 0 || h <= 0 || max_w <= 0 || max_h <= 0) return false;
    // Scaled to fill, the side that is too long loses (long - frame) / 2 at each end.
    const int64_t wide = int64_t(w) * max_h, tall = int64_t(h) * max_w;
    if (wide == tall) return true;
    // Too wide: shown width is w * max_h / h; cut a side = (shown - max_w) / 2 / shown = (wide - tall) / (2 * wide).
    return wide > tall ? (wide - tall) * 1000 <= int64_t(kMlFillMaxCutPermille) * 2 * wide
                       : (tall - wide) * 1000 <= int64_t(kMlFillMaxCutPermille) * 2 * tall;
}

bool MlFitToScreen(const RasterImage& source, int max_w, int max_h, RasterImage& out) try {
    out.Reset();
    if (source.empty() || max_w <= 0 || max_h <= 0) return false;
    if (source.width == max_w && source.height == max_h) {
        out = source;
        return !out.empty();
    }
    if (MlFillsFrame(source.width, source.height, max_w, max_h)) {
        // BookCoverFitImage only takes the pixels of its source when they already have the size of the frame, which was
        // dealt with above; it reads them otherwise.
        return BookCoverFitImage(const_cast<RasterImage&>(source), max_w, max_h, out, ThumbnailFit::Cover) && !out.empty();
    }
    if (source.width <= max_w && source.height <= max_h) {
        out = source;
        return !out.empty();
    }
    return ScaleRasterToFit(source, max_w, max_h, out) && !out.empty();
} catch (const std::bad_alloc&) {
    out.Reset();
    return false;
}
