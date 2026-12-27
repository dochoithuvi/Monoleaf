/**
 * @file monoleaf_cover_tile.cc
 * @brief Monoleaf: Library covers at the size of their tile (see monoleaf_cover_tile.h).
 */
#include "business/reader/monoleaf_cover_tile.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <new>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <esp_log.h>
#include "business/reader/book_cover_sidecar.h"
#include "infra/storage/sd_paths.h"

namespace {

constexpr const char* kTag = "MlCoverTile";
constexpr const char* kFolder = SD_PATH_BOOK_CACHE "/tiles";
constexpr uint32_t kMagic = 0x31544C4D;  // "MLT1"

// After the pixels, so that these start with a sector of the card and go straight to the picture.
struct Trailer {
    uint32_t magic;
    uint32_t sum;
    uint64_t path_hash, bytes;
    int64_t mtime;
    uint16_t box_w, box_h, width, height;
    uint32_t fit, reserved;
};
static_assert(sizeof(Trailer) == 48);

uint64_t PathHash(const std::string& path) {
    uint64_t hash = 14695981039346656037ull;
    for (const unsigned char c : path) hash = (hash ^ c) * 1099511628211ull;
    return hash;
}

// Short names in sixteen folders: a file is found among a few and not among all books.
struct Place {
    char folder[sizeof(SD_PATH_BOOK_CACHE) + 16];
    char file[sizeof(SD_PATH_BOOK_CACHE) + 48];
    explicit Place(uint64_t hash) {
        std::snprintf(folder, sizeof(folder), "%s/%X", kFolder, static_cast<unsigned>(hash & 15));
        std::snprintf(file, sizeof(file), "%s/%08lX.MLT", folder, static_cast<unsigned long>(hash >> 32));
    }
};

uint32_t Sum(const std::vector<uint8_t>& pixels) {
    uint32_t a = 1, b = 0;
    for (const uint8_t p : pixels) {
        a += p;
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

bool Matches(const Trailer& t, const MlCoverTileKey& key, uint64_t hash, size_t pixels) {
    return t.magic == kMagic && t.path_hash == hash && t.bytes == key.bytes && t.mtime == key.mtime &&
           t.box_w == key.width && t.box_h == key.height && t.fit == static_cast<uint32_t>(key.fit) && t.width > 0 &&
           t.height > 0 && BookCoverLooksReal(t.width, t.height) && t.width <= key.width && t.height <= key.height && size_t(t.width) * t.height == pixels;
}

// The size of the picture in an open file; 0 when it cannot be one for this key.
size_t PixelBytes(const File& file, const MlCoverTileKey& key) {
    struct stat info{};
    if (file.fd < 0 || fstat(file.fd, &info) != 0 || info.st_size <= static_cast<off_t>(sizeof(Trailer))) return 0;
    const size_t pixels = static_cast<size_t>(info.st_size) - sizeof(Trailer);
    return key.width > 0 && key.height > 0 && pixels <= size_t(key.width) * key.height ? pixels : 0;
}

}  // namespace

bool MlCoverTileLoad(const MlCoverTileKey& key, RasterImage& out) try {
    out.Reset();
    const uint64_t hash = PathHash(key.path);
    const File file(Place(hash).file);
    const size_t pixels = PixelBytes(file, key);
    if (!pixels) return false;
    out.pixels.resize(pixels);
    Trailer trailer{};
    if (!file.Read(out.pixels.data(), pixels) || !file.Read(&trailer, sizeof(trailer)) ||
        !Matches(trailer, key, hash, pixels) || trailer.sum != Sum(out.pixels)) {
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

bool MlCoverTileExists(const MlCoverTileKey& key) {
    const uint64_t hash = PathHash(key.path);
    const File file(Place(hash).file);
    const size_t pixels = PixelBytes(file, key);
    Trailer trailer{};
    return pixels && lseek(file.fd, static_cast<off_t>(pixels), SEEK_SET) == static_cast<off_t>(pixels) &&
           file.Read(&trailer, sizeof(trailer)) && Matches(trailer, key, hash, pixels);
}

bool MlCoverTileSave(const MlCoverTileKey& key, const RasterImage& image) {
    if (image.empty() || image.width > key.width || image.height > key.height ||
        image.pixels.size() != size_t(image.width) * image.height) {
        return false;
    }
    const uint64_t hash = PathHash(key.path);
    const Place place(hash);
    FILE* file = std::fopen(place.file, "wb");
    if (!file) {
        mkdir(kFolder, 0775);
        mkdir(place.folder, 0775);
        file = std::fopen(place.file, "wb");
    }
    if (!file) {
        ESP_LOGW(kTag, "operation=save stage=open errno=%d", errno);
        return false;
    }
    Trailer trailer{};
    trailer.magic = kMagic;
    trailer.sum = Sum(image.pixels);
    trailer.path_hash = hash;
    trailer.bytes = key.bytes;
    trailer.mtime = key.mtime;
    trailer.box_w = static_cast<uint16_t>(key.width);
    trailer.box_h = static_cast<uint16_t>(key.height);
    trailer.width = image.width;
    trailer.height = image.height;
    trailer.fit = static_cast<uint32_t>(key.fit);
    // No temporary copy: a file cut short has no trailer and is made again.
    bool ok = std::fwrite(image.pixels.data(), 1, image.pixels.size(), file) == image.pixels.size() &&
              std::fwrite(&trailer, 1, sizeof(trailer), file) == sizeof(trailer);
    ok = std::fclose(file) == 0 && ok;
    if (!ok) {
        ESP_LOGW(kTag, "operation=save stage=write errno=%d", errno);
        unlink(place.file);
    }
    return ok;
}

void MlCoverTileRemove(const std::string& path) { unlink(Place(PathHash(path)).file); }
