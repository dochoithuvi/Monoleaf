#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
#include <vector>
#include <cJSON.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <mbedtls/build_info.h>
#include <dirent.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <mbedtls/md.h>
#include "sd_data_layout.h"
#include "file_write.h"
#include "sd_file_commit.h"
#include "sd_paths.h"
#include "boards/common/storage/sd_access.h"

static const char* SdData_TAG = "SdLayout";
static const char* const kSdDataCacheSuffixes[] = {".cpg", ".idx", ".rsi", ".rsi.tmp", ".rsi.backup", ".a2l8", ".a2i1"};
static const char* const kReadingSuffixes[] = {".pos", ".bmk"};
static const char* const kRecoveryTails[] = {"", ".tmp", ".backup", ".previous", ".tmp.previous"};
static constexpr char kBookMetadataFile[] = "/metadata.json";
static std::mutex s_book_records;

// Monoleaf: how long the books are that have a record. A book that was never opened is only compared with the records of
// other names when one of them is of a book of the same length; before, each of them was read while the reader waited.
// Lengths of records that are gone may stay: they cost a look, never a result.
struct SdDataKnownSizes {
    unsigned mount = 0;
    bool whole = false;  // every record of this card was looked at
    std::vector<uint64_t> sizes;
    // 1.8.8: records still without the digest of the whole file, by the book's path below SD_PATH_BOOKS. Such a book loses
    // its place and bookmarks when it is renamed or moved, so SdDataCompleteBookRecords adds the digest in the background.
    std::vector<std::string> undigested;
};
static SdDataKnownSizes s_known_sizes;  // under s_book_records

static SdDataKnownSizes& SdDataSizesOfCard() {
    const unsigned mount = SdAccessMountGeneration();
    if (s_known_sizes.mount != mount) {
        s_known_sizes = {};
        s_known_sizes.mount = mount;
    }
    return s_known_sizes;
}

static void SdDataNoteSize(uint64_t size) {
    auto& known = SdDataSizesOfCard();
    try {
        if (std::find(known.sizes.begin(), known.sizes.end(), size) == known.sizes.end()) {
            known.sizes.push_back(size);
        }
    } catch (const std::bad_alloc&) {
        known.whole = false;
        known.mount = 0;  // looked for again
    }
}

static constexpr uint64_t kSdDataFullDigestMax = 8 * 1024 * 1024;  // as SdDataFullFingerprint
static constexpr size_t kSdDataUndigestedMax = 256;

// The record as it was just read or written: does it still wait for its digest?
static void SdDataNoteDigest(const SdBookRecord& record) {
    auto& known = SdDataSizesOfCard();
    auto& list = known.undigested;
    const auto found = std::find(list.begin(), list.end(), record.relative_path);
    const bool waits = record.full_fingerprint.empty() && record.file_size > 3072 &&
                       record.file_size <= kSdDataFullDigestMax && !record.relative_path.empty();
    if (!waits) {
        if (found != list.end()) list.erase(found);
        return;
    }
    if (found != list.end() || list.size() >= kSdDataUndigestedMax) return;
    try {
        list.push_back(record.relative_path);
    } catch (const std::bad_alloc&) {
    }
}

// Can no record of another name belong to a book of this length?
static bool SdDataNoRecordOfSize(uint64_t size) {
    const auto& known = SdDataSizesOfCard();
    return known.whole && std::find(known.sizes.begin(), known.sizes.end(), size) == known.sizes.end();
}

static bool SdDataExists(const std::string& path, bool* ok = nullptr) {
    struct stat st{};
    if (stat(path.c_str(), &st) == 0) {
        return S_ISREG(st.st_mode);
    }
    if (errno != ENOENT) {
        if (ok) {
            *ok = false;
        }
        ESP_LOGW(SdData_TAG, "auxiliary stat failed errno=%d", errno);
    }
    return false;
}

static bool SdDataEnds(const std::string& text, const char* suffix) {
    const size_t n = std::strlen(suffix);
    return text.size() >= n && text.compare(text.size() - n, n, suffix) == 0;
}

static bool SdDataRelative(const char* path, const char* root, std::string& out) {
    if (!path) {
        return false;
    }
    const std::string prefix = std::string(root) + "/";
    if (std::strncmp(path, prefix.c_str(), prefix.size())) {
        return false;
    }
    out = path + prefix.size();
    if (out.empty()) {
        return false;
    }
    size_t begin = 0;
    do {
        const size_t end = out.find('/', begin);
        const auto part = out.substr(begin, end - begin);
        if (part.empty() || part == "." || part == ".." || part.find('\\') != std::string::npos) {
            return false;
        }
        if (end == std::string::npos) {
            break;
        }
        begin = end + 1;
    } while (true);
    return true;
}

static std::string SdDataHex(const unsigned char* digest, size_t bytes) {
    static const char hex[] = "0123456789abcdef";
    std::string key(bytes * 2, '0');
    for (size_t i = 0; i < bytes; ++i) {
        key[i * 2] = hex[digest[i] >> 4];
        key[i * 2 + 1] = hex[digest[i] & 15];
    }
    return key;
}

static std::string SdDataKey(const std::string& relative) {
    unsigned char digest[32];
    const auto* algorithm = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (!algorithm ||
        mbedtls_md(algorithm, reinterpret_cast<const unsigned char*>(relative.data()), relative.size(), digest)) {
        ESP_LOGE(SdData_TAG, "path key failed");
        return {};
    }
    return SdDataHex(digest, sizeof(digest));
}

static bool SdDataIsReadingRecord(const char* suffix) {
    return !std::strncmp(suffix, ".pos", 4) || !std::strncmp(suffix, ".bmk", 4);
}

static std::string SdDataRecordDirectory(const std::string& relative, const std::string& key) {
    const auto name = relative.substr(relative.find_last_of('/') + 1);
    if (key.empty() || !SdIsValidFileName(name.c_str())) {
        return {};
    }
    return std::string(SD_PATH_BOOK_STATE) + "/" + name + "/" + key;
}

static std::string SdDataRecordFile(const std::string& directory, const char* suffix) {
    if (!std::strncmp(suffix, ".pos", 4)) {
        return directory + kSdBookProgressFile + (suffix + 4);
    }
    return directory + "/bookmarks" + suffix;
}

static SdBookRecordStatus SdDataReadBookMetadata(const std::string& path, SdBookRecord& record) {
    constexpr size_t kMaxMetadataBytes = 4096;
    std::unique_ptr<FILE, decltype(&std::fclose)> file(std::fopen(path.c_str(), "rb"), &std::fclose);
    if (!file) {
        return errno == ENOENT ? SdBookRecordStatus::Missing : SdBookRecordStatus::Invalid;
    }
    std::string json(kMaxMetadataBytes, '\0');
    const size_t bytes = std::fread(json.data(), 1, json.size(), file.get());
    if (bytes == json.size() || std::ferror(file.get())) {
        return SdBookRecordStatus::Invalid;
    }
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> doc(cJSON_ParseWithLengthOpts(json.data(), bytes + 1, nullptr, true),
                                                       &cJSON_Delete);
    const auto* key = cJSON_GetObjectItemCaseSensitive(doc.get(), "bookKey");
    const auto* relative = cJSON_GetObjectItemCaseSensitive(doc.get(), "path");
    const auto* fingerprint = cJSON_GetObjectItemCaseSensitive(doc.get(), "fingerprint");
    const auto* size = cJSON_GetObjectItemCaseSensitive(doc.get(), "size");
    const auto* mtime = cJSON_GetObjectItemCaseSensitive(doc.get(), "mtime");
    if (!cJSON_IsString(key) || std::strlen(key->valuestring) != 36 ||
        std::strspn(key->valuestring, "0123456789abcdef-") != 36 ||
        !cJSON_IsString(relative) || !SdIsValidRelativePath(relative->valuestring, SD_WEB_PATH_CAPACITY) ||
        !cJSON_IsString(fingerprint) || std::strlen(fingerprint->valuestring) != 64 ||
        std::strspn(fingerprint->valuestring, "0123456789abcdef") != 64 ||
        !cJSON_IsNumber(size) || !(size->valuedouble >= 0 && size->valuedouble < 9007199254740992.0) ||
        !cJSON_IsNumber(mtime) || !(mtime->valuedouble >= 0 && mtime->valuedouble < 9007199254740992.0)) {
        return SdBookRecordStatus::Invalid;
    }
    record.key = key->valuestring;
    record.relative_path = relative->valuestring;
    record.fingerprint = fingerprint->valuestring;
    record.file_size = static_cast<uint64_t>(size->valuedouble);
    record.mtime = static_cast<int64_t>(mtime->valuedouble);
    record.full_fingerprint.clear();
    const auto* full = cJSON_GetObjectItemCaseSensitive(doc.get(), "fullFingerprint");
    if (full) {
        if (!cJSON_IsString(full) || std::strlen(full->valuestring) != 64 ||
            std::strspn(full->valuestring, "0123456789abcdef") != 64)
            return SdBookRecordStatus::Invalid;
        record.full_fingerprint = full->valuestring;
    }
    return SdBookRecordStatus::Ok;
}

