/**
 * @file monoleaf_epub_import.cc
 * @brief Monoleaf: quét .epub khắp thẻ nhớ và chuyển vào metalio/e-ink/books; phông .ttf/.otf vào fonts_ttf.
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
#include "business/reader/monoleaf_library_groups.h"
#include "infra/storage/sd_paths.h"
#include "sysmgmt/tasks/task_executor.h"

static constexpr const char* kTag = "MonoleafImport";
static constexpr int kMaxDepth = 6;            // đủ sâu cho thư mục kiểu Tác giả/Bộ/Tập
static constexpr size_t kMaxEntries = 20000;   // chặn trên số mục duyệt cho thẻ rất đầy
static constexpr size_t kMaxImportsPerScan = 500;

static std::atomic<bool> s_running{false};
static std::atomic<int64_t> s_last_scan_us{0};
static std::atomic<unsigned> s_last_generation{~0u};

static bool EndsWith(const char* name, const char* ext) {
    const size_t n = std::strlen(name);
    const size_t e = std::strlen(ext);
    return n > e && strcasecmp(name + n - e, ext) == 0;
}

static bool EndsWithEpub(const char* name) {
    return EndsWith(name, ".epub");
}

static bool IsFontFile(const char* name) {
    return EndsWith(name, ".ttf") || EndsWith(name, ".otf");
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

/** @brief Chọn tên đích chưa tồn tại trong dir: "Tên.epub", "Tên (2).epub", … */
static std::string FreeTarget(const char* dir_path, const std::string& name) {
    const std::string dir = std::string(dir_path) + "/";
    if (!Exists(dir + name)) {
        return dir + name;
    }
    const size_t dot = name.find_last_of('.');
    const std::string stem = dot == std::string::npos ? name : name.substr(0, dot);
    const std::string ext = dot == std::string::npos ? std::string() : name.substr(dot);
    for (int i = 2; i < 1000; ++i) {
        std::string candidate = dir + stem + " (" + std::to_string(i) + ")" + ext;
        if (!Exists(candidate)) {
            return candidate;
        }
    }
    return {};
}

// Retain personal folder names when importing books from outside the canonical
// books directory. Existing canonical files and their reading state are untouched.
static std::string ImportTargetDirectory(const std::string& source) {
    const auto relative=ml_library::ImportFolder(source,SD_MOUNT_POINT);
    std::string dir=SD_PATH_BOOKS;
    if(relative.empty())return dir;
    if(!SdIsValidRelativePath(relative.c_str(),SD_WEB_PATH_CAPACITY-1))return {};
    size_t pos=0;
    while(pos<relative.size()){
        const auto slash=relative.find('/',pos);
        dir+="/"+relative.substr(pos,slash==std::string::npos?std::string::npos:slash-pos);
        if(dir.size()>=SD_FILE_PATH_CAPACITY||!SdEnsureDir(dir.c_str()))return {};
        if(slash==std::string::npos)break;
        pos=slash+1;
    }
    return dir;
}
static int s_fonts_moved = 0;

static int Scan() {
    SdAccessTransaction transaction;
    if (!transaction || SdAccessIsQuiescing() || !SdCardManager::GetInstance().IsMounted()) {
        return -1;
    }
    mkdir(SD_PATH_BOOKS, 0775);  // có sẵn thì bỏ qua (EEXIST)
    s_fonts_moved = 0;

    struct Pending {
        std::string path;
        int depth;
    };
    std::vector<Pending> stack{{SD_MOUNT_POINT, 0}};
    std::vector<std::pair<std::string, std::string>> found;  // đường dẫn đầy đủ, tên file
    std::vector<std::pair<std::string, std::string>> fonts;  // .ttf/.otf ngoài thư mục phông của máy
    // Phông .ttf/.otf chép nhầm vào metalio/e-ink/fonts (thư mục của .ef) cũng được chuyển sang fonts_ttf.
    if (DIR* dir = opendir(SD_PATH_FONTS)) {
        while (dirent* entry = readdir(dir)) {
            if (entry->d_type != DT_DIR && entry->d_name[0] != '.' && IsFontFile(entry->d_name)) {
                fonts.emplace_back(std::string(SD_PATH_FONTS) + "/" + entry->d_name, entry->d_name);
            }
        }
        closedir(dir);
    }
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
            } else if (name[0] != '.' && IsFontFile(name) && fonts.size() < 200) {
                fonts.emplace_back(std::move(full), name);
            }
        }
        closedir(dir);
    }

    int moved = 0;
    for (const auto& [from, name] : found) {
        if(SdAccessIsQuiescing())break;
        const auto dir=ImportTargetDirectory(from);
        if(dir.empty())continue;
        const std::string to = FreeTarget(dir.c_str(), name);
        if(to.size()>=SD_FILE_PATH_CAPACITY)continue;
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
    if (!fonts.empty()) {
        mkdir(SD_APP_ROOT, 0775);
        mkdir(SD_PATH_FONT_SRC, 0775);
    }
    for (const auto& [from, name] : fonts) {
        const std::string to = FreeTarget(SD_PATH_FONT_SRC, name);
        if (!to.empty() && rename(from.c_str(), to.c_str()) == 0) {
            ++s_fonts_moved;
            ESP_LOGI(kTag, "font %s -> %s", from.c_str(), to.c_str());
        } else {
            ESP_LOGW(kTag, "font move failed %s errno=%d", from.c_str(), errno);
        }
    }
    ESP_LOGI(kTag, "scan visited=%u found=%u moved=%d", static_cast<unsigned>(visited),
             static_cast<unsigned>(found.size()), moved);
    return moved;
}

bool MonoleafScheduleEpubImport(uint32_t min_interval_ms, void (*on_imported)(int books, int fonts)) {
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
            }
            if ((moved > 0 || s_fonts_moved > 0) && on_imported != nullptr) {
                on_imported(moved, s_fonts_moved);
            }
        },
        TaskDomain::Storage);
    if (!scheduled) {
        s_running.store(false);
    }
    return scheduled;
}
