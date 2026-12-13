#include <algorithm>
#include <cstdio>
#include <string>
#include <cstring>
#include <ctime>
#include <esp_log.h>
#include <lvgl.h>
#include "ui/common/drawing/font/ui_fonts.h"
#include "assets/lang_config.h"
#include "ui/apps/standby/standby_classic_priv.h"
#include "ui/apps/standby/standby_classic_todos.h"
#include "ui/apps/standby/standby_classic_ui.h"
#include "ui/common/widgets/weather_view.h"
#include "ui/common/runtime/haptic_feedback.h"
#include "ui/common/drawing/rendering/home_icon_source.h"
#include "ui/common/drawing/ui_layout.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/home/home_minimal.h"
#include "ui/home/monoleaf_ui.h"
#include "business/reader/book_home_snapshot.h"
#include "business/reader/book_library.h"
#include "business/reader/book_progress_cache.h"
#include "business/reader/book_session.h"

bool StandbyClassic_alive = false;
bool StandbyClassic_as_overlay = false;
std::vector<TodoItem> StandbyClassic_todos;

StandbyClassicUiState& StandbyClassic_State() {
    static StandbyClassicUiState s;
    return s;
}

const lv_font_t* StandbyClassic_WeatherFont() {
    return UiFont(UiFontRole::Large);
}

const lv_font_t* StandbyClassic_TodoFont() {
    return UiFont();
}

void StandbyClassic_RefreshDateOnce() {
    if (StandbyClassic_State().date_lbl == nullptr) {
        return;
    }
    time_t now = time(nullptr);
    struct tm tm_info = {};
    if (localtime_r(&now, &tm_info) == nullptr || tm_info.tm_year < (2020 - 1900)) {
        lv_label_set_text(StandbyClassic_State().date_lbl, LangString_STANDBY_DATE_PLACEHOLDER);
        return;
    }
    char date_str[48];
    std::snprintf(date_str, sizeof(date_str), LangString_STANDBY_DATE_FMT, tm_info.tm_mon + 1, tm_info.tm_mday);
    lv_label_set_text(StandbyClassic_State().date_lbl, date_str);
}