static bool SdDataWriteBookMetadata(const std::string& directory, const SdBookRecord& record) {
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> doc(cJSON_CreateObject(), &cJSON_Delete);
    const auto name = record.relative_path.substr(record.relative_path.find_last_of('/') + 1);
    if (!doc || !cJSON_AddStringToObject(doc.get(), "bookKey", record.key.c_str()) ||
        !cJSON_AddStringToObject(doc.get(), "name", name.c_str()) ||
        !cJSON_AddStringToObject(doc.get(), "path", record.relative_path.c_str()) ||
        !cJSON_AddStringToObject(doc.get(), "fingerprint", record.fingerprint.c_str()) ||
        !cJSON_AddNumberToObject(doc.get(), "size", record.file_size) ||
        !cJSON_AddNumberToObject(doc.get(), "mtime", record.mtime)) {
        return false;
    }
    if (!record.full_fingerprint.empty() &&
        !cJSON_AddStringToObject(doc.get(), "fullFingerprint", record.full_fingerprint.c_str()))
        return false;
    std::unique_ptr<char, decltype(&cJSON_free)> json(cJSON_PrintUnformatted(doc.get()), &cJSON_free);
    const auto path = directory + kBookMetadataFile;
    SdBookRecord saved;
    SdDataNoteSize(record.file_size);
    SdDataNoteDigest(record);
    return json && WriteFileAtomic(path.c_str(), reinterpret_cast<const uint8_t*>(json.get()), std::strlen(json.get())) &&
           SdDataReadBookMetadata(path, saved) == SdBookRecordStatus::Ok &&
           saved.key == record.key && saved.relative_path == record.relative_path &&
           saved.fingerprint == record.fingerprint && saved.file_size == record.file_size &&
           saved.mtime == record.mtime && saved.full_fingerprint == record.full_fingerprint;
}

static bool SdDataHasBookMetadata(const std::string& directory, bool* checked = nullptr) {
    if (directory.empty()) {
        return false;
    }
    const auto path = directory + kBookMetadataFile;
    return SdDataExists(path, checked) || ((!checked || *checked) && SdDataExists(path + ".backup", checked));
}

static bool SdDataIsCover(const char* suffix) {
    return !std::strcmp(suffix, ".a2l8") || !std::strcmp(suffix, ".a2i1");
}

static std::string SdDataLegacyBookPath(const char* book, const char* suffix) {
    std::string path = book;
    if (SdDataIsCover(suffix)) {
        const size_t dot = path.find_last_of('.');
        const size_t slash = path.find_last_of('/');
        if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
            path.resize(dot);
        }
    }
    return path + suffix;
}

static const char* SdDataBookRoot(const char* suffix) {
    return SdDataIsReadingRecord(suffix) ? SD_PATH_BOOK_STATE : SD_PATH_BOOK_CACHE;
}

static std::string SdDataStoredPath(const char* root, const std::string& key, const char* suffix, bool sharded = true) {
    return key.empty() ? std::string{}
                       : std::string(root) + "/" + (sharded ? key.substr(0, 1) + "/" : "") + key + suffix;
}

static bool SdDataEnsureParent(const std::string& path) {
    const auto slash = path.find_last_of('/');
    if (slash == std::string::npos || !SdEnsureDir(path.substr(0, slash).c_str())) {
        ESP_LOGE(SdData_TAG, "auxiliary parent unavailable errno=%d", errno);
        return false;
    }
    return true;
}

static bool SdDataHasData(const std::string& path, bool temporary, bool& ok, bool recover = false) {
    if (SdDataExists(path, &ok)) {
        return true;
    }
    if (!ok) {
        return false;
    }
    if (recover && SdDataExists(path + ".previous", &ok)) {
        if (rename((path + ".previous").c_str(), path.c_str())) {
            const int error = errno;
            if (!SdDataExists(path, &ok) || !ok) {
                ok = false;
                ESP_LOGE(SdData_TAG, "auxiliary recovery failed errno=%d", error);
            }
        }
        return ok;
    }
    return ok && temporary && (SdDataExists(path + ".tmp", &ok) ||
                               (ok && SdDataExists(path + ".backup", &ok)));
}

static std::string SdDataSelectStoredPath(const char* root, const std::string& key, const char* suffix,
                                          bool temporary = false) {
    if (key.empty()) {
        return {};
    }
    bool ok = true;
    for (const bool sharded : {true, false}) {
        const auto path = SdDataStoredPath(root, key, suffix, sharded);
        const bool present = SdDataHasData(path, temporary, ok, true);
        if (!ok) {
            return {};
        }
        if (present) {
            return path;
        }
    }
    const auto path = SdDataStoredPath(root, key, suffix);
    return SdDataEnsureParent(path) ? path : std::string{};
}

// 用户移动或改名时同步辅助文件；替换失败时保留可恢复副本。
static bool SdDataMove(const std::string& source, const std::string& target) {
    if (source.empty() || target.empty() || source == target) {
        return false;
    }
    const auto backup = target + ".previous";
    bool ok = true;
    const bool source_present = SdDataExists(source, &ok);
    if (!ok || !source_present) {
        return ok;
    }
    bool target_present = SdDataExists(target, &ok);
    bool backup_present = SdDataExists(backup, &ok);
    if (!ok) {
        return false;
    }
    if (!SdDataEnsureParent(target)) {
        return false;
    }
    if (backup_present) {
        if (target_present) {
            if (unlink(backup.c_str())) {
                goto fail;
            }
        } else if (rename(backup.c_str(), target.c_str())) {
            goto fail;
        }
        target_present = true;
    }
    if (target_present && rename(target.c_str(), backup.c_str())) {
        goto fail;
    }
    backup_present = target_present;
    if (rename(source.c_str(), target.c_str())) {
        const int saved = errno;
        if (backup_present && rename(backup.c_str(), target.c_str())) {
            ESP_LOGE(SdData_TAG, "auxiliary restore failed errno=%d", errno);
        }
        errno = saved;
        goto fail;
    }
    if (backup_present && unlink(backup.c_str())) {
        goto fail;
    }
    return true;
fail:
    ESP_LOGE(SdData_TAG, "auxiliary move failed errno=%d", errno);
    return false;
}

static bool SdDataBook(const std::string& path) {
    auto ext = path.substr(path.find_last_of('.') == std::string::npos ? path.size() : path.find_last_of('.'));
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c + 'a' - 'A' : c; });
    return ext == ".txt" || ext == ".epub" || ext == ".ebook" || ext == ".epu" || ext == ".ebo";
}

