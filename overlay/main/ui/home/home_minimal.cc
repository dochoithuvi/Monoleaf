/**
 * @file home_minimal.cc
 * @brief Monoleaf — trang chủ tối giản cho Metalio 4 Plus.
 *
 * Bố cục (thiết kế ở 360 × 640, co giãn theo chiều rộng màn hình):
 *   - Thanh trạng thái của hệ thống (giờ, pin) do HomeScreen tạo sẵn.
 *   - Thanh 4 biểu tượng, chỉ có hình, ô đang chọn nền đen:
 *     Thư viện · Chép sách · Cài đặt · Chờ.
 *   - Tiêu đề "Thư viện" và danh sách tối đa 4 sách đọc gần đây (bìa chữ cái, tên, % và thanh tiến độ).
 *   - Nút "Tất cả sách" mở kệ sách gốc.
 *
 * Tối ưu E-Ink: chữ 1-bit sắc nét, chỉ đen/trắng, viền 2px, không cuộn, không hiệu ứng; cập nhật tiến độ tại chỗ,
 * không vẽ lại cả trang. Không đọc thẻ nhớ trên luồng LVGL — tiến độ chưa có trong bộ nhớ đệm
 * được nạp trên luồng Storage rồi mới cập nhật nhãn.
 */
#include "ui/home/home_minimal.h"

#include <algorithm>
#include <cctype>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <memory>
#include <new>
#include <vector>
#include <esp_log.h>
#include <esp_timer.h>
#include "assets/lang_config.h"
#include "boards/common/storage/sd_access.h"
#include <sys/stat.h>
#include "business/reader/book_cover_sidecar.h"
#include "business/reader/book_home_snapshot.h"
#include "business/reader/list_thumbnail_cache.h"
#include "infra/image/raster_image.h"
#include "ui/common/drawing/rendering/epd_content_policy.h"
#include "business/reader/book_library.h"
#include "business/reader/book_progress_cache.h"
#include "business/reader/book_session.h"
#include "business/reader/monoleaf_epub_import.h"
#include "ui/common/widgets/screen_common.h"
#include "sysmgmt/tasks/task_executor.h"
#include "ui/application_ui.h"
#include "ui/apps/book/book_screen.h"
#include "ui/common/drawing/font/ui_fonts.h"
#include "ui/common/drawing/rendering/home_icon_source.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/haptic_feedback.h"
#include "ui/common/runtime/input/boot_key_handler.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/common/runtime/screen_common_nav.h"
#include "ui/common/widgets/screen_text.h"

static constexpr const char* kTag = "HomeMinimal";
static constexpr int kDesignW = 360;                         // thiết kế gốc 360 × 640
static constexpr uint32_t kRefreshMs = 1000;                 // kiểm tra tiến độ trong bộ nhớ đệm
static constexpr int64_t kProgressRetryUs = 5 * 1000000LL;   // thử lại khi thẻ nhớ bận
static constexpr int kTabCount = 4;

namespace {

enum class MinimalTab : int { Library = 0, Transfer, Settings, Standby };

struct MinimalRow {
    std::string path;
    lv_obj_t* fill = nullptr;     // phần đen của thanh tiến độ
    lv_obj_t* percent = nullptr;  // nhãn "62%"
    lv_obj_t* tag = nullptr;      // nhãn ĐANG ĐỌC / ĐÃ XONG
    lv_obj_t* cover = nullptr;    // khung bìa (chữ cái đầu cho tới khi ảnh bìa nạp xong)
    int shown = -2;               // giá trị đang hiển thị (x10), -2 = chưa vẽ
};

struct MinimalUi {
    lv_obj_t* root = nullptr;
    lv_coord_t width = 0;
    lv_coord_t height = 0;
    lv_coord_t bar_width = 0;
    std::vector<MinimalRow> rows;
    lv_timer_t* timer = nullptr;
};

}  // namespace

static MinimalUi s;
static std::atomic<bool> s_loading{false};
static std::atomic<int64_t> s_retry_at{0};
static std::string s_pending_open;  // đường dẫn sách chờ mở sau sự kiện chạm
static std::atomic<uint32_t> s_cover_gen{0};  // đổi mỗi lần dựng lại trang chủ: bỏ kết quả bìa cũ

