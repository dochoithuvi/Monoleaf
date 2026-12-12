/**
 * @file home_minimal.cc
 * @brief Monoleaf — trang chủ (phương án C) cho Metalio 4 Plus.
 *
 * Bố cục (thiết kế 360 × 640, co giãn theo chiều rộng màn hình):
 *   - Thanh trạng thái của hệ thống (giờ, pin) do HomeScreen tạo sẵn.
 *   - Ngày hôm nay và nút tròn mở thư viện.
 *   - Thẻ "Đang đọc": bìa, tên sách, thời gian đã đọc, tiến độ, nút "Tiếp tục đọc".
 *   - Thẻ "Thống kê đọc": hôm nay, tuần này, tổng thời gian, số sách đã đọc xong.
 *   - Thanh tab dạng viên thuốc màu đen ở đáy: Trang chủ · Thư viện · Nhập sách · Cài đặt.
 *
 * E-Ink: chỉ đen/trắng, viền mảnh, không cuộn, không hiệu ứng; số liệu cập nhật tại chỗ.
 * Không đọc thẻ nhớ trên luồng LVGL — tiến độ và bìa được nạp trên luồng Storage.
 */
#include "ui/home/home_minimal.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <new>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <esp_log.h>
#include <esp_timer.h>
#include "assets/lang_config.h"
#include "boards/common/storage/sd_access.h"
#include "business/reader/book_cover_sidecar.h"
#include "business/reader/book_home_snapshot.h"
#include "business/reader/book_library.h"
#include "business/reader/book_progress_cache.h"
#include "business/reader/book_session.h"
#include "business/reader/list_thumbnail_cache.h"
#include "business/reader/monoleaf_epub_import.h"
#include "infra/image/raster_image.h"
#include "sysmgmt/tasks/task_executor.h"
#include "ui/application_ui.h"
#include "ui/apps/book/book_screen.h"
#include "ui/common/drawing/font/font_awesome.h"
#include "ui/common/drawing/rendering/epd_content_policy.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/haptic_feedback.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/common/runtime/screen_common_nav.h"
#include "ui/common/widgets/screen_common.h"
#include "ui/home/monoleaf_fonts.h"
#include "ui/home/monoleaf_ui.h"

LV_FONT_DECLARE(font_awesome_30_1);

static constexpr const char* kTag = "HomeMinimal";
static constexpr uint32_t kRefreshMs = 1000;                 // kiểm tra tiến độ trong bộ nhớ đệm
static constexpr int64_t kProgressRetryUs = 5 * 1000000LL;   // thử lại khi thẻ nhớ bận

namespace {

struct HomeUi {
    lv_obj_t* root = nullptr;
    std::string path;                 // sách đang đọc (gần nhất)
    lv_obj_t* cover = nullptr;        // khung bìa
    lv_obj_t* fill = nullptr;         // phần đen của thanh tiến độ
    lv_obj_t* percent = nullptr;      // "70%"
    lv_obj_t* read_time = nullptr;    // "Đã đọc 3 giờ 12 phút"
    lv_obj_t* stat_values[4] = {};    // hôm nay, tuần này, tổng, đã xong
    int shown_x10 = -2;
    uint32_t shown_seconds = UINT32_MAX;
    lv_timer_t* timer = nullptr;
};

}  // namespace

static HomeUi s;
static std::atomic<bool> s_loading{false};
static std::atomic<int64_t> s_retry_at{0};
static std::atomic<uint32_t> s_cover_gen{0};  // đổi mỗi lần dựng lại trang chủ: bỏ kết quả bìa cũ
static unsigned s_fonts_checked_generation = 0;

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

/* ---------- Điều hướng (luôn chạy sau sự kiện chạm) ---------- */

static std::string s_pending_open;

static lv_obj_t* CreatePendingBook() {
    std::string path;
    path.swap(s_pending_open);
    return path.empty() ? BookScreen::CreateLatest() : BookScreen::CreateForPath(path);
}

static void OpenPendingAsync(void*) {
    ScreenNavigateTo(CreatePendingBook);
}

static void OnContinueClicked(lv_event_t*) {
    s_pending_open = s.path;
    if (lv_async_call(OpenPendingAsync, nullptr) != LV_RESULT_OK) {
        s_pending_open.clear();
    }
}

