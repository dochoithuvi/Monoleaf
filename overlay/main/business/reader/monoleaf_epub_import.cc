/**
 * @file monoleaf_epub_import.cc
 * @brief Monoleaf: quét .epub khắp thẻ nhớ và chuyển vào metalio/e-ink/books.
 */
#include "business/reader/monoleaf_epub_import.h"

#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>
#include <esp_log.h>
#include <esp_timer.h>
#include "boards/common/storage/SdCardManager.hpp"
#include "boards/common/storage/sd_access.h"
#include "business/reader/book_library.h"
#include "infra/storage/sd_paths.h"
#include "sysmgmt/tasks/task_executor.h"

static constexpr const char* kTag = "MonoleafImport";
static constexpr int kMaxDepth = 6;            // đủ sâu cho thư mục kiểu Tác giả/Bộ/Tập
static constexpr size_t kMaxEntries = 20000;   // chặn trên số mục duyệt cho thẻ rất đầy
static constexpr size_t kMaxImportsPerScan = 500;

static std::atomic<bool> s_running{false};
static std::atomic<int64_t> s_last_scan_us{0};
static std::atomic<unsigned> s_last_generation{~0u};

static bool EndsWithEpub(const char* name) {
    const size_t n = std::strlen(name);
    if (n < 6) {
        return false;
    }
    const char* ext = name + n - 5;
    return ext[0] == '.' && std::tolower(static_cast<unsigned char>(ext[1])) == 'e' &&
           std::tolower(static_cast<unsigned char>(ext[2])) == 'p' &&
           std::tolower(static_cast<unsigned char>(ext[3])) == 'u' &&
           std::tolower(static_cast<unsigned char>(ext[4])) == 'b';
}

static bool SkipDirectory(const std::string& parent, const char* name) {
    if (name[0] == '.' || name[0] == '$') {
        return true;  // ẩn, thùng rác của Windows/macOS (.Trashes, .Spotlight-V100, $RECYCLE.BIN)
    }
    static const char* kSkip[] = {"System Volume Information", "LOST.DIR", "Android", "FOUND.000"};
    for (const char* skip : kSkip) {
        if (strcasecmp(name, skip) == 0) {
            return true;
        }
    }
    // Toàn bộ dữ liệu của máy (sách đã có, phông, bộ nhớ đệm, cài đặt) nằm dưới metalio/.
    return parent == SD_MOUNT_POINT && strcasecmp(name, "metalio") == 0;
}

static bool Exists(const std::string& path) {
    struct stat st{};
    return stat(path.c_str(), &st) == 0;
}

/** @brief Chọn tên đích chưa tồn tại: "Tên.epub", "Tên (2).epub", … */
static std::string FreeTarget(const std::string& name) {
    const std::string dir = std::string(SD_PATH_BOOKS) + "/";
    if (!Exists(dir + name)) {
        return dir + name;
    }
    const size_t dot = name.size() - 5;
    const std::string stem = name.substr(0, dot);
    const std::string ext = name.substr(dot);
    for (int i = 2; i < 1000; ++i) {
        std::string candidate = dir + stem + " (" + std::to_string(i) + ")" + ext;
        if (!Exists(candidate)) {
            return candidate;
        }
    }
    return {};
}

static int Scan() {
    SdAccessTransaction transaction;
    if (!transaction || SdAccessIsQuiescing() || !SdCardManager::GetInstance().IsMounted()) {
        return -1;
    }
    mkdir(SD_PATH_BOOKS, 0775);  // có sẵn thì bỏ qua (EEXIST)

    struct Pending {
        std::string path;
        int depth;
    };
    std::vector<Pending> stack{{SD_MOUNT_POINT, 0}};
    std::vector<std::pair<std::string, std::string>> found;  // đường dẫn đầy đủ, tên file
    size_t visited = 0;
    while (!stack.empty() && visited < kMaxEntries && found.size() < kMaxImportsPerScan) {
        if (SdAccessIsQuiescing()) {
            return -1;  // đang tháo thẻ / chuyển sang ổ USB / vào chờ
        }
        const Pending current = stack.back();
        stack.pop_back();
        DIR* dir = opendir(current.path.c_str());
        if (dir == nullptr) {
            continue;
        }
        while (dirent* entry = readdir(dir)) {
            if (++visited >= kMaxEntries) {
                break;
            }
            const char* name = entry->d_name;
            if (std::strcmp(name, ".") == 0 || std::strcmp(name, "..") == 0) {
                continue;
            }
            std::string full = current.path + "/" + name;
            if (entry->d_type == DT_DIR) {
                if (current.depth < kMaxDepth && !SkipDirectory(current.path, name)) {
                    stack.push_back({std::move(full), current.depth + 1});
                }
            } else if (name[0] != '.' && EndsWithEpub(name)) {  // bỏ "._Tên.epub" của macOS
                found.emplace_back(std::move(full), name);
            }
        }
        closedir(dir);
    }

    int moved = 0;
    for (const auto& [from, name] : found) {
        const std::string to = FreeTarget(name);
        if (to.empty()) {
            continue;
        }
        if (rename(from.c_str(), to.c_str()) == 0) {
            ++moved;
            ESP_LOGI(kTag, "imported %s -> %s", from.c_str(), to.c_str());
        } else {
            ESP_LOGW(kTag, "import failed %s errno=%d", from.c_str(), errno);
        }
    }
    ESP_LOGI(kTag, "scan visited=%u found=%u moved=%d", static_cast<unsigned>(visited),
             static_cast<unsigned>(found.size()), moved);
    return moved;
}

bool MonoleafScheduleEpubImport(uint32_t min_interval_ms, void (*on_imported)(int count)) {
    const unsigned generation = SdAccessMountGeneration();
    const int64_t now = esp_timer_get_time();
    const bool remounted = generation != s_last_generation.load();
    if (!remounted && now - s_last_scan_us.load() < int64_t(min_interval_ms) * 1000) {
        return false;
    }
    if (!SdCardManager::GetInstance().IsMounted() || s_running.exchange(true)) {
        return false;
    }
    const bool scheduled = TaskExecutor::Schedule(
        [generation, on_imported]() {
            struct Done {
                ~Done() { s_running.store(false); }
            } done;
            const int moved = Scan();
            if (moved < 0) {
                return;  // thẻ bận: lần mở trang chủ sau sẽ thử lại
            }
            s_last_generation.store(generation);
            s_last_scan_us.store(esp_timer_get_time());
            if (moved > 0) {
                InvalidateBookLibraryCache();
                if (on_imported != nullptr) {
                    on_imported(moved);
                }
            }
        },
        TaskDomain::Storage);
    if (!scheduled) {
        s_running.store(false);
    }
    return scheduled;
}