struct SdDataCounts {
    unsigned scanned = 0, failed = 0;  // 辅助文件维护结果
};

static bool SdDataRemove(const std::string& path, SdDataCounts& counts) {
    if (unlink(path.c_str()) == 0 || errno == ENOENT) {
        return true;
    }
    ++counts.failed;
    ESP_LOGW(SdData_TAG, "cache cleanup failed errno=%d", errno);
    return false;
}

static bool SdDataWorkName(const std::string& name) {
    for (const auto* kind : {"rpages-", "rlines-", "rindex-"}) {
        const auto at = name.rfind(kind);
        if (at == std::string::npos || (at && (name[at - 1] != '.' || !SdDataBook(name.substr(0, at - 1))))) {
            continue;
        }
        size_t end = at + std::strlen(kind);
        const size_t first = end;
        while (end < name.size() && name[end] >= '0' && name[end] <= '9') {
            ++end;
        }
        if (end != first && (name.substr(end) == ".tmp" || name.substr(end) == ".tmp.idx")) {
            return true;
        }
    }
    return false;
}

static bool SdDataHexWorkName(const std::string& name, const char* prefix) {
    const size_t first = std::strlen(prefix);
    if (name.size() != first + 12 || name.compare(0, first, prefix) || !SdDataEnds(name, ".tmp")) {
        return false;
    }
    for (size_t i = first; i < first + 8; ++i) {
        if (!((name[i] >= '0' && name[i] <= '9') || (name[i] >= 'a' && name[i] <= 'f'))) {
            return false;
        }
    }
    return true;
}

// 每次只持有一个目录句柄，关闭后再处理文件，避免 FAT 删除导致遍历遗漏。
template <typename Visit>
static void SdDataWalk(const char* root, Visit visit, SdDataCounts& counts, bool recursive = true) {
    std::vector<std::string> pending{root};
    while (!pending.empty()) {
        const auto directory = std::move(pending.back());
        pending.pop_back();
        DIR* dir = opendir(directory.c_str());
        if (!dir) {
            if (errno != ENOENT) {
                ++counts.failed;
                ESP_LOGW(SdData_TAG, "auxiliary directory open failed errno=%d", errno);
            }
            continue;
        }
        std::unique_ptr<DIR, int (*)(DIR*)> handle(dir, closedir);
        std::vector<std::string> files;
        int read_error = 0;
        while (true) {
            errno = 0;
            const dirent* entry = readdir(dir);
            if (!entry) {
                read_error = errno;
                break;
            }
            if (!std::strcmp(entry->d_name, ".") || !std::strcmp(entry->d_name, "..")) {
                continue;
            }
            const auto path = directory + "/" + entry->d_name;
            unsigned char type = entry->d_type;
            if (type == DT_UNKNOWN) {
                struct stat st{};
                if (stat(path.c_str(), &st)) {
                    if (!counts.failed) {
                        ESP_LOGW(SdData_TAG, "auxiliary item stat failed errno=%d", errno);
                    }
                    ++counts.failed;
                    continue;
                }
                if (S_ISDIR(st.st_mode)) {
                    type = DT_DIR;
                } else if (S_ISREG(st.st_mode)) {
                    type = DT_REG;
                }
            }
            if (type == DT_DIR && recursive) {
                pending.push_back(path);
            } else if (type == DT_REG) {
                files.push_back(path);
            }
            if ((++counts.scanned & 15u) == 0) {
                vTaskDelay(1);
            }
        }
        if (closedir(handle.release())) {
            ++counts.failed;
            ESP_LOGW(SdData_TAG, "auxiliary directory close failed errno=%d", errno);
        }
        if (read_error) {
            ++counts.failed;
            ESP_LOGW(SdData_TAG, "auxiliary directory read failed errno=%d", read_error);
        }
        for (const auto& path : files) {
            visit(path);
        }
    }
}

static void SdDataRelocateFile(const std::string& source, const std::string& target, SdDataCounts& counts) {
    if (!SdDataMove(source, target)) {
        ++counts.failed;
    }
}

std::string SdDataBookPath(const char* book, const char* suffix) {
    std::string relative;
    if (!suffix || !SdDataRelative(book, SD_PATH_BOOKS, relative)) {
        return {};
    }
    const auto key = SdDataKey(relative);
    if (SdDataIsReadingRecord(suffix)) {
        const auto directory = SdDataRecordDirectory(relative, key);
        bool checked = true;
        if (SdDataHasBookMetadata(directory, &checked)) {
            return SdDataRecordFile(directory, suffix);
        }
        if (!checked) {
            return {};
        }
    }
    bool ok = true;
    const bool temporary = !std::strcmp(suffix, ".pos") || !std::strcmp(suffix, ".bmk");
    const auto legacy = SdDataLegacyBookPath(book, suffix);
    const bool old = SdDataHasData(legacy, temporary, ok);
    if (!ok) {
        return {};
    }
    return old ? legacy : SdDataSelectStoredPath(SdDataBookRoot(suffix), key, suffix, temporary);
}

static std::string SdDataBookFingerprint(const char* book, uint64_t size) {
    constexpr size_t kSampleBytes = 1024;
    if (size > SIZE_MAX || size > INT64_MAX) {
        return {};
    }
    std::unique_ptr<FILE, decltype(&std::fclose)> file(std::fopen(book, "rb"), &std::fclose);
    if (!file) {
        return {};
    }
    std::string data;
    data.reserve(8 + 3 * kSampleBytes);
    for (unsigned i = 0; i < 8; ++i) {
        data.push_back(static_cast<char>(size >> (8 * i)));
    }
    auto sample = [&](uint64_t offset, size_t length) {
        const auto start = data.size();
        data.resize(start + length);
        return fseeko(file.get(), static_cast<off_t>(offset), SEEK_SET) == 0 &&
               std::fread(data.data() + start, 1, length, file.get()) == length;
    };
    const bool ok = size <= 3 * kSampleBytes ? sample(0, static_cast<size_t>(size))
                    : sample(0, kSampleBytes) && sample((size - kSampleBytes) / 2, kSampleBytes) &&
                      sample(size - kSampleBytes, kSampleBytes);
    return ok ? SdDataKey(data) : std::string{};
}

// Full verification is bounded. Small files already have complete sampled
// fingerprints; large books never incur an unbounded synchronous read.
// `stop` ends it early, without an answer.
static std::string SdDataFullFingerprint(const char* book, uint64_t size, const std::function<bool()>& stop = {}) {
    constexpr uint64_t kMaxBytes = 8 * 1024 * 1024;
    if (size <= 3072 || size > kMaxBytes || SdAccessIsQuiescing()) return {};
    std::unique_ptr<FILE, decltype(&std::fclose)> file(std::fopen(book, "rb"), &std::fclose);
    auto buffer = std::unique_ptr<unsigned char[]>(new(std::nothrow) unsigned char[4096]);
    const auto* algorithm = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (!file || !buffer || !algorithm) return {};
    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    bool ok = mbedtls_md_setup(&ctx, algorithm, 0) == 0 && mbedtls_md_starts(&ctx) == 0;
    uint64_t read = 0;
    while (ok && read < size) {
        const auto count = static_cast<size_t>(std::min<uint64_t>(4096, size - read));
        ok = !SdAccessIsQuiescing() && std::fread(buffer.get(), 1, count, file.get()) == count &&
             mbedtls_md_update(&ctx, buffer.get(), count) == 0;
        if (ok) read += count;
        if (ok && (read & 0xffffu) == 0) {
            vTaskDelay(1);
            ok = !stop || !stop();
        }
    }
    unsigned char digest[32];
    ok = ok && std::fgetc(file.get()) == EOF && !std::ferror(file.get()) &&
         mbedtls_md_finish(&ctx, digest) == 0;
    mbedtls_md_free(&ctx);
    return ok ? SdDataHex(digest, sizeof(digest)) : std::string{};
}

