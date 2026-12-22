/**
 * @file monoleaf_cover_memo.cc
 * @brief Monoleaf 1.5.8: remembered cover decode results (see monoleaf_cover_memo.h).
 */
#include "business/reader/monoleaf_cover_memo.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include "boards/common/storage/sd_access.h"
#include "infra/storage/sd_paths.h"

namespace {

constexpr const char* kTag = "MlCoverMemo";
constexpr size_t kMaxEntries = 128;
constexpr const char* kFile = SD_PATH_BOOK_CACHE "/ml_cover_memo.tsv";
constexpr const char* kTemp = SD_PATH_BOOK_CACHE "/ml_cover_memo.tmp";
constexpr size_t kDefiniteFreePsram = 2 * 1024 * 1024;  // below this a failed decode may just be out of memory

struct Entry {
    std::string path;
    long long bytes = 0, mtime = 0;
    char kind = 'n';
    int w = 0, h = 0;
    unsigned failed_mount = 0;  // mount generation of the last failure; not saved
    unsigned seen_mount = 0;    // mount generation in which a worker matched this entry to the file; not saved
};

std::mutex s_mutex;
std::vector<Entry> s_entries;  // newest last
bool s_loaded = false;

bool Usable(const std::string& path, uint64_t bytes, int64_t mtime) {
    return !path.empty() && path[0] == '/' && path.find_first_of("\t\r\n") == std::string::npos &&
           (bytes != 0 || mtime != 0);
}

// Caller holds s_mutex and an admitted SdAccessTransaction.
void LoadLocked() {
    if (s_loaded) return;
    s_loaded = true;
    FILE* f = std::fopen(kFile, "r");
    if (!f) return;
    // On the heap: storage workers run with a few kilobytes of stack to spare.
    std::vector<char> buffer(SD_FILE_PATH_CAPACITY + 96);
    char* const line = buffer.data();
    while (std::fgets(line, static_cast<int>(buffer.size()), f) && s_entries.size() < kMaxEntries) {
        line[std::strcspn(line, "\r\n")] = '\0';
        char* fields[6] = {};
        int n = 0;
        for (char* p = line; n < 6;) {
            fields[n++] = p;
            p = std::strchr(p, '\t');
            if (!p) break;
            *p++ = '\0';
        }
        if (n != 6 || fields[0][0] != '/' || std::strlen(fields[3]) != 1 || !std::strchr("fns", fields[3][0])) {
            continue;
        }
        Entry entry;
        entry.path = fields[0];
        entry.bytes = std::strtoll(fields[1], nullptr, 10);
        entry.mtime = std::strtoll(fields[2], nullptr, 10);
        entry.kind = fields[3][0];
        entry.w = std::atoi(fields[4]);
        entry.h = std::atoi(fields[5]);
        s_entries.push_back(std::move(entry));
    }
    std::fclose(f);
}

// Caller holds s_mutex and an admitted SdAccessTransaction. A few kilobytes at most.
void SaveLocked() {
    FILE* f = std::fopen(kTemp, "w");
    bool ok = f != nullptr;
    for (const auto& entry : s_entries) {
        if (!ok) break;
        ok = std::fprintf(f, "%s\t%lld\t%lld\t%c\t%d\t%d\n", entry.path.c_str(), entry.bytes, entry.mtime, entry.kind,
                          entry.w, entry.h) > 0;
    }
    if (f) ok = std::fclose(f) == 0 && ok;
    if (ok) {
        std::remove(kFile);
        ok = std::rename(kTemp, kFile) == 0;
    } else {
        std::remove(kTemp);
    }
    if (!ok) ESP_LOGW(kTag, "operation=save result=failed");
}

Entry* FindLocked(const std::string& path) {
    for (auto& entry : s_entries) {
        if (entry.path == path) return &entry;
    }
    return nullptr;
}

bool Matches(const Entry& entry, uint64_t bytes, int64_t mtime) {
    return entry.bytes == static_cast<long long>(bytes) && entry.mtime == static_cast<long long>(mtime);
}

// Caller holds s_mutex. kind 0 forgets the book.
void PutLocked(const std::string& path, uint64_t bytes, int64_t mtime, char kind, int w, int h, unsigned mount) {
    Entry* old = FindLocked(path);
    const unsigned now = SdAccessMountGeneration();
    if (old && kind && old->kind == kind && old->w == w && old->h == h && Matches(*old, bytes, mtime)) {
        old->failed_mount = mount;
        old->seen_mount = now;
        return;
    }
    if (old) s_entries.erase(s_entries.begin() + (old - s_entries.data()));
    if (!old && !kind) return;
    if (kind) {
        if (s_entries.size() >= kMaxEntries) s_entries.erase(s_entries.begin());
        Entry entry;
        entry.path = path;
        entry.bytes = static_cast<long long>(bytes);
        entry.mtime = static_cast<long long>(mtime);
        entry.kind = kind;
        entry.w = w;
        entry.h = h;
        entry.failed_mount = mount;
        entry.seen_mount = now;
        s_entries.push_back(std::move(entry));
    }
    SaveLocked();
}

}  // namespace

