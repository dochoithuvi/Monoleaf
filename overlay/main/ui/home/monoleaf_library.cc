/**
 * @file monoleaf_library.cc
 * @brief Monoleaf: library list screen.
 *
 * The list is read from metalio/e-ink/books on the Storage task (recently read first, then by title) and shown six
 * books per page. Page keys and the ‹ › buttons turn pages; tapping a book opens it.
 */
#include "ui/home/monoleaf_library.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include "business/reader/epub_document.h"
#include "business/reader/book_cover_sidecar.h"
#include "business/reader/list_thumbnail_cache.h"
#include "infra/image/raster_image.h"
#include "ui/common/drawing/rendering/epd_content_policy.h"
#include <memory>
#include <new>
#include <string>
#include <vector>
#include <esp_log.h>
#include <esp_timer.h>
#include "boards/common/storage/sd_access.h"
#include "business/reader/book_home_snapshot.h"
#include "business/reader/book_library.h"
#include "business/reader/book_progress_cache.h"
#include "business/reader/book_session.h"
#include "infra/storage/sd_paths.h"
#include "sysmgmt/tasks/task_executor.h"
#include "ui/apps/book/book_screen.h"
#include "ui/common/drawing/font/font_awesome.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/haptic_feedback.h"
#include "ui/common/runtime/input/vk_key_handler.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/common/runtime/screen_common_nav.h"
#include "ui/common/widgets/screen_common.h"
#include "ui/home/monoleaf_ui.h"

LV_FONT_DECLARE(font_awesome_30_1);

static constexpr const char* kTag = "MlLibrary";
static constexpr const char* kScreenName = "ml_library";
static constexpr int kPerPage = 4;
static constexpr int kMaxBooks = 2000;

namespace {

struct Book {
    std::string path;
    std::string title;
};

struct RowUi {
    lv_obj_t* row = nullptr;
    lv_obj_t* cover = nullptr;
    lv_obj_t* author = nullptr;
    lv_obj_t* title = nullptr;
    lv_obj_t* sub = nullptr;
    lv_obj_t* status = nullptr;      // "45%", "Xong", "Mới"
    lv_obj_t* resume = nullptr;      // "Tiếp tục" pill (first book only)
    int shown = -3;
};

struct LibraryUi {
    lv_obj_t* screen = nullptr;
    lv_obj_t* subtitle = nullptr;
    lv_obj_t* page_label = nullptr;
    lv_obj_t* empty = nullptr;
    RowUi rows[kPerPage];
    std::vector<Book> books;
    std::string latest;   // most recently read book
    int page = 0;
    bool loaded = false;
    lv_timer_t* timer = nullptr;
};

}  // namespace

static LibraryUi s;
static std::atomic<uint32_t> s_generation{0};
static std::atomic<uint32_t> s_cover_epoch{0};
static std::atomic<bool> s_progress_loading{false};
static std::string s_pending_open;

/* ---------- Scanning (Storage task) ---------- */

static std::string Lower(std::string text) {
    for (auto& ch : text) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return text;
}

static void Walk(const std::string& dir, int depth, std::vector<Book>& out) {
    if (depth > 3 || static_cast<int>(out.size()) >= kMaxBooks) {
        return;
    }
    DIR* d = opendir(dir.c_str());
    if (d == nullptr) {
        return;
    }
    while (dirent* entry = readdir(d)) {
        const char* name = entry->d_name;
        if (name[0] == '.' || static_cast<int>(out.size()) >= kMaxBooks) {
            continue;
        }
        std::string full = dir + "/" + name;
        if (entry->d_type == DT_DIR) {
            Walk(full, depth + 1, out);
        } else if (DetectFormatByPath(full.c_str()) != BookFormat::kUnknown) {
            out.push_back({full, TitleFromPath(full.c_str())});
        }
    }
    closedir(d);
}

struct ScanResult {
    uint32_t generation = 0;
    std::vector<Book> books;
};

static void ApplyScan(void* user_data);

static void StartScan() {
    const uint32_t generation = s_generation.load();
    std::vector<std::string> recent;
    BookHomeSnapshotLoadRecentAbsPaths(recent);
    const bool scheduled = TaskExecutor::Schedule(
        [generation, recent]() {
            auto result = std::unique_ptr<ScanResult>(new (std::nothrow) ScanResult);
            if (!result) {
                return;
            }
            result->generation = generation;
            {
                SdAccessTransaction transaction;
                if (transaction && !SdAccessIsQuiescing()) {
                    Walk(SD_PATH_BOOKS, 0, result->books);
                }
            }
            auto rank = [&recent](const std::string& path) {
                auto it = std::find(recent.begin(), recent.end(), path);
                return it == recent.end() ? static_cast<long>(recent.size()) : static_cast<long>(it - recent.begin());
            };
            std::sort(result->books.begin(), result->books.end(), [&](const Book& a, const Book& b) {
                const long ra = rank(a.path), rb = rank(b.path);
                if (ra != rb) {
                    return ra < rb;
                }
                return Lower(a.title) < Lower(b.title);
            });
            ScanResult* raw = result.release();
            if (!ScreenLvAsync(ApplyScan, raw)) {
                delete raw;
            }
        },
        TaskDomain::Storage);
    if (!scheduled) {
        ESP_LOGW(kTag, "scan could not be scheduled");
    }
}