void StandbyClassic_ApplyWeatherUi() {
    if (!StandbyClassic_alive || StandbyClassic_State().weather_row == nullptr) {
        return;
    }
    const WeatherSnap snap = WeatherCacheSnapshot();
    if (!snap.valid) {
        lv_obj_add_flag(StandbyClassic_State().weather_row, LV_OBJ_FLAG_HIDDEN);
        if (StandbyClassic_State().meta_split != nullptr) {
            lv_obj_add_flag(StandbyClassic_State().meta_split, LV_OBJ_FLAG_HIDDEN);
        }
        if (StandbyClassic_State().lunar_lbl != nullptr) {
            lv_label_set_text(StandbyClassic_State().lunar_lbl, "");
        }
        return;
    }

    if (StandbyClassic_State().lunar_lbl != nullptr) {
        char sub[24];
        WeatherView_FormatLunarOrWeekday(sub, sizeof(sub), snap.lunar);
        lv_label_set_text(StandbyClassic_State().lunar_lbl, sub);
    }
    if (StandbyClassic_State().weather_text != nullptr) {
        lv_label_set_text(StandbyClassic_State().weather_text, WeatherView_LocalizedPhenomText(snap));
    }
    if (StandbyClassic_State().weather_temp != nullptr) {
        if (snap.has_temp) {
            char buf[16];
            std::snprintf(buf, sizeof(buf), "%d℃", snap.temp);
            lv_label_set_text(StandbyClassic_State().weather_temp, buf);
        } else {
            lv_label_set_text(StandbyClassic_State().weather_temp, "");
        }
    }
    if (StandbyClassic_State().weather_icon != nullptr) {
        if (snap.icon_code[0] != '\0') {
            char path[48];
            std::snprintf(path, sizeof(path), "A:ic_s_weather_%s.spng", snap.icon_code);
            if (HomeIconSetFullSource(StandbyClassic_State().weather_icon, path)) {
                lv_obj_remove_flag(StandbyClassic_State().weather_icon, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(StandbyClassic_State().weather_icon, LV_OBJ_FLAG_HIDDEN);
            }
        } else {
            lv_obj_add_flag(StandbyClassic_State().weather_icon, LV_OBJ_FLAG_HIDDEN);
        }
    }
    lv_obj_remove_flag(StandbyClassic_State().weather_row, LV_OBJ_FLAG_HIDDEN);
    if (StandbyClassic_State().meta_split != nullptr) {
        lv_obj_remove_flag(StandbyClassic_State().meta_split, LV_OBJ_FLAG_HIDDEN);
    }
}


#if METALIO_MINIMAL_UI
/**
 * @brief Màn hình chờ tối giản: ngày lớn, một câu ngắn, thẻ "Đang đọc" ở đáy.
 * Không hiện đồng hồ vì màn E-Ink đóng băng khi chờ — giờ sẽ sai ngay sau đó.
 */
static void StandbyMinimal_BuildUi(lv_obj_t* root) {
    // Monoleaf phương án C: ngày thật to, thời gian đã đọc hôm nay, thẻ "Đang đọc" bo góc.
    lv_obj_set_style_bg_color(root, UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(root, 0, 0);
    lv_obj_set_style_border_width(root, 0, 0);
    lv_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    StandbyClassic_todos.clear();
    StandbyClassic_State().date_lbl = nullptr;  // không để luồng ngày gốc ghi đè

    auto* col = MlColumn(root, 0);
    lv_obj_set_size(col, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_style_pad_hor(col, MlD(24), 0);
    lv_obj_set_style_pad_top(col, MlD(30), 0);
    lv_obj_set_style_pad_bottom(col, MlD(22), 0);

    auto* brand = MlLabel(col, "MONOLEAF", MlText::MetaBold);
    lv_obj_set_style_text_letter_space(brand, MlD(5), 0);

    time_t now = time(nullptr);
    struct tm tm_info = {};
    const bool valid = localtime_r(&now, &tm_info) != nullptr && tm_info.tm_year >= (2020 - 1900);
    static const char* kWd[] = {"Chủ Nhật", "Thứ Hai", "Thứ Ba", "Thứ Tư", "Thứ Năm", "Thứ Sáu", "Thứ Bảy"};
    auto* weekday = MlLabel(col, valid ? kWd[tm_info.tm_wday % 7] : "", MlText::HeroLight);
    lv_obj_set_style_margin_top(weekday, MlD(24), 0);
    char day[8] = "--";
    char month[32] = "";
    if (valid) {
        std::snprintf(day, sizeof(day), "%d", tm_info.tm_mday);
        std::strftime(month,sizeof(month),"%B %Y",&tm_info);
    }
    MlLabel(col, day, MlText::Huge);
    MlLabel(col, month, MlText::Hero);
    auto* rule = MlBox(col, true);
    lv_obj_set_size(rule, MlD(56), MlD(3));
    lv_obj_set_style_margin_top(rule, MlD(20), 0);

    // Thời gian đọc hôm nay (chỉ đọc bộ nhớ, không chạm thẻ nhớ khi đang vào chờ)
    uint32_t today = 0;
    const BookHomeSnapshotWeekStats week = BookHomeSnapshotLoadWeekStats();
    if (week.valid && valid) {
        const uint32_t date = static_cast<uint32_t>((tm_info.tm_year + 1900) * 10000 + (tm_info.tm_mon + 1) * 100 +
                                                    tm_info.tm_mday);
        for (int i = 0; i < 7; ++i) {
            if (week.dates[i] == date) {
                today = week.seconds[i];
            }
        }
    }
    char duration[32];
    char line[64];
    MlFormatDuration(today, duration, sizeof(duration));
    std::snprintf(line, sizeof(line), today >= 60 ? "You read for %s today." : "No reading yet today.",
                  duration);
    auto* note = MlLabel(col, line, MlText::Body, LV_HOR_RES - 2 * MlD(24), LV_LABEL_LONG_WRAP);
    lv_obj_set_style_margin_top(note, MlD(18), 0);

    auto* spacer = MlBox(col, false);
    lv_obj_set_width(spacer, LV_PCT(100));
    lv_obj_set_flex_grow(spacer, 1);

    const std::string path = BookHomeSnapshotLoadLatestAbsPath();
    if (!path.empty()) {
        auto* cover=MlBox(col,false);
        lv_obj_set_size(cover,LV_PCT(100),MlD(165));
        if(!HomeMinimal_AttachCachedCover(cover,path,MlD(116),MlD(157)))lv_obj_add_flag(cover,LV_OBJ_FLAG_HIDDEN);
        auto* card = MlCard(col, 16);
        lv_obj_set_style_pad_row(card, MlD(6), 0);
        MlLabel(card, "ĐANG ĐỌC", MlText::Caps);
        const lv_coord_t inner = LV_HOR_RES - 2 * MlD(24) - 2 * MlD(16) - 2 * std::max<lv_coord_t>(2, MlD(1));
        const std::string title = TitleFromPath(path.c_str());
        MlLabel(card, title.c_str(), MlText::Title, inner);
        BookSession::ProgressPeek peek;
        const bool has = BookProgressCacheTryGet(path.c_str(), peek) && peek.progress_x10 >= 0;
        auto* row = MlRow(card, 10);
        lv_obj_set_width(row, LV_PCT(100));
        MlProgress(row, inner - MlD(64), 8, has ? peek.progress_x10 : 0);
        char pct[8] = "--";
        if (has) {
            std::snprintf(pct, sizeof(pct), "%d%%", std::clamp(peek.progress_x10 / 10, 0, 100));
        }
        MlLabel(row, pct, MlText::MetaBold);
    }
    auto* hint = MlLabel(col, "Nhấn nút nguồn để mở máy", MlText::MetaBold, LV_HOR_RES - 2 * MlD(24));
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_margin_top(hint, MlD(14), 0);
}
#endif

void StandbyClassic_BuildUi(lv_obj_t* root) {
#if METALIO_MINIMAL_UI
    StandbyMinimal_BuildUi(root);
    return;
#endif
    lv_obj_set_style_bg_color(root, UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(root, 0, 0);
    lv_obj_set_style_border_width(root, 0, 0);
    lv_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);

    StandbyClassic_todos.clear();

    const lv_coord_t content_w = LV_HOR_RES - 2 * kSidePad;
    const lv_coord_t content_h = LV_VER_RES - kTopPad;

    lv_obj_t* center = lv_obj_create(root);
    lv_obj_remove_style_all(center);
    lv_obj_set_size(center, content_w, content_h);
    lv_obj_align(center, LV_ALIGN_TOP_MID, 0, kTopPad);
    lv_obj_set_style_bg_opa(center, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(center, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(center, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(center, 0, 0);
    lv_obj_clear_flag(center, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(center, LV_OBJ_FLAG_CLICKABLE);
    // 猫图宽=可绘区，略宽于 center 侧边距；允许溢出绘制
    lv_obj_add_flag(center, LV_OBJ_FLAG_OVERFLOW_VISIBLE);

    lv_obj_t* spacer = lv_obj_create(center);
    lv_obj_remove_style_all(spacer);
    lv_obj_set_width(spacer, lv_pct(100));
    lv_obj_set_flex_grow(spacer, 1);
    lv_obj_set_style_bg_opa(spacer, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(spacer, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(spacer, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* meta_row = lv_obj_create(center);
    lv_obj_remove_style_all(meta_row);
    lv_obj_set_width(meta_row, lv_pct(100));
    lv_obj_set_height(meta_row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(meta_row, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(meta_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(meta_row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(meta_row, kMetaGap, 0);
    lv_obj_set_style_margin_bottom(meta_row, kSectionGap, 0);
    lv_obj_clear_flag(meta_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(meta_row, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t* date_row = lv_obj_create(meta_row);
    lv_obj_remove_style_all(date_row);
    lv_obj_set_size(date_row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(date_row, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(date_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(date_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(date_row, kCalendarGap, 0);
    lv_obj_clear_flag(date_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(date_row, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t* cal_icon = lv_image_create(date_row);
    lv_image_set_src(cal_icon, HomeIconSource("A:ic_s_standby_calendar.spng"));
    lv_obj_set_size(cal_icon, kCalendarIconW, kCalendarIconH);
    lv_image_set_inner_align(cal_icon, LV_IMAGE_ALIGN_CONTAIN);
    lv_obj_clear_flag(cal_icon, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t* date_col = lv_obj_create(date_row);
    lv_obj_remove_style_all(date_col);
    lv_obj_set_size(date_col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(date_col, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(date_col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(date_col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(date_col, 4, 0);
    lv_obj_clear_flag(date_col, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(date_col, LV_OBJ_FLAG_CLICKABLE);

    const lv_font_t* wfont = StandbyClassic_WeatherFont();
    StandbyClassic_State().date_lbl = lv_label_create(date_col);
    lv_label_set_text(StandbyClassic_State().date_lbl, LangString_STANDBY_DATE_PLACEHOLDER);
    lv_obj_set_style_text_font(StandbyClassic_State().date_lbl, wfont, 0);
    lv_obj_set_style_text_color(StandbyClassic_State().date_lbl, UiColorForeground(), 0);
    lv_obj_set_style_text_align(StandbyClassic_State().date_lbl, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_clear_flag(StandbyClassic_State().date_lbl, LV_OBJ_FLAG_CLICKABLE);

    StandbyClassic_State().lunar_lbl = lv_label_create(date_col);
    lv_label_set_text(StandbyClassic_State().lunar_lbl, "");
    lv_obj_set_style_text_font(StandbyClassic_State().lunar_lbl, wfont, 0);
    lv_obj_set_style_text_color(StandbyClassic_State().lunar_lbl, UiColorForeground(), 0);
    lv_obj_set_style_text_align(StandbyClassic_State().lunar_lbl, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_clear_flag(StandbyClassic_State().lunar_lbl, LV_OBJ_FLAG_CLICKABLE);

    StandbyClassic_State().meta_split = lv_obj_create(meta_row);
    lv_obj_remove_style_all(StandbyClassic_State().meta_split);
    lv_obj_set_size(StandbyClassic_State().meta_split, kMetaSplitW, kWeatherIcon);
    lv_obj_set_style_bg_color(StandbyClassic_State().meta_split, UiColorForeground(), 0);
    lv_obj_set_style_bg_opa(StandbyClassic_State().meta_split, LV_OPA_COVER, 0);
    lv_obj_clear_flag(StandbyClassic_State().meta_split, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(StandbyClassic_State().meta_split, LV_OBJ_FLAG_HIDDEN);

    StandbyClassic_State().weather_row = lv_obj_create(meta_row);
    lv_obj_remove_style_all(StandbyClassic_State().weather_row);
    lv_obj_set_size(StandbyClassic_State().weather_row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(StandbyClassic_State().weather_row, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(StandbyClassic_State().weather_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(StandbyClassic_State().weather_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(StandbyClassic_State().weather_row, kWeatherGap, 0);
    lv_obj_clear_flag(StandbyClassic_State().weather_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(StandbyClassic_State().weather_row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(StandbyClassic_State().weather_row, LV_OBJ_FLAG_HIDDEN);

    StandbyClassic_State().weather_icon = lv_image_create(StandbyClassic_State().weather_row);
    lv_obj_set_size(StandbyClassic_State().weather_icon, kWeatherIcon, kWeatherIcon);
    lv_image_set_inner_align(StandbyClassic_State().weather_icon, LV_IMAGE_ALIGN_CONTAIN);
    lv_obj_clear_flag(StandbyClassic_State().weather_icon, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t* meta = lv_obj_create(StandbyClassic_State().weather_row);
    lv_obj_remove_style_all(meta);
    lv_obj_set_size(meta, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(meta, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(meta, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(meta, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(meta, 4, 0);
    lv_obj_clear_flag(meta, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(meta, LV_OBJ_FLAG_CLICKABLE);

    StandbyClassic_State().weather_text = lv_label_create(meta);
    lv_label_set_text(StandbyClassic_State().weather_text, "");
    lv_obj_set_style_text_font(StandbyClassic_State().weather_text, wfont, 0);
    lv_obj_set_style_text_color(StandbyClassic_State().weather_text, UiColorForeground(), 0);
    lv_obj_clear_flag(StandbyClassic_State().weather_text, LV_OBJ_FLAG_CLICKABLE);

    StandbyClassic_State().weather_temp = lv_label_create(meta);
    lv_label_set_text(StandbyClassic_State().weather_temp, "");
    lv_obj_set_style_text_font(StandbyClassic_State().weather_temp, wfont, 0);
    lv_obj_set_style_text_color(StandbyClassic_State().weather_temp, UiColorForeground(), 0);
    lv_obj_clear_flag(StandbyClassic_State().weather_temp, LV_OBJ_FLAG_CLICKABLE);

    StandbyClassic_State().todo_host = lv_obj_create(center);
    lv_obj_remove_style_all(StandbyClassic_State().todo_host);
    lv_obj_set_width(StandbyClassic_State().todo_host, lv_pct(100));
    lv_obj_set_height(StandbyClassic_State().todo_host, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(StandbyClassic_State().todo_host, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(StandbyClassic_State().todo_host, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(StandbyClassic_State().todo_host, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(StandbyClassic_State().todo_host, kTodoGap, 0);
    lv_obj_set_style_margin_bottom(StandbyClassic_State().todo_host, kSectionGap, 0);
    lv_obj_clear_flag(StandbyClassic_State().todo_host, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(StandbyClassic_State().todo_host, LV_OBJ_FLAG_CLICKABLE);

    StandbyClassic_State().home_btn = lv_obj_create(center);
    lv_obj_remove_style_all(StandbyClassic_State().home_btn);
    lv_obj_set_size(StandbyClassic_State().home_btn, content_w, kHomeBtnH);
    lv_obj_set_style_bg_color(StandbyClassic_State().home_btn, UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(StandbyClassic_State().home_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(StandbyClassic_State().home_btn, UiColorForeground(), 0);
    lv_obj_set_style_border_width(StandbyClassic_State().home_btn, kBorderW, 0);
    lv_obj_set_style_radius(StandbyClassic_State().home_btn, 8, 0);
    lv_obj_set_style_margin_bottom(StandbyClassic_State().home_btn, kHeroSectionGap, 0);
    lv_obj_clear_flag(StandbyClassic_State().home_btn, LV_OBJ_FLAG_SCROLLABLE);
    if (!StandbyClassic_as_overlay) {
        lv_obj_add_flag(StandbyClassic_State().home_btn, LV_OBJ_FLAG_CLICKABLE);
        HapticAttachClick(StandbyClassic_State().home_btn);
        lv_obj_add_event_cb(StandbyClassic_State().home_btn, StandbyClassic_OnHomeBtnClicked, LV_EVENT_CLICKED,
                            nullptr);
    } else {
        lv_obj_add_flag(StandbyClassic_State().home_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(StandbyClassic_State().home_btn, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_margin_bottom(StandbyClassic_State().home_btn, 0, 0);
    }

    lv_obj_t* menu_icon = lv_image_create(StandbyClassic_State().home_btn);
    lv_image_set_src(menu_icon, "A:ic_s_standby_menu.spng");
    lv_obj_set_size(menu_icon, kMenuIcon, kMenuIcon);
    lv_obj_center(menu_icon);
    lv_obj_clear_flag(menu_icon, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t* hero = lv_obj_create(center);
    lv_obj_remove_style_all(hero);
    lv_obj_set_width(hero, content_w);
    lv_obj_set_height(hero, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(hero, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(hero, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(hero, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(hero, kHeroInnerGap, 0);
    lv_obj_clear_flag(hero, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(hero, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(hero, LV_OBJ_FLAG_OVERFLOW_VISIBLE);

    lv_obj_t* bubble = lv_image_create(hero);
    lv_image_set_src(bubble, "A:ic_s_standby_bubble.spng");
    lv_obj_set_size(bubble, kBubbleW, kBubbleH);
    lv_obj_clear_flag(bubble, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t* cat = lv_image_create(hero);
    lv_image_set_src(cat, "A:ic_s_standby_cat.spng");
    const auto cat_size = UiLayoutFitImage({content_w, content_h / 3}, {424, 202});
    lv_obj_set_size(cat, cat_size.width, cat_size.height);
    lv_image_set_inner_align(cat, LV_IMAGE_ALIGN_CONTAIN);
    lv_obj_clear_flag(cat, LV_OBJ_FLAG_CLICKABLE);
}

void StandbyClassic_StartOverlayRuntime() {
    WeatherView_AddListener(StandbyClassic_ApplyWeatherUi);
    StandbyClassic_RefreshDateOnce();
    StandbyClassic_ApplyWeatherUi();
    StandbyClassic_ApplyTodosFromCache();
    WeatherView_RequestEnsure();
}

void StandbyClassic_Build(lv_obj_t* root, bool as_overlay) {
    if (root == nullptr) {
        return;
    }
    StandbyClassic_as_overlay = as_overlay;
    StandbyClassic_alive = true;
    StandbyClassic_State() = StandbyClassicUiState{};
    StandbyClassic_BuildUi(root);
}

void StandbyClassic_StartRuntime() {
    if (!StandbyClassic_alive) {
        return;
    }
    StandbyClassic_StartOverlayRuntime();
}

void StandbyClassic_StopRuntime() {
    WeatherView_RemoveListener(StandbyClassic_ApplyWeatherUi);
}

void StandbyClassic_Teardown() {
    StandbyClassic_StopRuntime();
    StandbyClassic_alive = false;
    StandbyClassic_as_overlay = false;
    StandbyClassic_todos.clear();
    StandbyClassic_State() = StandbyClassicUiState{};
}
