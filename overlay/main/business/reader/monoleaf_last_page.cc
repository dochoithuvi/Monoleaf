/**
 * @file monoleaf_last_page.cc
 * @brief Monoleaf: the last page of a book as a picture (see monoleaf_last_page.h).
 */
#include "business/reader/monoleaf_last_page.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>
#include <utility>
#include <vector>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <esp_log.h>
#include <esp_timer.h>
#include "boards/common/storage/sd_access.h"
#include "business/reader/book_library.h"
#include "business/reader/book_session.h"
#include "business/reader/monoleaf_page_pack.h"
#include "infra/diagnostics/firmware_memory.h"
#include "infra/storage/sd_paths.h"

namespace {

using Bytes = std::vector<uint8_t>;

constexpr const char* kTag = "MlLastPage";
constexpr const char* kFolder = SD_PATH_BOOK_CACHE "/pages";
constexpr unsigned kSlots = 128;             // files; a second book with the same number takes the place of the first
constexpr size_t kMaxPacked = 512 * 1024;    // a page of small letters takes about a quarter of this
constexpr size_t kMaxText = 1000, kMaxSide = 1600;
constexpr uint32_t kMagic = 0x31504C4D;      // "MLP1"

// The end of a file. Before it come the packed pixels, which then start with a sector of the card, and the three texts.
struct Trailer {
    uint32_t magic, sum;
    uint64_t path_hash, size, look;
    int64_t mtime;
    uint32_t chapter, block, offset, packed;
    uint16_t width, height, title, percent, pages, reserved;
    uint32_t reserved_end;
};
static_assert(sizeof(Trailer) == 72);

// A page in memory, as it is on the card.
struct Packed {
    std::string path;
    std::shared_ptr<const Bytes> file;
    uint64_t look = 0;
    uint32_t revision = 0;  // of the library: a changed card may have another book under this path
    bool saved = false;
};

std::mutex s_mutex;                 // held for moments only, never while the card is asked
std::unique_ptr<LastPage> s_fresh;  // of the book that was just closed, not packed yet
Packed s_packed;
uint64_t s_on_card[2] = {};         // path and sum of the file that was written or read last: it is not written again

uint64_t PathHash(const std::string& path) {
    uint64_t hash = 14695981039346656037ull;
    for (const unsigned char c : path) hash = (hash ^ c) * 1099511628211ull;
    return hash;
}

struct FileName {
    char text[sizeof(SD_PATH_BOOK_CACHE) + 24];
    explicit FileName(uint64_t path_hash) {
        std::snprintf(text, sizeof(text), "%s/%02X.MLP", kFolder, static_cast<unsigned>((path_hash >> 32) % kSlots));
    }
};

Trailer End(const Bytes& file) {
    Trailer end;
    std::memcpy(&end, file.data() + file.size() - sizeof(end), sizeof(end));
    return end;
}

// Of everything in the file but the sum itself.
uint32_t Sum(const Bytes& file, Trailer end) {
    end.sum = 0;
    uint32_t hash = 2166136261u;
    const auto add = [&hash](const uint8_t* data, size_t size) {
        for (uint32_t word; size >= sizeof(word); data += sizeof(word), size -= sizeof(word)) {
            std::memcpy(&word, data, sizeof(word));
            hash = (hash ^ word) * 16777619u;
            hash ^= hash >> 15;
        }
        for (; size > 0; --size) {
            hash = (hash ^ *data++) * 16777619u;
        }
    };
    add(file.data(), file.size() - sizeof(end));
    add(reinterpret_cast<const uint8_t*>(&end), sizeof(end));
    return hash;
}

bool Pack(const LastPage& page, Bytes& file) {
    const auto& picture = page.picture;
    const size_t pixels = size_t(picture.width) * picture.height;
    if (picture.empty() || picture.pixels.size() != pixels || picture.width > kMaxSide || picture.height > kMaxSide ||
        page.title.size() > kMaxText || page.percent.size() > kMaxText || page.pages.size() > kMaxText) {
        return false;
    }
    file.reserve(96 * 1024);
    if (!page_pack::Pack(picture.pixels.data(), pixels, picture.width, file, kMaxPacked)) {
        return false;
    }
    Trailer end{};
    end.magic = kMagic;
    end.path_hash = PathHash(page.path);
    end.size = page.size;
    end.look = page.look;
    end.mtime = page.mtime;
    end.chapter = page.at.chapter;
    end.block = page.at.block;
    end.offset = page.at.offset;
    end.packed = static_cast<uint32_t>(file.size());
    end.width = picture.width;
    end.height = picture.height;
    end.title = static_cast<uint16_t>(page.title.size());
    end.percent = static_cast<uint16_t>(page.percent.size());
    end.pages = static_cast<uint16_t>(page.pages.size());
    for (const auto* text : {&page.title, &page.percent, &page.pages}) {
        file.insert(file.end(), text->begin(), text->end());
    }
    file.resize(file.size() + sizeof(end));
    end.sum = Sum(file, end);
    std::memcpy(file.data() + file.size() - sizeof(end), &end, sizeof(end));
    return true;
}

// Only for files that Pack() made or ReadFile() has checked.
std::unique_ptr<LastPage> Unpack(const Bytes& file, const std::string& path) {
    const Trailer end = End(file);
    auto page = std::make_unique<LastPage>();
    page->path = path;
    page->size = end.size;
    page->mtime = end.mtime;
    page->look = end.look;
    page->at = {end.chapter, end.block, end.offset};
    const char* text = reinterpret_cast<const char*>(file.data()) + end.packed;
    page->title.assign(text, end.title);
    page->percent.assign(text + end.title, end.percent);
    page->pages.assign(text + end.title + end.percent, end.pages);
    auto& picture = page->picture;
    const size_t pixels = size_t(end.width) * end.height;
    if (!FirmwarePsramCanAllocate(pixels, kFirmwarePsramReserveBytes)) {
        return nullptr;
    }
    picture.pixels.resize(pixels);
    if (!page_pack::Unpack(file.data(), end.packed, end.width, picture.pixels.data(), picture.pixels.size())) {
        return nullptr;
    }
    picture.width = end.width;
    picture.height = end.height;
    picture.BindDsc();
    return page;
}

// The file of this book, whole and undamaged, or nothing. `look` is the one that is wanted: after another font was chosen all
// these files have another look, and the end of a file tells it without reading the rest while the book is being opened.
std::shared_ptr<const Bytes> ReadFile(uint64_t path_hash, const uint64_t* look = nullptr, bool* other_look = nullptr) {
    struct Handle {
        int fd;
        ~Handle() {
            if (fd >= 0) close(fd);
        }
    } const handle{open(FileName(path_hash).text, O_RDONLY)};
    struct stat info{};
    if (handle.fd < 0 || fstat(handle.fd, &info) != 0 || info.st_size <= static_cast<off_t>(sizeof(Trailer)) ||
        info.st_size > static_cast<off_t>(kMaxPacked + 3 * kMaxText + sizeof(Trailer))) {
        return nullptr;
    }
    if (look) {
        Trailer end;
        if (lseek(handle.fd, info.st_size - static_cast<off_t>(sizeof(end)), SEEK_SET) < 0 ||
            read(handle.fd, &end, sizeof(end)) != static_cast<ssize_t>(sizeof(end)) || end.magic != kMagic ||
            end.path_hash != path_hash) {
            return nullptr;
        }
        *other_look = end.look != *look;
        if (*other_look || lseek(handle.fd, 0, SEEK_SET) != 0) {
            return nullptr;
        }
    }
    auto file = std::make_shared<Bytes>(static_cast<size_t>(info.st_size));
    for (size_t at = 0; at < file->size();) {
        const auto got = read(handle.fd, file->data() + at, file->size() - at);
        if (got <= 0) {
            return nullptr;
        }
        at += static_cast<size_t>(got);
    }
    const Trailer end = End(*file);
    if (end.magic != kMagic || end.path_hash != path_hash || end.width == 0 || end.height == 0 || end.width > kMaxSide ||
        end.height > kMaxSide ||
        size_t(end.packed) + end.title + end.percent + end.pages + sizeof(Trailer) != file->size() || end.sum != Sum(*file, end)) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(s_mutex);
    s_on_card[0] = path_hash;
    s_on_card[1] = end.sum;
    return file;
}

bool WriteFile(const Bytes& file) {
    const Trailer end = End(file);
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        if (s_on_card[0] == end.path_hash && s_on_card[1] == end.sum) {
            return true;
        }
    }
    const SdAccessTransaction transaction;
    if (!transaction) {
        return false;
    }
    static std::mutex writing;
    std::lock_guard<std::mutex> only_one(writing);
    const FileName name(end.path_hash);
    int fd = open(name.text, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) {
        mkdir(kFolder, 0775);
        fd = open(name.text, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    }
    if (fd < 0) {
        ESP_LOGW(kTag, "operation=save stage=open errno=%d", errno);
        return false;
    }
    // No temporary copy: a file that is cut short has no end and is not used.
    size_t at = 0;
    while (at < file.size()) {
        const auto put = write(fd, file.data() + at, std::min<size_t>(file.size() - at, 32 * 1024));
        if (put <= 0) {
            break;
        }
        at += static_cast<size_t>(put);
    }
    int error = at == file.size() ? 0 : errno;
    if (close(fd) != 0 && error == 0) {
        error = errno;
    }
    if (at != file.size() || error != 0) {
        ESP_LOGW(kTag, "operation=save stage=write errno=%d", error);
        unlink(name.text);
        return false;
    }
    std::lock_guard<std::mutex> lock(s_mutex);
    s_on_card[0] = end.path_hash;
    s_on_card[1] = end.sum;
    return true;
}

// The book was not replaced, and it opens where this page begins.
bool StillThere(const std::string& path, const Trailer& end) {
    struct stat info{};
    BookSourcePosition at;
    uint64_t size = 0;
    int64_t mtime = 0;
    return stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode) && static_cast<uint64_t>(info.st_size) == end.size &&
           info.st_mtime == end.mtime && BookSession::PeekSavedPlace(path.c_str(), at, size, mtime) && size == end.size &&
           mtime == end.mtime && at.chapter == end.chapter && at.block == end.block && at.offset == end.offset;
}

