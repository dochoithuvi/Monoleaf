/**
 * @file monoleaf_opds_ui.cc
 * @brief Library › Import › OPDS (Monoleaf 1.2).
 *
 * One screen with two lists, both paged like the Library (no scrolling on E-Ink):
 *   Catalogs  saved servers, "Add catalog", edit with the pen;
 *   Browse    a catalog's folders and books; tap a folder to open it, tap a book to
 *             download it into the Library (same file name = replaced, not duplicated).
 * Nothing is added to Home. Network and storage work runs on worker tasks
 * (monoleaf_opds.cc); results come back with ScreenLvAsync and are dropped when the
 * screen has changed since the request (generation counter).
 */
#include "ui/home/monoleaf_opds_ui.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <esp_log.h>

#include "business/reader/monoleaf_opds.h"
#include "sysmgmt/tasks/task_executor.h"
#include "ui/apps/book/book_screen.h"
#include "ui/common/drawing/font/font_awesome.h"
#include "ui/common/drawing/rendering/epd_content_policy.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/haptic_feedback.h"
#include "ui/common/runtime/input/vk_key_handler.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/common/runtime/screen_common_nav.h"
#include "ui/common/widgets/screen_common.h"
#include "ui/common/widgets/screen_keyboard.h"
#include "ui/home/monoleaf_ui.h"

LV_FONT_DECLARE(font_awesome_30_1);

