/**
 * @file monoleaf_library.cc
 * @brief Monoleaf: library list screen.
 *
 * The list is read from metalio/e-ink/books on the Storage task (recently read first, then by title) and shown four
 * books per page. Page keys and the ‹ › buttons turn pages; tapping a book opens it.
 * With the One book Home style the same list is shown as nine covers per page, and groups as nine names.
 * With Settings > Home & library > List every page is rows of title, author and progress, without covers.
 */
#include "ui/home/monoleaf_library.h"
#include "assets/lang_config.h"
#include "assets/lang_plural.h"
#include "ui/home/monoleaf_cover_page.h"
#include "ui/home/monoleaf_audiobooks.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include "business/reader/epub_document.h"
#include "business/reader/book_cover_sidecar.h"
#include "business/reader/monoleaf_cover_memo.h"
#include "business/reader/monoleaf_kosync.h"
#include "business/reader/monoleaf_cover_tile.h"
#include "business/reader/monoleaf_epub_jobs.h"
#include "business/reader/list_thumbnail_cache.h"
#include "infra/image/raster_image.h"
#include "infra/monoleaf_perf.h"
#include "infra/monoleaf_status_prefs.h"
#include "ui/common/drawing/adapter/monoleaf_frame_hold.h"
#include "ui/common/drawing/rendering/epd_content_policy.h"
#include <memory>
#include <mutex>
#include <new>
#include <unordered_map>
#include <string>
#include <utility>
#include <vector>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "boards/common/storage/sd_access.h"
#include "business/reader/book_home_snapshot.h"
#include "business/reader/book_library.h"
#include "business/reader/monoleaf_library_groups.h"
#include "business/reader/book_progress_cache.h"
#include "business/reader/book_session.h"
#include "infra/storage/sd_paths.h"
#include "infra/storage/file_write.h"
#include "sysmgmt/power/power_lifecycle.h"
#include "sysmgmt/tasks/task_executor.h"
#include "ui/apps/book/book_screen.h"
#include "ui/common/drawing/font/font_awesome.h"
#include "ui/common/drawing/font/monoleaf_glyph_lookup.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/haptic_feedback.h"

static constexpr const char* TAG = "MonoleafLibrary";
#include "ui/common/runtime/input/vk_key_handler.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/common/runtime/page_lifecycle.h"
#include "ui/common/runtime/screen_common_nav.h"
#include "ui/common/widgets/screen_common.h"
#include "ui/common/widgets/storage_error_text.h"
#include "ui/common/widgets/screen_keyboard.h"
#include "ui/home/home_minimal.h"
#include "ui/home/monoleaf_one_book.h"
#include "ui/home/monoleaf_test_books.h"
#include "sysmgmt/power/policy/power_policy.h"
#include "ui/home/monoleaf_ui.h"

LV_FONT_DECLARE(font_awesome_30_1);

static constexpr const char* kTag = "MlLibrary";
static constexpr const char* kScreenName = "ml_library";
static constexpr int kListRows = 4;
static constexpr int kMaxRows = std::max(kListRows, one_book::kPerPage);
static constexpr int kMaxBooks = 5000;
// A longer list is kept once and not twice, and is read only while this much PSRAM stays free: a book needs it.
static constexpr size_t kLightBooks = 2000;
static constexpr size_t kScanFreeBytes = 3 * 1024 * 1024;
// The first picture of a page waits at most this long for covers that are on the card already. Without them it would be
// a panel refresh of its own, and the covers would come a whole refresh later.
static constexpr uint32_t kFirstPictureMs = 500;

namespace {

struct Book {
    std::string path;
    std::string title;
    std::string author;
    bool indexed = false;
    bool checked = false;  // list: the file was compared with the title and author kept for it
    // Screen-local progress survives eviction from the shared 64-book cache.
    int progress_x10 = -2;
};

struct RowUi {
    lv_obj_t* row = nullptr;
    lv_obj_t* cover = nullptr;
    lv_obj_t* author = nullptr;
    lv_obj_t* title = nullptr;
    lv_obj_t* sub = nullptr;
    lv_obj_t* progress = nullptr;
    lv_obj_t* status = nullptr;      // "45%", "Xong", "Mới"
    lv_obj_t* resume = nullptr;      // "Tiếp tục" pill (first book only)
    int shown = -3;
};

// The cover a tile already shows, with the version of the book file it was made from.
struct ShownCover {
    bool shown = false;
    size_t bytes = 0;
    int64_t mtime = 0;
};

struct LibraryUi {
    lv_obj_t* screen = nullptr;
    lv_obj_t* subtitle = nullptr;
    lv_obj_t* page_label = nullptr;
    lv_obj_t* empty = nullptr;
    bool one = false;                 // One book style: cover grid
    bool list = false;                // rows of text in place of covers, in any style
    RowUi rows[kMaxRows];
    ShownCover covers[kMaxRows];
    RowUi names[one_book::kPerPage];  // rows of text (title, author, status): the list, and One book's groups
    lv_obj_t* names_parent = nullptr;  // One book: where they are made
    lv_obj_t* tab_labels[4] = {};  // One book: also Audio, which is a page of its own
    lv_obj_t* tab_row = nullptr;
    lv_obj_t* search_label = nullptr;
    lv_obj_t* arrows[2] = {};
    std::vector<Book*> books;
    std::vector<Book> all;
    std::string query, draft;
    lv_obj_t* tabs[3] = {};
    lv_obj_t* search_panel = nullptr;
    lv_obj_t* search_keyboard = nullptr;
    lv_obj_t* search_text = nullptr;
    int filter = 0;
    std::vector<ml_library::Group> groups;
    std::string group_key, group_label;
    int group_page = 0;
    lv_obj_t* group_back = nullptr;
    bool indexing = false;
    size_t index_pos = 0;
    std::string latest;   // most recently read book
    int page = 0;
    bool loaded = false;
    int reading_count = 0;
    int shown_books = -1, shown_reading = -1;
    bool whole = true;                // nothing that the page shows, except covers, is still being read
    bool more = false;                // the card has books that did not fit in `all`
    bool recheck = false;             // shown from the prepared list: the card is looked at when the page is on the panel
    int64_t built_us = 0;             // when its objects were made and its covers asked for
    int64_t hold_us = 0;              // the wait for its first picture that it asked for
    bool timed = false;               // the time until its covers are seen is being taken
    int64_t asked_us = 0;             // when the Library or this page was asked for; 0 once its covers were seen
    lv_timer_t* timer = nullptr;
};

}  // namespace

static LibraryUi s;
static int PerPage() {
    return s.one ? one_book::kPerPage : s.list ? one_book::kListRows : kListRows;
}
static std::atomic<uint32_t> s_generation{0};

/* ---------- Book metadata cache ----------
 * Monoleaf 1.4.5: EPUB title/author are read once, then kept in memory for the whole
 * session and on the SD card, so entering the Library no longer unzips every visible
 * book again. Storage task only (it runs under an SD transaction). */
namespace {
struct MetaEntry {
    size_t size = 0;  // 0 = unknown; a different size means the file was replaced
    std::string title, author;
};
std::mutex s_meta_mutex;
std::mutex s_meta_io_mutex;
std::unordered_map<std::string, MetaEntry> s_meta;
bool s_meta_loaded = false, s_meta_dirty = false;
uint64_t s_meta_generation = 0;
constexpr const char* kMetaFile = SD_PATH_BOOK_CACHE "/ml_library_meta.tsv";
std::string MetaField(std::string text) {
    for (char& c : text) if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    return text;
}
}  // namespace
static void MetaLoad() {
    std::lock_guard<std::mutex> io_lock(s_meta_io_mutex);
    {
        std::lock_guard<std::mutex> lock(s_meta_mutex);
        if (s_meta_loaded) return;
    }
    const int64_t started_us = esp_timer_get_time();
    FILE* f = std::fopen(kMetaFile, "r");
    if (!f) return;
    std::unordered_map<std::string, MetaEntry> loaded;
    std::string line;
    char buf[512];
    while (std::fgets(buf, sizeof(buf), f)) {
        line += buf;
        if (line.empty() || line.back() != '\n') {
            if (!std::feof(f)) continue;  // long line: keep reading
        }
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        const size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t', a + 1),
                     c = b == std::string::npos ? b : line.find('\t', b + 1);
        if (c != std::string::npos) {
            MetaEntry e;
            e.size = static_cast<size_t>(std::strtoull(line.c_str(), nullptr, 10));
            e.title = line.substr(b + 1, c - b - 1);
            e.author = line.substr(c + 1);
            loaded[line.substr(a + 1, b - a - 1)] = std::move(e);
        }
        line.clear();
        if (loaded.size() >= static_cast<size_t>(kMaxBooks) + 2000) break;  // also some that are gone
    }
    std::fclose(f);
    const int64_t duration_us = esp_timer_get_time() - started_us;
    if (duration_us >= 100000) {
        ESP_LOGW(TAG, "operation=library_meta stage=load result=done duration_ms=%lld",
                 static_cast<long long>(duration_us / 1000));
    }
    std::lock_guard<std::mutex> lock(s_meta_mutex);
    if (!s_meta_loaded) {
        s_meta = std::move(loaded);
        s_meta_loaded = true;
    }
}
static bool MetaLookup(const std::string& path, size_t size, std::string& title, std::string& author) {
    std::lock_guard<std::mutex> io_lock(s_meta_io_mutex);
    std::lock_guard<std::mutex> lock(s_meta_mutex);
    auto it = s_meta.find(path);
    if (it == s_meta.end() || (size && it->second.size && size != it->second.size)) return false;
    title = it->second.title;
    author = it->second.author;
    return true;
}
bool MonoleafLibrary_KnownBook(const std::string& path, std::string& title, std::string& author) {
    std::lock_guard<std::mutex> lock(s_meta_mutex);  // not the one that is held while the card is read
    const auto it = s_meta.find(path);
    if (it == s_meta.end() || it->second.title.empty()) return false;
    title = it->second.title;
    author = it->second.author;
    return true;
}
bool MonoleafLibrary_ReadKnownBook(const std::string& path, size_t size, std::string& title, std::string& author) {
    MetaLoad();
    std::string found, by;
    if (!MetaLookup(path, size, found, by) || found.empty()) return false;
    title = std::move(found);
    author = std::move(by);
    return true;
}
static void MetaStore(const std::string& path, size_t size, const std::string& title, const std::string& author) {
    std::lock_guard<std::mutex> lock(s_meta_mutex);
    auto& e = s_meta[path];
    if (e.size == size && e.title == title && e.author == author) return;
    e.size = size; e.title = MetaField(title); e.author = MetaField(author);
    s_meta_dirty = true;
    ++s_meta_generation;
}
static void MetaSave() {
    std::lock_guard<std::mutex> io_lock(s_meta_io_mutex);
    std::string contents;
    uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(s_meta_mutex);
        if (!s_meta_dirty) return;
        generation = s_meta_generation;
        size_t size = 0;
        for (const auto& [path, e] : s_meta) size += path.size() + e.title.size() + e.author.size() + 24;
        contents.reserve(size);  // one block, and not one of up to twice the size beside the last
        for (const auto& [path, e] : s_meta) {
            contents += std::to_string(e.size);
            contents += '\t';
            contents += MetaField(path);
            contents += '\t';
            contents += e.title;
            contents += '\t';
            contents += e.author;
            contents += '\n';
        }
    }
    if (contents.empty()) contents = "\n";
    const int64_t started_us = esp_timer_get_time();
    const bool saved = WriteFileAtomic(kMetaFile, reinterpret_cast<const uint8_t*>(contents.data()), contents.size());
    const int64_t duration_us = esp_timer_get_time() - started_us;
    if (duration_us >= 100000) {
        ESP_LOGW(TAG, "operation=library_meta stage=save result=%d duration_ms=%lld", saved ? 1 : 0,
                 static_cast<long long>(duration_us / 1000));
    }
    std::lock_guard<std::mutex> lock(s_meta_mutex);
    if (saved && generation == s_meta_generation) {
        s_meta_dirty = false;
    }
}
// The file is rewritten as a whole, so a long list is saved less often: about as many bytes per book as a short one.
static int BatchesPerSave() {
    std::lock_guard<std::mutex> lock(s_meta_mutex);
    return std::max(8, static_cast<int>(s_meta.size() / 96));
}
void MonoleafLibrary_NoteBook(const std::string& path, const std::string& title, const std::string& author) {
    if (path.empty() || title.empty() || (author.empty() && title == TitleFromPath(path.c_str()))) return;
    std::string known, by;
    if (MonoleafLibrary_KnownBook(path, known, by) && known == MetaField(title) && by == MetaField(author)) return;
    TaskExecutor::Schedule([path, title, author] {
        SdAccessTransaction transaction;
        struct stat st{};
        if (!transaction || SdAccessIsQuiescing() || stat(path.c_str(), &st) != 0) return;
        MetaLoad();
        {
            std::lock_guard<std::mutex> lock(s_meta_mutex);
            // The names of the other books are on the card but could not be read: do not write over them.
            if (!s_meta_loaded && access(kMetaFile, F_OK) == 0) return;
        }
        MetaStore(path, static_cast<size_t>(st.st_size), MetaField(title), MetaField(author));
        MetaSave();  // nothing when they were known already
    }, TaskDomain::Storage);
}
static std::atomic<uint32_t> s_cover_epoch{0};
// Shared by the page on screen and its cover job. The flags are only ever set, by the UI task except `prefetching`.
struct CoverControl {
    std::atomic<bool> abort{false};
    std::atomic<bool> no_prefetch{false};
    std::atomic<bool> prefetching{false};
};
static std::shared_ptr<CoverControl> s_cover_control;  // UI task
// The covers being loaded are no longer wanted: also ends a decode in progress, which can take a second or two.
static void LeaveCoverPage() {
    s_cover_epoch.fetch_add(1);
    if (s_cover_control) s_cover_control->abort.store(true);
    s_cover_control.reset();
}
// A book is opening: covers of neighbouring pages wait, those on screen are still finished.
static void StopCoverPrefetch() {
    if (!s_cover_control) return;
    s_cover_control->no_prefetch.store(true);
    if (s_cover_control->prefetching.load()) s_cover_control->abort.store(true);
}
static std::atomic<bool> s_progress_loading{false};
static std::string s_pending_open;