const char* HomeMinimal_Text(const char* vi, const char* en, const char* zh) {
    const char* lang = LangCurrent();
    if (lang != nullptr && std::strcmp(lang, "zh-CN") == 0) {
        return zh;
    }
#if METALIO_MINIMAL_UI_VIETNAMESE
    (void)en;
    return vi;
#else
    (void)vi;
    return en;
#endif
}

bool HomeMinimal_AppAllowed(int ui_app_id) {
    const auto id = static_cast<UiAppId>(ui_app_id);
    return id == UiAppId::Book || id == UiAppId::Cloud || id == UiAppId::Settings;
}

/** @brief Đổi đơn vị thiết kế (360 px ngang) sang điểm ảnh thật. */
static lv_coord_t D(int value) {
    return static_cast<lv_coord_t>((value * s.width + kDesignW / 2) / kDesignW);
}

static lv_coord_t Line() {
    return std::max<lv_coord_t>(1, D(1));
}

static lv_obj_t* Box(lv_obj_t* parent, lv_coord_t x, lv_coord_t y, lv_coord_t w, lv_coord_t h, bool black) {
    auto* obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_color(obj, black ? UiColorForeground() : UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    return obj;
}

static void Border(lv_obj_t* obj, lv_coord_t width, lv_border_side_t side = LV_BORDER_SIDE_FULL) {
    lv_obj_set_style_border_color(obj, UiColorForeground(), 0);
    lv_obj_set_style_border_width(obj, width, 0);
    lv_obj_set_style_border_side(obj, side, 0);
}

static lv_obj_t* Label(lv_obj_t* parent, const char* text, const lv_font_t* font, lv_coord_t x, lv_coord_t y,
                       lv_coord_t width, bool inverse = false) {
    auto* label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, inverse ? UiColorBackground() : UiColorForeground(), 0);
    lv_label_set_text(label, text);
    if (width > 0) {
        lv_obj_set_width(label, width);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_set_height(label, lv_font_get_line_height(font));
    }
    lv_obj_set_pos(label, x, y);
    lv_obj_clear_flag(label, LV_OBJ_FLAG_CLICKABLE);
    return label;
}

/** @brief Hai chữ cái đầu (theo UTF-8) của tên sách, dùng làm bìa chữ. */
static std::string Initials(const std::string& title) {
    std::string out;
    bool at_word = true;
    int taken = 0;
    for (size_t i = 0; i < title.size() && taken < 2;) {
        const unsigned char c = static_cast<unsigned char>(title[i]);
        const size_t len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
        const bool space = c == ' ' || c == '_' || c == '-' || c == '.';
        if (space) {
            at_word = true;
        } else if (at_word) {
            std::string glyph = title.substr(i, len);
            if (len == 1) {
                glyph[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(glyph[0])));
            }
            out += glyph;
            ++taken;
            at_word = false;
        }
        i += len;
    }
    return out.empty() ? std::string("?") : out;
}