namespace {

constexpr const char* kTag = "MlOpdsUi";
constexpr const char* kScreenName = "ml_opds";
constexpr size_t kMaxDepth = 16;     // feed pages kept for Back
constexpr size_t kMaxField = 300;    // bytes per text field

enum class Mode { Catalogs, Browse };
enum Field { kName = 0, kAddress, kUser, kPassword, kFieldCount };

struct Level {
    std::string url;
    ml_opds::Feed feed;
    int page = 0;
    bool via_next = false;  // reached with the pager: Prev at page 0 returns here
};

struct RowUi {
    lv_obj_t* row = nullptr;
    lv_obj_t* title = nullptr;
    lv_obj_t* meta = nullptr;
    lv_obj_t* action = nullptr;  // icon / percentage lane on the right
    lv_obj_t* icon = nullptr;
    lv_obj_t* text = nullptr;
};

struct Ui {
    lv_obj_t* screen = nullptr;
    lv_obj_t* title = nullptr;
    lv_obj_t* subtitle = nullptr;
    lv_obj_t* find = nullptr;
    lv_obj_t* list = nullptr;
    lv_obj_t* status = nullptr;
    lv_obj_t* retry = nullptr;
    lv_obj_t* prev = nullptr;
    lv_obj_t* next = nullptr;
    lv_obj_t* page_label = nullptr;
    std::vector<RowUi> rows;
    Mode mode = Mode::Catalogs;
    std::vector<OpdsCatalog> catalogs;
    bool catalogs_loaded = false;
    bool catalogs_loading = false;
    int catalog = -1;
    int catalog_page = 0;
    std::vector<Level> stack;
    bool loading = false;
    std::string error;
    // Retry repeats the last request.
    std::string retry_url;
    std::string retry_terms;
    bool retry_next = false;
    // Catalog editor.
    lv_obj_t* editor = nullptr;
    lv_obj_t* keyboard = nullptr;
    lv_obj_t* boxes[kFieldCount] = {};
    lv_obj_t* values[kFieldCount] = {};
    int field = -1;
    int edit_index = -1;
    OpdsCatalog draft;
    std::string text;
    bool show_password = false;
    lv_obj_t* reveal = nullptr;  // "Show" / "Hide" next to the password label
    // Search.
    lv_obj_t* search_panel = nullptr;
    lv_obj_t* search_keyboard = nullptr;
    lv_obj_t* search_text = nullptr;
    std::string query;
};

Ui s;
std::atomic<uint32_t> s_generation{0};
uint32_t s_catalog_load_serial = 0; // UI thread only; invalidates stale catalog loads

// Download state outlives the screen: leaving and coming back shows the progress.
std::string s_download_href;
int s_download_permille = -2;  // -2 idle, -1 unknown size
uint64_t s_download_bytes = 0;
// Books downloaded in this session: link -> saved path (tap opens, long press downloads again).
std::vector<std::pair<std::string, std::string>> s_saved;
std::string s_open_path;  // book to open next (screen factory has no arguments)

const std::string* SavedPath(const std::string& href) {
    for (const auto& item : s_saved) {
        if (item.first == href) {
            return &item.second;
        }
    }
    return nullptr;
}
// Last failure stays on the book's row (a toast is easy to miss on E-Ink).
std::string s_failed_href;
std::string s_failed_reason;

void Render();
void RenderEntryRow(RowUi& row, const ml_opds::Entry& e);
void ShowCatalogs();
void OpenCatalog(int index);

/* ---------- small widgets ---------- */

lv_obj_t* IconButton(lv_obj_t* parent, const char* symbol, lv_event_cb_t cb) {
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

void SetEnabled(lv_obj_t* obj, bool enabled) {
    if (obj == nullptr) {
        return;
    }
    lv_obj_set_style_opa(obj, enabled ? LV_OPA_COVER : LV_OPA_20, 0);
    lv_obj_set_flag(obj, LV_OBJ_FLAG_CLICKABLE, enabled);
}

const OpdsCatalog* Catalog() {
    return s.catalog >= 0 && s.catalog < static_cast<int>(s.catalogs.size()) ? &s.catalogs[s.catalog] : nullptr;
}

std::string HostOf(const std::string& url) {
    const size_t scheme = url.find("://");
    std::string rest = scheme == std::string::npos ? url : url.substr(scheme + 3);
    return rest;
}

/* ---------- list model ---------- */

int ItemCount() {
    if (s.mode == Mode::Catalogs) {
        return static_cast<int>(s.catalogs.size()) + (s.catalogs.size() < kOpdsMaxCatalogs ? 1 : 0);
    }
    return s.stack.empty() ? 0 : static_cast<int>(s.stack.back().feed.entries.size());
}

int PageCount() {
    const int per = std::max<int>(1, s.rows.size());
    return std::max(1, (ItemCount() + per - 1) / per);
}

int& CurrentPage() {
    static int none = 0;
    if (s.mode == Mode::Catalogs) {
        return s.catalog_page;
    }
    return s.stack.empty() ? none : s.stack.back().page;
}

/* ---------- async results ---------- */

struct FeedResult {
    uint32_t generation = 0;
    bool via_next = false;
    OpdsPage page;
};

void ApplyFeed(void* data) {
    std::unique_ptr<FeedResult> result(static_cast<FeedResult*>(data));
    if (s.screen == nullptr || result->generation != s_generation.load() || s.mode != Mode::Browse) {
        return;
    }
    s.loading = false;
    if (!result->page.ok) {
        s.error = result->page.error.empty() ? "Something went wrong. Try again." : result->page.error;
        Render();
        return;
    }
    s.error.clear();
    Level level;
    level.url = result->page.url;
    level.feed = std::move(result->page.feed);
    level.via_next = result->via_next;
    if (s.stack.size() >= kMaxDepth) {
        s.stack.erase(s.stack.begin());
    }
    s.stack.push_back(std::move(level));
    Render();
}

void PostFeed(uint32_t generation, bool via_next, OpdsPage page) {
    auto* result = new (std::nothrow) FeedResult{generation, via_next, std::move(page)};
    if (result != nullptr && !ScreenLvAsync(ApplyFeed, result)) {
        delete result;
    }
}

// Named callbacks (see monoleaf_opds.cc): short RTTI names in std::function.
struct FeedDone {
    uint32_t generation;
    bool via_next;
    void operator()(OpdsPage page) const {
        PostFeed(generation, via_next, std::move(page));
    }
};

struct CatalogLoadResult : ScreenUiCompletion {
    uint32_t serial;
    bool ok;
    std::vector<OpdsCatalog> catalogs;

    CatalogLoadResult(uint32_t serial, bool ok, std::vector<OpdsCatalog> catalogs)
        : serial(serial), ok(ok), catalogs(std::move(catalogs)) {}
};

void ApplyCatalogLoad(ScreenUiCompletion* completion) {
    std::unique_ptr<CatalogLoadResult> result(static_cast<CatalogLoadResult*>(completion));
    if (s.screen == nullptr || result->serial != s_catalog_load_serial) return;
    s.catalogs_loading = false;
    if (!result->ok) {
        s.catalogs_loaded = false;
        s.error = "Could not load catalogs";
        Render();
        return;
    }
    s.catalogs = std::move(result->catalogs);
    s.catalogs_loaded = true;
    s.error.clear();
    if (s.mode == Mode::Catalogs) {
        if (s.catalogs.size() == 1) OpenCatalog(0);
        else Render();
    }
}

void LoadCatalogsAsync() {
    if (s.catalogs_loaded || s.catalogs_loading) return;
    s.catalogs_loading = true;
    const uint32_t serial = ++s_catalog_load_serial;
    auto* result = new (std::nothrow) CatalogLoadResult{serial, true, {}};
    if (result == nullptr) {
        s.catalogs_loading = false;
        s.error = "Could not load catalogs";
        Render();
        return;
    }
    result->apply = [](ScreenUiCompletion* completion) { ApplyCatalogLoad(completion); };
    const bool scheduled = TaskExecutor::Schedule([result]() mutable {
        try {
            result->catalogs = OpdsLoadCatalogs();
        } catch (const std::bad_alloc&) {
            result->ok = false;
            result->catalogs.clear();
        }
        ScreenCompleteWork(result, true);
    }, TaskDomain::Storage);
    if (!scheduled) {
        delete result;
        s.catalogs_loading = false;
        s.error = "Could not load catalogs";
        Render();
    }
}

struct CatalogSaveResult : ScreenUiCompletion {
    uint32_t generation;
    bool saved;
    bool removed;

    CatalogSaveResult(uint32_t generation, bool saved, bool removed)
        : generation(generation), saved(saved), removed(removed) {}
};

void ApplyCatalogSave(ScreenUiCompletion* completion) {
    std::unique_ptr<CatalogSaveResult> result(static_cast<CatalogSaveResult*>(completion));
    if (s.screen == nullptr || result->generation != s_generation.load()) return;
    if (!result->saved) {
        ScreenShowToast("Could not save the catalog");
    } else {
        ScreenShowToast(result->removed ? "Catalog removed" : "Catalog saved");
    }
}

bool SaveCatalogsAsync(std::vector<OpdsCatalog> catalogs, bool removed = false) {
    ++s_catalog_load_serial;
    s.catalogs_loading = false;
    const uint32_t generation = s_generation.load();
    return TaskExecutor::Schedule([catalogs = std::move(catalogs), generation, removed]() mutable {
        const bool saved = OpdsSaveCatalogs(catalogs);
        auto* result = new (std::nothrow) CatalogSaveResult(generation, saved, removed);
        if (result != nullptr) {
            result->apply = [](ScreenUiCompletion* completion) { ApplyCatalogSave(completion); };
            ScreenCompleteWork(result, true);
        }
    }, TaskDomain::Storage);
}

void Load(const std::string& url, bool via_next) {
    const OpdsCatalog* catalog = Catalog();
    if (catalog == nullptr) {
        return;
    }
    OpdsCancel();
    s.loading = true;
    s.error.clear();
    s.retry_url = url;
    s.retry_terms.clear();
    s.retry_next = via_next;
    const uint32_t generation = s_generation.fetch_add(1) + 1;
    if (!OpdsFetchFeed(*catalog, url, FeedDone{generation, via_next})) {
        s.loading = false;
        s.error = "The device is busy. Try again in a moment.";
    }
    Render();
}

void RunSearch(const std::string& terms) {
    const OpdsCatalog* catalog = Catalog();
    if (catalog == nullptr || s.stack.empty() || terms.empty()) {
        return;
    }
    OpdsCancel();
    s.loading = true;
    s.error.clear();
    s.retry_url.clear();
    s.retry_terms = terms;
    const uint32_t generation = s_generation.fetch_add(1) + 1;
    if (!OpdsSearch(*catalog, s.stack.back().feed, terms, FeedDone{generation, false})) {
        s.loading = false;
        s.error = "The device is busy. Try again in a moment.";
    }
    Render();
}

/* ---------- downloads ---------- */

struct DownloadProgress {
    std::string href;
    int permille;
    uint64_t bytes;
};

void ApplyProgress(void* data) {
    std::unique_ptr<DownloadProgress> p(static_cast<DownloadProgress*>(data));
    if (p->href != s_download_href) {
        return;
    }
    s_download_permille = p->permille;
    s_download_bytes = p->bytes;
    if (s.screen == nullptr || s.mode != Mode::Browse || s.loading || !s.error.empty() || s.stack.empty()) {
        return;
    }
    // Touch only the book's own percentage: a partial E-Ink update of one small label.
    const auto& entries = s.stack.back().feed.entries;
    const int per = static_cast<int>(s.rows.size());
    for (int i = 0; i < per; ++i) {
        const int index = s.stack.back().page * per + i;
        if (index < static_cast<int>(entries.size()) && entries[index].acq_href == s_download_href) {
            RenderEntryRow(s.rows[i], entries[index]);
        }
    }
}

struct DownloadDone {
    std::string href;
    OpdsDownloadResult result;
};

void ApplyDownloadDone(void* data) {
    std::unique_ptr<DownloadDone> d(static_cast<DownloadDone*>(data));
    if (d->href == s_download_href) {
        s_download_href.clear();
        s_download_permille = -2;
        s_download_bytes = 0;
    }
    const auto& r = d->result;
    if (!r.ok && !r.cancelled) {
        s_failed_href = d->href;
        s_failed_reason = r.error.empty() ? "Download failed" : r.error;
    } else if (d->href == s_failed_href) {
        s_failed_href.clear();
        s_failed_reason.clear();
    }
    if (r.ok) {
        auto it = std::find_if(s_saved.begin(), s_saved.end(), [&](const auto& item) { return item.first == d->href; });
        if (it == s_saved.end()) {
            s_saved.emplace_back(d->href, r.path);
        } else {
            it->second = r.path;
        }
        ScreenShowToast(r.replaced ? "Updated in Library" : "Saved to Library");
    } else if (r.cancelled) {
        ScreenShowToast("Download cancelled");
    } else {
        ScreenShowToast(r.error.empty() ? "Download failed" : r.error.c_str());
    }
    if (s.screen != nullptr && s.mode == Mode::Browse && !s.loading) {
        Render();
    }
}

// E-Ink friendly progress: at most every 5 % (or 512 KB when the size is unknown).
struct ProgressSink {
    std::string href;
    int last_permille = 0;
    uint64_t last_bytes = 0;
    void operator()(int permille, uint64_t bytes) {
        const bool due = permille >= 0 ? (permille - last_permille >= 50 || permille >= 1000)
                                       : bytes - last_bytes >= 512 * 1024;
        if (!due) {
            return;
        }
        last_permille = permille;
        last_bytes = bytes;
        auto* p = new (std::nothrow) DownloadProgress{href, permille, bytes};
        if (p != nullptr && !ScreenLvAsync(ApplyProgress, p)) {
            delete p;
        }
    }
};

struct DoneSink {
    std::string href;
    void operator()(OpdsDownloadResult result) const {
        auto* d = new (std::nothrow) DownloadDone{href, std::move(result)};
        if (d != nullptr && !ScreenLvAsync(ApplyDownloadDone, d)) {
            delete d;
        }
    }
};

void StartDownload(const ml_opds::Entry& entry) {
    const OpdsCatalog* catalog = Catalog();
    if (catalog == nullptr) {
        return;
    }
    if (OpdsDownloadBusy()) {
        ScreenShowToast("One book at a time. Tap the book being saved to cancel it.");
        return;
    }
    const std::string href = entry.acq_href;
    s_download_href = href;
    s_download_permille = 0;
    s_download_bytes = 0;
    const bool started = OpdsDownload(*catalog, entry, ProgressSink{href}, DoneSink{href});
    if (!started) {
        s_download_href.clear();
        s_download_permille = -2;
        ScreenShowToast("Could not start the download. Try again.");
        return;
    }
    ScreenShowToast("Downloading to Library…");
    Render();
}

/* ---------- rendering ---------- */

void SetAction(RowUi& row, const char* icon, const char* text) {
    lv_obj_set_flag(row.icon, LV_OBJ_FLAG_HIDDEN, icon == nullptr);
    lv_obj_set_flag(row.text, LV_OBJ_FLAG_HIDDEN, text == nullptr);
    if (icon != nullptr) {
        lv_label_set_text(row.icon, icon);
    }
    if (text != nullptr) {
        lv_label_set_text(row.text, text);
    }
}

void RenderCatalogRow(RowUi& row, int index) {
    if (index < static_cast<int>(s.catalogs.size())) {
        const auto& c = s.catalogs[index];
        lv_label_set_text(row.title, OpdsCatalogLabel(c).c_str());
        std::string meta = HostOf(c.url);
        if (!c.username.empty()) {
            meta += " \xC2\xB7 " + c.username;
        }
        lv_label_set_text(row.meta, meta.c_str());
        SetAction(row, FONT_AWESOME_PEN_TO_SQUARE, nullptr);
    } else {
        lv_label_set_text(row.title, "Add catalog");
        lv_label_set_text(row.meta, "Calibre, Calibre-Web, Kavita, Komga, COPS…");
        SetAction(row, nullptr, "+");
    }
}

void RenderEntryRow(RowUi& row, const ml_opds::Entry& e) {
    lv_label_set_text(row.title, e.title.c_str());
    std::string meta;
    if (!e.nav_href.empty()) {
        meta = e.summary;
        SetAction(row, FONT_AWESOME_ANGLE_RIGHT, nullptr);
    } else {
        meta = e.author;
        if (!e.formats.empty()) {
            meta += (meta.empty() ? "" : " \xC2\xB7 ") + e.formats;
        }
        if (e.unsupported_only) {
            meta += meta.empty() ? "No EPUB or TXT" : " \xC2\xB7 no EPUB";
            SetAction(row, nullptr, "");
        } else if (!s_download_href.empty() && e.acq_href == s_download_href) {
            char text[24];
            if (s_download_permille >= 0) {
                std::snprintf(text, sizeof(text), "%d%%", s_download_permille / 10);
            } else {
                std::snprintf(text, sizeof(text), "%u KB", static_cast<unsigned>(s_download_bytes / 1024));
            }
            SetAction(row, nullptr, text);
        } else if (e.acq_href == s_failed_href) {
            meta = "Not saved: " + s_failed_reason;
            SetAction(row, FONT_AWESOME_DOWNLOAD, nullptr);
        } else if (SavedPath(e.acq_href) != nullptr) {
            meta = "In Library \xC2\xB7 tap to read";
            SetAction(row, FONT_AWESOME_CHECK, nullptr);
        } else {
            SetAction(row, FONT_AWESOME_DOWNLOAD, nullptr);
        }
    }
    lv_label_set_text(row.meta, meta.c_str());
}

void Render() {
    if (s.screen == nullptr) {
        return;
    }
    const bool browse = s.mode == Mode::Browse;
    const OpdsCatalog* catalog = Catalog();
    // Header.
    if (!browse) {
        lv_label_set_text(s.title, "OPDS");
        if (s.catalogs_loading) {
            lv_label_set_text(s.subtitle, "Loading catalogs…");
        } else {
            lv_label_set_text(s.subtitle, s.catalogs.empty() ? "Browse a book server and download to Library" :
                                                               "Your catalogs");
        }
    } else {
        std::string title = !s.stack.empty() && !s.stack.back().feed.title.empty() ? s.stack.back().feed.title :
                            catalog != nullptr ? OpdsCatalogLabel(*catalog) : "Catalog";
        lv_label_set_text(s.title, title.c_str());
        std::string sub = catalog != nullptr ? OpdsCatalogLabel(*catalog) : "";
        if (s.loading) {
            sub += sub.empty() ? "Loading…" : " \xC2\xB7 Loading…";
        } else if (!s.stack.empty()) {
            const int count = static_cast<int>(s.stack.back().feed.entries.size());
            char text[48];
            std::snprintf(text, sizeof(text), "%d %s", count, count == 1 ? "item" : "items");
            sub += (sub.empty() ? "" : " \xC2\xB7 ") + std::string(text);
        }
        lv_label_set_text(s.subtitle, sub.c_str());
    }
    const bool searchable = browse && !s.loading && !s.stack.empty() &&
                            (!s.stack.back().feed.search_template.empty() ||
                             !s.stack.back().feed.search_description.empty());
    lv_obj_set_flag(s.find, LV_OBJ_FLAG_HIDDEN, !searchable);

    // Status line: loading, error or empty catalog.
    std::string status;
    if (browse && s.loading) {
        status = "Loading…";
    } else if (browse && !s.error.empty()) {
        status = s.error;
    } else if (!browse && s.catalogs_loading) {
        status = "Loading…";
    } else if (!browse && !s.error.empty()) {
        status = s.error;
    } else if (browse && !s.stack.empty() && s.stack.back().feed.entries.empty()) {
        status = "Nothing here.";
    } else if (!browse && s.catalogs.empty()) {
        status = "Add your book server's OPDS address, e.g. http://192.168.1.20:8083/opds. "
                 "Plain HTTP on your home network works; sign-in is optional.";
    }
    lv_label_set_text(s.status, status.c_str());
    lv_obj_set_flag(s.status, LV_OBJ_FLAG_HIDDEN, status.empty());
    const bool catalog_retry = !browse && !s.catalogs_loaded && !s.catalogs_loading && !s.error.empty();
    lv_obj_set_flag(s.retry, LV_OBJ_FLAG_HIDDEN, !(catalog_retry || (browse && !s.loading && !s.error.empty())));

    // Rows.
    const bool rows_visible = browse ? (!s.loading && s.error.empty()) : (!s.catalogs_loading && s.error.empty());
    int& page = CurrentPage();
    page = std::clamp(page, 0, PageCount() - 1);
    const int per = static_cast<int>(s.rows.size());
    for (int i = 0; i < per; ++i) {
        RowUi& row = s.rows[i];
        const int index = page * per + i;
        const bool show = rows_visible && index < ItemCount();
        lv_obj_set_flag(row.row, LV_OBJ_FLAG_HIDDEN, !show);
        if (!show) {
            continue;
        }
        if (browse) {
            RenderEntryRow(row, s.stack.back().feed.entries[index]);
        } else {
            RenderCatalogRow(row, index);
        }
    }

    // Pager: local pages, then the feed's own next page.
    const bool has_feed_next = browse && !s.stack.empty() && !s.stack.back().feed.next.empty();
    const bool back_to_previous = browse && !s.stack.empty() && s.stack.back().via_next;
    const bool can_prev = rows_visible && (page > 0 || back_to_previous);
    const bool can_next = rows_visible && (page + 1 < PageCount() || has_feed_next);
    SetEnabled(s.prev, can_prev);
    SetEnabled(s.next, can_next);
    char text[40];
    if (!rows_visible) {
        text[0] = '\0';
    } else if (has_feed_next && page + 1 >= PageCount()) {
        std::snprintf(text, sizeof(text), "Page %d / %d \xE2\x80\xBA", page + 1, PageCount());
    } else {
        std::snprintf(text, sizeof(text), "Page %d / %d", page + 1, PageCount());
    }
    lv_label_set_text(s.page_label, text);
}

/* ---------- navigation ---------- */

void OpenCatalog(int index) {
    if (index < 0 || index >= static_cast<int>(s.catalogs.size())) {
        return;
    }
    s.mode = Mode::Browse;
    s.catalog = index;
    s.stack.clear();
    Load(s.catalogs[index].url, false);
}

void Back() {
    if (s.mode == Mode::Catalogs) {
        // Back to the page that opened it. Opening Import again would put this page behind it, and the two pages
        // would lead to each other for ever.
        OpdsCancel();
        ScreenNavigateBack();
        return;
    }
    if (s.loading) {
        OpdsCancel();
        s_generation.fetch_add(1);
        s.loading = false;
        if (s.stack.empty()) {
            ShowCatalogs();
        } else {
            s.error.clear();
            Render();
        }
        return;
    }
    if (!s.error.empty() && !s.stack.empty()) {
        s.error.clear();  // stay on the page that loaded last
        Render();
        return;
    }
    if (s.stack.size() > 1) {
        s.stack.pop_back();
        s.error.clear();
        Render();
        return;
    }
    ShowCatalogs();
}

void ShowCatalogs() {
    OpdsCancel();
    s_generation.fetch_add(1);
    s.mode = Mode::Catalogs;
    s.loading = false;
    s.error.clear();
    s.stack.clear();
    s.catalog = -1;
    if (!s.catalogs_loaded) LoadCatalogsAsync();
    Render();
}

bool Turn(int delta) {
    if (s.loading || (s.mode == Mode::Browse && !s.error.empty())) {
        return true;
    }
    int& page = CurrentPage();
    if (delta > 0) {
        if (page + 1 < PageCount()) {
            ++page;
            Render();
        } else if (s.mode == Mode::Browse && !s.stack.empty() && !s.stack.back().feed.next.empty()) {
            Load(s.stack.back().feed.next, true);
        }
    } else {
        if (page > 0) {
            --page;
            Render();
        } else if (s.mode == Mode::Browse && s.stack.size() > 1 && s.stack.back().via_next) {
            s.stack.pop_back();
            Render();
        }
    }
    return true;
}

/* ---------- catalog editor ---------- */

std::string& DraftField(int field) {
    switch (field) {
        case kName:
            return s.draft.name;
        case kAddress:
            return s.draft.url;
        case kUser:
            return s.draft.username;
        default:
            return s.draft.password;
    }
}

void RenderField(int field) {
    if (s.values[field] == nullptr) {
        return;
    }
    const bool active = field == s.field;
    std::string shown = active ? s.text : DraftField(field);
    if (field == kPassword && !s.show_password) {
        shown = std::string(shown.size(), '*');
    }
    if (!active && shown.empty()) {
        shown = field == kAddress ? "http://" : "Optional";
    }
    lv_label_set_text(s.values[field], shown.c_str());
    lv_obj_set_style_border_width(s.boxes[field], active ? std::max<lv_coord_t>(3, MlD(2)) : 1, 0);
}

void CommitField() {
    if (s.field >= 0) {
        DraftField(s.field) = s.text;
    }
}

void CloseKeyboard() {
    if (s.keyboard != nullptr && lv_obj_is_valid(s.keyboard)) {
        lv_obj_delete(s.keyboard);
    }
    s.keyboard = nullptr;
}

void SelectField(int field);

/** Apply one keyboard event to @p text (UTF-8 aware backspace). @return true for Confirm. */
bool EditText(std::string& text, ScreenKeyboardEvent event, const char* input, size_t max) {
    switch (event) {
        case ScreenKeyboardEvent::kInsert:
            if (input != nullptr && text.size() + std::strlen(input) <= max) {
                text += input;
            }
            break;
        case ScreenKeyboardEvent::kBackspace:
            if (!text.empty()) {
                size_t n = text.size() - 1;
                while (n > 0 && (static_cast<unsigned char>(text[n]) & 0xC0) == 0x80) {
                    --n;
                }
                text.resize(n);
            }
            break;
        case ScreenKeyboardEvent::kClear:
            text.clear();
            break;
        case ScreenKeyboardEvent::kConfirm:
            return true;
    }
    return false;
}

void EditorKeyboard(ScreenKeyboardEvent event, const char* text, void*) {
    if (s.editor == nullptr || s.field < 0) {
        return;
    }
    if (EditText(s.text, event, text, kMaxField)) {
        lv_async_call([](void* arg) { SelectField(static_cast<int>(reinterpret_cast<intptr_t>(arg))); },
                      reinterpret_cast<void*>(static_cast<intptr_t>(s.field + 1)));
        return;
    }
    RenderField(s.field);
}

void SelectField(int field) {
    if (s.editor == nullptr) {
        return;
    }
    CommitField();
    const int previous = s.field;
    s.field = field >= 0 && field < kFieldCount ? field : -1;
    s.text = s.field >= 0 ? DraftField(s.field) : std::string();
    if (previous >= 0) {
        RenderField(previous);
    }
    if (s.field < 0) {
        CloseKeyboard();
        return;
    }
    RenderField(s.field);
    if (s.keyboard == nullptr) {
        s.keyboard = ScreenKeyboardCreate(s.screen, nullptr, EditorKeyboard);
        if (s.keyboard != nullptr) {
            ScreenKeyboardReset(s.keyboard);
            lv_obj_move_foreground(s.keyboard);
        }
    }
}

void CloseEditor() {
    CloseKeyboard();
    if (s.editor != nullptr && lv_obj_is_valid(s.editor)) {
        lv_obj_delete(s.editor);
    }
    s.editor = nullptr;
    std::fill(std::begin(s.boxes), std::end(s.boxes), nullptr);
    std::fill(std::begin(s.values), std::end(s.values), nullptr);
    s.field = -1;
    s.text.clear();
    s.show_password = false;
    s.reveal = nullptr;
}

void SaveEditor() {
    CommitField();
    s.draft.url = OpdsNormalizeUrl(s.draft.url);
    const auto& url = s.draft.url;
    if ((url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) || url.size() <= 8) {
        ScreenShowToast("Enter the catalog address, e.g. http://192.168.1.20:8083/opds");
        SelectField(kAddress);
        return;
    }
    auto catalogs = s.catalogs;
    if (s.edit_index >= 0 && s.edit_index < static_cast<int>(catalogs.size())) {
        catalogs[s.edit_index] = s.draft;
    } else if (catalogs.size() < kOpdsMaxCatalogs) {
        catalogs.push_back(s.draft);
    }
    s.catalogs = std::move(catalogs);
    s.catalogs_loaded = true;
    CloseEditor();
    ShowCatalogs();
    if (!SaveCatalogsAsync(s.catalogs)) ScreenShowToast("Could not save the catalog");
}

void DeleteFromEditor() {
    if (s.edit_index >= 0 && s.edit_index < static_cast<int>(s.catalogs.size())) {
        auto catalogs = s.catalogs;
        catalogs.erase(catalogs.begin() + s.edit_index);
        s.catalogs = std::move(catalogs);
        s.catalogs_loaded = true;
        CloseEditor();
        ShowCatalogs();
        if (!SaveCatalogsAsync(s.catalogs, true)) ScreenShowToast("Could not save the catalog");
    } else {
        CloseEditor();
        ShowCatalogs();
    }
}

void OnFieldClicked(lv_event_t* e) {
    SelectField(static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e))));
}