static std::string SdDataNewBookKey() {
    unsigned char bytes[16];
    esp_fill_random(bytes, sizeof(bytes));
    bytes[6] = (bytes[6] & 0x0f) | 0x40;
    bytes[8] = (bytes[8] & 0x3f) | 0x80;
    auto key = SdDataHex(bytes, sizeof(bytes));
    for (const size_t offset : {20, 16, 12, 8}) {
        key.insert(offset, 1, '-');
    }
    return key;
}

static bool SdDataCopyBookRecord(const std::string& source, const std::string& target) {
    const auto temporary = target + ".migrate";
    std::unique_ptr<FILE, decltype(&std::fclose)> input(std::fopen(source.c_str(), "rb"), &std::fclose);
    std::unique_ptr<FILE, decltype(&std::fclose)> output(input ? std::fopen(temporary.c_str(), "w+b") : nullptr,
                                                       &std::fclose);
    if (!output) {
        return false;
    }
    char buffer[512], check[512];
    size_t count = 0;
    bool ok = true;
    while ((count = std::fread(buffer, 1, sizeof(buffer), input.get())) != 0) {
        if (std::fwrite(buffer, 1, count, output.get()) != count) {
            ok = false;
            break;
        }
    }
    ok = ok && !std::ferror(input.get()) && std::fflush(output.get()) == 0 && fsync(fileno(output.get())) == 0 &&
         std::fseek(input.get(), 0, SEEK_SET) == 0 && std::fseek(output.get(), 0, SEEK_SET) == 0;
    while (ok && (count = std::fread(buffer, 1, sizeof(buffer), input.get())) != 0) {
        ok = std::fread(check, 1, count, output.get()) == count && std::memcmp(buffer, check, count) == 0;
    }
    ok = ok && !std::ferror(input.get()) && std::fgetc(output.get()) == EOF && !std::ferror(output.get());
    ok = std::fclose(output.release()) == 0 && ok;
    if (ok && SdCommitFile(temporary, target, true, target + ".migration-backup") == SdCommitResult::Ok) {
        return true;
    }
    unlink(temporary.c_str());
    return false;
}

SdBookRecordStatus SdDataReadBookRecord(const std::string& directory, SdBookRecord& record) {
    if (directory.empty()) {
        return SdBookRecordStatus::Missing;
    }
    const auto path = directory + kBookMetadataFile;
    const auto primary = SdDataReadBookMetadata(path, record);
    if (primary == SdBookRecordStatus::Ok) {
        return primary;
    }
    const auto backup = SdDataReadBookMetadata(path + ".backup", record);
    return backup == SdBookRecordStatus::Missing ? primary : backup;
}