bool MlCoverMemoFind(const std::string& path, uint64_t bytes, int64_t mtime, MlCoverMemoEntry& out) {
    out = {};
    if (!Usable(path, bytes, mtime)) return false;
    std::lock_guard<std::mutex> lock(s_mutex);
    LoadLocked();
    Entry* entry = FindLocked(path);
    if (!entry || !Matches(*entry, bytes, mtime)) return false;
    entry->seen_mount = SdAccessMountGeneration();
    out.kind = entry->kind;
    out.w = entry->w;
    out.h = entry->h;
    out.failed_this_mount = entry->failed_mount != 0 && entry->failed_mount == SdAccessMountGeneration();
    return true;
}

bool MlCoverMemoSkipDecode(const MlCoverMemoEntry& entry) {
    return entry.kind == 'n' || (entry.kind == 'f' && entry.failed_this_mount);
}

bool MlCoverMemoSavedIsFull(const MlCoverMemoEntry& entry, int have_w, int have_h) {
    return entry.kind == 's' && entry.w > 0 && entry.h > 0 && have_w >= entry.w - 2 && have_h >= entry.h - 2;
}

void MlCoverMemoNoteDecoded(const std::string& path, uint64_t bytes, int64_t mtime, int w, int h, int max_w,
                            int max_h) {
    if (!Usable(path, bytes, mtime) || w <= 0 || h <= 0) return;
    const bool small = w < max_w - 2 && h < max_h - 2;  // neither side reached the frame: the book's own size
    std::lock_guard<std::mutex> lock(s_mutex);
    LoadLocked();
    PutLocked(path, bytes, mtime, small ? 's' : 0, small ? w : 0, small ? h : 0, 0);
}

void MlCoverMemoNoteFailed(const std::string& path, uint64_t bytes, int64_t mtime, bool definite) {
    if (!Usable(path, bytes, mtime)) return;
    if (!definite && heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < kDefiniteFreePsram) return;
    const unsigned mount = SdAccessMountGeneration();
    std::lock_guard<std::mutex> lock(s_mutex);
    LoadLocked();
    const Entry* old = FindLocked(path);
    const bool again = old && old->kind == 'f' && Matches(*old, bytes, mtime) && old->failed_mount != mount;
    const char kind = definite || again ? 'n' : 'f';
    PutLocked(path, bytes, mtime, kind, 0, 0, mount);
    ESP_LOGI(kTag, "operation=note_failed kind=%c", kind);
}

bool MlCoverMemoKnownMissing(const std::string& path) {
    const unsigned mount = SdAccessMountGeneration();
    std::unique_lock<std::mutex> lock(s_mutex, std::try_to_lock);
    if (!lock.owns_lock() || mount == 0) return false;  // a worker is saving; never wait for the card here
    for (const auto& entry : s_entries) {
        if (entry.path != path) continue;
        // Only an entry matched to the file in this mount: the book may have been replaced since it was saved.
        return entry.seen_mount == mount &&
               (entry.kind == 'n' || (entry.kind == 'f' && entry.failed_mount == mount));
    }
    return false;
}