void Reclaim(void*) {
    std::unique_ptr<LastPage> fresh;
    Packed packed;
    std::unique_lock<std::mutex> lock(s_mutex, std::try_to_lock);
    if (lock.owns_lock()) {
        fresh.swap(s_fresh);
        std::swap(packed, s_packed);
        lock.unlock();
    }
}

bool MemoryLeft() {
    static FirmwareCacheReclaimer reclaimer(Reclaim, nullptr);
    return FirmwarePsramCanAllocate(0, 2 * kFirmwarePsramReserveBytes);
}

int Milliseconds(int64_t since_us) {
    return static_cast<int>((esp_timer_get_time() - since_us) / 1000);
}

}  // namespace

void ForgetLastPage(const std::string& path) {
    std::unique_ptr<LastPage> fresh;
    Packed packed;
    std::lock_guard<std::mutex> lock(s_mutex);
    if (s_fresh && s_fresh->path == path) {
        fresh.swap(s_fresh);
    }
    if (s_packed.path == path) {
        std::swap(packed, s_packed);
    }
}

void KeepLastPage(std::unique_ptr<LastPage> page) {
    if (!page) {
        return;
    }
    if (page->path.empty() || page->picture.empty() || !MemoryLeft()) {
        ForgetLastPage(page->path);
        return;
    }
    Packed packed;
    std::lock_guard<std::mutex> lock(s_mutex);
    s_fresh.swap(page);
    std::swap(packed, s_packed);
}