static std::string Extension(const std::string& path) {
    const auto dot = path.find_last_of('.');
    if (dot == std::string::npos || dot + 1 >= path.size()) {
        return "";
    }
    std::string ext = path.substr(dot + 1);
    for (auto& ch : ext) {
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    return ext;
}

/* ---------- Điều hướng (luôn chạy sau sự kiện chạm, không xoá màn hình đang xử lý sự kiện) ---------- */

static lv_obj_t* CreatePendingBook() {
    std::string path;
    path.swap(s_pending_open);
    return path.empty() ? BookScreen::CreateLatest() : BookScreen::CreateForPath(path);
}

static void RunTab(void* user_data) {
    switch (static_cast<MinimalTab>(reinterpret_cast<intptr_t>(user_data))) {
        case MinimalTab::Library:
            ScreenNavigateTo(BookScreen::Create);
            break;
        case MinimalTab::Transfer:
            UiOpenApp(UiAppId::Cloud);
            break;
        case MinimalTab::Settings:
            UiOpenApp(UiAppId::Settings);
            break;
        case MinimalTab::Standby:
            PowerKey_OnClick();
            break;
    }
}

static void OnTabClicked(lv_event_t* e) {
    if (lv_async_call(RunTab, lv_event_get_user_data(e)) != LV_RESULT_OK) {
        ESP_LOGW(kTag, "tab navigation could not be queued");
    }
}

static void OpenPendingAsync(void*) {
    ScreenNavigateTo(CreatePendingBook);
}

static void OnRowClicked(lv_event_t* e) {
    const auto index = static_cast<size_t>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if (index >= s.rows.size()) {
        return;
    }
    s_pending_open = s.rows[index].path;
    if (lv_async_call(OpenPendingAsync, nullptr) != LV_RESULT_OK) {
        s_pending_open.clear();
    }
}

/* ---------- Thanh 5 biểu tượng ---------- */

static void TabIconImage(lv_obj_t* cell, const char* path, lv_coord_t edge, bool active) {
    auto* icon = lv_image_create(cell);
    if (!HomeIconSetFullSource(icon, path)) {
        lv_image_set_src(icon, HomeIconSource(path));
    }
    lv_obj_set_size(icon, edge, edge);
    lv_image_set_inner_align(icon, LV_IMAGE_ALIGN_CONTAIN);
    lv_image_set_antialias(icon, true);
    lv_obj_set_style_image_recolor(icon, active ? UiColorBackground() : UiColorForeground(), 0);
    lv_obj_set_style_image_recolor_opa(icon, LV_OPA_COVER, 0);
    lv_obj_clear_flag(icon, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(icon);
}

/** @brief Trăng khuyết vẽ bằng hai hình tròn — không cần tài nguyên ảnh. */
static void TabMoon(lv_obj_t* cell, lv_coord_t edge, bool active) {
    const lv_coord_t d = edge * 3 / 4;
    auto* holder = lv_obj_create(cell);
    lv_obj_remove_style_all(holder);
    lv_obj_set_size(holder, d, d);
    lv_obj_clear_flag(holder, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(holder, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_center(holder);
    auto* disc = Box(holder, 0, 0, d, d, !active);
    lv_obj_set_style_radius(disc, LV_RADIUS_CIRCLE, 0);
    auto* cut = Box(holder, d * 2 / 5, -d / 6, d * 4 / 5, d * 4 / 5, active);
    lv_obj_set_style_radius(cut, LV_RADIUS_CIRCLE, 0);
    lv_obj_add_flag(holder, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    lv_obj_set_style_clip_corner(holder, false, 0);
}

static void BuildTabs(lv_coord_t y) {
    const lv_coord_t h = D(48);
    const lv_coord_t edge = D(24);
    auto* bar = Box(s.root, 0, y, s.width, h, false);
    Border(bar, D(2), LV_BORDER_SIDE_BOTTOM);
    const char* names[kTabCount] = {
        HomeMinimal_Text("Thư viện", "Library", "书库"),
        HomeMinimal_Text("Chép sách", "Transfer", "传输"),
        HomeMinimal_Text("Cài đặt", "Settings", "设置"),
        HomeMinimal_Text("Chờ", "Standby", "待机"),
    };
    for (int i = 0; i < kTabCount; ++i) {
        const lv_coord_t x0 = s.width * i / kTabCount;
        const lv_coord_t x1 = s.width * (i + 1) / kTabCount;
        const bool active = i == static_cast<int>(MinimalTab::Library);
        auto* cell = Box(bar, x0, 0, x1 - x0, h - D(2), active);
        if (i > 0) {
            Border(cell, Line(), LV_BORDER_SIDE_LEFT);
        }
        lv_obj_add_flag(cell, LV_OBJ_FLAG_CLICKABLE);
        HapticAttachClick(cell);
        lv_obj_add_event_cb(cell, OnTabClicked, LV_EVENT_CLICKED, reinterpret_cast<void*>(static_cast<intptr_t>(i)));
        // Chỉ có biểu tượng; tên chỉ ghi vào nhật ký khi chạm.
        (void)names;
        switch (static_cast<MinimalTab>(i)) {
            case MinimalTab::Library:
                TabIconImage(cell, "A:ic_px_book.spng", edge, active);
                break;
            case MinimalTab::Transfer:
                TabIconImage(cell, "A:ic_px_cloud.spng", edge, active);
                break;
            case MinimalTab::Settings:
                TabIconImage(cell, "A:ic_px_setting.spng", edge, active);
                break;
            case MinimalTab::Standby:
                TabMoon(cell, edge, active);
                break;
        }
    }
}

/* ---------- Danh sách sách gần đây ---------- */

static void SetRowProgress(MinimalRow& row, int progress_x10, bool is_current) {
    if (row.shown == progress_x10) {
        return;
    }
    row.shown = progress_x10;
    const int pct = progress_x10 < 0 ? 0 : std::clamp(progress_x10 / 10, 0, 100);
    char text[8];
    if (progress_x10 < 0) {
        std::snprintf(text, sizeof(text), "--");
    } else {
        std::snprintf(text, sizeof(text), "%d%%", pct);
    }
    lv_label_set_text(row.percent, text);
    lv_obj_set_width(row.fill, std::max<lv_coord_t>(0, s.bar_width * pct / 100));
    if (row.tag != nullptr) {
        if (is_current) {
            lv_label_set_text(row.tag, HomeMinimal_Text("ĐANG ĐỌC", "READING", "在读"));
        } else if (pct >= 100) {
            lv_label_set_text(row.tag, HomeMinimal_Text("ĐÃ XONG", "FINISHED", "读完"));
        }
        lv_obj_set_style_bg_opa(row.tag, is_current ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(row.tag, is_current ? UiColorBackground() : UiColorForeground(), 0);
        if (!is_current && pct < 100) {
            lv_obj_add_flag(row.tag, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_flag(row.tag, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void BuildRow(lv_coord_t y, lv_coord_t h, size_t index, const std::string& path) {
    const lv_coord_t pad = D(14);
    const lv_coord_t row_w = s.width - 2 * pad;
    auto* row = Box(s.root, pad, y, row_w, h, false);
    Border(row, Line(), LV_BORDER_SIDE_BOTTOM);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    HapticAttachClick(row);
    lv_obj_add_event_cb(row, OnRowClicked, LV_EVENT_CLICKED, reinterpret_cast<void*>(static_cast<intptr_t>(index)));

    const std::string title = TitleFromPath(path.c_str());
    const lv_coord_t cover_w = D(44), cover_h = D(62);
    auto* cover = Box(row, 0, (h - cover_h) / 2, cover_w, cover_h, false);
    Border(cover, D(2));
    auto* initials = Label(cover, Initials(title).c_str(), UiFont(UiFontRole::TitleEmphasis), 0, 0, 0);
    lv_obj_align(initials, LV_ALIGN_TOP_MID, 0, D(6));
    const std::string ext = Extension(path);
    auto* format = Label(cover, ext.c_str(), UiFont(UiFontRole::Caption), 0, 0, 0);
    lv_obj_align(format, LV_ALIGN_BOTTOM_MID, 0, -D(3));

    const lv_coord_t text_x = cover_w + D(12);
    const lv_coord_t tag_w = D(64);
    const lv_coord_t text_w = row_w - text_x;
    const auto* title_font = UiFont(UiFontRole::TitleEmphasis);
    const auto* small_font = UiFont(UiFontRole::CaptionEmphasis);
    const lv_coord_t title_y = (h - cover_h) / 2 + D(2);
    Label(row, title.c_str(), title_font, text_x, title_y, text_w - tag_w - D(6));

    MinimalRow r;
    r.path = path;
    r.cover = cover;
    r.tag = Label(row, "", small_font, 0, 0, 0);
    lv_obj_set_style_pad_hor(r.tag, D(4), 0);
    lv_obj_set_style_pad_ver(r.tag, D(2), 0);
    lv_obj_set_style_bg_color(r.tag, UiColorForeground(), 0);
    Border(r.tag, std::max<lv_coord_t>(1, D(1)));
    lv_obj_align(r.tag, LV_ALIGN_TOP_RIGHT, 0, title_y);
    lv_obj_add_flag(r.tag, LV_OBJ_FLAG_HIDDEN);

    const lv_coord_t pct_w = D(40);
    const lv_coord_t bar_h = D(7);
    const lv_coord_t bar_y = title_y + lv_font_get_line_height(title_font) + D(12);
    s.bar_width = text_w - pct_w - D(8);
    auto* bar = Box(row, text_x, bar_y, s.bar_width, bar_h, false);
    Border(bar, std::max<lv_coord_t>(1, D(1)));
    r.fill = Box(bar, 0, 0, 0, bar_h, true);
    r.percent = Label(row, "--", small_font, text_x + s.bar_width + D(8),
                      bar_y + (bar_h - lv_font_get_line_height(small_font)) / 2, pct_w);
    lv_obj_set_style_text_align(r.percent, LV_TEXT_ALIGN_RIGHT, 0);
    SetRowProgress(r, -1, index == 0);
    s.rows.push_back(std::move(r));
}

/* ---------- Ảnh bìa thật (nạp trên luồng Storage, dùng chung bộ nhớ đệm bìa với kệ sách) ---------- */

struct CoverResult {
    uint32_t gen = 0;
    size_t index = 0;
    RasterImage image;
};

static void FreeCoverImage(lv_event_t* e) {
    delete static_cast<RasterImage*>(lv_event_get_user_data(e));
}

static void ApplyCover(void* user_data) {
    std::unique_ptr<CoverResult> result(static_cast<CoverResult*>(user_data));
    if (result->gen != s_cover_gen.load() || s.root == nullptr || result->index >= s.rows.size()) {
        return;
    }
    lv_obj_t* frame = s.rows[result->index].cover;
    if (frame == nullptr || !lv_obj_is_valid(frame) || result->image.empty()) {
        return;
    }
    auto* image = new (std::nothrow) RasterImage(std::move(result->image));
    if (image == nullptr) {
        return;
    }
    image->BindDsc();
    // Ẩn bìa chữ, đặt ảnh vào giữa khung; ảnh được giải phóng cùng đối tượng.
    for (uint32_t i = 0; i < lv_obj_get_child_count(frame); ++i) {
        lv_obj_add_flag(lv_obj_get_child(frame, i), LV_OBJ_FLAG_HIDDEN);
    }
    auto* img = lv_image_create(frame);
    lv_obj_add_event_cb(img, FreeCoverImage, LV_EVENT_DELETE, image);
    lv_image_set_src(img, &image->dsc);
    EpdSetContentRole(img, EpdContentRole::Cover);
    lv_obj_clear_flag(img, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(img);
}

static void LoadCovers(int max_w, int max_h) {
    struct Job {
        size_t index;
        std::string path;
    };
    std::vector<Job> jobs;
    for (size_t i = 0; i < s.rows.size(); ++i) {
        jobs.push_back({i, s.rows[i].path});
    }
    if (jobs.empty() || max_w <= 0 || max_h <= 0) {
        return;
    }
    const uint32_t gen = s_cover_gen.load();
    const bool scheduled = TaskExecutor::Schedule(
        [jobs, gen, max_w, max_h]() {
            for (const auto& job : jobs) {
                if (gen != s_cover_gen.load()) {
                    return;
                }
                auto result = std::unique_ptr<CoverResult>(new (std::nothrow) CoverResult);
                if (!result) {
                    return;
                }
                {
                    SdAccessTransaction transaction;
                    if (!transaction || SdAccessIsQuiescing()) {
                        return;
                    }
                    struct stat st{};
                    if (stat(job.path.c_str(), &st) != 0) {
                        continue;
                    }
                    BookInfo info;
                    info.path = job.path;
                    info.title = TitleFromPath(job.path.c_str());
                    info.format = DetectFormatByPath(job.path.c_str());
                    info.file_size = static_cast<size_t>(st.st_size);
                    info.mtime = st.st_mtime;
                    if (!GetListThumbnail(info.path.c_str(), max_w, max_h, info.file_size, info.mtime,
                                          result->image)) {
                        if (BookCoverLoader_LoadBookDetailCover(info, max_w, max_h, result->image) &&
                            !result->image.empty()) {
                            CacheListThumbnail(info.path.c_str(), max_w, max_h, info.file_size, info.mtime,
                                               result->image);
                        }
                    }
                }
                if (result->image.empty()) {
                    continue;
                }
                result->gen = gen;
                result->index = job.index;
                CoverResult* raw = result.release();
                if (!ScreenLvAsync(ApplyCover, raw)) {
                    delete raw;
                }
            }
        },
        TaskDomain::Storage);
    if (!scheduled) {
        ESP_LOGW(kTag, "cover task scheduling failed");
    }
}

/** @brief Cập nhật tiến độ từ bộ nhớ đệm; sách chưa có thì nạp trên luồng Storage. */
static void RefreshProgress() {
    std::vector<std::string> missing;
    for (size_t i = 0; i < s.rows.size(); ++i) {
        BookSession::ProgressPeek peek;
        if (BookProgressCacheTryGet(s.rows[i].path.c_str(), peek)) {
            SetRowProgress(s.rows[i], peek.progress_x10, i == 0);
        } else {
            missing.push_back(s.rows[i].path);
        }
    }
    if (missing.empty() || esp_timer_get_time() < s_retry_at.load() || s_loading.exchange(true)) {
        return;
    }
    const bool scheduled = TaskExecutor::Schedule(
        [missing]() {
            struct Guard {
                ~Guard() {
                    s_retry_at.store(esp_timer_get_time() + kProgressRetryUs);
                    s_loading.store(false);
                }
            } guard;
            SdAccessTransaction transaction;
            if (!transaction || SdAccessIsQuiescing()) {
                return;
            }
            for (const auto& path : missing) {
                BookProgressCacheUpsert(path.c_str(), BookSession::PeekProgress(path.c_str()));
            }
        },
        TaskDomain::Storage);
    if (!scheduled) {
        s_retry_at.store(esp_timer_get_time() + kProgressRetryUs);
        s_loading.store(false);
        ESP_LOGE(kTag, "progress task scheduling failed");
    }
}

/* ---------- Tự nhập .epub từ khắp thẻ nhớ ---------- */

static int s_imported_count = 0;
static int s_imported_fonts = 0;

static void ShowImportedToast(void*) {
    static char text[120];
    if (s_imported_count > 0 && s_imported_fonts > 0) {
        std::snprintf(text, sizeof(text),
                      HomeMinimal_Text("Đã thêm %d sách và %d phông chữ", "Added %d book(s) and %d font(s)",
                                       "已加入 %d 本书和 %d 个字体"),
                      s_imported_count, s_imported_fonts);
    } else if (s_imported_fonts > 0) {
        std::snprintf(text, sizeof(text),
                      HomeMinimal_Text("Đã thêm %d phông chữ (chọn trong cài đặt đọc)",
                                       "Added %d font(s) - pick them in the reading settings", "已加入 %d 个字体"),
                      s_imported_fonts);
    } else {
        std::snprintf(text, sizeof(text),
                      HomeMinimal_Text("Đã thêm %d sách mới vào thư viện", "Added %d new book(s) to the library",
                                       "已将 %d 本新书加入书库"),
                      s_imported_count);
    }
    ScreenShowToast(text);
}

static void OnImported(int books, int fonts) {
    // Luồng Storage → chuyển về luồng giao diện.
    s_imported_count = books;
    s_imported_fonts = fonts;
    if (!ScreenLvAsync(ShowImportedToast)) {
        ESP_LOGW(kTag, "imported %d books, %d fonts (toast not queued)", books, fonts);
    }
}

static void OnTimer(lv_timer_t*) {
    if (s.root == nullptr || lv_obj_get_screen(s.root) != lv_screen_active()) {
        return;
    }
    RefreshProgress();
}

void HomeMinimal_Build(lv_obj_t* screen, lv_coord_t status_height) {
    HomeMinimal_Stop();
    s.width = LV_HOR_RES;
    s.height = LV_VER_RES - status_height;
    s.root = Box(screen, 0, status_height, s.width, s.height, false);
    lv_obj_add_event_cb(
        s.root,
        [](lv_event_t* e) {
            if (lv_event_get_target(e) == s.root) {
                HomeMinimal_Stop();
            }
        },
        LV_EVENT_DELETE, nullptr);

    lv_coord_t y = 0;
    BuildTabs(y);
    y += D(48);

    // Tiêu đề
    const lv_coord_t pad = D(14);
    const auto* title_font = UiFont(UiFontRole::LargeEmphasis);
    const auto* caption_font = UiFont(UiFontRole::CaptionEmphasis);
    y += D(12);
    Label(s.root, HomeMinimal_Text("Thư viện", "Library", "书库"), title_font, pad, y, s.width / 2);
    auto* recent = Label(s.root, HomeMinimal_Text("ĐỌC GẦN ĐÂY", "RECENTLY READ", "最近阅读"), caption_font, 0, 0, 0);
    lv_obj_update_layout(recent);
    lv_obj_set_x(recent, s.width - pad - lv_obj_get_width(recent));
    lv_obj_set_y(recent, y + lv_font_get_line_height(title_font) - lv_font_get_line_height(caption_font));
    y += lv_font_get_line_height(title_font) + D(10);
    auto* rule = Box(s.root, pad, y, s.width - 2 * pad, D(2), true);
    (void)rule;

    // Danh sách gần đây (MRU tối đa 4 cuốn, chỉ đọc bộ nhớ)
    std::vector<std::string> paths;
    BookHomeSnapshotLoadRecentAbsPaths(paths);
    const lv_coord_t button_h = D(48);
    const lv_coord_t stats_h = D(8);
    const lv_coord_t list_h = s.height - y - button_h - stats_h - D(24);
    const lv_coord_t row_h = std::min<lv_coord_t>(D(84), list_h / 4);
    if (paths.empty()) {
        auto* empty = lv_label_create(s.root);
        lv_label_set_text(empty, HomeMinimal_Text(
                                     "Chưa có sách đọc gần đây.\nChạm \"Tất cả sách\" để chọn sách, hoặc dùng biểu "
                                     "tượng Chép sách để gửi sách vào máy.",
                                     "No recent books yet.\nTap \"All books\" to pick one, or use Transfer to send "
                                     "books to the device.",
                                     "还没有最近阅读。\n点「全部书籍」选书，或用「传输」把书发送到设备。"));
        lv_obj_set_style_text_font(empty, UiFont(), 0);
        lv_obj_set_style_text_color(empty, UiColorForeground(), 0);
        lv_obj_set_width(empty, s.width - 2 * pad);
        lv_label_set_long_mode(empty, LV_LABEL_LONG_WRAP);
        lv_obj_set_pos(empty, pad, y + D(24));
    }
    s_cover_gen.fetch_add(1);
    for (size_t i = 0; i < paths.size() && i < 4; ++i) {
        BuildRow(y + D(2) + static_cast<lv_coord_t>(i) * row_h, row_h, i, paths[i]);
    }
    LoadCovers(D(44) - 2 * D(2), D(62) - 2 * D(2));

    // Nút "Tất cả sách" — mở kệ sách gốc (lưới bìa, thư mục, tìm kiếm)
    const lv_coord_t button_y = s.height - stats_h - button_h - D(8);
    auto* all = Box(s.root, pad, button_y, s.width - 2 * pad, button_h, true);
    lv_obj_add_flag(all, LV_OBJ_FLAG_CLICKABLE);
    HapticAttachClick(all);
    lv_obj_add_event_cb(all, OnTabClicked, LV_EVENT_CLICKED,
                        reinterpret_cast<void*>(static_cast<intptr_t>(MinimalTab::Library)));
    auto* all_label = Label(all, HomeMinimal_Text("Tất cả sách  ›", "All books  ›", "全部书籍  ›"),
                            UiFont(UiFontRole::TitleEmphasis), 0, 0, 0, true);
    lv_obj_center(all_label);

    RefreshProgress();
    // Mỗi lần về trang chủ (tối đa 15 giây một lần, và ngay khi thẻ vừa gắn lại / vừa rút khỏi máy tính):
    // tìm .epub ở mọi thư mục trên thẻ và đưa vào thư viện.
    MonoleafScheduleEpubImport(15000, OnImported);
    s.timer = lv_timer_create(OnTimer, kRefreshMs, nullptr);
    ESP_LOGI(kTag, "built recent=%u", static_cast<unsigned>(paths.size()));
}

void HomeMinimal_Stop() {
    s_cover_gen.fetch_add(1);
    if (s.timer != nullptr) {
        lv_timer_delete(s.timer);
    }
    s = MinimalUi{};
}

bool HomeMinimal_OnVkKey(const char* key) {
    if (key == nullptr) {
        return false;
    }
    if (std::strcmp(key, "vk_next") == 0) {
        // Nút "trang sau" trên trang chủ: đọc tiếp cuốn gần nhất.
        s_pending_open.clear();
        lv_async_call(OpenPendingAsync, nullptr);
        return true;
    }
    if (std::strcmp(key, "vk_prev") == 0) {
        // Nút "trang trước": mở kệ sách đầy đủ.
        lv_async_call(RunTab, reinterpret_cast<void*>(static_cast<intptr_t>(MinimalTab::Library)));
        return true;
    }
    return std::strcmp(key, "vk_home") == 0;  // đã ở trang chủ
}

bool HomeMinimal_OnPageKey(const char* key, bool long_press) {
    if (long_press) {
        return true;
    }
    return HomeMinimal_OnVkKey(key);
}