void OpenEditor(int index) {
    if (s.screen == nullptr || s.editor != nullptr) {
        return;
    }
    s.edit_index = index;
    s.draft = index >= 0 && index < static_cast<int>(s.catalogs.size()) ? s.catalogs[index] : OpdsCatalog{};
    s.field = -1;
    auto* panel = MlBox(s.screen, false);
    s.editor = panel;
    lv_obj_set_size(panel, LV_HOR_RES, LV_VER_RES);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);  // swallow taps meant for the list below
    const lv_coord_t width = LV_HOR_RES - 2 * MlD(18);
    auto* col = MlColumn(panel, 8);
    lv_obj_set_pos(col, MlD(18), MlD(20));
    lv_obj_set_width(col, width);
    auto* head = MlRow(col, 10);
    lv_obj_set_width(head, width);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    MlLabel(head, index >= 0 ? "Edit catalog" : "Add catalog", MlText::Hero);
    auto* actions = MlRow(head, 8);
    MlPillButton(actions, "Cancel", false, 36, [](lv_event_t*) { lv_async_call([](void*) { CloseEditor(); }, nullptr); });
    MlPillButton(actions, "Save", true, 36, [](lv_event_t*) { lv_async_call([](void*) { SaveEditor(); }, nullptr); });
    const char* labels[kFieldCount] = {"Name", "Address", "Username (optional)", "Password (optional)"};
    for (int i = 0; i < kFieldCount; ++i) {
        if (i == kPassword) {
            // Label row with a Show/Hide switch: check what was typed before saving.
            auto* label_row = MlRow(col, 8);
            lv_obj_set_width(label_row, width);
            lv_obj_set_flex_align(label_row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            MlLabel(label_row, labels[i], MlText::MetaBold);
            s.reveal = MlPillButton(label_row, "Show", false, 28, [](lv_event_t*) {
                s.show_password = !s.show_password;
                if (s.reveal != nullptr) {
                    lv_label_set_text(lv_obj_get_child(s.reveal, 0), s.show_password ? "Hide" : "Show");
                }
                RenderField(kPassword);
            });
        } else {
            MlLabel(col, labels[i], MlText::MetaBold);
        }
        auto* box = MlBox(col, false);
        s.boxes[i] = box;
        lv_obj_set_size(box, width, LV_SIZE_CONTENT);
        lv_obj_set_style_border_color(box, UiColorForeground(), 0);
        lv_obj_set_style_border_width(box, 1, 0);
        lv_obj_set_style_radius(box, MlD(6), 0);
        lv_obj_set_style_pad_hor(box, MlD(10), 0);
        lv_obj_set_style_pad_ver(box, MlD(7), 0);
        lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
        HapticAttachClick(box);
        lv_obj_add_event_cb(box, OnFieldClicked, LV_EVENT_CLICKED, reinterpret_cast<void*>(static_cast<intptr_t>(i)));
        s.values[i] = MlLabel(box, "", MlText::Body, width - 2 * MlD(10), LV_LABEL_LONG_DOT);
        EpdSetContentRole(s.values[i], EpdContentRole::FastMonochrome);
        RenderField(i);
    }
    MlLabel(col,
            "The password stays on this device and is sent only to this server.",
            MlText::Meta, width, LV_LABEL_LONG_WRAP);
    if (index >= 0) {
        MlPillButton(col, "Remove catalog", false, 32,
                     [](lv_event_t*) { lv_async_call([](void*) { DeleteFromEditor(); }, nullptr); });
    }
    SelectField(index >= 0 ? -1 : kAddress);
}