/* ---------- Scanning (Storage task) ---------- */

static std::string Lower(std::string text) {
    for (auto& ch : text) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return text;
}

// What the walk may not go on for. `more`: the card has a book that did not fit.
struct WalkLimits {
    const std::atomic<uint32_t>& current;
    uint32_t generation;
    bool more = false;
    bool Stale() const { return current.load() != generation; }  // nobody waits for the list any more
    bool Full(size_t books) const {
        return books >= static_cast<size_t>(kMaxBooks) ||
               (books >= kLightBooks && books % 64 == 0 && heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < kScanFreeBytes);
    }
};
static void Walk(const std::string& dir, int depth, std::vector<Book>& out, WalkLimits& limits) {
    if (depth > 6 || SdAccessIsQuiescing() || limits.more || limits.Stale()) {
        return;
    }
    DIR* d = opendir(dir.c_str());
    if (d == nullptr) {
        return;
    }
    while (dirent* entry = readdir(d)) {
        const char* name = entry->d_name;
        if (SdAccessIsQuiescing() || limits.more || limits.Stale()) break;
        if (name[0] == '.' || name[0] == '$') continue;
        std::string full = dir + "/" + name;
        auto type = entry->d_type;
        // FAT/VFS implementations can return DT_UNKNOWN. Resolve it only when needed.
        if (type == DT_UNKNOWN) {
            struct stat st{};
            if (stat(full.c_str(), &st) != 0) continue;
            if (S_ISDIR(st.st_mode)) type = DT_DIR;
            else if (S_ISREG(st.st_mode)) type = DT_REG;
        }
        if (type == DT_DIR) {
            Walk(full, depth + 1, out, limits);
        } else if (type == DT_REG && DetectFormatByPath(full.c_str()) != BookFormat::kUnknown) {
            if (limits.Full(out.size())) {
                limits.more = true;
                break;
            }
            out.push_back({full, TitleFromPath(full.c_str())});
        }
    }
    closedir(d);
}

struct ScanResult {
    uint32_t generation = 0;
    std::vector<Book> books;
    bool more = false;
};

static void ApplyScan(void* user_data);
static void ApplyFilter();
static void EnsureIndex();
static void RefreshProgress();
static void SetTextIfNew(lv_obj_t* label,const std::string& text);
static const char*& kNoBooks = LangString_LIBRARY_EMPTY;
static bool GroupList(){return s.filter!=0 && s.group_key.empty();}
static bool GroupsPending(){return s.filter!=0 && std::any_of(s.all.begin(),s.all.end(),[](const Book& b){return !b.indexed;});}
static ml_library::Group GroupFor(const Book& b){return s.filter==1?ml_library::AuthorGroup(b.author):ml_library::CollectionGroup(b.path,SD_PATH_BOOKS);}
static void LeaveGroup();