// Journal records are keyed by relative path. An external move does not call SdDataRelocate.
// Search only the existing same-basename state directory; never scan the book library.
bool SdDataRecoverMovedBookRecord(const char* book, std::string& previous_path, bool allow_renamed) try {
    previous_path.clear();
    SdAccessTransaction access;
    if (!access || SdAccessIsQuiescing()) return false;
    std::lock_guard<std::mutex> lock(s_book_records);
    std::string relative;
    if (!SdDataRelative(book, SD_PATH_BOOKS, relative)) return false;
    const auto basename = relative.substr(relative.find_last_of('/') + 1);
    if (!SdIsValidFileName(basename.c_str())) return false;
    const auto parent = std::string(SD_PATH_BOOK_STATE) + "/" + basename;
    std::unique_ptr<DIR, decltype(&closedir)> dir(opendir(parent.c_str()), &closedir);
    if (!dir && (errno != ENOENT || !allow_renamed)) return false;
    // Library fast path keeps the original single-directory probe.
    const auto key = SdDataKey(relative);
    const auto destination = SdDataRecordDirectory(relative, key);
    if (destination.empty()) return false;
    struct stat st{};
    // A directory of any kind, including an incomplete new record, blocks automatic recovery.
    if (stat(destination.c_str(), &st) == 0 || errno != ENOENT) return false;
    if (stat(book, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) return false;
    const uint64_t size = static_cast<uint64_t>(st.st_size);
    const auto mtime = st.st_mtime;

    std::string fingerprint, full, candidate, former;
    SdBookRecord selected;
    unsigned total = 0;
    bool weak = false;
    const auto scan = [&](DIR* entries, const std::string& group, bool renamed) {
        unsigned seen = 0;
        for (;;) {
            errno = 0;
            const auto* entry = readdir(entries);
            if (!entry) return errno == 0;
            if (++seen > 64 || ++total > 256 || SdAccessIsQuiescing()) return false;
            if ((total & 15u) == 0) vTaskDelay(1);
            const std::string name = entry->d_name;
            if (name.size() != 64 || std::strspn(name.c_str(), "0123456789abcdef") != 64) continue;
            const auto path = group + "/" + name;
            SdBookRecord record;
            const auto status = SdDataReadBookRecord(path, record);
            if (status == SdBookRecordStatus::Invalid) return false;
            if (status != SdBookRecordStatus::Ok || record.file_size != size || record.relative_path == relative ||
                SdDataRecordDirectory(record.relative_path, SdDataKey(record.relative_path)) != path) continue;
            const auto old_book = std::string(SD_PATH_BOOKS) + "/" + record.relative_path;
            if (stat(old_book.c_str(), &st) == 0) continue; // a live source is a copy
            if (errno != ENOENT) return false; // an inaccessible source is inconclusive
            if (fingerprint.empty()) {
                fingerprint = SdDataBookFingerprint(book, size);
                if (fingerprint.empty()) return false;
            }
            if (record.fingerprint != fingerprint) continue;
            if (!record.full_fingerprint.empty()) {
                if (full.empty()) full = SdDataFullFingerprint(book, size);
                if (full.empty()) return false;
                if (record.full_fingerprint != full) continue;
            } else if (renamed && size > 3072) {
                // A sampled match is insufficient across different filenames.
                weak = true;
                continue;
            }
            if (!candidate.empty()) return false;
            candidate = path;
            former = old_book;
            selected = std::move(record);
        }
    };
    if (dir && !scan(dir.get(), parent, false)) return false;
    dir.reset();
    // Only explicit open tries renamed recovery, and only after the cheap
    // same-name recovery did not identify a candidate.
    if (candidate.empty() && allow_renamed && !SdDataNoRecordOfSize(size)) {
        std::unique_ptr<DIR, decltype(&closedir)> root(opendir(SD_PATH_BOOK_STATE), &closedir);
        if (!root) return false;
        unsigned names = 0;
        for (;;) {
            errno = 0;
            const auto* entry = readdir(root.get());
            if (!entry) { if (errno != 0) return false; break; }
            if (++names > 128 || SdAccessIsQuiescing()) return false;
            const std::string name = entry->d_name;
            if (name == "." || name == ".." || name == basename || !SdIsValidFileName(name.c_str())) continue;
            const auto group = std::string(SD_PATH_BOOK_STATE) + "/" + name;
            if (stat(group.c_str(), &st) != 0) return false;
            if (!S_ISDIR(st.st_mode)) continue;
            std::unique_ptr<DIR, decltype(&closedir)> other(opendir(group.c_str()), &closedir);
            if (!other || !scan(other.get(), group, true)) return false;
        }
        if (weak) return false;
    }
    if (candidate.empty() || SdAccessIsQuiescing()) return false;
    // Legacy state at the new location also wins. Do not use the path resolver here:
    // it can recover temporary files, which would make this check destructive.
    // Monoleaf: thirty looks at the card, so only when there is something to recover.
    for (auto suffix : kReadingSuffixes) {
        for (const auto* tail : kRecoveryTails) {
            bool checked = true;
            if (SdDataExists(SdDataLegacyBookPath(book, suffix) + tail, &checked) || !checked)
                return false;
            for (const bool sharded : {true, false}) {
                if (SdDataExists(SdDataStoredPath(SD_PATH_BOOK_STATE, key, suffix, sharded) + tail, &checked) || !checked)
                    return false;
            }
        }
    }
    // Recheck the source and target immediately before moving the complete directory.
    if (stat(former.c_str(), &st) == 0 || errno != ENOENT ||
        stat(destination.c_str(), &st) == 0 || errno != ENOENT ||
        stat(book, &st) != 0 || !S_ISREG(st.st_mode) || static_cast<uint64_t>(st.st_size) != size ||
        st.st_mtime != mtime) return false;
    // Same filesystem: move the complete record, never overwrite a destination.
    if (!SdDataEnsureParent(destination) || SdAccessIsQuiescing() ||
        stat(destination.c_str(), &st) == 0 || errno != ENOENT ||
        rename(candidate.c_str(), destination.c_str()) != 0) return false;
    previous_path = std::move(former);
    selected.relative_path = relative;
    selected.mtime = mtime;
    // If this metadata refresh fails, OpenImpl can retry it. The record remains at the
    // new key with its original data and identity; do not delete or roll it back.
    if (!SdDataWriteBookMetadata(destination, selected)) {
        ESP_LOGW(SdData_TAG, "operation=recover_external_move stage=refresh_identity result=deferred");
    }
    ESP_LOGI(SdData_TAG, "operation=recover_external_move result=ok");
    return true;
} catch (const std::bad_alloc&) {
    ESP_LOGW(SdData_TAG, "operation=recover_external_move result=no_memory");
    return !previous_path.empty();
}

void SdDataLearnBookSizes() try {
    std::vector<std::string> groups;
    unsigned mount = 0;
    {
        SdAccessTransaction access;
        std::lock_guard<std::mutex> lock(s_book_records);
        if (!access || SdAccessIsQuiescing() || SdDataSizesOfCard().whole) return;
        mount = SdAccessMountGeneration();
        std::unique_ptr<DIR, decltype(&closedir)> root(opendir(SD_PATH_BOOK_STATE), &closedir);
        if (!root) return;
        for (;;) {
            errno = 0;
            const auto* entry = readdir(root.get());
            if (!entry) { if (errno != 0) return; break; }
            const std::string name = entry->d_name;
            if (name == "." || name == ".." || !SdIsValidFileName(name.c_str())) continue;
            // As the search for a renamed book: beyond this many names it gives up, and so do we. It then has nothing to find.
            if (groups.size() >= 128) break;
            groups.push_back(name);
        }
    }
    unsigned records = 0;
    for (const auto& name : groups) {
        // One name at a time: a book that is opened meanwhile does not wait for the others.
        SdAccessTransaction access;
        std::lock_guard<std::mutex> lock(s_book_records);
        if (!access || SdAccessIsQuiescing() || mount != SdAccessMountGeneration()) return;
        const auto group = std::string(SD_PATH_BOOK_STATE) + "/" + name;
        struct stat st{};
        if (stat(group.c_str(), &st) != 0) {
            if (errno == ENOENT) continue;  // moved meanwhile: its size was noted then
            return;
        }
        if (!S_ISDIR(st.st_mode)) continue;
        std::unique_ptr<DIR, decltype(&closedir)> dir(opendir(group.c_str()), &closedir);
        if (!dir) return;
        for (;;) {
            errno = 0;
            const auto* entry = readdir(dir.get());
            if (!entry) { if (errno != 0) return; break; }
            const std::string key = entry->d_name;
            if (key.size() != 64 || std::strspn(key.c_str(), "0123456789abcdef") != 64) continue;
            SdBookRecord record;
            if (SdDataReadBookRecord(group + "/" + key, record) == SdBookRecordStatus::Ok) {
                SdDataNoteSize(record.file_size);
                SdDataNoteDigest(record);
            }
            ++records;
        }
        vTaskDelay(1);
    }
    std::lock_guard<std::mutex> lock(s_book_records);
    auto& known = SdDataSizesOfCard();
    if (known.mount == mount && mount == SdAccessMountGeneration()) known.whole = true;
    ESP_LOGI(SdData_TAG, "operation=learn_books names=%u records=%u", static_cast<unsigned>(groups.size()), records);
} catch (const std::bad_alloc&) {
    ESP_LOGW(SdData_TAG, "operation=learn_books result=no_memory");
}

bool SdDataCompleteBookRecord(const char* book, const std::function<bool()>& stop) try {
    std::string relative;
    if (!SdDataRelative(book, SD_PATH_BOOKS, relative)) return false;
    const auto directory = SdDataRecordDirectory(relative, SdDataKey(relative));
    const auto same = [](const SdBookRecord& a, const SdBookRecord& b) {
        return a.key == b.key && a.relative_path == b.relative_path && a.fingerprint == b.fingerprint &&
               a.file_size == b.file_size && a.mtime == b.mtime && a.full_fingerprint == b.full_fingerprint;
    };
    const auto is_file_of = [book](const SdBookRecord& record) {
        struct stat st{};
        return stat(book, &st) == 0 && S_ISREG(st.st_mode) && static_cast<uint64_t>(st.st_size) == record.file_size &&
               st.st_mtime == record.mtime;
    };
    SdBookRecord record;
    {
        SdAccessTransaction access;
        std::lock_guard<std::mutex> lock(s_book_records);
        if (!access || SdDataReadBookRecord(directory, record) != SdBookRecordStatus::Ok) return false;
        if (!record.full_fingerprint.empty() || record.file_size <= 3072) return true;
        if (record.relative_path != relative || !is_file_of(record)) return false;
    }
    // The file is read without the lock: another book may be opened, and its record written, meanwhile.
    const int64_t started_us = esp_timer_get_time();
    std::string full;
    {
        SdAccessTransaction access;
        if (!access) return false;
        full = SdDataFullFingerprint(book, record.file_size, stop);
    }
    if (full.empty()) return false;
    SdAccessTransaction access;
    std::lock_guard<std::mutex> lock(s_book_records);
    SdBookRecord now;
    if (!access || SdAccessIsQuiescing() || SdDataReadBookRecord(directory, now) != SdBookRecordStatus::Ok ||
        !same(now, record) || !is_file_of(record)) {
        return false;
    }
    now.full_fingerprint = std::move(full);
    const bool ok = SdDataWriteBookMetadata(directory, now);
    ESP_LOGI(SdData_TAG, "operation=complete_book result=%s ms=%d", ok ? "ok" : "failed",
             static_cast<int>((esp_timer_get_time() - started_us) / 1000));
    return ok;
} catch (const std::bad_alloc&) {
    return false;
}

bool SdDataHasUndigestedBooks() {
    std::lock_guard<std::mutex> lock(s_book_records);
    return !SdDataSizesOfCard().undigested.empty();
}

void SdDataCompleteBookRecords(const std::function<bool()>& stop) try {
    const int64_t started_us = esp_timer_get_time();
    unsigned done = 0, dropped = 0;
    for (;;) {
        if ((stop && stop()) || SdAccessIsQuiescing()) break;
        std::string relative;
        unsigned mount = 0;
        {
            std::lock_guard<std::mutex> lock(s_book_records);
            auto& known = SdDataSizesOfCard();
            if (known.undigested.empty()) break;
            relative = known.undigested.front();
            mount = known.mount;
        }
        const auto book = std::string(SD_PATH_BOOKS) + "/" + relative;
        const bool ok = SdDataCompleteBookRecord(book.c_str(), stop);
        if (!ok && ((stop && stop()) || SdAccessIsQuiescing())) break;  // tried again next time
        std::lock_guard<std::mutex> lock(s_book_records);
        auto& known = SdDataSizesOfCard();
        if (known.mount != mount) break;
        // Done, or not to be done: the book is gone or changed, and its next opening writes the record again.
        const auto found = std::find(known.undigested.begin(), known.undigested.end(), relative);
        if (found != known.undigested.end()) known.undigested.erase(found);
        ++(ok ? done : dropped);
    }
    if (done || dropped) {
        ESP_LOGI(SdData_TAG, "operation=complete_books done=%u dropped=%u ms=%d", done, dropped,
                 static_cast<int>((esp_timer_get_time() - started_us) / 1000));
    }
} catch (const std::bad_alloc&) {
}

// Could this file hold the place or the bookmarks of the book `stem`? FAT does not tell capital letters apart. For letters
// beyond ASCII that is not worked out here: then every such file counts.
static bool SdDataMayBeReadingFile(const std::string& name, const std::string& stem) {
    const auto fold = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 'a' - 'A') : c; };
    const auto same = [&](size_t at, const char* text, size_t size) {
        for (size_t i = 0; i < size; ++i) {
            if (fold(name[at + i]) != fold(text[i])) {
                return false;
            }
        }
        return true;
    };
    for (const auto* suffix : kReadingSuffixes) {
        for (const auto* tail : kRecoveryTails) {
            const std::string ending = std::string(suffix) + tail;
            if (name.size() <= ending.size() || !same(name.size() - ending.size(), ending.c_str(), ending.size())) {
                continue;
            }
            if (std::any_of(stem.begin(), stem.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x80; }) ||
                (name.size() == stem.size() + ending.size() && same(0, stem.c_str(), stem.size()))) {
                return true;
            }
        }
    }
    return false;
}