/* ---------- search ---------- */

void CloseSearch() {
    if (s.search_keyboard != nullptr && lv_obj_is_valid(s.search_keyboard)) {
        lv_obj_delete(s.search_keyboard);
    }
    if (s.search_panel != nullptr && lv_obj_is_valid(s.search_panel)) {
        lv_obj_delete(s.search_panel);
    }
    s.search_keyboard = nullptr;
    s.search_panel = nullptr;
    s.search_text = nullptr;
}

void SubmitSearch(void*) {
    if (s.search_panel == nullptr) {
        return;
    }
    const std::string terms = s.query;
    CloseSearch();
    if (!terms.empty()) {
        RunSearch(terms);
    }
}

void SearchKeyboard(ScreenKeyboardEvent event, const char* text, void*) {
    if (s.search_text == nullptr) {
        return;
    }
    if (EditText(s.query, event, text, 120)) {
        lv_async_call(SubmitSearch, nullptr);
        return;
    }
    lv_label_set_text(s.search_text, s.query.c_str());
}

void OnFind(lv_event_t*) {
    if (s.screen == nullptr || s.search_panel != nullptr || s.loading) {
        return;
    }
    auto* panel = MlBox(s.screen, false);
    s.search_panel = panel;
    lv_obj_set_size(panel, LV_HOR_RES, LV_VER_RES);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);
    const lv_coord_t width = LV_HOR_RES - 2 * MlD(18);
    auto* col = MlColumn(panel, 16);
    lv_obj_set_pos(col, MlD(18), MlD(28));
    lv_obj_set_width(col, width);
    MlLabel(col, "Search catalog", MlText::Page);
    const OpdsCatalog* catalog = Catalog();
    MlLabel(col, catalog != nullptr ? ("Title or author in " + OpdsCatalogLabel(*catalog)).c_str() : "Title or author",
            MlText::Meta, width);
    s.search_text = MlLabel(col, s.query.c_str(), MlText::Body, width, LV_LABEL_LONG_WRAP);
    EpdSetContentRole(s.search_text, EpdContentRole::FastMonochrome);  // typed text must not need the slow grey update
    // Underlined input line (no "|" cursor character).
    lv_obj_set_style_border_side(s.search_text, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(s.search_text, 2, 0);
    lv_obj_set_style_border_color(s.search_text, UiColorForeground(), 0);
    lv_obj_set_style_pad_bottom(s.search_text, MlD(4), 0);
    lv_obj_set_style_min_height(s.search_text, lv_font_get_line_height(MlFont(MlText::Body)) + MlD(4), 0);
    auto* row = MlRow(col, 10);
    MlPillButton(row, "Search", true, 44, [](lv_event_t*) { lv_async_call(SubmitSearch, nullptr); });
    MlPillButton(row, "Cancel", false, 44, [](lv_event_t*) { lv_async_call([](void*) { CloseSearch(); }, nullptr); });
    s.search_keyboard = ScreenKeyboardCreate(s.screen, nullptr, SearchKeyboard);
    if (s.search_keyboard != nullptr) {
        ScreenKeyboardReset(s.search_keyboard);
        lv_obj_move_foreground(s.search_keyboard);
    }
}