/* ---------- Progress ---------- */

static void LoadMissingProgress(const std::vector<std::string>& paths) {
    if (paths.empty() || s_progress_loading.exchange(true)) {
        return;
    }
    const bool scheduled = TaskExecutor::Schedule(
        [paths]() {
            struct Guard {
                ~Guard() {
                    s_progress_loading.store(false);
                }
            } guard;
            SdAccessTransaction transaction;
            if (!transaction || SdAccessIsQuiescing()) {
                return;
            }
            for (const auto& path : paths) {
                BookProgressCacheUpsert(path.c_str(), BookSession::PeekProgress(path.c_str()));
            }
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
        std::snprintf(sub, sizeof(sub), "Chưa đọc");
        std::snprintf(status, sizeof(status), "Mới");
    } else if (x10 >= 995) {
        std::snprintf(sub, sizeof(sub), "Đã đọc xong");
        std::snprintf(status, sizeof(status), "Xong");
    } else {
        std::snprintf(sub, sizeof(sub), "Đã đọc %d%%", x10 / 10);
        std::snprintf(status, sizeof(status), "%d%%", x10 / 10);
    }
    lv_label_set_text(row.sub, sub);
    if (row.status != nullptr) {
        lv_label_set_text(row.status, status);
    }
}

static void RefreshProgress() {
    std::vector<std::string> missing;
    for (int i = 0; i < kPerPage; ++i) {
        const int index = s.page * kPerPage + i;
        if (index >= static_cast<int>(s.books.size()) || s.rows[i].row == nullptr) {
            continue;
        }
        BookSession::ProgressPeek peek;
        if (BookProgressCacheTryGet(s.books[index].path.c_str(), peek)) {
            SetRowProgress(s.rows[i], peek.progress_x10, true);
        } else {
            SetRowProgress(s.rows[i], -1, false);
            missing.push_back(s.books[index].path);
        }
    }
    LoadMissingProgress(missing);
    if (s.subtitle != nullptr && s.loaded) {
        int reading = 0;
        for (const auto& book : s.books) {
            BookSession::ProgressPeek peek;
            if (BookProgressCacheTryGet(book.path.c_str(), peek) && peek.progress_x10 > 0 && peek.progress_x10 < 995) {
                ++reading;
            }
        }
        char text[64];
        std::snprintf(text, sizeof(text), "%u cuốn sách · %d đang đọc", static_cast<unsigned>(s.books.size()), reading);
        lv_label_set_text(s.subtitle, text);
    }
}

/* ---------- Rows and pages ---------- */

static int PageCount() {
    return std::max(1, static_cast<int>((s.books.size() + kPerPage - 1) / kPerPage));
}

struct LibraryCoverResult {
    uint32_t epoch = 0;
    int row = 0;
    RasterImage image;
    std::string title, author;
};
static void FreeLibraryCover(lv_event_t* e) {
    delete static_cast<RasterImage*>(lv_event_get_user_data(e));
}
static void ApplyLibraryCover(void* data) {
    std::unique_ptr<LibraryCoverResult> r(static_cast<LibraryCoverResult*>(data));
    if(!s.screen || r->epoch!=s_cover_epoch.load() || r->row<0 || r->row>=kPerPage) return;
    auto& row=s.rows[r->row];
    if(!r->title.empty()) lv_label_set_text(row.title,r->title.c_str());
    if(!r->author.empty()) lv_label_set_text(row.author,r->author.c_str());
    if(r->image.empty() || !row.cover) return;
    auto* img=new(std::nothrow) RasterImage(std::move(r->image));
    if(!img) return;
    img->BindDsc();
    lv_obj_clean(row.cover);
    auto* obj=lv_image_create(row.cover);
    lv_image_set_src(obj,&img->dsc);
    lv_obj_add_event_cb(obj,FreeLibraryCover,LV_EVENT_DELETE,img);
    EpdSetContentRole(obj,EpdContentRole::Cover);
    lv_obj_clear_flag(obj,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(obj);
}
static void LoadVisibleCovers() {
    const uint32_t epoch=s_cover_epoch.load();
    const int w=MlD(54)-4, h=MlD(76)-4;
    std::vector<std::string> paths;
    for(int i=0;i<kPerPage;++i) {
        const int idx=s.page*kPerPage+i;
        if(idx>=static_cast<int>(s.books.size())) break;
        paths.push_back(s.books[idx].path);
    }
    if(paths.empty()) return;
    TaskExecutor::Schedule([paths,epoch,w,h] {
        for(int i=0;i<static_cast<int>(paths.size());++i) {
            if(epoch!=s_cover_epoch.load()) return;
            auto result=std::unique_ptr<LibraryCoverResult>(new(std::nothrow) LibraryCoverResult);
            if(!result) return;
            result->epoch=epoch; result->row=i;
            {
                SdAccessTransaction transaction;
                if(!transaction || SdAccessIsQuiescing()) return;
                struct stat st{};
                if(stat(paths[i].c_str(),&st)!=0) continue;
                BookInfo info;
                info.path=paths[i];info.title=TitleFromPath(info.path.c_str());
                info.format=DetectFormatByPath(info.path.c_str());
                info.file_size=static_cast<size_t>(st.st_size);info.mtime=st.st_mtime;
                result->title=info.title;
                EpubDocument epub;
                if(epub.Open(info.path.c_str(),false)){
                    result->title=epub.Title();result->author=epub.Author();epub.Close();
                }
                if(epoch!=s_cover_epoch.load()) return;
                if(!GetListThumbnail(info.path.c_str(),w,h,info.file_size,info.mtime,result->image)) {
                    if(BookCoverLoader_LoadBookDetailCover(info,w,h,result->image)&&!result->image.empty())
                        CacheListThumbnail(info.path.c_str(),w,h,info.file_size,info.mtime,result->image);
                }
            }
            if(epoch!=s_cover_epoch.load()) return;
            auto* raw=result.release();
            if(!ScreenLvAsync(ApplyLibraryCover,raw)) delete raw;
        }
    },TaskDomain::Storage);
}
static void ShowPage() {
    if (s.screen == nullptr) {
        return;
    }
    s.page = std::clamp(s.page, 0, PageCount() - 1);
    s_cover_epoch.fetch_add(1);
    for (int i = 0; i < kPerPage; ++i) {
        RowUi& row = s.rows[i];
        const int index = s.page * kPerPage + i;
        if (index >= static_cast<int>(s.books.size())) {
            lv_obj_add_flag(row.row, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(row.row, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clean(row.cover);
        auto* placeholder=MlLabel(row.cover,"EPUB",MlText::MetaBold);
        lv_obj_center(placeholder);
        lv_label_set_text(row.author, "");
        lv_label_set_text(row.title, s.books[index].title.c_str());
        const bool latest = !s.latest.empty() && s.books[index].path == s.latest;
        if (latest) {
            lv_obj_remove_flag(row.resume, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(row.status, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(row.resume, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(row.status, LV_OBJ_FLAG_HIDDEN);
        }
        row.shown = -3;
    }
    if (s.empty != nullptr) {
        if (s.loaded && s.books.empty()) {
            lv_obj_remove_flag(s.empty, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s.empty, LV_OBJ_FLAG_HIDDEN);
        }
    }
    char text[32];
    std::snprintf(text, sizeof(text), "Trang %d / %d", s.page + 1, PageCount());
    lv_label_set_text(s.page_label, s.loaded ? text : "Đang đọc thẻ nhớ...");
    RefreshProgress();
    LoadVisibleCovers();
}

static void ApplyScan(void* user_data) {
    std::unique_ptr<ScanResult> result(static_cast<ScanResult*>(user_data));
    if (result->generation != s_generation.load() || s.screen == nullptr) {
        return;
    }
    s.books = std::move(result->books);
    s.loaded = true;
    ShowPage();
    ESP_LOGI(kTag, "books=%u", static_cast<unsigned>(s.books.size()));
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
    const int index = s.page * kPerPage + static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if (index < 0 || index >= static_cast<int>(s.books.size())) {
        return;
    }
    s_pending_open = s.books[index].path;
    if (lv_async_call(OpenPendingAsync, nullptr) != LV_RESULT_OK) {
        s_pending_open.clear();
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

lv_obj_t* MonoleafLibrary_Create() {
    s_generation.fetch_add(1);
    s_cover_epoch.fetch_add(1);
    if (s.timer != nullptr) {
        lv_timer_delete(s.timer);
    }
    s = LibraryUi{};
    std::vector<std::string> recent;
    BookHomeSnapshotLoadRecentAbsPaths(recent);
    s.latest = recent.empty() ? std::string() : recent.front();

    lv_obj_t* scr = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr, UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    s.screen = scr;
    lv_obj_add_event_cb(
        scr,
        [](lv_event_t* e) {
            if (lv_event_get_target(e) == s.screen) {
                s_generation.fetch_add(1);
                s_cover_epoch.fetch_add(1);
                if (s.timer != nullptr) {
                    lv_timer_delete(s.timer);
                }
                s = LibraryUi{};
            }
        },
        LV_EVENT_DELETE, nullptr);
    ScreenSetIsHome(false);
    EpdStatusBar status = ScreenCreateStatusBar(scr);

    auto* root = MlBox(scr, false);
    lv_obj_set_pos(root, 0, status.height);
    lv_obj_set_size(root, LV_HOR_RES, LV_VER_RES - status.height);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(root, MlD(16), 0);
    lv_obj_set_style_pad_row(root, MlD(6), 0);

    // Header: "Nhập sách" on the right, then the page title and the count.
    auto* header = MlRow(root, 0);
    lv_obj_set_size(header, LV_PCT(100), MlD(50));
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    MlPillButton(header, "Nhập sách", false, 40, OnTransfer);
    auto* titles = MlColumn(root, 2);
    lv_obj_set_style_pad_left(titles, MlD(4), 0);
    MlLabel(titles, "Thư viện", MlText::Page);
    s.subtitle = MlLabel(titles, "", MlText::Body);

    const lv_coord_t border = std::max<lv_coord_t>(2, MlD(1));
    const lv_coord_t inner_w = LV_HOR_RES - 2 * MlD(16) - 2 * MlD(16) - 2 * border;
    auto* card = MlColumn(root, 0);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_style_pad_hor(card, MlD(16), 0);
    lv_obj_set_style_pad_ver(card, MlD(2), 0);
    lv_obj_set_style_margin_top(card, MlD(8), 0);
    const lv_coord_t cover_w = MlD(54);
    const lv_coord_t right_w = MlD(45);
    const lv_coord_t text_w = inner_w - cover_w - right_w - 2 * MlD(10);
    for (int i = 0; i < kPerPage; ++i) {
        RowUi& row = s.rows[i];
        row.row = MlRow(card, 10);
        lv_obj_set_size(row.row, LV_PCT(100), MlD(90));
        if (i < kPerPage - 1) {
            lv_obj_set_style_border_color(row.row, UiColorForeground(), 0);
            lv_obj_set_style_border_width(row.row, std::max<lv_coord_t>(1, MlD(1)), 0);
            lv_obj_set_style_border_side(row.row, LV_BORDER_SIDE_BOTTOM, 0);
        }
        lv_obj_add_flag(row.row, LV_OBJ_FLAG_CLICKABLE);
        HapticAttachClick(row.row);
        lv_obj_add_event_cb(row.row, OnRowClicked, LV_EVENT_CLICKED, reinterpret_cast<void*>(static_cast<intptr_t>(i)));
        row.cover = MlBox(row.row, false);
        lv_obj_set_size(row.cover,cover_w,MlD(76));
        lv_obj_set_style_border_color(row.cover,UiColorForeground(),0);
        lv_obj_set_style_border_width(row.cover,1,0);
        auto* text = MlColumn(row.row, 1);
        lv_obj_set_width(text, text_w);
        // Explicit line budgets: long titles may use two lines, author and
        // progress one line each. LVGL ellipsizes within the fixed height.
        row.title = MlLabel(text, "", MlText::Title, text_w, LV_LABEL_LONG_DOT);
        lv_obj_set_height(row.title, 2 * lv_font_get_line_height(MlFont(MlText::Title)));
        row.author = MlLabel(text, "", MlText::Meta, text_w, LV_LABEL_LONG_DOT);
        lv_obj_set_height(row.author, lv_font_get_line_height(MlFont(MlText::Meta)));
        row.sub = MlLabel(text, "", MlText::Meta, text_w, LV_LABEL_LONG_DOT);
        lv_obj_set_height(row.sub, lv_font_get_line_height(MlFont(MlText::Meta)));
        auto* right = MlBox(row.row, false);
        lv_obj_set_size(right, right_w, MlD(40));
        row.status = MlLabel(right, "", MlText::MetaBold, right_w);
        lv_obj_set_style_text_align(row.status, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_align(row.status, LV_ALIGN_RIGHT_MID, 0, 0);
        row.resume = MlLabel(right, "Đọc ›", MlText::MetaBold, right_w);
        lv_obj_align(row.resume, LV_ALIGN_RIGHT_MID, 0, 0);
        lv_obj_add_flag(row.resume, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(row.row, LV_OBJ_FLAG_HIDDEN);
    }
    s.empty = MlLabel(card, "Chưa có sách. Chép tệp .epub vào thẻ nhớ (thư mục nào cũng được) hoặc chạm \"Nhập sách\".",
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

    VkKeyScreenDesc desc;
    desc.factory = MonoleafLibrary_Create;
    desc.on_key = OnKey;
    desc.on_page_key = OnPageKey;
    VkKey_AttachScreen(scr, kScreenName, desc);

    ShowPage();
    StartScan();
    s.timer = lv_timer_create(OnTimer, 1000, nullptr);
    return scr;
}
