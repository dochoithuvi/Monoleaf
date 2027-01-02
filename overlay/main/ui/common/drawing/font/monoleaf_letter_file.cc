/**
 * @file monoleaf_letter_file.cc
 * @brief Monoleaf: drawn letters on the card (see monoleaf_letter_file.h).
 */
#include "ui/common/drawing/font/monoleaf_letter_file.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>
#include <utility>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include "boards/common/storage/sd_access.h"
#include "infra/diagnostics/firmware_memory.h"
#include "infra/storage/sd_paths.h"

namespace letter_file {
namespace {

constexpr const char* kTag = "MlLetters";
constexpr const char* kFolder = SD_PATH_BOOK_CACHE "/letters";
constexpr unsigned kSlots = 256;     // files; each font has two it may use, so that two of them seldom take turns in one
constexpr size_t kMostWaiting = 16;  // files that wait to be written
constexpr size_t kMostWaitingBytes = 768 * 1024;
constexpr uint32_t kMagic = 0x3154464C;  // "LFT1"
// Raise the first number when letters are drawn differently than before.
constexpr uint32_t kLook = 1u << 24 | FREETYPE_MAJOR << 16 | FREETYPE_MINOR << 8 | FREETYPE_PATCH;

struct Head {
    uint32_t magic, sum;
    uint64_t key;
    uint32_t count, pixels;
};
static_assert(sizeof(Head) == 24);

struct Entry {
    uint32_t codepoint, glyph;
    uint16_t advance, width, height;
    int16_t left, bottom;
    uint16_t reserved;
};
static_assert(sizeof(Entry) == 20);

constexpr size_t kMostFile = sizeof(Head) + kMostLetters * sizeof(Entry) + kMostBytes;

uint64_t KeyOf(const Font& font) {
    uint64_t key = 14695981039346656037ull;
    const auto add = [&key](const void* data, size_t size) {
        for (const auto* byte = static_cast<const uint8_t*>(data); size > 0; --size) {
            key = (key ^ *byte++) * 1099511628211ull;
        }
    };
    add(font.path.data(), font.path.size());
    const int64_t numbers[] = {static_cast<int64_t>(font.bytes), font.modified, font.pixels, kLook};
    add(numbers, sizeof(numbers));
    return key;
}

struct Name {
    char text[sizeof(SD_PATH_BOOK_CACHE) + 24];
    Name(uint64_t key, unsigned choice) {
        const unsigned slot = (choice == 0 ? key >> 32 : key >> 48) % kSlots;
        std::snprintf(text, sizeof(text), "%s/%02X.MLF", kFolder, slot);
    }
};

// Of everything in the file but the magic number and the sum itself.
uint32_t Sum(const uint8_t* data, size_t size) {
    uint32_t hash = 2166136261u;
    data += 8;
    size -= 8;
    for (uint32_t word; size >= sizeof(word); data += sizeof(word), size -= sizeof(word)) {
        std::memcpy(&word, data, sizeof(word));
        hash = (hash ^ word) * 16777619u;
        hash ^= hash >> 15;
    }
    for (; size > 0; --size) {
        hash = (hash ^ *data++) * 16777619u;
    }
    return hash;
}

struct Handle {
    int fd;
    ~Handle() {
        if (fd >= 0) close(fd);
    }
};

// Opens the file when its head says that it belongs to this font.
int OpenMine(uint64_t key, unsigned choice, Head& head) {
    const int fd = open(Name(key, choice).text, O_RDONLY);
    if (fd >= 0 && (read(fd, &head, sizeof(head)) != static_cast<ssize_t>(sizeof(head)) || head.magic != kMagic || head.key != key)) {
        close(fd);
        return -1;
    }
    return fd;
}

struct Letters {
    Font font;
    std::shared_ptr<const File> file;
};
std::mutex s_mutex;  // held for moments only, never while the card is asked
std::vector<Letters> s_waiting;

int Milliseconds(int64_t since_us) {
    return static_cast<int>((esp_timer_get_time() - since_us) / 1000);
}

// Both, the new ones first: when there is no room for all, those are on the page that is read.
std::shared_ptr<const File> Together(const Font& font, const File& fresh, const File& old, size_t& added) {
    auto letters = fresh.Letters();
    std::vector<uint32_t> have;
    have.reserve(letters.size());
    for (const auto& letter : letters) {
        have.push_back(letter.codepoint);
    }
    std::sort(have.begin(), have.end());
    size_t again = 0;
    for (const auto& letter : old.Letters()) {
        if (std::binary_search(have.begin(), have.end(), letter.codepoint)) {
            ++again;
        } else {
            letters.push_back(letter);
        }
    }
    added = have.size() - again;
    return added != 0 ? File::Make(font, letters) : nullptr;
}

bool Write(const File& file) {
    const uint64_t key = file.Key();
    // The place this font has, else one that is free or damaged, else the first.
    unsigned choice = 2;
    for (unsigned i = 0; i < 2 && choice == 2; ++i) {
        Head head{};
        const Handle mine{OpenMine(key, i, head)};
        if (mine.fd >= 0) choice = i;
    }
    for (unsigned i = 0; i < 2 && choice == 2; ++i) {
        struct stat info{};
        if (stat(Name(key, i).text, &info) != 0) choice = i;
    }
    const Name name(key, choice % 2);
    int fd = open(name.text, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) {
        mkdir(kFolder, 0775);
        fd = open(name.text, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    }
    if (fd < 0) {
        ESP_LOGW(kTag, "operation=save stage=open errno=%d", errno);
        return false;
    }
    // No temporary copy: a file that is cut short has a wrong size and is not used.
    size_t at = 0;
    while (at < file.Bytes()) {
        const auto put = write(fd, file.Data() + at, std::min<size_t>(file.Bytes() - at, 32 * 1024));
        if (put <= 0) {
            break;
        }
        at += static_cast<size_t>(put);
    }
    int error = at == file.Bytes() ? 0 : errno;
    if (close(fd) != 0 && error == 0) {
        error = errno;
    }
    if (at != file.Bytes() || error != 0) {
        ESP_LOGW(kTag, "operation=save stage=write errno=%d", error);
        unlink(name.text);
        return false;
    }
    return true;
}

}  // namespace

bool IsKept(uint32_t codepoint) {
    return codepoint >= 0x20 && codepoint < 0x3000;
}

File::~File() {
    heap_caps_free(data_);
}

std::shared_ptr<File> File::New(size_t size) {
    std::shared_ptr<File> file(new File);
    {   // Nothing is given up for it: the letters can be drawn.
        std::lock_guard<std::mutex> lock(firmware_psram_budget_mutex);
        if (FirmwarePsramCanAllocate(size)) {
            file->data_ = static_cast<uint8_t*>(heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        }
    }
    file->size_ = size;
    return file->data_ ? file : nullptr;
}

uint64_t File::Key() const {
    Head head;
    std::memcpy(&head, data_, sizeof(head));
    return head.key;
}

std::shared_ptr<const File> File::Make(const Font& font, const std::vector<Letter>& letters) {
    size_t count = 0, pixels = 0;
    const auto fits = [&](const Letter& letter) {
        const size_t bytes = size_t(letter.width) * letter.height;
        return count < kMostLetters && bytes <= kMostBytes - pixels && (bytes == 0 || letter.picture);
    };
    for (const auto& letter : letters) {
        if (fits(letter)) {
            ++count;
            pixels += size_t(letter.width) * letter.height;
        }
    }
    auto file = count != 0 ? New(sizeof(Head) + count * sizeof(Entry) + pixels) : nullptr;
    if (!file) {
        return nullptr;
    }
    Head head{kMagic, 0, KeyOf(font), static_cast<uint32_t>(count), static_cast<uint32_t>(pixels)};
    uint8_t* entry = file->data_ + sizeof(head);
    uint8_t* picture = entry + count * sizeof(Entry);
    count = pixels = 0;
    for (const auto& letter : letters) {
        if (!fits(letter)) {
            continue;
        }
        const size_t bytes = size_t(letter.width) * letter.height;
        const Entry made{letter.codepoint, letter.glyph, letter.advance, letter.width, letter.height, letter.left, letter.bottom, 0};
        std::memcpy(entry, &made, sizeof(made));
        if (bytes != 0) {
            std::memcpy(picture, letter.picture, bytes);
        }
        entry += sizeof(made);
        picture += bytes;
        pixels += bytes;
        ++count;
    }
    std::memcpy(file->data_, &head, sizeof(head));
    head.sum = Sum(file->data_, file->size_);
    std::memcpy(file->data_, &head, sizeof(head));
    return file;
}

bool File::Good(const Font& font) const {
    Head head;
    std::memcpy(&head, data_, sizeof(head));
    if (head.magic != kMagic || head.key != KeyOf(font) || head.count == 0 || head.count > kMostLetters || head.pixels > kMostBytes ||
        size_ != sizeof(Head) + size_t(head.count) * sizeof(Entry) + head.pixels || head.sum != Sum(data_, size_)) {
        return false;
    }
    size_t pixels = 0;
    for (size_t i = 0; i < head.count; ++i) {
        Entry entry;
        std::memcpy(&entry, data_ + sizeof(head) + i * sizeof(entry), sizeof(entry));
        pixels += size_t(entry.width) * entry.height;
        if (pixels > head.pixels) {
            return false;
        }
    }
    return pixels == head.pixels;
}

std::vector<Letter> File::Letters() const {
    Head head;
    std::memcpy(&head, data_, sizeof(head));
    std::vector<Letter> letters;
    letters.reserve(head.count);
    const uint8_t* picture = data_ + sizeof(head) + size_t(head.count) * sizeof(Entry);
    for (size_t i = 0; i < head.count; ++i) {
        Entry entry;
        std::memcpy(&entry, data_ + sizeof(head) + i * sizeof(entry), sizeof(entry));
        letters.push_back({entry.codepoint, entry.glyph, entry.advance, entry.width, entry.height, entry.left, entry.bottom, picture});
        picture += size_t(entry.width) * entry.height;
    }
    return letters;
}

std::shared_ptr<const File> Read(const Font& font) {
    const uint64_t key = KeyOf(font);
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        for (const auto& waiting : s_waiting) {
            if (waiting.file->Key() == key) return waiting.file;
        }
    }
    const SdAccessTransaction transaction;
    if (!transaction) {
        return nullptr;
    }
    for (unsigned choice = 0; choice < 2; ++choice) {
        Head head{};
        const Handle handle{OpenMine(key, choice, head)};
        struct stat info{};
        if (handle.fd < 0 || fstat(handle.fd, &info) != 0 || info.st_size <= static_cast<off_t>(sizeof(head)) ||
            info.st_size > static_cast<off_t>(kMostFile)) {
            continue;
        }
        const auto file = File::New(static_cast<size_t>(info.st_size));
        if (!file) {
            return nullptr;
        }
        std::memcpy(file->data_, &head, sizeof(head));
        size_t at = sizeof(head);
        while (at < file->size_) {
            const auto got = read(handle.fd, file->data_ + at, file->size_ - at);
            if (got <= 0) {
                break;
            }
            at += static_cast<size_t>(got);
        }
        if (at == file->size_ && file->Good(font)) {
            return file;
        }
    }
    return nullptr;
}

bool Exists(const Font& font) {
    const uint64_t key = KeyOf(font);
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        for (const auto& waiting : s_waiting) {
            if (waiting.file->Key() == key) return true;
        }
    }
    const SdAccessTransaction transaction;
    for (unsigned choice = 0; transaction && choice < 2; ++choice) {
        Head head{};
        const Handle handle{OpenMine(key, choice, head)};
        if (handle.fd >= 0) return true;
    }
    return false;
}

bool Keep(const Font& font, std::shared_ptr<const File> file) {
    if (!file) {
        return false;
    }
    std::lock_guard<std::mutex> lock(s_mutex);
    size_t bytes = file->Bytes();
    for (auto& waiting : s_waiting) {
        if (waiting.file->Key() == file->Key()) {
            waiting.file = std::move(file);  // the font has these longer, and so has more of them
            return true;
        }
        bytes += waiting.file->Bytes();
    }
    if (s_waiting.size() >= kMostWaiting || bytes > kMostWaitingBytes) {
        return false;
    }
    s_waiting.push_back({font, std::move(file)});
    return true;
}

bool Waiting() {
    std::lock_guard<std::mutex> lock(s_mutex);
    return !s_waiting.empty();
}

void WriteKept(const std::function<bool()>& stop) {
    static std::mutex writing;
    std::lock_guard<std::mutex> only_one(writing);
    while (!stop()) {
        Letters next;
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            if (s_waiting.empty()) {
                return;
            }
            next = s_waiting.front();
        }
        const SdAccessTransaction transaction;
        if (!transaction) {
            return;
        }
        const int64_t started_us = esp_timer_get_time();
        // What is on the card already: Read() gives the waiting one, so it is taken from the list first. A font that is opened
        // just now then draws its letters, or finds the old file.
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            const auto at = std::find_if(s_waiting.begin(), s_waiting.end(), [&](const auto& w) { return w.file == next.file; });
            if (at == s_waiting.end()) {
                continue;  // newer ones came for it
            }
            s_waiting.erase(at);
        }
        size_t added = next.file->Letters().size();
        auto file = next.file;
        if (const auto old = Read(next.font)) {
            file = Together(next.font, *next.file, *old, added);
        }
        if (!file) {
            continue;
        }
        const bool saved = Write(*file);
        ESP_LOGI(kTag, "operation=save result=%s px=%d added=%u bytes=%u ms=%d", saved ? "ok" : "failed", next.font.pixels,
                 static_cast<unsigned>(added), static_cast<unsigned>(file->Bytes()), Milliseconds(started_us));
        if (!saved) {
            return;  // the card is full or gone: not once more for each of the others
        }
    }
}

}  // namespace letter_file