/* ---------- events ---------- */

void OnRow(lv_event_t* e) {
    const int slot = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    const int index = CurrentPage() * static_cast<int>(s.rows.size()) + slot;
    if (s.loading || index >= ItemCount()) {
        return;
    }
    if (s.mode == Mode::Catalogs) {
        if (index < static_cast<int>(s.catalogs.size())) {
            OpenCatalog(index);
        } else {
            OpenEditor(-1);
        }
        return;
    }
    const ml_opds::Entry entry = s.stack.back().feed.entries[index];
    if (!entry.nav_href.empty()) {
        Load(entry.nav_href, false);
        return;
    }
    if (entry.unsupported_only || entry.acq_href.empty()) {
        const std::string message = "Monoleaf opens EPUB and TXT. This book is only available as " +
                                    (entry.formats.empty() ? std::string("another format") : entry.formats) + ".";
        ScreenShowToast(message.c_str());
        return;
    }
    if (entry.acq_href == s_download_href) {
        OpdsCancelDownload();
        ScreenShowToast("Cancelling download…");
        return;
    }
    if (const std::string* path = SavedPath(entry.acq_href)) {
        // Already saved in this session: open it straight away.
        s_open_path = *path;
        lv_async_call([](void*) {
            ScreenNavigateTo([]() -> lv_obj_t* {
                std::string path;
                path.swap(s_open_path);
                return BookScreen::CreateForPath(path);
            });
        }, nullptr);
        return;
    }
    StartDownload(entry);
}