void SaveLastPage() try {
    const int64_t started_us = esp_timer_get_time();
    std::unique_ptr<LastPage> page;
    std::shared_ptr<const Bytes> file;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        page.swap(s_fresh);
        if (!page && !s_packed.saved) {
            file = s_packed.file;
        }
    }
    if (page) {
        auto made = std::make_shared<Bytes>();
        if (!Pack(*page, *made)) {
            return;
        }
        file = std::move(made);
        Packed packed{page->path, file, page->look, BookLibraryRevision(), false};
        std::lock_guard<std::mutex> lock(s_mutex);
        if (!s_fresh) {  // or another book was closed meanwhile: that one is opened sooner
            std::swap(packed, s_packed);
        }
    }
    const int packed_ms = Milliseconds(started_us);
    if (!file) {
        return;
    }
    const bool saved = WriteFile(*file);
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        if (s_packed.file == file) {
            s_packed.saved = saved;
        }
    }
    ESP_LOGI(kTag, "operation=save result=%s bytes=%u pack_ms=%d ms=%d", saved ? "ok" : "failed",
             static_cast<unsigned>(file->size()), packed_ms, Milliseconds(started_us));
} catch (const std::bad_alloc&) {
    ESP_LOGW(kTag, "operation=save result=no_memory");
}