static void OnLibraryClicked(lv_event_t*) {
    MlOpenTab(MlTab::Library);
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
    if (result->gen != s_cover_gen.load() || s.root == nullptr || result->index != 0) {
        return;
    }
    lv_obj_t* frame = s.cover;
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
    if (!s.path.empty()) {
        jobs.push_back({0, s.path});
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

/* ---------- Tiến độ và thống kê ---------- */

static void SetProgress(int progress_x10, uint32_t seconds) {
    if (s.percent == nullptr) {
        return;
    }
    if (progress_x10 != s.shown_x10) {
        s.shown_x10 = progress_x10;
        char text[12];
        if (progress_x10 < 0) {
            std::snprintf(text, sizeof(text), "--");
        } else {
            std::snprintf(text, sizeof(text), "%d%%", std::clamp(progress_x10 / 10, 0, 100));
        }
        lv_label_set_text(s.percent, text);
        MlProgressSet(s.fill, std::max(0, progress_x10));
    }
    if (seconds != s.shown_seconds && s.read_time != nullptr) {
        s.shown_seconds = seconds;
        char duration[32];
        char text[48];
        MlFormatDuration(seconds, duration, sizeof(duration));
        std::snprintf(text, sizeof(text), seconds < 60 ? "Chưa đọc" : "Đã đọc %s", duration);
        lv_label_set_text(s.read_time, text);
    }
}

static void RefreshStats() {
    if (s.stat_values[0] == nullptr) {
        return;
    }
    const BookHomeSnapshotWeekStats week = BookHomeSnapshotLoadWeekStats();
    const BookHomeSnapshotAggregateStats total = BookHomeSnapshotLoadAggregateStats();
    uint32_t today = 0;
    if (week.valid) {
        const std::time_t now = std::time(nullptr);
        std::tm local{};
        localtime_r(&now, &local);
        const uint32_t date = static_cast<uint32_t>((local.tm_year + 1900) * 10000 + (local.tm_mon + 1) * 100 +
                                                    local.tm_mday);
        for (int i = 0; i < 7; ++i) {
            if (week.dates[i] == date) {
                today = week.seconds[i];
            }
        }
    }
    char text[40];
    MlFormatDuration(today, text, sizeof(text));
    lv_label_set_text(s.stat_values[0], week.valid ? text : "--");
    MlFormatDuration(week.total_seconds, text, sizeof(text));
    lv_label_set_text(s.stat_values[1], week.valid ? text : "--");
    MlFormatDuration(total.total_seconds, text, sizeof(text));
    lv_label_set_text(s.stat_values[2], total.valid ? text : "--");
    std::snprintf(text, sizeof(text), "%d cuốn", total.finished_count);
    lv_label_set_text(s.stat_values[3], total.valid ? text : "--");
}

/** @brief Cập nhật tiến độ từ bộ nhớ đệm; sách chưa có thì nạp trên luồng Storage. */
static void RefreshProgress() {
    if (s.path.empty()) {
        return;
    }
    BookSession::ProgressPeek peek;
    if (BookProgressCacheTryGet(s.path.c_str(), peek)) {
        SetProgress(peek.progress_x10, peek.reading_seconds);
        return;
    }
    if (esp_timer_get_time() < s_retry_at.load() || s_loading.exchange(true)) {
        return;
    }
    const std::string path = s.path;
    const bool scheduled = TaskExecutor::Schedule(
        [path]() {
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
            BookProgressCacheUpsert(path.c_str(), BookSession::PeekProgress(path.c_str()));
        },
        TaskDomain::Storage);
    if (!scheduled) {
        s_retry_at.store(esp_timer_get_time() + kProgressRetryUs);
        s_loading.store(false);
        ESP_LOGE(kTag, "progress task scheduling failed");
    }
}

static void OnTimer(lv_timer_t*) {
    if (s.root == nullptr || lv_obj_get_screen(s.root) != lv_screen_active()) {
        return;
    }
    RefreshProgress();
    RefreshStats();
}

/* ---------- Dựng giao diện ---------- */

static lv_obj_t* CenteredCaps(lv_obj_t* parent, const char* text) {
    auto* label = MlLabel(parent, text, MlText::Caps, LV_PCT(100));
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_letter_space(label, MlD(1), 0);
    return label;
}

static lv_obj_t* SpreadRow(lv_obj_t* parent) {
    auto* row = MlRow(parent, 8);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return row;
}

static void BuildHeader(lv_obj_t* root) {
    auto* row = SpreadRow(root);
    lv_obj_set_height(row, MlD(50));
    const char* today = MlTodayText();
    MlLabel(row, today[0] != '\0' ? today : "Monoleaf", MlText::BodyBold);
    auto* button = MlBox(row, false);
    lv_obj_set_size(button, MlD(44), MlD(44));
    lv_obj_set_style_radius(button, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_color(button, UiColorForeground(), 0);
    lv_obj_set_style_border_width(button, std::max<lv_coord_t>(2, MlD(1)), 0);
    lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
    HapticAttachClick(button);
    lv_obj_add_event_cb(button, OnLibraryClicked, LV_EVENT_CLICKED, nullptr);
    auto* icon = lv_label_create(button);
    lv_obj_set_style_text_font(icon, &font_awesome_30_1, 0);
    lv_obj_set_style_text_color(icon, UiColorForeground(), 0);
    lv_label_set_text(icon, FONT_AWESOME_MAGNIFYING_GLASS);
    lv_obj_center(icon);
}

static void BuildReadingCard(lv_obj_t* root, lv_coord_t inner_w) {
    auto* card = MlCard(root, 16);
    lv_obj_set_style_pad_row(card, MlD(12), 0);
    CenteredCaps(card, "ĐANG ĐỌC");
    if (s.path.empty()) {
        auto* empty = MlLabel(card, "Chưa có sách nào đang đọc. Chép sách vào thẻ nhớ hoặc qua Wi-Fi, rồi chọn trong thư viện.",
                              MlText::Body, inner_w, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
        auto* button = MlPillButton(card, "Mở thư viện", true, 48, OnLibraryClicked);
        lv_obj_set_width(button, LV_PCT(100));
        return;
    }
    auto* top = MlRow(card, 16);
    lv_obj_set_width(top, LV_PCT(100));
    const lv_coord_t cover_w = MlD(76), cover_h = MlD(108);
    s.cover = MlBox(top, false);
    lv_obj_set_size(s.cover, cover_w, cover_h);
    lv_obj_set_style_border_color(s.cover, UiColorForeground(), 0);
    lv_obj_set_style_border_width(s.cover, std::max<lv_coord_t>(2, MlD(1)), 0);
    lv_obj_set_style_radius(s.cover, MlD(4), 0);
    lv_obj_set_style_clip_corner(s.cover, true, 0);
    const std::string title = TitleFromPath(s.path.c_str());
    auto* initials = MlLabel(s.cover, title.c_str(), MlText::MetaBold, cover_w - MlD(12), LV_LABEL_LONG_WRAP);
    lv_obj_set_pos(initials, MlD(6), MlD(6));
    lv_obj_set_height(initials, cover_h - MlD(12));

    auto* text = MlColumn(top, 6);
    const lv_coord_t text_w = inner_w - cover_w - MlD(16);
    auto* title_label = MlLabel(text, title.c_str(), MlText::Hero, text_w, LV_LABEL_LONG_DOT);
    lv_obj_set_height(title_label, 2 * lv_font_get_line_height(MlFont(MlText::Hero)));
    lv_obj_set_style_max_height(title_label, 2 * lv_font_get_line_height(MlFont(MlText::Hero)), 0);
    lv_label_set_long_mode(title_label, LV_LABEL_LONG_DOT);
    s.read_time = MlLabel(text, "", MlText::Meta, text_w);

    auto* line = SpreadRow(card);
    MlLabel(line, "Tiến độ", MlText::MetaBold);
    s.percent = MlLabel(line, "--", MlText::Meta);
    s.fill = MlProgress(card, inner_w, 8, 0);
    auto* button = MlPillButton(card, "Tiếp tục đọc  →", true, 48, OnContinueClicked);
    lv_obj_set_width(button, LV_PCT(100));
}

static void BuildStatsCard(lv_obj_t* root, lv_coord_t inner_w) {
    auto* card = MlCard(root, 16);
    lv_obj_set_style_pad_row(card, MlD(14), 0);
    CenteredCaps(card, "THỐNG KÊ ĐỌC");
    auto* grid = MlRow(card, 0);
    lv_obj_set_width(grid, LV_PCT(100));
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(grid, MlD(14), 0);
    static const char* const kIcons[] = {FONT_AWESOME_CLOCK, FONT_AWESOME_CALENDAR, FONT_AWESOME_STAR,
                                         FONT_AWESOME_CIRCLE_CHECK};
    static const char* const kNames[] = {"Hôm nay", "Tuần này", "Tổng thời gian", "Đã đọc xong"};
    for (int i = 0; i < 4; ++i) {
        auto* cell = MlRow(grid, 10);
        lv_obj_set_width(cell, inner_w / 2);
        auto* icon = lv_label_create(cell);
        lv_obj_set_style_text_font(icon, &font_awesome_30_1, 0);
        lv_obj_set_style_text_color(icon, UiColorForeground(), 0);
        lv_label_set_text(icon, kIcons[i]);
        auto* col = MlColumn(cell, 0);
        const lv_coord_t text_w = inner_w / 2 - MlD(10) - MlD(30);
        MlLabel(col, kNames[i], MlText::Meta, text_w);
        s.stat_values[i] = MlLabel(col, "--", MlText::BodyBold, text_w);
    }
}

static void InstallFontsOnce() {
    const unsigned generation = SdAccessMountGeneration();
    if (generation == s_fonts_checked_generation) {
        return;
    }
    s_fonts_checked_generation = generation;
    if (!TaskExecutor::Schedule([] { MlInstallBundledFonts(); }, TaskDomain::Storage)) {
        s_fonts_checked_generation = 0;
    }
}

void HomeMinimal_Build(lv_obj_t* screen, lv_coord_t status_height) {
    HomeMinimal_Stop();
    const lv_coord_t width = LV_HOR_RES;
    const lv_coord_t height = LV_VER_RES - status_height;
    s.root = MlBox(screen, false);
    lv_obj_set_pos(s.root, 0, status_height);
    lv_obj_set_size(s.root, width, height);
    lv_obj_set_flex_flow(s.root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(s.root, MlD(16), 0);
    lv_obj_set_style_pad_top(s.root, MlD(2), 0);
    lv_obj_set_style_pad_row(s.root, MlD(12), 0);
    lv_obj_add_event_cb(
        s.root,
        [](lv_event_t* e) {
            if (lv_event_get_target(e) == s.root) {
                HomeMinimal_Stop();
            }
        },
        LV_EVENT_DELETE, nullptr);

    std::vector<std::string> paths;
    BookHomeSnapshotLoadRecentAbsPaths(paths);
    s.path = paths.empty() ? std::string() : paths.front();

    const lv_coord_t inner_w = width - 2 * MlD(16) - 2 * MlD(16) - 2 * std::max<lv_coord_t>(2, MlD(1));
    BuildHeader(s.root);
    BuildReadingCard(s.root, inner_w);
    BuildStatsCard(s.root, inner_w);
    MlPillNav(s.root, MlTab::Home);

    s_cover_gen.fetch_add(1);
    LoadCovers(MlD(76) - 2 * MlD(2), MlD(108) - 2 * MlD(2));
    RefreshProgress();
    RefreshStats();
    InstallFontsOnce();
    // Mỗi lần về trang chủ (tối đa 15 giây một lần, và ngay khi thẻ vừa gắn lại / vừa rút khỏi máy tính):
    // tìm .epub và phông chữ ở mọi thư mục trên thẻ và đưa vào đúng chỗ.
    MonoleafScheduleEpubImport(15000, OnImported);
    s.timer = lv_timer_create(OnTimer, kRefreshMs, nullptr);
    ESP_LOGI(kTag, "built recent=%u", static_cast<unsigned>(paths.size()));
}

void HomeMinimal_Stop() {
    s_cover_gen.fetch_add(1);
    if (s.timer != nullptr) {
        lv_timer_delete(s.timer);
    }
    s = HomeUi{};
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
        MlOpenTab(MlTab::Library);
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