void OnRowLongPress(lv_event_t* e) {
    // Long press on a book downloads it again (replacing the copy in the Library).
    const int slot = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    const int index = CurrentPage() * static_cast<int>(s.rows.size()) + slot;
    if (s.mode != Mode::Browse || s.loading || index >= ItemCount()) {
        return;
    }
    const ml_opds::Entry entry = s.stack.back().feed.entries[index];
    if (!entry.acq_href.empty() && entry.acq_href != s_download_href && !entry.unsupported_only) {
        StartDownload(entry);
    }
}

void OnRowAction(lv_event_t* e) {
    // The pen on a catalog row edits it; elsewhere the action lane behaves like the row.
    const int slot = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    const int index = CurrentPage() * static_cast<int>(s.rows.size()) + slot;
    if (s.mode == Mode::Catalogs && index < static_cast<int>(s.catalogs.size())) {
        lv_event_stop_bubbling(e);
        OpenEditor(index);
    }
}

bool OnKey(const char* key) {
    if (key == nullptr) {
        return false;
    }
    const bool home = std::strcmp(key, "vk_home") == 0;
    if (s.editor != nullptr) {
        if (home) {
            CloseEditor();
        }
        return true;
    }
    if (s.search_panel != nullptr) {
        if (home) {
            CloseSearch();
        }
        return true;
    }
    if (home) {
        Back();
        return true;
    }
    if (std::strcmp(key, "vk_next") == 0) {
        return Turn(1);
    }
    if (std::strcmp(key, "vk_prev") == 0) {
        return Turn(-1);
    }
    return false;
}