// Recently read first, then by title.
static void SortBooks(const std::vector<std::string>& recent, std::vector<Book>& books) {
    struct Key {
        size_t rank;
        std::string title;
    };
    ml_library::SortByKey(
        books,
        [&recent](const Book& book) {
            return Key{static_cast<size_t>(std::find(recent.begin(), recent.end(), book.path) - recent.begin()), Lower(book.title)};
        },
        [](const Key& a, const Key& b) { return a.rank != b.rank ? a.rank < b.rank : a.title < b.title; });
}
// The books on the card with the titles and authors known for them.
static void ReadBooks(const std::vector<std::string>& recent, std::vector<Book>& books, WalkLimits& limits) {
    const int64_t started_us = esp_timer_get_time();
    int64_t walked_us = started_us;
    {
        SdAccessTransaction transaction;
        if (transaction && !SdAccessIsQuiescing()) {
            Walk(SD_PATH_BOOKS, 0, books, limits);
            walked_us = esp_timer_get_time();
            if (limits.Stale()) return;
            MetaLoad();
            for (auto& book : books) {
                std::string title, author;
                if (MetaLookup(book.path, 0, title, author)) {
                    if (!title.empty()) book.title = std::move(title);
                    book.author = std::move(author);
                    book.indexed = true;
                }
            }
        }
    }
    const int64_t named_us = esp_timer_get_time();
    SortBooks(recent, books);
    const int64_t done_us = esp_timer_get_time();
    ESP_LOGI(kTag, "perf scan books=%u ms=%d card=%d names=%d sort=%d more=%d psram free=%uK", static_cast<unsigned>(books.size()),
             static_cast<int>((done_us - started_us) / 1000), static_cast<int>((walked_us - started_us) / 1000),
             static_cast<int>((named_us - walked_us) / 1000), static_cast<int>((done_us - named_us) / 1000), limits.more ? 1 : 0,
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
}

// Reads the books on the Storage task; `apply` gets a ScanResult on the UI task, unless `current` has moved on meanwhile.
static bool ScheduleScan(const std::atomic<uint32_t>& current, std::vector<std::string> recent, void (*apply)(void*)) {
    const bool scheduled = TaskExecutor::Schedule(
        [&current, generation = current.load(), recent = std::move(recent), apply]() {
            WalkLimits limits{current, generation};
            if (limits.Stale()) return;
            auto result = std::unique_ptr<ScanResult>(new (std::nothrow) ScanResult);
            if (!result) {
                return;
            }
            result->generation = generation;
            ReadBooks(recent, result->books, limits);
            if (limits.Stale()) return;
            result->more = limits.more;
            ScanResult* raw = result.release();
            if (!ScreenLvAsync(apply, raw)) {
                delete raw;
            }
        },
        TaskDomain::Storage);
    if (!scheduled) {
        ESP_LOGW(kTag, "scan could not be scheduled");
    }
    return scheduled;
}

/* ---------- Progress ---------- */

static void LoadMissingProgress(const std::vector<std::string>& paths) {
    if (paths.empty() || s_progress_loading.exchange(true)) {
        return;
    }
    const bool scheduled = TaskExecutor::Schedule(
        [paths]() {
            struct Guard {
                bool done = false;
                ~Guard() {
                    s_progress_loading.store(false);
                    // Show it now and not at the next look of the timer, up to a second later.
                    if (done) ScreenLvAsync([](void*) {
                        if (s.screen != nullptr && s.screen == lv_screen_active() && s.loaded) RefreshProgress();
                    }, nullptr);
                }
            } guard;
            SdAccessTransaction transaction;
            if (!transaction || SdAccessIsQuiescing()) {
                return;
            }
            for (const auto& path : paths) {
                BookProgressCacheUpsert(path.c_str(), BookSession::PeekProgress(path.c_str()));
            }
            guard.done = true;
        },
        TaskDomain::Storage);
    if (!scheduled) {
        s_progress_loading.store(false);
    }
}

static void SetRowProgress(RowUi& row, int x10, bool known) {
    const int state = known ? x10 : -2;
    if (row.shown == state) {
        return;
    }
    row.shown = state;
    char sub[48];
    char status[16];
    if (!known) {
        std::snprintf(sub, sizeof(sub), "...");
        status[0] = '\0';
    } else if (x10 <= 0) {
        std::snprintf(sub, sizeof(sub), "%s", LangString_HOME_UNREAD);
        status[0]='\0';
    } else if (x10 >= 995) {
        std::snprintf(sub, sizeof(sub), "%s", LangString_LIBRARY_FINISHED);
        std::snprintf(status, sizeof(status), "100%%");
    } else {
        std::snprintf(sub, sizeof(sub), LangString_LIBRARY_READ_PERCENT_FMT, x10 / 10);
        std::snprintf(status, sizeof(status), "%d%%", x10 / 10);
    }
    lv_label_set_text(row.sub, sub);
    if(row.progress) {
        MlProgressSet(row.progress,known?std::clamp(x10,0,1000):0);
        lv_obj_set_flag(lv_obj_get_parent(lv_obj_get_parent(row.progress)),LV_OBJ_FLAG_HIDDEN,!known||x10<=0);
        lv_obj_set_flag(row.sub,LV_OBJ_FLAG_HIDDEN,known&&x10>0);
    }
    if (row.status != nullptr) {
        lv_label_set_text(row.status, status);
    }
}

// List: the progress at the right end of a row; empty while it is not known yet.
static std::string ListStatus(int x10, bool known) {
    if (!known) return {};
    if (x10 <= 0) return LangString_LIBRARY_NEW;
    if (x10 >= 995) return LangString_LIBRARY_DONE;
    return std::to_string(std::max(1, x10 / 10)) + "%";
}

static bool IsReading(int x10) {
    return x10 > 0 && x10 < 995;
}

// Only the UI task changes these counters; no per-tick full-library scan.
static void RefreshSubtitle() {
    if (!s.subtitle || !s.loaded) return;
    if(GroupList()) return;
    const int books = static_cast<int>(s.books.size());
    if (books == s.shown_books && s.reading_count == s.shown_reading) return;
    s.shown_books = books;
    s.shown_reading = s.reading_count;
    char count[32];
    LangFormatBookCount(static_cast<uint32_t>(std::max(books, 0)), count, sizeof(count));
    char text[64];
    std::snprintf(text, sizeof(text), LangString_LIBRARY_COUNTS_FMT, count, s.reading_count);
    if(s.group_key.empty()) lv_label_set_text(s.subtitle,text);
    else lv_label_set_text(s.subtitle,(s.group_label+" · "+text).c_str());
}

static void RefreshProgress() {
    // One book: the grid shows covers only, so the card is not read for progress.
    if((s.one&&!s.list)||GroupList()){if(s.timer)lv_timer_pause(s.timer);return;}
    std::vector<std::string> missing;
    for (int i = 0; i < PerPage(); ++i) {
        const int index = s.page * PerPage() + i;
        if (index >= static_cast<int>(s.books.size()) || !(s.list ? s.names[i].row : s.rows[i].row)) continue;
        auto& book = *s.books[index];
        BookSession::ProgressPeek peek;
        if (BookProgressCacheTryGet(book.path.c_str(), peek)) {
            if (book.progress_x10 != peek.progress_x10) {
                s.reading_count += int(IsReading(peek.progress_x10)) - int(IsReading(book.progress_x10));
                book.progress_x10 = peek.progress_x10;
            }
        }
        const bool known = book.progress_x10 != -2;
        if (!known) missing.push_back(book.path);
        if (s.list) SetTextIfNew(s.names[i].status, ListStatus(book.progress_x10, known));
        else SetRowProgress(s.rows[i], known ? book.progress_x10 : -1, known);
    }
    s.whole = missing.empty();
    RefreshSubtitle();
    // Poll only while visible rows are waiting for Storage. When all are
    // resolved, the library has no progress polling timer wakeups.
    if (s.timer) {
        if (missing.empty()) lv_timer_pause(s.timer);
        else lv_timer_resume(s.timer);
    }
    LoadMissingProgress(missing);
}

/* ---------- Rows and pages ---------- */

static UiPageLifecycle s_page_frames;  // tells when a picture of the page has reached the panel

// Once after power-on, and after the page: with its picture the words would be gone soon after they are seen.
static void TellMoreBooks() {
    static bool told = false;
    if (!s.more || !s.screen || s.screen != lv_screen_active() || std::exchange(told, true)) return;
    char text[160];
    std::snprintf(text, sizeof(text), LangString_LIBRARY_MORE_FMT, static_cast<int>(s.all.size()));
    ScreenShowToast(text);
}
// The prepared list was shown: read the card once more, now that the panel does not wait for this task or the card.
static void RecheckList() {
    TellMoreBooks();
    if (!s.screen || s.screen != lv_screen_active() || !std::exchange(s.recheck, false)) return;
    std::vector<std::string> recent;
    BookHomeSnapshotLoadRecentAbsPaths(recent);
    ScheduleScan(s_generation, std::move(recent), ApplyScan);
}
static void LogCoversSeen() {
    RecheckList();
    if (!s.screen || !s.asked_us) return;
    int books = 0, covers = 0;
    for (const auto& row : s.rows) {
        if (!row.row || lv_obj_has_flag(row.row, LV_OBJ_FLAG_HIDDEN)) continue;
        const auto* shown = lv_obj_get_child(row.cover, 0);
        ++books;
        covers += shown && lv_obj_check_type(shown, &lv_image_class);
    }
    mlperf::Record(mlperf::Stat::TapLibrary, esp_timer_get_time() - s.asked_us);
    ESP_LOGI("MlPerf", "library covers seen page=%d covers=%d/%d built=%dms render=%d/%dms drawn=%dms after=%dms letters=%u/%u", s.page + 1,
             covers, books, static_cast<int>((s.built_us - s.asked_us) / 1000), frame_hold::RenderMs(), frame_hold::CopyMs(),
             static_cast<int>((frame_hold::drawn_us.load() - s.asked_us) / 1000),
             static_cast<int>((esp_timer_get_time() - s.asked_us) / 1000),
             static_cast<unsigned>(g_glyph_lookups.read.exchange(0)), static_cast<unsigned>(g_glyph_lookups.asked.exchange(0)));
    s.asked_us = 0;
}
// Everything that loads quickly is on the page, or there was nothing to wait for.
static void EndFirstPictureWait() {
    frame_hold::End();
    frame_hold::SetWhole(s.whole);  // else the progress of the books comes any moment
    if (s.asked_us && !std::exchange(s.timed, true)) s_page_frames.DeferDetails(LogCoversSeen, RecheckList);
}

static int PageCount() {
    const auto count=GroupList()?s.groups.size():s.books.size();
    return std::max(1, static_cast<int>((count + PerPage() - 1) / PerPage()));
}

struct LibraryCoverResult {
    int row = 0;
    RasterImage image;
    std::string title, author;
};
struct LibraryCoverBatch {
    uint32_t epoch = 0;
    bool group_cover = false;
    std::vector<LibraryCoverResult> covers;
};
static void FreeLibraryCover(lv_event_t* e) {
    delete static_cast<RasterImage*>(lv_event_get_user_data(e));
}
static bool PlaceCover(RowUi& row,RasterImage&& image) {
    if(image.empty() || !row.cover) return false;
    auto* img=new(std::nothrow) RasterImage(std::move(image));
    if(!img) return false;
    img->BindDsc();
    if(s.one)row.title=nullptr;  // the title card is part of the cover box cleaned here
    lv_obj_clean(row.cover);
    auto* obj=lv_image_create(row.cover);
    lv_image_set_src(obj,&img->dsc);
    lv_obj_add_event_cb(obj,FreeLibraryCover,LV_EVENT_DELETE,img);
    EpdSetContentRole(obj,EpdContentRole::Cover);
    lv_obj_clear_flag(obj,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(obj);
    if(s.one){
        // Covers of a row stand on one line; a hairline keeps a white cover apart from the white page.
        lv_obj_align(obj,LV_ALIGN_BOTTOM_LEFT,0,0);
        lv_obj_set_style_outline_width(obj,1,0);
        lv_obj_set_style_outline_color(obj,UiColorForeground(),0);
        lv_obj_set_style_outline_opa(obj,LV_OPA_COVER,0);
    }
    return true;
}
// Setting a label to the text it has still redraws it on the panel.
static void SetTextIfNew(lv_obj_t* label,const std::string& text) {
    if(label&&text!=lv_label_get_text(label))lv_label_set_text(label,text.c_str());
}
static void ApplyLibraryCover(LibraryCoverResult& r,bool group_cover) {
    if(r.row<0 || r.row>=PerPage()) return;
    auto& row=s.rows[r.row];
    const size_t idx=static_cast<size_t>(s.page*PerPage()+r.row);
    if(group_cover) {
        if(!GroupList() || idx>=s.groups.size())return;
        // Only replace the thumbnail, never the group name or book count.
    } else {
        if(GroupList() || idx>=s.books.size())return;
        auto& book = *s.books[idx];
        if(!r.title.empty()&&r.title!=book.title){SetTextIfNew(row.title,r.title);book.title=r.title;}
        if(!r.author.empty()&&r.author!=book.author){SetTextIfNew(row.author,r.author);book.author=r.author;}
    }
    PlaceCover(row,std::move(r.image));
}
static void ApplyLibraryCovers(void* data) {
    std::unique_ptr<LibraryCoverBatch> batch(static_cast<LibraryCoverBatch*>(data));
    if(!s.screen || batch->epoch!=s_cover_epoch.load()) return;
    for(auto& cover:batch->covers)ApplyLibraryCover(cover,batch->group_cover);
}

struct CoverSize { int w, h; ThumbnailFit fit; };
static CoverSize LibraryCoverSize(bool one) {
    // One book: every cover fills its tile, so that a row has one height. The list keeps whole covers.
    if(one)return {one_book::kTileW,one_book::kTileH,ThumbnailFit::Cover};
    return {MlD(73)-4,MlD(86)-4,ThumbnailFit::Contain};
}
// A cover still in memory is part of the first picture of the page; the card is not read for it.
static bool ShowKeptCover(int i,const std::string& path) {
    s.covers[i]={};
    if(path.empty())return false;
    const auto size=LibraryCoverSize(s.one);
    RasterImage image;
    ShownCover kept;
    if(!GetListThumbnailNow(path.c_str(),size.w,size.h,image,size.fit,kept.bytes,kept.mtime) ||
       !PlaceCover(s.rows[i],std::move(image)))return false;
    kept.shown=true;
    s.covers[i]=kept;
    return true;
}

struct CoverStats {
    int shown=0, memory=0, tile=0, saved=0, book=0;
    struct Untiled { std::string path; size_t bytes; int64_t mtime; };
    std::vector<Untiled> untiled;  // shown, but not on the card at this size yet
};
struct CoverJob {
    uint32_t epoch = 0;
    std::shared_ptr<CoverControl> control;
    CoverSize size{};
    bool group = false;
    bool only_missing = false;  // getting ready: make what the card does not have yet, and keep nothing in memory
    bool progress = false;      // getting ready: the page also shows how far each book was read
    std::vector<std::string> paths, next, previous;  // the page on screen and its neighbours
    std::vector<ShownCover> shown;
    bool drawn_first = false;  // every cover is on the page: the card is left alone until it is given to the panel
    uint32_t frame = 0;        // the frames given to the panel before it
    bool Cancelled() const { return epoch!=s_cover_epoch.load() || control->abort.load(); }
};
static bool HasSavedCover(const std::string& path) {
    char saved[SD_FILE_PATH_CAPACITY];
    return BookCoverSidecarPath(path.c_str(),saved,sizeof(saved)) && access(saved,F_OK)==0;
}
// One cover, and the title and author of a book not seen before. Opening the book takes a second or two, so that is
// only done when may_open_book.
static cover_page::Step LoadCover(const CoverJob& job,const std::string& path,const ShownCover& shown,bool may_open_book,
                                  LibraryCoverResult& result,CoverStats& stats,bool& new_metadata) {
    using cover_page::Step;
    if(job.Cancelled())return Step::Stop;
    if(path.empty())return Step::Nothing;  // the placeholder stays
    const int w=job.size.w,h=job.size.h;
    const auto fit=job.size.fit;
    SdAccessTransaction transaction;
    if(!transaction || SdAccessIsQuiescing())return Step::Stop;
    struct stat st{};
    if(stat(path.c_str(),&st)!=0)return Step::Nothing;
    BookInfo info;
    info.path=path;info.title=TitleFromPath(info.path.c_str());
    info.format=DetectFormatByPath(info.path.c_str());
    info.file_size=static_cast<size_t>(st.st_size);info.mtime=st.st_mtime;
    bool metadata_loaded=false;
    if(!job.group){
        result.title=info.title;
        std::string title,author;
        metadata_loaded=MetaLookup(info.path,info.file_size,title,author);
        if(metadata_loaded){
            if(!title.empty())result.title=title;
            result.author=author;
        }
    }
    const bool need_metadata=!job.group && !metadata_loaded && info.format==BookFormat::kEpub;
    const bool current=shown.shown && shown.bytes==info.file_size && shown.mtime==static_cast<int64_t>(info.mtime);
    const bool in_memory=!current && GetListThumbnail(info.path.c_str(),w,h,info.file_size,info.mtime,result.image,fit) &&
                         !result.image.empty();
    const MlCoverTileKey tile_key{info.path,info.file_size,info.mtime,w,h,fit};
    bool have_cover=current || in_memory || ListThumbnailUnavailable(info.path.c_str(),info.file_size,info.mtime);
    // Ready to show, or else the larger saved cover, which has to be scaled first.
    const bool tile=!have_cover && (job.only_missing?MlCoverTileExists(tile_key):MlCoverTileLoad(tile_key,result.image));
    if(job.only_missing && in_memory && !MlCoverTileExists(tile_key))MlCoverTileSave(tile_key,result.image);
    if(tile && !job.only_missing)CacheListThumbnail(info.path.c_str(),w,h,info.file_size,info.mtime,result.image,fit);
    have_cover=have_cover || tile;
    const auto keep=[&]{
        if(job.only_missing){MlCoverTileSave(tile_key,result.image);return;}
        CacheListThumbnail(info.path.c_str(),w,h,info.file_size,info.mtime,result.image,fit);
        stats.untiled.push_back({info.path,info.file_size,info.mtime});  // written when the page is done
    };
    const bool scaled=!have_cover && BookCoverLoadSaved(info.path.c_str(),w,h,result.image,fit,&job.control->abort);
    if(job.Cancelled())return Step::Stop;
    if(scaled)keep();
    have_cover=have_cover || scaled;
    const bool saved=!have_cover && HasSavedCover(info.path);
    if(!may_open_book && (need_metadata || (!have_cover && !saved)))return Step::Later;
    if(job.only_missing && !need_metadata){
        MlCoverMemoEntry memo;
        if(scaled)++stats.saved;
        if(have_cover || (!saved && MlCoverMemoFind(info.path,info.file_size,info.mtime,memo) && MlCoverMemoSkipDecode(memo)))
            return Step::Nothing;
    }
    if(job.Cancelled())return Step::Stop;
    MonoleafEpubCoverOptions options;
    options.generation=&s_cover_epoch;
    options.expected_generation=job.epoch;
    options.abort=&job.control->abort;
    options.fit=fit;
    if(have_cover){
        if(need_metadata)MonoleafLoadEpubMetadataAndCover(info,w,h,nullptr,options);
    }else{
        bool loaded=false;
        bool opened=false;
        if(need_metadata){
            const auto epub=MonoleafLoadEpubMetadataAndCover(info,w,h,&result.image,options);
            opened=epub.opened;
            loaded=epub.cover_ready && !result.image.empty();
        }
        if(!opened)loaded=BookCoverLoader_LoadBookDetailCover(info,w,h,result.image,fit,&job.control->abort) &&
                          !result.image.empty();
        if(job.Cancelled())return Step::Stop;
        if(loaded)keep();
    }
    if(job.Cancelled())return Step::Stop;
    if(!job.group){
        if(!info.title.empty() && !metadata_loaded)result.title=info.title;
        if(!info.author.empty() && !metadata_loaded)result.author=info.author;
        if(need_metadata){
            MetaStore(info.path,info.file_size,result.title,result.author);
            new_metadata=true;
        }
    }
    if(current)++stats.shown;
    else if(in_memory)++stats.memory;
    else if(tile)++stats.tile;
    else if(scaled)++stats.saved;
    else if(!result.image.empty())++(saved&&!need_metadata?stats.saved:stats.book);
    return job.group&&result.image.empty()?Step::Nothing:Step::Ready;
}
// The covers just shown, at their size, for the next start. Stops with the page.
static void SaveTiles(const CoverJob& job,const CoverStats& stats) {
    for(const auto& cover:stats.untiled){
        SdAccessTransaction transaction;
        if(!transaction || SdAccessIsQuiescing() || job.Cancelled())return;
        RasterImage image;
        if(GetListThumbnail(cover.path.c_str(),job.size.w,job.size.h,cover.bytes,cover.mtime,image,job.size.fit) && !image.empty())
            MlCoverTileSave({cover.path,cover.bytes,cover.mtime,job.size.w,job.size.h,job.size.fit},image);
    }
}
static void SaveNewMetadata() {
    TaskExecutor::Schedule([]{
        SdAccessTransaction transaction;
        if(transaction && !SdAccessIsQuiescing()) MetaSave();
    },TaskDomain::Storage);
}
// What loads quickly is on the page now, unless the page changed meanwhile.
static void PostFirstPictureReady(uint32_t epoch) {
    ScreenLvAsync([](void* data){
        if(s.screen && static_cast<uint32_t>(reinterpret_cast<uintptr_t>(data))==s_cover_epoch.load())EndFirstPictureWait();
    },reinterpret_cast<void*>(static_cast<uintptr_t>(epoch)));
}
// How far the books of a page that is not shown yet were read. A page that has to look for it is drawn twice, and the second
// picture comes before the panel has started with the first: 0.1 s more until it is seen.
static void ReadProgressAhead(const CoverJob& job,const std::vector<std::string>& paths) {
    for(const auto& path:paths){
        BookSession::ProgressPeek peek;
        if(path.empty()||BookProgressCacheTryGet(path.c_str(),peek))continue;
        SdAccessTransaction transaction;
        if(!transaction||SdAccessIsQuiescing()||job.Cancelled())return;
        peek=BookSession::PeekProgress(path.c_str());
        BookSession::ProgressPeek newer;
        if(!BookProgressCacheTryGet(path.c_str(),newer))BookProgressCacheUpsert(path.c_str(),peek);
    }
}
// Until the page is on its way to the panel, or `rounds` of 10 ms.
static void WaitForPagePicture(const CoverJob& job,int rounds) {
    for(int i=0;i<rounds&&frame_hold::frames.load()==job.frame&&!job.Cancelled();++i)vTaskDelay(pdMS_TO_TICKS(10));
}
static void RunCoverJob(const CoverJob& job) {
    if(job.drawn_first)WaitForPagePicture(job,30);
    const int64_t started_us=esp_timer_get_time();
    const auto elapsed_ms=[started_us]{return static_cast<int>((esp_timer_get_time()-started_us)/1000);};
    CoverStats stats;
    bool new_metadata=false;
    int updates=0,first_ms=0,quick_ms=0;
    bool page_drawn=false;
    std::unique_ptr<LibraryCoverBatch> batch;
    CoverStats ahead;
    // The next page, then the previous one, so that turning to it shows its covers at once. Only while all of them fit in
    // memory together, or they would push out the page on screen.
    const auto read_ahead=[&](bool may_open_book){
        job.control->prefetching.store(true);
        const size_t each=static_cast<size_t>(job.size.w)*job.size.h;
        size_t pages=job.paths.size();
        bool stopped=false;
        for(const auto* page:{&job.next,&job.previous}){
            pages+=page->size();
            if(stopped||!ListThumbnailsFit(pages*each))break;
            for(const auto& path:*page){
                if(job.control->no_prefetch.load()){stopped=true;break;}
                LibraryCoverResult unused;
                // Books of the page before were opened when it was shown.
                if(LoadCover(job,path,{},may_open_book&&page==&job.next,unused,ahead,new_metadata)==cover_page::Step::Stop){
                    stopped=true;break;
                }
            }
            if(!stopped&&!job.group&&job.progress)ReadProgressAhead(job,*page);
        }
        job.control->prefetching.store(false);
    };
    const bool finished=cover_page::Run(static_cast<int>(job.paths.size()),
        [&](int i,bool may_open_book){
            if(may_open_book&&!page_drawn){
                WaitForPagePicture(job,50);  // reading a book takes the card and a processor from the page itself
                page_drawn=true;
                // A book takes a second or two, and turning the page ends it: what is quick for the next page comes before.
                read_ahead(false);
            }
            LibraryCoverResult result;
            result.row=i;
            const auto step=LoadCover(job,job.paths[i],job.shown[i],may_open_book,result,stats,new_metadata);
            if(step!=cover_page::Step::Ready)return step;
            if(!batch)batch.reset(new LibraryCoverBatch{job.epoch,job.group,{}});
            batch->covers.push_back(std::move(result));
            return step;
        },
        [&]{
            const bool drawn=std::any_of(batch->covers.begin(),batch->covers.end(),
                                         [](const LibraryCoverResult& r){return !r.image.empty();});
            auto* raw=batch.release();
            const bool held=frame_hold::Active();  // then it is part of the first picture and no refresh of its own
            if(!ScreenLvAsync(ApplyLibraryCovers,raw)){delete raw;return;}
            if(!drawn)return;
            if(!first_ms)first_ms=elapsed_ms();
            if(!held)++updates;
        },
        []{return esp_timer_get_time();},frame_hold::Active,
        [&]{quick_ms=elapsed_ms();PostFirstPictureReady(job.epoch);});
    if(!finished)return;
    ESP_LOGI("MlPerf","library covers page=%u kept=%d memory=%d tile=%d saved=%d book=%d first=%dms quick=%dms all=%dms updates=%d",
             static_cast<unsigned>(job.paths.size()),stats.shown,stats.memory,stats.tile,stats.saved,stats.book,first_ms,
             quick_ms,elapsed_ms(),updates);
    read_ahead(true);
    if(ahead.tile||ahead.saved||ahead.book)ESP_LOGI("MlPerf","library covers ahead tile=%d saved=%d book=%d until=%dms",
                                                    ahead.tile,ahead.saved,ahead.book,elapsed_ms());
    SaveTiles(job,stats);
    SaveTiles(job,ahead);
    if(new_metadata)SaveNewMetadata();
}
static std::vector<std::string> CoverPathsOfPage(int page) {
    std::vector<std::string> paths;
    if(page<0||page>=PageCount())return paths;
    const bool group_covers=GroupList();
    for(int i=0;i<PerPage();++i) {
        const size_t idx=static_cast<size_t>(page*PerPage()+i);
        if(group_covers) {
            if(idx>=s.groups.size())break;
            paths.push_back(s.groups[idx].cover_path);
        } else {
            if(idx>=s.books.size())break;
            paths.push_back(s.books[idx]->path);
        }
    }
    return paths;
}
// A cover that is not in memory, and may come from the card without opening the book.
static bool WaitsForCovers(const CoverJob& job) {
    for(size_t i=0;i<job.paths.size();++i){
        const auto& path=job.paths[i];
        if(!path.empty() && !job.shown[i].shown && DetectFormatByPath(path.c_str())!=BookFormat::kTxt &&
           !MlCoverMemoKnownMissing(path))return true;
    }
    return false;
}
static void LoadVisibleCovers() {
    const bool group_covers=GroupList();
    // Text only: the card is not read for covers, nor for the next page's.
    if(s.list||(s.one&&group_covers)){frame_hold::End();return;}
    CoverJob job;
    job.paths=CoverPathsOfPage(s.page);
    if(std::none_of(job.paths.begin(),job.paths.end(),[](const std::string& path){return !path.empty();})){
        if(s.loaded)frame_hold::End();  // else the books are still being read
        return;
    }
    job.next=CoverPathsOfPage(s.page+1);
    job.previous=CoverPathsOfPage(s.page-1);
    job.shown.assign(s.covers,s.covers+job.paths.size());
    job.epoch=s_cover_epoch.load();
    job.size=LibraryCoverSize(s.one);
    job.group=group_covers;
    job.progress=!s.one;  // that grid shows covers only
    s_cover_control=std::make_shared<CoverControl>();
    job.control=s_cover_control;
    const bool waits=WaitsForCovers(job);
    if(waits){frame_hold::Begin(kFirstPictureMs);s.hold_us=frame_hold::until_us.load();}
    job.drawn_first=!waits;
    job.frame=frame_hold::frames.load();
    s.built_us=esp_timer_get_time();
    // Not behind the card writes of the Storage task; there only when the image task has no room.
    const auto run=[job=std::move(job)]{RunCoverJob(job);};
    const bool scheduled=TaskExecutor::Schedule(run,TaskDomain::Image)||TaskExecutor::Schedule(run,TaskDomain::Storage);
    if(!waits||!scheduled)EndFirstPictureWait();
}
// As SetTextIfNew: LVGL also redraws an object whose flag is set to what it is already.
static void HideIfNew(lv_obj_t* obj,bool hidden) {
    if(lv_obj_has_flag(obj,LV_OBJ_FLAG_HIDDEN)!=hidden)lv_obj_set_flag(obj,LV_OBJ_FLAG_HIDDEN,hidden);
}
// Rows of text: a title over its author, or alone in the middle of the row.
static void SetTextRow(RowUi& row,const std::string& title,const std::string& author,const std::string& status) {
    SetTextIfNew(row.title,title);
    SetTextIfNew(row.author,author);
    SetTextIfNew(row.status,status);
    if(lv_obj_has_flag(row.author,LV_OBJ_FLAG_HIDDEN)!=author.empty()){
        lv_obj_set_flag(row.author,LV_OBJ_FLAG_HIDDEN,author.empty());
        lv_obj_align(row.title,LV_ALIGN_LEFT_MID,0,author.empty()?0:one_book::ListLineY(0,
            lv_font_get_line_height(MlFont(MlText::Title)),lv_font_get_line_height(MlFont(MlText::Meta))));
    }
}
static void CreateGridTextRow(int i);
static void ShowTextRows() {
    const bool groups=GroupList();
    const bool shown=s.list||groups;
    const size_t count=groups?s.groups.size():s.books.size();
    for(int i=0;i<PerPage();++i){
        auto& row=s.names[i];
        const size_t idx=static_cast<size_t>(s.page*PerPage()+i);
        const bool used=shown&&idx<count;
        if(!row.row&&used&&s.one)CreateGridTextRow(i);
        if(row.row)HideIfNew(row.row,!used);
        if(!used)continue;
        if(groups)SetTextRow(row,s.groups[idx].label,"",std::to_string(s.groups[idx].count));
        else SetTextRow(row,s.books[idx]->title,s.books[idx]->author,
                        ListStatus(s.books[idx]->progress_x10,s.books[idx]->progress_x10!=-2));
    }
}
static lv_obj_t* CreateTextRow(lv_obj_t* parent,int i,lv_coord_t w,lv_coord_t h) {
    auto& row=s.names[i];
    row.row=MlBox(parent,false);
    lv_obj_set_size(row.row,w,h);
    const lv_coord_t title_h=lv_font_get_line_height(MlFont(MlText::Title));
    const lv_coord_t author_h=lv_font_get_line_height(MlFont(MlText::Meta));
    row.title=MlLabel(row.row,"",MlText::Title,w-one_book::kListStatusW,LV_LABEL_LONG_DOT);
    lv_obj_set_height(row.title,title_h);
    lv_obj_align(row.title,LV_ALIGN_LEFT_MID,0,0);
    row.author=MlLabel(row.row,"",MlText::Meta,w-one_book::kListStatusW,LV_LABEL_LONG_DOT);
    lv_obj_set_height(row.author,author_h);
    lv_obj_align(row.author,LV_ALIGN_LEFT_MID,0,one_book::ListLineY(1,title_h,author_h));
    lv_obj_add_flag(row.author,LV_OBJ_FLAG_HIDDEN);
    row.status=MlLabel(row.row,"",MlText::Body);
    lv_obj_align(row.status,LV_ALIGN_RIGHT_MID,0,0);
    return row.row;
}
// List: the cover jobs that notice a replaced book file do not run, so each page looks once whether the title and author
// kept for its books are still those of the files. Books that changed are read again.
static void CheckListedFiles() {
    if(!s.list||s.filter!=0||!s.loaded)return;
    std::vector<std::string> paths;
    for(int i=0;i<PerPage();++i){
        const size_t idx=static_cast<size_t>(s.page*PerPage()+i);
        if(idx>=s.books.size())break;
        auto& book=*s.books[idx];
        if(!book.indexed||book.checked||DetectFormatByPath(book.path.c_str())!=BookFormat::kEpub)continue;
        book.checked=true;
        paths.push_back(book.path);
    }
    if(paths.empty())return;
    struct Changed{uint32_t generation;std::vector<std::string> paths;};
    const auto generation=s_generation.load();
    TaskExecutor::Schedule([generation,paths=std::move(paths)]{
        auto changed=std::unique_ptr<Changed>(new(std::nothrow) Changed{generation,{}});
        if(!changed)return;
        {
            SdAccessTransaction transaction;
            if(!transaction||SdAccessIsQuiescing())return;
            for(const auto& path:paths){
                if(generation!=s_generation.load())return;
                struct stat st{};
                std::string title,author;
                if(stat(path.c_str(),&st)==0&&!MetaLookup(path,static_cast<size_t>(st.st_size),title,author))
                    changed->paths.push_back(path);
            }
        }
        if(changed->paths.empty())return;
        auto* raw=changed.release();
        if(!ScreenLvAsync([](void* data){
            std::unique_ptr<Changed> result(static_cast<Changed*>(data));
            if(!s.screen||result->generation!=s_generation.load())return;
            for(auto& book:s.all)
                if(std::find(result->paths.begin(),result->paths.end(),book.path)!=result->paths.end())book.indexed=false;
            s.index_pos=0;
            EnsureIndex();
        },raw))delete raw;
    },TaskDomain::Storage);
}
// One book: nine covers (a title card until a cover is there, or for good when the book has none), or nine names.
static void ShowOneBookPage() {
    const bool names=GroupList();
    const size_t count=names?s.groups.size():s.books.size();
    ShowTextRows();
    for(int i=0;i<PerPage()&&!s.list;++i){
        const size_t idx=static_cast<size_t>(s.page*PerPage()+i);
        const bool used=!names&&idx<count;
        auto& tile=s.rows[i];
        lv_obj_set_flag(tile.row,LV_OBJ_FLAG_HIDDEN,!used);
        tile.title=nullptr;
        lv_obj_clean(tile.cover);
        if(!used)continue;
        if(ShowKeptCover(i,s.books[idx]->path))continue;
        auto* card=MlBox(tile.cover,false);
        lv_obj_set_size(card,one_book::kTileW,one_book::kTileH);
        lv_obj_set_style_border_color(card,UiColorForeground(),0);
        lv_obj_set_style_border_width(card,2,0);
        tile.title=MlLabel(card,s.books[idx]->title.c_str(),MlText::MetaBold,one_book::kTileW-32,LV_LABEL_LONG_DOT);
        lv_obj_set_height(tile.title,one_book::kTileH-40);
        lv_obj_set_pos(tile.title,14,18);
    }
    if(s.empty){
        const bool show=s.loaded&&count==0;
        // An unreadable or missing card must not look like an empty library.
        const char* card_problem=show&&!names?StorageCardProblemText():nullptr;
        if(card_problem)lv_label_set_text(s.empty,card_problem);
        lv_obj_set_flag(s.empty,LV_OBJ_FLAG_HIDDEN,!show);
    }
    char text[32];
    // A single page needs no number.
    if(PageCount()>1)std::snprintf(text,sizeof(text),"%d / %d",s.page+1,PageCount());
    else text[0]='\0';
    lv_label_set_text(s.page_label,s.loaded?text:LangString_LIBRARY_READING_SD);
    lv_obj_set_flag(s.arrows[0],LV_OBJ_FLAG_HIDDEN,!s.loaded||s.page==0);
    lv_obj_set_flag(s.arrows[1],LV_OBJ_FLAG_HIDDEN,!s.loaded||s.page+1>=PageCount());
    RefreshProgress();  // list only
    LoadVisibleCovers();
}
static void ShowPageContent() {
    if(s.one){ShowOneBookPage();return;}
    if(s.list)ShowTextRows();
    if(GroupList()) {
        for(int i=0;i<PerPage()&&!s.list;++i){
            auto& row=s.rows[i];const size_t idx=s.page*PerPage()+i;
            lv_obj_set_flag(row.row,LV_OBJ_FLAG_HIDDEN,idx>=s.groups.size());
            if(idx>=s.groups.size())continue;
            const auto& group=s.groups[idx];
            lv_obj_clean(row.cover);
            if(!ShowKeptCover(i,group.cover_path)){
                auto* icon=MlLabel(row.cover,s.filter==1?"A":LangString_LIBRARY_FOLDER,MlText::Title);lv_obj_center(icon);
            }
            lv_label_set_text(row.title,group.label.c_str());
            char count[32];LangFormatBookCount(group.count,count,sizeof(count));
            lv_label_set_text(row.author,count);
            lv_obj_add_flag(row.sub,LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(lv_obj_get_parent(lv_obj_get_parent(row.progress)),LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(row.resume,LV_OBJ_FLAG_HIDDEN);
            row.shown=-3;
        }
        if(s.empty)lv_obj_set_flag(s.empty,LV_OBJ_FLAG_HIDDEN,!s.loaded||!s.groups.empty());
        if(s.subtitle){
            char label[64];
            if(GroupsPending())std::snprintf(label,sizeof(label),"%s",s.filter==1?LangString_LIBRARY_INDEXING_AUTHORS:LangString_LIBRARY_INDEXING_BOOKS);
            else std::snprintf(label,sizeof(label),s.filter==1?LangString_LIBRARY_AUTHORS_COUNT_FMT:LangString_LIBRARY_COLLECTIONS_COUNT_FMT,static_cast<unsigned>(s.groups.size()));
            lv_label_set_text(s.subtitle,label);
        }
        char text[32];std::snprintf(text,sizeof(text),LangString_LIBRARY_PAGE_FMT,s.page+1,PageCount());
        lv_label_set_text(s.page_label,s.loaded?text:LangString_LIBRARY_READING_SD);
        if(s.timer)lv_timer_pause(s.timer);
        LoadVisibleCovers();
        return;
    }
    for (int i = 0; i < PerPage() && !s.list; ++i) {
        RowUi& row = s.rows[i];
        const int index = s.page * PerPage() + i;
        if (index >= static_cast<int>(s.books.size())) {
            lv_obj_add_flag(row.row, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(row.row, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clean(row.cover);
        if(!ShowKeptCover(i,s.books[index]->path)){
            auto* placeholder=MlLabel(row.cover,"EPUB",MlText::MetaBold);
            lv_obj_center(placeholder);
        }
        lv_label_set_text(row.author, s.books[index]->author.c_str());
        lv_label_set_text(row.title, s.books[index]->title.c_str());
        lv_obj_add_flag(row.resume, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(row.status, LV_OBJ_FLAG_HIDDEN);
        row.shown = -3;
    }
    if (s.empty != nullptr) {
        if (s.loaded && s.books.empty()) {
            // An unreadable or missing card used to look like an empty library.
            const char* problem = StorageCardProblemText();
            lv_label_set_text(s.empty, problem ? problem : kNoBooks);
            lv_obj_remove_flag(s.empty, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s.empty, LV_OBJ_FLAG_HIDDEN);
        }
    }
    char text[32];
    std::snprintf(text, sizeof(text), LangString_LIBRARY_PAGE_FMT, s.page + 1, PageCount());
    lv_label_set_text(s.page_label, s.loaded ? text : LangString_LIBRARY_READING_SD);
    RefreshProgress();
    LoadVisibleCovers();
}
static void ShowPage() {
    if (s.screen == nullptr) {
        return;
    }
    s.page = std::clamp(s.page, 0, PageCount() - 1);
    LeaveCoverPage();
    s_page_frames.CancelDetails();
    s.timed = false;
    s.asked_us = esp_timer_get_time();
    std::fill(std::begin(s.covers),std::end(s.covers),ShownCover{});
    ShowPageContent();
    if(s.list&&!GroupList()){
        // Titles and authors otherwise come with the covers.
        CheckListedFiles();
        EnsureIndex();
    }
}

// The time of the first page counts from opening the Library and not from its last change.
static void ShowFirstPage() {
    const int64_t asked_us = s.asked_us;
    ApplyFilter();
    s.asked_us = asked_us;
}

static void ApplyScan(void* user_data) {
    std::unique_ptr<ScanResult> result(static_cast<ScanResult*>(user_data));
    if (result->generation != s_generation.load() || s.screen == nullptr) {
        return;
    }
    s.more = result->more;
    // The list prepared while Home was shown is on screen already: drawn again only when the card says otherwise. A list
    // that is shorter because there is less memory now says nothing new.
    const bool shorter = result->more && result->books.size() < s.all.size();
    if (s.loaded && (shorter || std::equal(s.all.begin(), s.all.end(), result->books.begin(), result->books.end(),
                                           [](const Book& a, const Book& b) {
                                               return a.path == b.path && a.title == b.title && a.author == b.author &&
                                                      a.indexed == b.indexed;
                                           }))) {
        TellMoreBooks();
        return;
    }
    const int page = s.loaded ? s.page : 0;
    s.all = std::move(result->books);
    s.loaded = true;
    ShowFirstPage();
    if (page > 0 && PageCount() > 1) {  // the card is read again after the first picture: the page may have been turned
        s.page = page;
        ShowPage();
    }
    if(s.filter!=0||!s.query.empty())EnsureIndex();
    if(s.list)TellMoreBooks();  // no covers are waited for there
    ESP_LOGI(kTag, "books=%u", static_cast<unsigned>(s.books.size()));
}

// Vietnamese search ignores case and common accents. Original metadata is
// never modified. Author indexing happens in bounded Storage jobs on demand.
static std::string SearchKey(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for(size_t i=0;i<text.size();) {
        const auto lead=static_cast<unsigned char>(text[i]);
        uint32_t cp=lead;size_t n=1;
        if((lead&0xe0)==0xc0){cp=lead&31;n=2;}
        else if((lead&0xf0)==0xe0){cp=lead&15;n=3;}
        else if((lead&0xf8)==0xf0){cp=lead&7;n=4;}
        if(i+n>text.size())break;
        for(size_t j=1;j<n;++j)cp=(cp<<6)|(static_cast<unsigned char>(text[i+j])&63);
        if(cp<128){out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(cp))));}
        else if(cp>=0x300&&cp<=0x36f){} // combining marks
        else if(cp<0xc0||(cp>0x1b0&&cp<0x1ea0)||cp>0x1ef9)out.append(text,i,n); // none of the letters below
        else {
            const char32_t* groups[]={U"àáảãạăằắẳẵặâầấẩẫậÀÁẢÃẠĂẰẮẲẴẶÂẦẤẨẪẬ",U"èéẻẽẹêềếểễệÈÉẺẼẸÊỀẾỂỄỆ",U"ìíỉĩịÌÍỈĨỊ",U"òóỏõọôồốổỗộơờớởỡợÒÓỎÕỌÔỒỐỔỖỘƠỜỚỞỠỢ",U"ùúủũụưừứửữựÙÚỦŨỤƯỪỨỬỮỰ",U"ỳýỷỹỵỲÝỶỸỴ",U"đĐ"};
            const char latin[]="aeiouyd";bool found=false;
            for(int k=0;k<7&&!found;++k)for(auto* p=groups[k];*p;++p)if(*p==cp){out.push_back(latin[k]);found=true;break;}
            if(!found)out.append(text,i,n);
        }
        i+=n;
    }
    return out;
}
static void ApplyFilter(){
    if(!s.screen)return;
    s.books.clear();s.groups.clear();s.reading_count=0;
    s.shown_books=-1;s.shown_reading=-1;
    const bool group_list=GroupList();
    const bool pending=GroupsPending();
    const std::string query=SearchKey(s.query);
    const int64_t started_us=esp_timer_get_time();
    std::vector<std::string> title_keys(query.empty()&&s.filter==0?0:s.all.size());  // of the books that need one
    std::unordered_map<std::string,size_t> group_index;
    std::vector<size_t> filtered_indices;
    filtered_indices.reserve(s.all.size());
    for(size_t i=0;i<s.all.size();++i) {
        auto& b=s.all[i];
        if(!query.empty()) {
            title_keys[i]=SearchKey(b.title);
            if(title_keys[i].find(query)==std::string::npos &&
               SearchKey(b.author).find(query)==std::string::npos && SearchKey(b.path).find(query)==std::string::npos)
                continue;
        }
        if(s.filter!=0){
            if(pending)continue;
            auto group=GroupFor(b);
            if(group_list){
                if(DetectFormatByPath(b.path.c_str())==BookFormat::kEpub){
                    group.cover_path=b.path;
                    group.cover_sort_key=query.empty()?SearchKey(b.title):title_keys[i];
                }
                ml_library::AddGroup(s.groups,std::move(group),group_index);continue;
            }
            if(group.key!=s.group_key)continue;
            if(query.empty())title_keys[i]=SearchKey(b.title);
        }
        BookSession::ProgressPeek peek;
        if(BookProgressCacheTryGet(b.path.c_str(),peek)) b.progress_x10=peek.progress_x10;
        if(IsReading(b.progress_x10)) ++s.reading_count;
        s.books.push_back(&b);
        filtered_indices.push_back(i);
    }
    if(group_list)ml_library::SortGroups(s.groups);
    else if(s.filter!=0) {
        std::stable_sort(filtered_indices.begin(),filtered_indices.end(),[&](size_t a,size_t b){
            return title_keys[a]<title_keys[b];
        });
        std::vector<Book*> sorted;
        sorted.reserve(s.books.size());
        for(size_t index:filtered_indices) sorted.push_back(&s.all[index]);
        s.books=std::move(sorted);
    }
    if(const int ms=static_cast<int>((esp_timer_get_time()-started_us)/1000);ms>=20)
        ESP_LOGI(kTag,"perf list filter=%d search=%d books=%u groups=%u ms=%d",s.filter,query.empty()?0:1,
                 static_cast<unsigned>(s.books.size()),static_cast<unsigned>(s.groups.size()),ms);
    if(s.one){
        // The chosen list is bold; inside an author or collection its name takes the place of the three words.
        for(int i=0;i<3;++i)if(s.tab_labels[i])
            lv_obj_set_style_text_font(s.tab_labels[i],MlFont(i==s.filter?MlText::BodyBold:MlText::Body),0);
        if(s.tab_row)lv_obj_set_flag(s.tab_row,LV_OBJ_FLAG_HIDDEN,!s.group_key.empty());
        if(s.group_back&&!s.group_key.empty())
            lv_label_set_text(lv_obj_get_child(s.group_back,0),("‹  "+s.group_label).c_str());
        if(s.search_label)lv_obj_set_style_text_font(s.search_label,MlFont(s.query.empty()?MlText::Body:MlText::BodyBold),0);
    }else for(int i=0;i<3;++i)if(s.tabs[i]){
        lv_obj_set_style_border_width(s.tabs[i],i==s.filter?3:0,0);
        lv_obj_set_style_border_side(s.tabs[i],LV_BORDER_SIDE_BOTTOM,0);
    }
    if(s.group_back)lv_obj_set_flag(s.group_back,LV_OBJ_FLAG_HIDDEN,s.group_key.empty());
    if(s.empty)lv_label_set_text(s.empty,pending?LangString_LIBRARY_METADATA_PENDING:
        (!s.query.empty()?LangString_LIBRARY_NO_MATCHES:(s.filter==2?LangString_LIBRARY_NO_COLLECTIONS:LangString_LIBRARY_NO_BOOKS_IMPORT)));
    s.page=0;ShowPage();
}
static void LeaveGroup(){
    if(s.group_key.empty())return;
    s.group_key.clear();s.group_label.clear();
    ApplyFilter();
    s.page=std::clamp(s.group_page,0,PageCount()-1);
    if(s.page)ShowPage();
}
struct IndexBatch{uint32_t generation;size_t start;std::vector<Book> books;bool ok=false;};
static void IndexNext();
static void ApplyIndex(void* arg){
    std::unique_ptr<IndexBatch> batch(static_cast<IndexBatch*>(arg));
    if(!s.screen||batch->generation!=s_generation.load())return;
    if(!batch->ok){
        s.indexing=false;
        // The list reads titles by itself and tries again with the next page.
        if(s.filter!=0||!s.query.empty())ScreenShowToast(LangString_LIBRARY_SD_NOT_READY);
        return;
    }
    for(size_t i=0;i<batch->books.size();++i){
        const size_t idx=batch->start+i;
        if(idx<s.all.size()&&s.all[idx].path==batch->books[i].path) {
            // The asynchronous metadata batch may predate a progress result.
            batch->books[i].progress_x10=s.all[idx].progress_x10;
            s.all[idx]=std::move(batch->books[i]);
        }
    }
    if(s.list&&!GroupList())ShowTextRows();
    IndexNext();
}
static void IndexNext(){
    if(!s.screen||!s.indexing)return;
    while(s.index_pos<s.all.size()&&s.all[s.index_pos].indexed)++s.index_pos;
    if(s.index_pos>=s.all.size()){s.indexing=false;if(s.filter!=0||!s.query.empty())ApplyFilter();return;}
    size_t start=s.index_pos,size=12;
    // List: the books on screen first.
    if(s.list&&!GroupList())for(int i=0;i<PerPage();++i){
        const size_t idx=static_cast<size_t>(s.page*PerPage()+i);
        if(idx>=s.books.size())break;
        if(s.books[idx]->indexed)continue;
        start=static_cast<size_t>(s.books[idx]-s.all.data());
        size=static_cast<size_t>(PerPage()-i);
        break;
    }
    const size_t end=std::min(start+size,s.all.size());
    std::vector<Book> books(s.all.begin()+start,s.all.begin()+end);
    const auto generation=s_generation.load();
    // The whole list is rewritten on every save: do that once per 96 books and at the end, not per batch.
    const auto indexed=[](const Book& b){return b.indexed;};
    const bool last=std::all_of(s.all.begin(),s.all.begin()+start,indexed)&&std::all_of(s.all.begin()+end,s.all.end(),indexed);
    if(!TaskExecutor::Schedule([generation,start,last,books=std::move(books)]() mutable {
        if(generation!=s_generation.load())return;
        auto batch=std::unique_ptr<IndexBatch>(new(std::nothrow) IndexBatch{generation,start,std::move(books),false});
        if(!batch)return;
        {
            SdAccessTransaction transaction;
            if(transaction&&!SdAccessIsQuiescing()){
                batch->ok=true;
                for(auto& b:batch->books){
                    if(generation!=s_generation.load())return;
                    if(!b.indexed&&DetectFormatByPath(b.path.c_str())==BookFormat::kEpub){
                        std::string title,author;
                        struct stat st{};
                        const size_t size=stat(b.path.c_str(),&st)==0?static_cast<size_t>(st.st_size):0;
                        if(MetaLookup(b.path,size,title,author)){
                            if(!title.empty())b.title=title;
                            b.author=author;
                        }else{
                            EpubDocument doc;
                            if(doc.Open(b.path.c_str(),false)){
                                if(!doc.Title().empty())b.title=doc.Title();
                                b.author=doc.Author();doc.Close();
                            }
                            MetaStore(b.path,size,b.title,b.author);
                        }
                    }
                    b.indexed=true;
                }
                static int unsaved_batches=0; // Storage worker only
                if(last||++unsaved_batches>=BatchesPerSave()){MetaSave();unsaved_batches=0;}
            }
        }
        auto* raw=batch.release();if(!ScreenLvAsync(ApplyIndex,raw))delete raw;
    },TaskDomain::Storage)){s.indexing=false;if(s.filter!=0||!s.query.empty())ScreenShowToast(LangString_COMMON_BUSY_RETRY);}
}
static void EnsureIndex(){
    if(!s.loaded||s.indexing||std::none_of(s.all.begin(),s.all.end(),[](const Book& b){return !b.indexed;}))return;
    s.indexing=true;s.index_pos=0;IndexNext();
}
static void OnFilter(lv_event_t* e){
    s.filter=static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    s.group_key.clear();s.group_label.clear();s.group_page=0;
    ApplyFilter();
    if(s.filter!=0)EnsureIndex();
}
static void CloseSearch(){
    if(s.search_keyboard&&lv_obj_is_valid(s.search_keyboard))lv_obj_delete(s.search_keyboard);
    if(s.search_panel&&lv_obj_is_valid(s.search_panel))lv_obj_delete(s.search_panel);
    s.search_keyboard=nullptr;s.search_panel=nullptr;s.search_text=nullptr;
}
// Trial builds only: test books made or removed in short jobs, so that the card stays free for the rest of the reader.
struct TestBatch {
    int next = 1, last = 0;
    bool make = false, ok = true;
    int64_t started_us = 0;
};
static bool s_test_running = false;  // UI task
static void NextTestBatch(void* data);
static void RunTestBatch(TestBatch* batch) {
    const bool scheduled = TaskExecutor::Schedule([batch] {
        {
            SdAccessTransaction transaction;
            batch->ok = transaction && !SdAccessIsQuiescing();
            for (int n = 0; n < 10 && batch->ok && batch->next <= batch->last; ++n) {
                batch->ok = batch->make ? test_books::Make(SD_PATH_BOOKS, batch->next) : test_books::Remove(SD_PATH_BOOKS, batch->next);
                if (batch->ok) ++batch->next;
            }
            if (batch->ok && !batch->make && batch->next > batch->last) {
                MetaLoad();
                {
                    std::lock_guard<std::mutex> lock(s_meta_mutex);
                    for (int i = 1; i <= test_books::kAll; ++i) {
                        if (s_meta.erase(test_books::Path(SD_PATH_BOOKS, i))) {
                            s_meta_dirty = true;
                            ++s_meta_generation;
                        }
                    }
                }
                MetaSave();
            }
        }
        if (!ScreenLvAsync(NextTestBatch, batch)) {
            s_test_running = false;
            delete batch;
        }
    }, TaskDomain::Storage);
    if (!scheduled) {
        batch->ok = false;
        NextTestBatch(batch);
    }
}
static void NextTestBatch(void* data) {
    auto* batch = static_cast<TestBatch*>(data);
    const int done = batch->next - 1;
    char text[96];
    if (batch->ok && done < batch->last) {
        PowerPolicy::GetInstance().NotifyUserActivity();  // no standby half way
        if (done % 200 == 0) {
            std::snprintf(text, sizeof(text), "Test books: %d / %d", done, batch->last);
            ScreenShowToast(text);
        }
        RunTestBatch(batch);
        return;
    }
    ESP_LOGI(kTag, "test books make=%d done=%d/%d ms=%d", batch->make, done, batch->last,
             static_cast<int>((esp_timer_get_time() - batch->started_us) / 1000));
    std::snprintf(text, sizeof(text), batch->ok ? "Test books: done. Go Home, then open the Library." : "Test books stopped at %d. Type it again.", done);
    delete batch;
    s_test_running = false;
    InvalidateBookLibraryCache();
    ScreenShowToast(text);
}
static bool StartTestBooks(const std::string& typed) {
    const int wanted = test_books::Wanted(typed);
    if (wanted < 0) return false;
    if (std::exchange(s_test_running, true)) return true;
    auto* batch = new TestBatch;
    batch->make = wanted > 0;
    batch->last = batch->make ? wanted : test_books::kAll;
    batch->started_us = esp_timer_get_time();
    ScreenShowToast(batch->make ? "Making test books…" : "Removing test books…");
    RunTestBatch(batch);
    return true;
}
static void ApplySearch(void*){
    if(!s.screen||!s.search_panel)return;
    if(StartTestBooks(Lower(s.draft))){CloseSearch();return;}
    s.query=s.draft;CloseSearch();s.group_key.clear();s.group_label.clear();s.group_page=0;ApplyFilter();
    if(!s.query.empty())EnsureIndex();
}
static void SearchKeyboard(ScreenKeyboardEvent event,const char* text,void*){
    if(!s.search_text)return;
    if(event==ScreenKeyboardEvent::kConfirm){lv_async_call(ApplySearch,nullptr);return;}
    if(event==ScreenKeyboardEvent::kClear)s.draft.clear();
    if(event==ScreenKeyboardEvent::kInsert&&text&&s.draft.size()<120)s.draft+=text;
    if(event==ScreenKeyboardEvent::kBackspace&&!s.draft.empty()){
        size_t n=s.draft.size()-1;while(n>0&&(static_cast<unsigned char>(s.draft[n])&0xc0)==0x80)--n;s.draft.resize(n);
    }
    lv_label_set_text(s.search_text,s.draft.c_str());
}
static void OnSearch(lv_event_t*){
    if(!s.screen||s.search_panel)return;
    s.draft=s.query;
    auto* panel=MlBox(s.screen,false);s.search_panel=panel;
    lv_obj_set_size(panel,LV_HOR_RES,LV_VER_RES);lv_obj_add_flag(panel,LV_OBJ_FLAG_CLICKABLE);
    auto* col=MlColumn(panel,16);lv_obj_set_pos(col,MlD(18),MlD(28));lv_obj_set_width(col,LV_HOR_RES-2*MlD(18));
    MlLabel(col,LangString_LIBRARY_FIND_BOOKS,MlText::Page);
    MlLabel(col,LangString_LIBRARY_TITLE_AUTHOR,MlText::Meta);
    s.search_text=MlLabel(col,s.draft.c_str(),MlText::Body,LV_HOR_RES-2*MlD(18),LV_LABEL_LONG_WRAP);
    EpdSetContentRole(s.search_text,EpdContentRole::FastMonochrome);  // typed text must not need the slow grey update
    // Underlined input line instead of a "|" cursor character.
    lv_obj_set_style_border_side(s.search_text,LV_BORDER_SIDE_BOTTOM,0);
    lv_obj_set_style_border_width(s.search_text,2,0);
    lv_obj_set_style_border_color(s.search_text,UiColorForeground(),0);
    lv_obj_set_style_pad_bottom(s.search_text,MlD(4),0);
    lv_obj_set_style_min_height(s.search_text,lv_font_get_line_height(MlFont(MlText::Body))+MlD(4),0);
    auto* row=MlRow(col,10);
    MlPillButton(row,LangString_LIBRARY_FIND,true,44,[](lv_event_t*){lv_async_call(ApplySearch,nullptr);});
    MlPillButton(row,LangString_COMMON_CANCEL,false,44,[](lv_event_t*){lv_async_call([](void*){CloseSearch();},nullptr);});
    s.search_keyboard=ScreenKeyboardCreate(s.screen,nullptr,SearchKeyboard);
    if(s.search_keyboard){ScreenKeyboardReset(s.search_keyboard);lv_obj_move_foreground(s.search_keyboard);}
}
static lv_obj_t* CreatePendingBook() {
    std::string path;
    path.swap(s_pending_open);
    return BookScreen::CreateForPath(path);
}

static void OpenPendingAsync(void*) {
    if (!s_pending_open.empty()) {
        ScreenNavigateTo(CreatePendingBook);
    }
}

static void OnRowClicked(lv_event_t* e) {
    const int index = s.page * PerPage() + static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if(GroupList()){
        if(index<0||index>=static_cast<int>(s.groups.size()))return;
        s.group_page=s.page;s.group_key=s.groups[index].key;s.group_label=s.groups[index].label;
        ApplyFilter();return;
    }
    if (index < 0 || index >= static_cast<int>(s.books.size())) {
        return;
    }
    s_pending_open = s.books[index]->path;
    StopCoverPrefetch();
    if (lv_async_call(OpenPendingAsync, nullptr) != LV_RESULT_OK) {
        s_pending_open.clear();
    }
}

// A finger that stays on a book: mark it as read, or as unread when it is finished.
struct MarkResult {
    std::string path;
    int x10 = 0;  // as in the row; -1 when nothing changed
    int error = 0;
};
static void ApplyMark(void* data) {
    std::unique_ptr<MarkResult> result(static_cast<MarkResult*>(data));
    if (result->x10 < 0) {
        ScreenShowToast(result->error == EBUSY ? LangString_COMMON_BUSY_RETRY
                        : result->error == ENOTSUP ? LangString_LIBRARY_OPEN_ONCE
                                                   : LangString_LIBRARY_MARK_FAILED);
        return;
    }
    ScreenShowToast(result->x10 ? LangString_LIBRARY_MARKED_READ : LangString_LIBRARY_MARKED_UNREAD);
    if (s.screen && s.screen == lv_screen_active() && s.loaded) RefreshProgress();
}
static void MarkBook(const std::string& path, bool finished) {
    const bool scheduled = TaskExecutor::Schedule([path, finished] {
        auto result = std::unique_ptr<MarkResult>(new (std::nothrow) MarkResult);
        if (!result) return;
        result->path = path;
        int before = -1;
        errno = 0;
        const bool ok = BookSession::SetFinished(path.c_str(), finished, before);
        result->error = ok ? 0 : errno;
        result->x10 = !ok ? -1 : finished ? 1000 : 0;
        ESP_LOGI(kTag, "operation=mark finished=%d before=%d ok=%d errno=%d", finished, before, ok, result->error);
        // The sync server keeps the place where reading stopped. After starting again it must not bring that place back.
        if (ok && !finished && before > 0) KosyncNotePosition(path, 0, 1000);
        auto* raw = result.release();
        if (!ScreenLvAsync(ApplyMark, raw)) delete raw;
    }, TaskDomain::Storage);
    if (!scheduled) ScreenShowToast(LangString_COMMON_BUSY_RETRY);
}
static void OnRowLongPressed(lv_event_t* e) {
    const int index = s.page * PerPage() + static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if (!s.screen || s.search_panel || GroupList() || index < 0 || index >= static_cast<int>(s.books.size())) return;
    const auto& book = *s.books[index];
    BookSession::ProgressPeek peek;
    // One book shows covers only: there the progress may not have been read yet, and both are offered.
    const bool known = book.progress_x10 != -2 || BookProgressCacheTryGet(book.path.c_str(), peek);
    const int x10 = book.progress_x10 != -2 ? book.progress_x10 : peek.progress_x10;
    ScreenDialogAction actions[3];
    size_t count = 0;
    const std::string path = book.path;
    if (!known || x10 < 995) actions[count++] = {LangString_LIBRARY_MARK_READ, [path] { MarkBook(path, true); }};
    if (!known || x10 >= 995) actions[count++] = {LangString_LIBRARY_MARK_UNREAD, [path] { MarkBook(path, false); }};
    actions[count++] = {LangString_COMMON_CANCEL, {}};
    lv_obj_t* title = nullptr;
    if (ScreenShowChoiceDialog(s.screen, book.title.c_str(), actions, count, &title) && title) {
        const auto* font = MlFont(MlText::BodyBold);
        lv_obj_set_style_text_font(title, font, 0);
        lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
        lv_obj_set_style_max_height(title, 3 * lv_font_get_line_height(font), 0);
    }
}

static bool TurnPage(int delta) {
    const int next = std::clamp(s.page + delta, 0, PageCount() - 1);
    if (next != s.page) {
        s.page = next;
        ShowPage();
    }
    return true;
}

static void OnPrev(lv_event_t*) {
    TurnPage(-1);
}

static void OnNext(lv_event_t*) {
    TurnPage(1);
}

static void OnTransfer(lv_event_t*) {
    MlOpenTab(MlTab::Transfer);
}

static bool OnKey(const char* key) {
    if (key == nullptr) {
        return false;
    }
    if(s.search_panel){if(std::strcmp(key,"vk_home")==0)CloseSearch();return true;}
    if(std::strcmp(key,"vk_home")==0&&!s.group_key.empty()){LeaveGroup();return true;}
    if (std::strcmp(key, "vk_next") == 0) {
        return TurnPage(1);
    }
    if (std::strcmp(key, "vk_prev") == 0) {
        return TurnPage(-1);
    }
    return false;
}

static bool OnPageKey(const char* key, bool long_press) {
    if (long_press) {
        return true;
    }
    return OnKey(key);
}

static void OnTimer(lv_timer_t*) {
    if (s.screen != nullptr && s.screen == lv_screen_active() && s.loaded) {
        RefreshProgress();
    }
}

static lv_obj_t* RoundIconButton(lv_obj_t* parent, const char* symbol, lv_event_cb_t cb) {
    auto* button = MlBox(parent, false);
    lv_obj_set_size(button, MlD(44), MlD(40));
    lv_obj_set_style_radius(button, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_color(button, UiColorForeground(), 0);
    lv_obj_set_style_border_width(button, std::max<lv_coord_t>(2, MlD(1)), 0);
    lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
    HapticAttachClick(button);
    lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, nullptr);
    auto* icon = lv_label_create(button);
    lv_obj_set_style_text_font(icon, &font_awesome_30_1, 0);
    lv_obj_set_style_text_color(icon, UiColorForeground(), 0);
    lv_label_set_text(icon, symbol);
    lv_obj_center(icon);
    return button;
}

static int s_open_filter = 0;
void MonoleafLibrary_OpenList(int filter) { s_open_filter = std::clamp(filter, 0, 2); }

lv_obj_t* MonoleafLibrary_OneBookWords(lv_obj_t* root, int selected, lv_event_cb_t cb, lv_obj_t** labels) {
    using namespace one_book;
    constexpr int kWords = 4;
    static const char* const* const names[kWords] = {&LangString_LIBRARY_BOOKS, &LangString_LIBRARY_AUTHORS, &LangString_LIBRARY_COLLECTIONS, &LangString_LIBRARY_AUDIO};
    int width[kWords], x[kWords];
    for (int i = 0; i < kWords; ++i) {
        lv_point_t bold{};  // the places are for the bold form, so choosing another word moves nothing
        lv_text_get_size(&bold, *names[i], MlFont(MlText::BodyBold), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        width[i] = static_cast<int>(bold.x);
    }
    const int gap = SpreadWords(width, kWords, x);
    auto* row = MlBox(root, false);
    lv_obj_set_pos(row, 0, kTabsY);
    lv_obj_set_size(row, kPanelW, kTabsH);
    for (int i = 0; i < kWords; ++i) {
        auto* word = MlWordButton(row, *names[i], cb, i);
        const int left = i ? x[i] - gap / 2 : kMargin;
        const int right = i + 1 < kWords ? x[i] + width[i] + gap / 2 : kPanelW - kMargin;
        lv_obj_set_pos(word, left, 0);
        lv_obj_set_size(word, right - left, kTabsH);
        auto* label = lv_obj_get_child(word, 0);
        if (i == selected) lv_obj_set_style_text_font(label, MlFont(MlText::BodyBold), 0);
        // By the start of the word: bold and regular begin at the same pixel; the last one ends at the margin.
        if (i + 1 < kWords) lv_obj_align(label, LV_ALIGN_LEFT_MID, x[i] - left, 0);
        else lv_obj_align(label, LV_ALIGN_RIGHT_MID, 0, 0);
        if (labels) labels[i] = label;
    }
    return row;
}

// A short touch opens; one that stays offers the marks. CLICKED would also come at the end of a long one.
static void ListenToRow(lv_obj_t* target, int i) {
    auto* arg = reinterpret_cast<void*>(static_cast<intptr_t>(i));
    HapticAttachClick(target);
    lv_obj_add_event_cb(target, OnRowClicked, LV_EVENT_SHORT_CLICKED, arg);
    lv_obj_add_event_cb(target, OnRowLongPressed, LV_EVENT_LONG_PRESSED, arg);
}
static void MakeRowClickable(lv_obj_t* target, int i) {
    lv_obj_add_flag(target, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(target, LV_OBJ_FLAG_HIDDEN);
    ListenToRow(target, i);
}
// Made when a page of names is first shown; a page of covers opens without them.
static void CreateGridTextRow(int i) {
    const one_book::Box line = one_book::GroupRow(i);
    auto* name = CreateTextRow(s.names_parent, i, line.w, line.h);
    lv_obj_set_pos(name, line.x, line.y);
    MakeRowClickable(name, i);
}
static void BuildOneBookLibrary(lv_obj_t* scr) {
    using namespace one_book;
    auto* root = MlBox(scr, false);
    lv_obj_set_size(root, LV_HOR_RES, LV_VER_RES);

    s.tab_row = MonoleafLibrary_OneBookWords(root, s.filter, [](lv_event_t* e) {
        if (reinterpret_cast<intptr_t>(lv_event_get_user_data(e)) != 3) return OnFilter(e);
        lv_async_call([](void*) { ScreenNavigateReplace(MonoleafAudiobooks_Create); }, nullptr);
    }, s.tab_labels);
    const lv_coord_t bold_line = lv_font_get_line_height(MlFont(MlText::BodyBold));
    s.group_back = MlWordButton(root, "", [](lv_event_t*) { LeaveGroup(); });
    lv_obj_set_pos(s.group_back, kMargin, kTabsY);
    lv_obj_set_size(s.group_back, kPanelW - 2 * kMargin, kTabsH);
    auto* group = lv_obj_get_child(s.group_back, 0);
    lv_obj_set_style_text_font(group, MlFont(MlText::BodyBold), 0);
    lv_label_set_long_mode(group, LV_LABEL_LONG_DOT);
    lv_obj_set_size(group, kPanelW - 2 * kMargin, bold_line);
    lv_obj_add_flag(s.group_back, LV_OBJ_FLAG_HIDDEN);

    for (int i = 0; i < kPerPage; ++i) {
        auto& row = s.rows[i];
        if (!s.list) {
            const Box tile = Tile(i);
            row.row = MlBox(root, false);
            lv_obj_set_pos(row.row, tile.x, tile.y);
            lv_obj_set_size(row.row, tile.w, tile.h);
            lv_obj_add_flag(row.row, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
            row.cover = MlBox(row.row, false);
            lv_obj_set_size(row.cover, tile.w, tile.h);
            lv_obj_add_flag(row.cover, LV_OBJ_FLAG_OVERFLOW_VISIBLE);  // the hairline around a cover
        }
        if (row.row != nullptr) MakeRowClickable(row.row, i);
    }
    s.names_parent = root;
    s.empty = MlLabel(root, kNoBooks, MlText::Body, kPanelW - 2 * kMargin, LV_LABEL_LONG_WRAP);
    lv_obj_set_pos(s.empty, kMargin, kGridY + 20);
    lv_obj_add_flag(s.empty, LV_OBJ_FLAG_HIDDEN);

    // Search            ‹  1 / 6  ›            Import
    auto* search = MlWordButton(root, LangString_LIBRARY_SEARCH, OnSearch);
    lv_obj_set_pos(search, kMargin, kPagerY);
    lv_obj_set_size(search, kWordW, kPagerH);
    s.search_label = lv_obj_get_child(search, 0);
    lv_obj_align(s.search_label, LV_ALIGN_LEFT_MID, 0, 0);
    auto* import = MlWordButton(root, LangString_NAV_IMPORT, OnTransfer);
    lv_obj_set_pos(import, kPanelW - kMargin - kWordW, kPagerY);
    lv_obj_set_size(import, kWordW, kPagerH);
    lv_obj_align(lv_obj_get_child(import, 0), LV_ALIGN_RIGHT_MID, 0, 0);
    const lv_coord_t line = lv_font_get_line_height(MlFont(MlText::Body));
    s.page_label = MlLabel(root, "", MlText::Body, kPageLabelW);
    lv_obj_set_height(s.page_label, line);
    lv_obj_set_pos(s.page_label, (kPanelW - kPageLabelW) / 2, kPagerY + (kPagerH - line) / 2);
    lv_obj_set_style_text_align(s.page_label, LV_TEXT_ALIGN_CENTER, 0);
    for (int i = 0; i < 2; ++i) {
        s.arrows[i] = MlWordButton(root, i ? "›" : "‹", i ? OnNext : OnPrev);
        lv_obj_set_size(s.arrows[i], kArrowW, kPagerH);
        lv_obj_set_pos(s.arrows[i], ArrowX(i), kPagerY);
        lv_obj_add_flag(s.arrows[i], LV_OBJ_FLAG_HIDDEN);
    }
}

/* ---------- Ready before it is opened ----------
 * While Home is shown: the books are listed, the covers of the first page are put in memory, and books without a cover at
 * the size of the tile or without a title get them, one at a time. All of it stops when Home is left. */
namespace {
struct Ready {
    bool running = false;  // a job is under way
    bool listed = false;   // `books` was read since Home appeared
    bool page = false;     // the covers of the first page are in memory
    bool worked = false;   // new covers or titles: the list and the first page are looked at once more
    bool again = false;    // that was done
    bool unsaved = false;  // new titles are not on the card yet
    uint32_t revision = 0;
    std::vector<std::string> recent;
    std::vector<Book> books;
    bool more = false;  // as in LibraryUi
    std::vector<std::string> rest;  // the books that were not checked yet
    size_t next = 0;
    std::vector<uint32_t> checked;  // hashes of the paths checked since power-on; one block and not many small ones
};
struct ReadyResult {
    uint32_t epoch = 0;
    bool finished = false, worked = false, titles = false;
    size_t checked = 0;
};
uint32_t PathHash(const std::string& path) { return static_cast<uint32_t>(std::hash<std::string>{}(path)); }
Ready s_ready;  // UI task
}  // namespace
static constexpr size_t kReadyBatch = 32;
static constexpr size_t kReadySortBooks = 200;
static constexpr int64_t kReadyWorkUs = 200 * 1000;  // then the next second goes on, so that other pictures get their turn

static size_t ReadyPageSize() { return static_cast<size_t>(HomeMinimal_IsOneBook() ? one_book::kPerPage : kListRows); }

// The prepared list may stand for a scan: same card, and no title found since. After reading only the order has changed;
// a short list is put in order here, on the UI task, and a long one is read again.
static bool ReadyListUsable(const std::vector<std::string>& recent) {
    if (s_ready.books.empty() || s_ready.worked || s_ready.revision != BookLibraryRevision()) return false;
    if (s_ready.recent == recent) return true;
    if (s_ready.books.size() > kReadySortBooks) return false;
    SortBooks(recent, s_ready.books);
    s_ready.recent = recent;
    return true;
}

static void RunReadyJob(const CoverJob& job) {
    const int64_t started_us = esp_timer_get_time();
    CoverStats stats;
    bool new_metadata = false;
    ReadyResult done;
    done.epoch = job.epoch;
    done.checked = job.paths.size();
    const auto load = [&](size_t i, bool may_open_book) {
        LibraryCoverResult unused;
        return LoadCover(job, job.paths[i], {}, may_open_book, unused, stats, new_metadata);
    };
    if (job.only_missing) {
        for (size_t i = 0; i < job.paths.size(); ++i) {
            done.checked = i;
            if (load(i, true) == cover_page::Step::Stop) break;
            done.checked = i + 1;
            if (esp_timer_get_time() - started_us >= kReadyWorkUs) break;
        }
        done.finished = done.checked == job.paths.size();
    } else {
        done.finished = cover_page::Run(static_cast<int>(job.paths.size()), load, [] {},
                                        [] { return esp_timer_get_time(); }, [] { return false; }, [] {});
    }
    if (job.progress && done.finished) ReadProgressAhead(job, job.paths);
    done.titles = new_metadata;
    done.worked = new_metadata || stats.book > 0;
    if (!job.only_missing || done.worked || stats.saved) {
        ESP_LOGI("MlPerf", "library ready %s=%u memory=%d tile=%d saved=%d book=%d ms=%d",
                 job.only_missing ? "checked" : "page", static_cast<unsigned>(done.checked), stats.memory, stats.tile,
                 stats.saved, stats.book, static_cast<int>((esp_timer_get_time() - started_us) / 1000));
    }
    auto* raw = new (std::nothrow) ReadyResult(done);
    if (raw && !ScreenLvAsync(
                   [](void* data) {
                       std::unique_ptr<ReadyResult> result(static_cast<ReadyResult*>(data));
                       if (result->epoch != s_cover_epoch.load()) return;
                       s_ready.running = false;
                       s_ready.worked = s_ready.worked || result->worked;
                       s_ready.unsaved = s_ready.unsaved || result->titles;
                       if (!s_ready.page) {
                           s_ready.page = result->finished;
                           return;
                       }
                       for (; result->checked > 0 && s_ready.next < s_ready.rest.size(); --result->checked) {
                           s_ready.checked.push_back(PathHash(s_ready.rest[s_ready.next++]));
                       }
                   },
                   raw)) {
        delete raw;
    }
}

static void ApplyReadyList(void* data) {
    std::unique_ptr<ScanResult> result(static_cast<ScanResult*>(data));
    if (result->generation != s_cover_epoch.load()) return;
    s_ready.running = false;
    s_ready.listed = true;
    s_ready.books = std::move(result->books);
    s_ready.more = result->more;
    s_ready.rest.clear();
    s_ready.next = 0;
    std::sort(s_ready.checked.begin(), s_ready.checked.end());
    for (const auto& book : s_ready.books) {
        const auto& path = book.path;
        if (DetectFormatByPath(path.c_str()) != BookFormat::kTxt &&
            !std::binary_search(s_ready.checked.begin(), s_ready.checked.end(), PathHash(path))) {
            s_ready.rest.push_back(path);
        }
    }
    MonoleafLibrary_GetReady();  // the first page at once
}

void MonoleafLibrary_GetReady() {
    if (s.screen || s_ready.running || MonoleafLibraryList() || SdAccessIsQuiescing() || PowerLifecycleIsPoweringOff()) {
        return;
    }
    const uint32_t revision = BookLibraryRevision();
    if (!s_ready.listed || s_ready.revision != revision) {
        s_ready.listed = s_ready.page = s_ready.worked = false;
        s_ready.revision = revision;
        s_ready.books.clear();
        BookHomeSnapshotLoadRecentAbsPaths(s_ready.recent);
        s_ready.running = ScheduleScan(s_cover_epoch, s_ready.recent, ApplyReadyList);
        return;
    }
    CoverJob job;
    job.size = LibraryCoverSize(HomeMinimal_IsOneBook());
    if (!s_ready.page) {
        for (size_t i = 0; i < std::min(ReadyPageSize(), s_ready.books.size()); ++i) {
            job.paths.push_back(s_ready.books[i].path);
        }
        if (job.paths.empty()) {
            s_ready.page = true;
            return;
        }
        job.only_missing = !ListThumbnailsFit(job.paths.size() * job.size.w * job.size.h);
        job.progress = !HomeMinimal_IsOneBook();
    } else if (s_ready.next < s_ready.rest.size()) {
        const auto first = s_ready.rest.begin() + s_ready.next;
        job.paths.assign(first, first + std::min(kReadyBatch, s_ready.rest.size() - s_ready.next));
        job.only_missing = true;
    } else {
        if (s_ready.unsaved) {
            s_ready.unsaved = false;
            SaveNewMetadata();
        }
        if (s_ready.worked && !s_ready.again) {
            // New titles change the order of the books, and so perhaps the first page.
            s_ready.again = true;
            s_ready.listed = false;
        }
        return;
    }
    job.epoch = s_cover_epoch.load();
    s_cover_control = std::make_shared<CoverControl>();
    job.control = s_cover_control;
    s_ready.running = TaskExecutor::Schedule([job = std::move(job)] { RunReadyJob(job); }, TaskDomain::Image);
}

void MonoleafLibrary_StopGettingReady() {
    s_ready.running = s_ready.listed = s_ready.page = s_ready.again = false;  // Home looks again; the list stays
    std::vector<std::string>().swap(s_ready.rest);
    s_ready.next = 0;
    if (!s.screen) LeaveCoverPage();
}

void MonoleafLibrary_MakeRoomForBook() {
    MonoleafLibrary_StopGettingReady();
    if (s_ready.books.size() > kLightBooks) std::vector<Book>().swap(s_ready.books);
}

// Keys, the progress timer and the first pictures are the same for both forms of the Library.
static void FinishCreate(lv_obj_t* scr) {
    VkKeyScreenDesc desc;
    desc.factory = MonoleafLibrary_Create;
    desc.on_key = OnKey;
    desc.on_page_key = OnPageKey;
    VkKey_AttachScreen(scr, kScreenName, desc);

    s.timer = lv_timer_create(OnTimer, 1000, nullptr);
    ShowFirstPage();
    if (s.loaded && s.filter != 0) EnsureIndex();
}

lv_obj_t* MonoleafLibrary_Create() {
    s_generation.fetch_add(1);
    LeaveCoverPage();
    MonoleafLibrary_StopGettingReady();
    if (s.timer != nullptr) {
        lv_timer_delete(s.timer);
    }
    s = LibraryUi{};
    s.asked_us = esp_timer_get_time();
    s.one = HomeMinimal_IsOneBook();
    s.list = MonoleafLibraryList();
    s.filter = std::exchange(s_open_filter, 0);
    std::vector<std::string> recent;
    BookHomeSnapshotLoadRecentAbsPaths(recent);
    s.latest = recent.empty() ? std::string() : recent.front();
    if (!s.list) {
        if (ReadyListUsable(recent)) {
            if (s_ready.books.size() > kLightBooks) s.all = std::move(s_ready.books);
            else s.all = s_ready.books;
            s.more = s_ready.more;
            s.loaded = true;
            s.recheck = s.filter == 0;  // after the first picture
        } else if (s.filter == 0) {
            frame_hold::Begin(kFirstPictureMs);  // no picture of an empty page while the books are read
            s.hold_us = frame_hold::until_us.load();
        }
    }
    // While the page is being built. A prepared list is compared with it.
    if (!s.recheck) ScheduleScan(s_generation, std::move(recent), ApplyScan);

    lv_obj_t* scr = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr, UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    s.screen = scr;
    s_page_frames.Bind(scr);
    lv_obj_add_event_cb(
        scr,
        [](lv_event_t* e) {
            if (lv_event_get_target(e) == s.screen) {
                s_generation.fetch_add(1);
                LeaveCoverPage();
                frame_hold::EndOwn(s.hold_us);  // a book that is opened waits for its page by now
                if (s.screen == lv_screen_active()) frame_hold::SetWhole(false);  // else the mark is the next page's
                if (s.timer != nullptr) {
                    lv_timer_delete(s.timer);
                }
                s = LibraryUi{};
            }
        },
        LV_EVENT_DELETE, nullptr);
    ScreenSetIsHome(false);
    EpdStatusBar status = ScreenCreateStatusBar(scr);
    if (s.one) {
        // As on Home: the bar keeps its live bindings (quick settings, battery warning) but is not shown.
        if (status.bar) lv_obj_add_flag(status.bar, LV_OBJ_FLAG_HIDDEN);
        if (status.overlay) lv_obj_add_flag(status.overlay, LV_OBJ_FLAG_HIDDEN);
        BuildOneBookLibrary(scr);
        FinishCreate(scr);
        return scr;
    }

    auto* root = MlBox(scr, false);
    lv_obj_set_pos(root, 0, status.height);
    lv_obj_set_size(root, LV_HOR_RES, LV_VER_RES - status.height);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(root, MlD(16), 0);
    lv_obj_set_style_pad_row(root, MlD(6), 0);

    // Editorial header.
    auto* header = MlRow(root, 0);
    lv_obj_set_size(header, LV_PCT(100), MlD(50));
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    MlLabel(header, LangString_NAV_LIBRARY, MlText::Page);
    auto* actions=MlRow(header,6);
    MlPillButton(actions,LangString_LIBRARY_FIND,false,36,OnSearch);
    MlPillButton(actions,"+",false,36,OnTransfer);
    auto* media=MlRow(root,6);
    MlPillButton(media,LangString_LIBRARY_BOOKS,true,28,nullptr);
    MlPillButton(media,LangString_LIBRARY_AUDIOBOOKS,false,28,[](lv_event_t*){
        lv_async_call([](void*){ScreenNavigateReplace(MonoleafAudiobooks_Create);},nullptr);
    });
    auto* titles = MlRow(root, 4);
    lv_obj_set_width(titles,LV_PCT(100));
    lv_obj_set_style_pad_left(titles, MlD(4), 0);
    s.group_back=MlPillButton(titles,LangString_LIBRARY_BACK,false,28,[](lv_event_t*){LeaveGroup();});
    lv_obj_add_flag(s.group_back,LV_OBJ_FLAG_HIDDEN);
    s.subtitle = MlLabel(titles, "", MlText::Meta);
    lv_obj_set_width(s.subtitle,0);lv_obj_set_flex_grow(s.subtitle,1);lv_label_set_long_mode(s.subtitle,LV_LABEL_LONG_DOT);
    auto* tabs=MlRow(root,8);
    lv_obj_set_size(tabs,LV_PCT(100),MlD(34));
    lv_obj_set_flex_align(tabs,LV_FLEX_ALIGN_SPACE_BETWEEN,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    const char* names[]={LangString_LIBRARY_RECENT,LangString_LIBRARY_AUTHORS,LangString_LIBRARY_COLLECTIONS};
    for(int i=0;i<3;++i){
        auto* tab=MlBox(tabs,false);s.tabs[i]=tab;
        lv_obj_set_style_bg_opa(tab,LV_OPA_TRANSP,0);
        lv_obj_set_size(tab,MlD(i==2?116:94),MlD(34));
        lv_obj_set_style_border_color(tab,UiColorForeground(),0);
        auto* label=MlLabel(tab,names[i],MlText::Body);lv_obj_center(label);
        lv_obj_add_flag(tab,LV_OBJ_FLAG_CLICKABLE);HapticAttachClick(tab);
        lv_obj_add_event_cb(tab,OnFilter,LV_EVENT_CLICKED,reinterpret_cast<void*>(static_cast<intptr_t>(i)));
    }

    const lv_coord_t inner_w = LV_HOR_RES - 2 * MlD(16);
    auto* card = MlColumn(root, 0);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_style_pad_hor(card, 0, 0);
    lv_obj_set_style_pad_ver(card, MlD(2), 0);
    lv_obj_set_style_margin_top(card, MlD(8), 0);
    const lv_coord_t cover_w = MlD(73);
    const lv_coord_t right_w = MlD(45);
    const lv_coord_t text_w = inner_w - cover_w - MlD(10);
    if (s.list) {
        // Header, media, titles (as high as the Back pill), tabs, the pager, the gaps between them and this card's own.
        const int taken = MlD(50) + 2 * MlD(28) + MlD(34) + MlD(40) + 5 * MlD(6) + MlD(8) + 2 * MlD(2);
        const int row_h = one_book::ListRowHeight(LV_VER_RES - status.height - taken);
        for (int i = 0; i < PerPage(); ++i) {
            auto* row = CreateTextRow(card, i, inner_w, row_h);
            lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
            ListenToRow(row, i);
        }
    }
    for (int i = 0; i < PerPage() && !s.list; ++i) {
        RowUi& row = s.rows[i];
        row.row = MlRow(card, 10);
        lv_obj_set_size(row.row, LV_PCT(100), MlD(86));
        // White space separates books.
        lv_obj_add_flag(row.row, LV_OBJ_FLAG_CLICKABLE);
        ListenToRow(row.row, i);
        row.cover = MlBox(row.row, false);
        lv_obj_set_size(row.cover,cover_w,MlD(78));
        lv_obj_set_style_border_color(row.cover,UiColorForeground(),0);
        lv_obj_set_style_border_width(row.cover,0,0);
        lv_obj_set_style_bg_opa(row.cover,LV_OPA_TRANSP,0);
        auto* text = MlColumn(row.row, 3);
        lv_obj_set_width(text, text_w);
        // Explicit line budgets: long titles may use two lines, author and
        // progress one line each. LVGL ellipsizes within the fixed height.
        row.title = MlLabel(text, "", MlText::Title, text_w, LV_LABEL_LONG_DOT);
        lv_obj_set_height(row.title, LV_SIZE_CONTENT);
        lv_obj_set_style_max_height(row.title, 2 * lv_font_get_line_height(MlFont(MlText::Title)),0);
        row.author = MlLabel(text, "", MlText::Meta, text_w, LV_LABEL_LONG_DOT);
        lv_obj_set_height(row.author, lv_font_get_line_height(MlFont(MlText::Meta)));
        row.sub = MlLabel(text, "", MlText::Meta, text_w, LV_LABEL_LONG_DOT);
        lv_obj_set_height(row.sub, lv_font_get_line_height(MlFont(MlText::Meta)));
        auto* progress_row=MlRow(text,6);
        lv_obj_set_size(progress_row,text_w,lv_font_get_line_height(MlFont(MlText::Meta)));
        row.progress=MlProgress(progress_row,text_w-right_w-MlD(6),4,0);
        row.status=MlLabel(progress_row,"",MlText::Meta,right_w);
        lv_obj_set_style_text_align(row.status,LV_TEXT_ALIGN_RIGHT,0);
        row.resume=MlLabel(text,LangString_LIBRARY_READ,MlText::MetaBold,right_w);
        lv_obj_add_flag(row.resume, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(row.row, LV_OBJ_FLAG_HIDDEN);
    }
    s.empty = MlLabel(card, kNoBooks,
                      MlText::Body, inner_w, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_pad_ver(s.empty, MlD(14), 0);
    lv_obj_add_flag(s.empty, LV_OBJ_FLAG_HIDDEN);

    // Pager: ‹  Trang 1 / 4  ›
    auto* pager = MlRow(root, 12);
    lv_obj_set_width(pager, LV_PCT(100));
    lv_obj_set_flex_align(pager, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    RoundIconButton(pager, FONT_AWESOME_ANGLE_LEFT, OnPrev);
    s.page_label = MlLabel(pager, "", MlText::MetaBold);
    RoundIconButton(pager, FONT_AWESOME_ANGLE_RIGHT, OnNext);

    // Invisible UI: no persistent Home shortcut bar on library.

    FinishCreate(scr);
    return scr;
}