bool SdDataBookIsNew(const char* book) try {
    constexpr unsigned kMaxNames = 4096;
    SdAccessTransaction access;
    if (!access || SdAccessIsQuiescing()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(s_book_records);
    std::string relative;
    if (!SdDataRelative(book, SD_PATH_BOOKS, relative)) {
        return false;
    }
    const auto key = SdDataKey(relative);
    const auto directory = SdDataRecordDirectory(relative, key);
    struct stat st{};
    // A folder of its own, even one without a complete record, is looked at in the usual way.
    if (directory.empty() || stat(directory.c_str(), &st) == 0 || errno != ENOENT) {
        return false;
    }
    const std::string path = book;
    const auto slash = path.find_last_of('/');
    const std::string root = SD_PATH_BOOK_STATE;
    const struct {
        std::string folder, stem;
    } places[] = {{path.substr(0, slash), path.substr(slash + 1)}, {root + "/" + key.substr(0, 1), key}, {root, key}};
    unsigned names = 0;
    for (const auto& place : places) {
        errno = 0;
        std::unique_ptr<DIR, decltype(&closedir)> dir(opendir(place.folder.c_str()), &closedir);
        if (!dir) {
            if (errno == ENOENT) {
                continue;
            }
            return false;
        }
        for (;;) {
            errno = 0;
            const auto* entry = readdir(dir.get());
            if (!entry) {
                if (errno != 0) {
                    return false;
                }
                break;
            }
            if (++names > kMaxNames || SdAccessIsQuiescing() || SdDataMayBeReadingFile(entry->d_name, place.stem)) {
                return false;
            }
        }
    }
    return true;
} catch (const std::bad_alloc&) {
    return false;
}

bool SdDataPrepareBookRecord(const char* book, uint64_t size, bool import_progress, bool import_bookmarks,
                             bool& matched_fingerprint) {
    matched_fingerprint = false;
    SdAccessTransaction access;
    std::lock_guard<std::mutex> lock(s_book_records);
    std::string relative;
    if (!access || !SdDataRelative(book, SD_PATH_BOOKS, relative)) {
        return false;
    }
    const auto key = SdDataKey(relative);
    const auto directory = SdDataRecordDirectory(relative, key);
    struct stat source_stat{};
    if (stat(book, &source_stat) != 0 || static_cast<uint64_t>(source_stat.st_size) != size) {
        ESP_LOGE(SdData_TAG, "operation=prepare_book stage=source_identity errno=%d", errno);
        return false;
    }
    SdBookRecord previous;
    const auto metadata = SdDataReadBookRecord(directory, previous);
    if (metadata == SdBookRecordStatus::Invalid) {
        ESP_LOGE(SdData_TAG, "operation=prepare_book stage=metadata result=invalid");
        return false;
    }
    const bool existing = metadata == SdBookRecordStatus::Ok;
    const auto fingerprint = SdDataBookFingerprint(book, size);
    if (directory.empty() || fingerprint.empty()) {
        ESP_LOGW(SdData_TAG, "operation=prepare_book stage=fingerprint result=unavailable");
        return !existing;
    }
    if (existing) {
        bool same = previous.fingerprint == fingerprint;
        if (same && !previous.full_fingerprint.empty() && previous.mtime != source_stat.st_mtime) {
            const auto full = SdDataFullFingerprint(book, size);
            if (full.empty()) return false;
            same = full == previous.full_fingerprint;
        }
        if (same) {
            // Monoleaf: a record without the digest of the whole file gets it from SdDataCompleteBookRecord.
            if (previous.relative_path != relative || previous.mtime != source_stat.st_mtime) {
                // 内容一致时刷新文件身份，也修复移动后尚未提交的路径。
                previous.relative_path = relative;
                previous.mtime = source_stat.st_mtime;
                if (!SdDataWriteBookMetadata(directory, previous)) {
                    ESP_LOGW(SdData_TAG, "operation=prepare_book stage=refresh_identity result=failed");
                }
            }
            matched_fingerprint = true;
            return true;
        }
        const auto archive = directory + "-" + previous.key;
        if (rename(directory.c_str(), archive.c_str()) != 0) {
            ESP_LOGE(SdData_TAG, "operation=prepare_book stage=archive errno=%d", errno);
            return false;
        }
    }
    std::vector<std::string> copied;
    const auto migrate = [&]() {
        struct stat had{};
        const bool made = stat(directory.c_str(), &had) != 0 && errno == ENOENT;  // then nothing can be left in it
        if (!SdDataEnsureParent(directory) || !SdEnsureDir(directory.c_str())) {
            return false;
        }
        if (!existing) {
            for (const auto* suffix : kReadingSuffixes) {
                const bool import = suffix[1] == 'p' ? import_progress : import_bookmarks;
                const auto source = import ? SdDataBookPath(book, suffix) : std::string{};
                if (import && source.empty()) {
                    return false;
                }
                const auto target = SdDataRecordFile(directory, suffix);
                for (const auto* tail : kRecoveryTails) {
                    bool inspected = true;
                    const auto old = source.empty() ? std::string{} : source + tail;
                    const bool present = !old.empty() && SdDataExists(old, &inspected);
                    const auto candidate = target + tail;
                    if (!inspected) {
                        return false;
                    }
                    if (present) {
                        if (!SdDataCopyBookRecord(old, candidate)) {
                            return false;
                        }
                        copied.push_back(old);
                    } else if (!made && unlink(candidate.c_str()) != 0 && errno != ENOENT) {
                        // 未提交迁移可能留下目标文件，缺少源文件时不能将其纳入新记录。
                        return false;
                    }
                }
            }
        }
        // Monoleaf: the digest of the whole file comes later, from SdDataCompleteBookRecord: reading a book of some
        // megabytes to its end took longer than all the rest of opening it.
        return SdDataWriteBookMetadata(directory,
                                       {SdDataNewBookKey(), relative, fingerprint, size, source_stat.st_mtime, {}});
    };
    if (!migrate()) {
        ESP_LOGW(SdData_TAG, "operation=prepare_book stage=migrate errno=%d; legacy records retained", errno);
        bool checked = true;
        return !existing && !SdDataHasBookMetadata(directory, &checked) && checked;
    }
    for (const auto& path : copied) {
        if (unlink(path.c_str()) != 0 && errno != ENOENT) {
            ESP_LOGW(SdData_TAG, "operation=prepare_book stage=cleanup errno=%d", errno);
        }
    }
    return true;
}

static bool SdDataPreserveSidecar(const std::string& source, const std::string& target) {
    bool checked = true;
    const bool exists = SdDataExists(target, &checked);
    if (exists) {
        errno = EEXIST;
    } else if (checked && SdDataEnsureParent(target) &&
        rename(source.c_str(), target.c_str()) == 0) {
        return true;
    }
    ESP_LOGW(SdData_TAG, "operation=preserve_book stage=move_sidecar errno=%d", errno);
    return false;
}

bool SdDataPreserveBookSidecars(const char* book) {
    std::lock_guard<std::mutex> lock(s_book_records);
    std::string relative;
    if (!SdDataRelative(book, SD_PATH_BOOKS, relative)) {
        return false;
    }
    const auto key = SdDataKey(relative);
    if (key.empty()) {
        return false;
    }
    for (const auto* suffix : kReadingSuffixes) {
        const auto source = SdDataLegacyBookPath(book, suffix);
        const auto target = SdDataStoredPath(SD_PATH_BOOK_STATE, key, suffix);
        for (const auto* tail : kRecoveryTails) {
            bool checked = true;
            const bool present = SdDataExists(source + tail, &checked);
            if (!checked || (present && !SdDataPreserveSidecar(source + tail, target + tail))) {
                return false;
            }
        }
    }
    return true;
}

bool SdDataPreserveOrphanBookSidecar(const char* path, bool& preserved) {
    preserved = false;
    std::string relative;
    if (!SdDataRelative(path, SD_PATH_BOOKS, relative)) {
        return true;
    }
    for (const auto* suffix : kReadingSuffixes) {
        for (const auto* tail : kRecoveryTails) {
            const auto ending = std::string(suffix) + tail;
            if (!SdDataEnds(relative, ending.c_str())) {
                continue;
            }
            const auto book = relative.substr(0, relative.size() - ending.size());
            if (!SdDataBook(book)) {
                return true;
            }
            const auto key = SdDataKey(book);
            if (key.empty()) {
                return false;
            }
            std::lock_guard<std::mutex> lock(s_book_records);
            preserved = SdDataPreserveSidecar(path, SdDataStoredPath(SD_PATH_BOOK_STATE, key, suffix) + tail);
            return preserved;
        }
    }
    return true;
}

std::string SdDataWallpaperMetaPath(const char* wallpaper) {
    std::string relative;
    if (!SdDataRelative(wallpaper, SD_PATH_WALLPAPER, relative)) {
        return {};
    }
    bool ok = true;
    for (const auto* suffix : {".meta.json", ".meta"}) {
        const std::string old = std::string(wallpaper) + suffix;
        const bool present = SdDataHasData(old, false, ok);
        if (!ok) {
            return {};
        }
        if (present) {
            return old;
        }
    }
    return SdDataSelectStoredPath(SD_PATH_WALLPAPER_META, SdDataKey(relative), ".json");
}

std::string SdDataBookWorkPath(const char* kind, unsigned id) {
    if (!SdEnsureDirectory(SD_PATH_BOOK_WORK)) {
        ESP_LOGE(SdData_TAG, "book work directory unavailable errno=%d", errno);
        return {};
    }
    return std::string(SD_PATH_BOOK_WORK) + "/" + kind + "-" + std::to_string(id) + ".tmp";
}

void SdDataPrepare() try {
    SdDataCounts counts;
    if (!SdEnsureAppLayout()) {
        ESP_LOGE(SdData_TAG, "storage layout unavailable");
        return;
    }
    // 旧解码器工作文件不再产生，挂载后仅清理其受限前缀。
    SdDataCleanWorkFiles(SD_PATH_WALLPAPER_TEMP, "pj-");
    // 活动下载和图片处理缓存由所属模块清理；这里只维护分页工作文件和原图备份。
    SdDataWalk(
        SD_PATH_BOOK_WORK,
        [&](const std::string& path) {
            if (SdDataWorkName(path.substr(path.find_last_of('/') + 1))) {
                SdDataRemove(path, counts);
            }
        },
        counts, false);
    // 保留覆盖保存中断后的原图恢复，避免工作缓存清理丢失唯一原图。
    SdDataWalk(
        SD_PATH_WALLPAPER_BACKUP,
        [&](const std::string& path) {
            const auto name = path.substr(path.find_last_of('/') + 1);
            if (!SdIsValidFileName(name.c_str())) {
                return;
            }
            const auto image = std::string(SD_PATH_WALLPAPER) + "/" + name;
            if (SdDataExists(image)) {
                SdDataRemove(path, counts);
            } else {
                SdDataRelocateFile(path, image, counts);
            }
        },
        counts);
    if (counts.failed) {
        ESP_LOGW(SdData_TAG, "storage work cleanup incomplete failed=%u", counts.failed);
    }
} catch (const std::bad_alloc&) {
    ESP_LOGE(SdData_TAG, "storage work cleanup interrupted: no memory");
}

bool SdDataCleanWorkFiles(const char* root, const char* prefix) try {
    if (!root || !prefix) {
        return false;
    }
    SdDataCounts counts;
    SdDataWalk(
        root,
        [&](const std::string& path) {
            if (SdDataHexWorkName(path.substr(path.find_last_of('/') + 1), prefix)) {
                SdDataRemove(path, counts);
            }
        },
        counts, false);
    return counts.failed == 0;
} catch (const std::bad_alloc&) {
    ESP_LOGE(SdData_TAG, "work cleanup interrupted: no memory");
    return false;
}

bool SdDataDeleteBookData(const char* book) {
    std::string relative;
    if (!SdDataRelative(book, SD_PATH_BOOKS, relative)) {
        return false;
    }
    const auto key = SdDataKey(relative);
    if (key.empty()) {
        return false;
    }
    SdDataCounts counts;
    for (const auto* suffix : kSdDataCacheSuffixes) {
        if (SdDataEnds(suffix, ".tmp")) {
            continue;
        }
        for (const bool sharded : {true, false}) {
            const auto candidate = SdDataStoredPath(SdDataBookRoot(suffix), key, suffix, sharded);
            for (const auto* tail : {"", ".tmp", ".previous", ".tmp.previous"}) {
                SdDataRemove(candidate + tail, counts);
            }
        }
        if (!SdDataIsCover(suffix)) {
            const auto legacy = SdDataLegacyBookPath(book, suffix);
            for (const auto* tail : {"", ".tmp", ".previous"}) {
                SdDataRemove(legacy + tail, counts);
            }
        }
    }
    SdDataRemove(std::string(book) + ".tmp", counts);
    const auto cover = SdDataLegacyBookPath(book, ".a2l8");
    bool ok = true;
    const auto mono = SdDataLegacyBookPath(book, ".a2i1");
    const bool have_cover = SdDataExists(cover, &ok) || SdDataExists(mono, &ok) || SdDataExists(cover + ".tmp", &ok) ||
                            SdDataExists(mono + ".tmp", &ok);
    if (!ok) {
        ++counts.failed;
    }
    if (ok && have_cover) {
        const auto stem = cover.substr(0, cover.size() - 5);
        bool shared = false;
        for (const auto* suffix : {".txt", ".epub", ".ebook", ".epu", ".ebo"}) {
            shared |= SdDataExists(stem + suffix, &ok);
        }
        if (!ok) {
            ++counts.failed;
        }
        if (ok && !shared) {
            for (const auto* suffix : {".a2l8", ".a2i1"}) {
                const auto path = SdDataLegacyBookPath(book, suffix);
                SdDataRemove(path, counts);
                SdDataRemove(path + ".tmp", counts);
            }
        }
    }
    // 带未知会话编号的旧工作文件由所属目录删除处理，单书删除不遍历书籍目录。
    return counts.failed == 0;
}

bool SdDataDeleteWallpaperData(const char* wallpaper) {
    std::string relative;
    if (!SdDataRelative(wallpaper, SD_PATH_WALLPAPER, relative)) {
        return false;
    }
    const auto key = SdDataKey(relative);
    if (key.empty()) {
        return false;
    }
    SdDataCounts counts;
    for (const bool sharded : {true, false}) {
        const auto path = SdDataStoredPath(SD_PATH_WALLPAPER_META, key, ".json", sharded);
        for (const auto* tail : {"", ".tmp", ".previous"}) {
            SdDataRemove(path + tail, counts);
        }
    }
    for (const auto* suffix : {".meta.json", ".meta"}) {
        const auto legacy = std::string(wallpaper) + suffix;
        SdDataRemove(legacy, counts);
        SdDataRemove(legacy + ".tmp", counts);
    }
    return counts.failed == 0;
}

static void SdDataRelocateReadingFiles(const std::string& original, const std::string& destination,
                                      const std::string& source_key, const std::string& target_key,
                                      bool preflight, SdDataCounts& counts) {
    for (const auto* suffix : kReadingSuffixes) {
        const auto old_sidecar = preflight ? std::string{} : SdDataLegacyBookPath(original.c_str(), suffix);
        const auto new_sidecar = SdDataLegacyBookPath(destination.c_str(), suffix);
        bool checked = true;
        for (const auto* tail : kRecoveryTails) {
            for (const bool sharded : {true, false}) {
                const auto target = SdDataStoredPath(SD_PATH_BOOK_STATE, target_key, suffix, sharded) + tail;
                if (!preflight) {
                    SdDataRelocateFile(SdDataStoredPath(SD_PATH_BOOK_STATE, source_key, suffix, sharded) + tail,
                                       target, counts);
                } else if (SdDataExists(target, &checked) || !checked) {
                    ++counts.failed;
                    return;
                }
            }
            if (preflight) {
                if (SdDataExists(new_sidecar + tail, &checked) || !checked) {
                    ++counts.failed;
                    return;
                }
            } else {
                SdDataRelocateFile(old_sidecar + tail, new_sidecar + tail, counts);
            }
        }
    }
}

bool SdDataRelocate(const char* from, const char* to, bool rollback) try {
    std::lock_guard<std::mutex> lock(s_book_records);
    SdDataCounts counts;
    struct stat st{};
    if (stat(to, &st)) {
        ESP_LOGE(SdData_TAG, "auxiliary relocation inspect failed errno=%d", errno);
        return false;
    }
    const auto destination_length = std::strlen(to);
    auto relocate = [&](const std::string& destination, bool preflight) {
        std::string relative, original_relative;
        const bool book = SdDataBook(destination) && SdDataRelative(destination.c_str(), SD_PATH_BOOKS, relative);
        if (preflight && !book) {
            return;
        }
        const char* root = book ? SD_PATH_BOOKS : SD_PATH_WALLPAPER;
        if (!book && !SdDataRelative(destination.c_str(), root, relative)) {
            return;
        }
        const auto target_key = SdDataKey(relative);
        if (target_key.empty()) {
            ++counts.failed;
            return;
        }
        if (preflight) {
            bool checked = true;
            if (SdDataHasBookMetadata(SdDataRecordDirectory(relative, target_key), &checked) || !checked) {
                ++counts.failed;
            } else {
                SdDataRelocateReadingFiles({}, destination, {}, target_key, true, counts);
            }
            return;
        }
        const auto original = std::string(from) + destination.substr(destination_length);
        if (!SdDataRelative(original.c_str(), root, original_relative)) {
            return;
        }
        const auto source_key = SdDataKey(original_relative);
        if (source_key.empty()) {
            ++counts.failed;
            return;
        }
        if (book) {
            const auto source_record = SdDataRecordDirectory(original_relative, source_key);
            const auto target_record = SdDataRecordDirectory(relative, target_key);
            const bool same_name = original_relative.substr(original_relative.find_last_of('/') + 1) ==
                                   relative.substr(relative.find_last_of('/') + 1);
            bool move_reading_records = same_name;
            if (same_name && SdDataHasBookMetadata(source_record)) {
                SdBookRecord record;
                struct stat source{};
                if (SdDataReadBookRecord(source_record, record) != SdBookRecordStatus::Ok ||
                    stat(destination.c_str(), &source) != 0) {
                    ++counts.failed;
                    ESP_LOGE(SdData_TAG, "operation=move_book stage=source_identity errno=%d", errno);
                    return;
                }
                const auto fingerprint = SdDataBookFingerprint(destination.c_str(), source.st_size);
                if (fingerprint.empty()) {
                    ++counts.failed;
                    ESP_LOGE(SdData_TAG, "operation=move_book stage=fingerprint result=unavailable");
                    return;
                }
                move_reading_records = fingerprint == record.fingerprint;
                if (move_reading_records) {
                    if (!SdDataEnsureParent(target_record) || SdDataHasBookMetadata(target_record) ||
                        rename(source_record.c_str(), target_record.c_str()) != 0) {
                        ++counts.failed;
                        ESP_LOGE(SdData_TAG, "operation=move_book stage=record errno=%d", errno);
                        return;
                    }
                    record.relative_path = relative;
                    record.mtime = source.st_mtime;
                    if (!SdDataWriteBookMetadata(target_record, record)) {
                        if (rename(target_record.c_str(), source_record.c_str()) != 0) {
                            ESP_LOGE(SdData_TAG, "operation=move_book stage=rollback errno=%d", errno);
                        } else {
                            record.relative_path = original_relative;
                            if (!SdDataWriteBookMetadata(source_record, record)) {
                                ESP_LOGE(SdData_TAG, "operation=move_book stage=restore_metadata result=failed");
                            }
                        }
                        ++counts.failed;
                        return;
                    }
                }
            }
            if (move_reading_records) {
                SdDataRelocateReadingFiles(original, destination, source_key, target_key, false, counts);
            }
            for (const auto* suffix : kSdDataCacheSuffixes) {
                for (const bool sharded : {true, false}) {
                    SdDataRelocateFile(SdDataStoredPath(SdDataBookRoot(suffix), source_key, suffix, sharded),
                                       SdDataStoredPath(SdDataBookRoot(suffix), target_key, suffix, sharded), counts);
                }
                SdDataRelocateFile(SdDataLegacyBookPath(original.c_str(), suffix),
                                   SdDataLegacyBookPath(destination.c_str(), suffix), counts);
            }
        } else {
            for (const bool sharded : {true, false}) {
                SdDataRelocateFile(SdDataStoredPath(SD_PATH_WALLPAPER_META, source_key, ".json", sharded),
                                   SdDataStoredPath(SD_PATH_WALLPAPER_META, target_key, ".json", sharded), counts);
            }
            for (const auto* suffix : {".meta", ".meta.json"}) {
                SdDataRelocateFile(original + suffix, destination + suffix, counts);
            }
        }
    };
    auto visit_destination = [&](bool preflight) {
        if (S_ISDIR(st.st_mode)) {
            SdDataWalk(to, [&](const std::string& path) { relocate(path, preflight); }, counts);
        } else {
            relocate(to, preflight);
        }
    };
    if (!rollback && (!std::strncmp(to, SD_PATH_BOOKS "/", sizeof(SD_PATH_BOOKS)) || !std::strcmp(to, SD_PATH_BOOKS))) {
        // 先检查整个目录，避免发现冲突前已移动部分记录。
        visit_destination(true);
        if (counts.failed) {
            ESP_LOGW(SdData_TAG, "operation=move_book stage=check_destination result=unavailable");
            errno = EEXIST;
            return false;
        }
    }
    visit_destination(false);
    if (counts.failed) {
        errno = EIO;
    }
    return !counts.failed;
} catch (const std::bad_alloc&) {
    ESP_LOGE(SdData_TAG, "auxiliary relocation failed: no memory");
    errno = ENOMEM;
    return false;
}