bool OnPageKey(const char* key, bool long_press) {
    if (long_press) {
        return true;
    }
    return OnKey(key);
}

}  // namespace

lv_obj_t* MonoleafOpds_Create() {
    s_generation.fetch_add(1);
    s = Ui{};

    lv_obj_t* scr = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr, UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    s.screen = scr;
    lv_obj_add_event_cb(
        scr,
        [](lv_event_t* e) {
            if (lv_event_get_target(e) == s.screen) {
                OpdsCancel();  // a running download continues; it reports with a toast
                s_generation.fetch_add(1);
                s = Ui{};
            }
        },
        LV_EVENT_DELETE, nullptr);
    ScreenSetIsHome(false);
    const EpdStatusBar status = ScreenCreateStatusBar(scr);

    auto* root = MlBox(scr, false);
    const lv_coord_t root_h = LV_VER_RES - status.height;
    lv_obj_set_pos(root, 0, status.height);
    lv_obj_set_size(root, LV_HOR_RES, root_h);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(root, MlD(16), 0);
    lv_obj_set_style_pad_top(root, MlD(6), 0);
    lv_obj_set_style_pad_bottom(root, MlD(10), 0);
    lv_obj_set_style_pad_row(root, MlD(6), 0);
    if (!UiDecorativeArtHidden()) MlAtelierArt(root, true, 0);
    const lv_coord_t inner_w = LV_HOR_RES - 2 * MlD(16);

    // Header: ‹  Title ………………… [Find]
    auto* header = MlRow(root, 10);
    lv_obj_set_size(header, LV_PCT(100), MlD(50));
    MlPillButton(header, "\xE2\x80\xB9", false, 36, [](lv_event_t*) { lv_async_call([](void*) { Back(); }, nullptr); });
    s.title = MlLabel(header, "", MlText::Hero, 0, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s.title, 0);
    lv_obj_set_flex_grow(s.title, 1);
    lv_label_set_long_mode(s.title, LV_LABEL_LONG_DOT);
    s.find = IconButton(header, FONT_AWESOME_MAGNIFYING_GLASS, OnFind);
    s.subtitle = MlLabel(root, "", MlText::Meta, inner_w, LV_LABEL_LONG_DOT);
    lv_obj_set_style_pad_left(s.subtitle, MlD(4), 0);
    auto* rule = MlBox(root, true);
    lv_obj_set_size(rule, MlD(22), 2);

    // Paged list sized to the space left above the pager.
    const lv_coord_t row_h = MlD(82);
    const lv_coord_t pager_h = MlD(48);
    const lv_coord_t used = MlD(6) + MlD(50) + lv_font_get_line_height(MlFont(MlText::Meta)) + 2 + pager_h +
                            MlD(10) + 5 * MlD(6) + MlD(8);
    const int per_page = std::clamp<int>((root_h - used) / row_h, 2, 7);
    s.list = MlColumn(root, 0);
    lv_obj_set_size(s.list, LV_PCT(100), per_page * row_h + MlD(8));
    lv_obj_set_style_pad_top(s.list, MlD(4), 0);
    const lv_coord_t action_w = MlD(56);
    const lv_coord_t text_w = inner_w - action_w - MlD(8);
    s.rows.resize(per_page);
    for (int i = 0; i < per_page; ++i) {
        RowUi& row = s.rows[i];
        row.row = MlRow(s.list, 8);
        lv_obj_set_size(row.row, LV_PCT(100), row_h);
        lv_obj_set_style_border_side(row.row, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_color(row.row, UiColorForeground(), 0);
        lv_obj_set_style_border_width(row.row, 1, 0);
        lv_obj_add_flag(row.row, LV_OBJ_FLAG_CLICKABLE);
        HapticAttachClick(row.row);
        lv_obj_add_event_cb(row.row, OnRow, LV_EVENT_SHORT_CLICKED, reinterpret_cast<void*>(static_cast<intptr_t>(i)));
        lv_obj_add_event_cb(row.row, OnRowLongPress, LV_EVENT_LONG_PRESSED,
                            reinterpret_cast<void*>(static_cast<intptr_t>(i)));
        auto* text = MlColumn(row.row, 2);
        lv_obj_set_width(text, text_w);
        row.title = MlLabel(text, "", MlText::Title, text_w, LV_LABEL_LONG_DOT);
        lv_obj_set_height(row.title, LV_SIZE_CONTENT);
        lv_obj_set_style_max_height(row.title, 2 * lv_font_get_line_height(MlFont(MlText::Title)), 0);
        row.meta = MlLabel(text, "", MlText::Meta, text_w, LV_LABEL_LONG_DOT);
        lv_obj_set_height(row.meta, lv_font_get_line_height(MlFont(MlText::Meta)));
        row.action = MlBox(row.row, false);
        lv_obj_set_size(row.action, action_w, row_h - MlD(8));
        lv_obj_add_flag(row.action, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(row.action, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_add_event_cb(row.action, OnRowAction, LV_EVENT_SHORT_CLICKED,
                            reinterpret_cast<void*>(static_cast<intptr_t>(i)));
        row.icon = lv_label_create(row.action);
        lv_obj_set_style_text_font(row.icon, &font_awesome_30_1, 0);
        lv_obj_set_style_text_color(row.icon, UiColorForeground(), 0);
        lv_obj_center(row.icon);
        row.text = MlLabel(row.action, "", MlText::MetaBold);
        lv_obj_center(row.text);
        lv_obj_add_flag(row.row, LV_OBJ_FLAG_HIDDEN);
    }
    s.status = MlLabel(s.list, "", MlText::Body, inner_w, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_pad_ver(s.status, MlD(14), 0);
    s.retry = MlPillButton(s.list, "Try again", false, 36, [](lv_event_t*) {
        lv_async_call(
            [](void*) {
                if (!s.catalogs_loaded && s.mode == Mode::Catalogs) {
                    ShowCatalogs();
                } else if (!s.retry_terms.empty()) {
                    RunSearch(s.retry_terms);
                } else if (!s.retry_url.empty()) {
                    Load(s.retry_url, s.retry_next);
                }
            },
            nullptr);
    });

    auto* pager = MlRow(root, 12);
    lv_obj_set_size(pager, LV_PCT(100), pager_h);
    lv_obj_set_flex_align(pager, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s.prev = IconButton(pager, FONT_AWESOME_ANGLE_LEFT, [](lv_event_t*) { Turn(-1); });
    s.page_label = MlLabel(pager, "", MlText::MetaBold);
    s.next = IconButton(pager, FONT_AWESOME_ANGLE_RIGHT, [](lv_event_t*) { Turn(1); });

    VkKeyScreenDesc desc;
    desc.factory = MonoleafOpds_Create;
    desc.on_key = OnKey;
    desc.on_page_key = OnPageKey;
    VkKey_AttachScreen(scr, kScreenName, desc);

    LoadCatalogsAsync();
    Render();
    return scr;
}