std::unique_ptr<LastPage> FindLastPage(const std::string& path, uint64_t look) try {
    std::shared_ptr<const Bytes> file;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        if (s_fresh && s_fresh->path == path) {
            return s_fresh->look == look ? std::make_unique<LastPage>(*s_fresh) : nullptr;
        }
        if (!path.empty() && s_packed.path == path && s_packed.look == look &&
            s_packed.revision == BookLibraryRevision()) {
            file = s_packed.file;
        }
    }
    return file ? Unpack(*file, path) : nullptr;
} catch (const std::bad_alloc&) {
    return nullptr;
}

std::unique_ptr<LastPage> LoadLastPage(const std::string& path, uint64_t look) try {
    const int64_t started_us = esp_timer_get_time();
    const SdAccessTransaction transaction;
    if (!transaction) {
        return nullptr;
    }
    bool other_look = false;
    const auto file = ReadFile(PathHash(path), &look, &other_look);
    std::unique_ptr<LastPage> page;
    const char* result = other_look ? "other_look" : "none";
    if (file) {
        const Trailer end = End(*file);
        if (end.look != look) {
            result = "other_look";
        } else if (!StillThere(path, end)) {
            result = "other_place";
        } else {
            page = Unpack(*file, path);
            result = page ? "ok" : "damaged";
        }
    }
    ESP_LOGI(kTag, "operation=load result=%s bytes=%u ms=%d", result, file ? static_cast<unsigned>(file->size()) : 0,
             Milliseconds(started_us));
    return page;
} catch (const std::bad_alloc&) {
    return nullptr;
}

void PrepareLastPage(const std::string& path) try {
    const SdAccessTransaction transaction;
    if (!transaction || path.empty() || SdAccessIsQuiescing()) {
        return;
    }
    Packed page;
    const uint32_t revision = BookLibraryRevision();
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        if ((s_fresh && s_fresh->path == path) ||
            (s_packed.path == path && s_packed.revision == revision && s_packed.saved)) {
            return;
        }
        if (s_packed.path == path) {
            page = s_packed;
        }
    }
    if (!page.file) {
        page.path = path;
        page.file = ReadFile(PathHash(path));
        page.saved = true;
    }
    if (!page.file || !StillThere(path, End(*page.file))) {
        ForgetLastPage(path);
        return;
    }
    page.look = End(*page.file).look;
    page.revision = revision;
    page.saved = page.saved || WriteFile(*page.file);
    if (!MemoryLeft()) {
        return;
    }
    std::lock_guard<std::mutex> lock(s_mutex);
    if (!s_fresh) {  // or a book was closed meanwhile: its page goes first
        std::swap(page, s_packed);
    }
} catch (const std::bad_alloc&) {
}

void RemoveLastPage(const std::string& path) {
    ForgetLastPage(path);
    const uint64_t path_hash = PathHash(path);
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        if (s_on_card[0] == path_hash) {
            s_on_card[0] = s_on_card[1] = 0;
        }
    }
    unlink(FileName(path_hash).text);
}
