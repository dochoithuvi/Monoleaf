/**
 * @file monoleaf_ui.cc
 * @brief Monoleaf option C building blocks.
 */
#include "ui/home/monoleaf_ui.h"

#include <algorithm>
#include <cmath>
#include <new>
#include "infra/image/raster_image.h"
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <esp_log.h>
#include "ui/application_ui.h"
#include "ui/common/drawing/font/font_awesome.h"
#include "ui/common/drawing/rendering/home_icon_source.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/haptic_feedback.h"
#include "ui/common/runtime/screen_common_nav.h"
#include "ui/home/monoleaf_library.h"

LV_FONT_DECLARE(font_awesome_30_1);

static constexpr const char* kTag = "MlUi";

lv_coord_t MlD(int value) {
    return static_cast<lv_coord_t>((value * LV_HOR_RES + 180) / 360);
}

// Shared native-pixel L8 artwork; no full-screen bitmap and no image assets in flash.
void MlAtelierArt(lv_obj_t* parent, bool header, int y) {
    if (LV_HOR_RES != 684 || LV_VER_RES != 1216 ||
        !lv_color_eq(UiColorBackground(), lv_color_white())) return;
    static RasterImage art[2];
    auto& a = art[header ? 1 : 0];
    if (a.empty()) {
        const int w = 684, h = header ? 220 : 144;
        try { a.pixels.resize(w*h); } catch (const std::bad_alloc&) { return; }
        a.width=w; a.height=h;
        for(int x=0;x<w;++x) {
            const float u=x/683.0f;
            const float r1=h*(0.70f-0.37f*u+0.11f*std::sin(13*u));
            const float r2=h*(0.96f-0.47f*u+0.10f*std::sin(10*u+1.5f));
            for(int yy=0;yy<h;++yy) {
                float v=255;
                if(header) {
                    const float dx=x-513,dy=yy-102;
                    if(dx*dx+dy*dy<88*88) v=170+85*std::clamp((yy-14)/176.0f,0.0f,1.0f);
                }
                if(yy>=r1) v=std::min(v,204+51*std::clamp((yy-r1)/(h*0.55f),0.0f,1.0f));
                if(yy>=r2) v=std::min(v,187+68*std::clamp((yy-r2)/(h*0.45f),0.0f,1.0f));
                a.pixels[yy*w+x]=static_cast<uint8_t>(std::clamp(int(v+8)/17,0,15)*17);
            }
        }
        a.BindDsc();
    }
    auto* image=lv_image_create(parent);
    lv_image_set_src(image,&a.dsc);
    lv_obj_add_flag(image,LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_clear_flag(image,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(image,0,y);
    lv_obj_move_background(image);
}
static lv_coord_t Hairline() {
    return std::max<lv_coord_t>(2, MlD(1));
}

lv_obj_t* MlBox(lv_obj_t* parent, bool black) {
    auto* obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_style_bg_color(obj, black ? UiColorForeground() : UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    return obj;
}

static lv_obj_t* Flex(lv_obj_t* parent, lv_flex_flow_t flow, int gap_du) {
    auto* obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_size(obj, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(obj, flow);
    lv_obj_set_style_pad_row(obj, MlD(gap_du), 0);
    lv_obj_set_style_pad_column(obj, MlD(gap_du), 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    return obj;
}

lv_obj_t* MlColumn(lv_obj_t* parent, int gap_du) {
    return Flex(parent, LV_FLEX_FLOW_COLUMN, gap_du);
}

lv_obj_t* MlRow(lv_obj_t* parent, int gap_du) {
    auto* row = Flex(parent, LV_FLEX_FLOW_ROW, gap_du);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return row;
}

lv_obj_t* MlCard(lv_obj_t* parent, int pad_du) {
    auto* card = MlColumn(parent, 0);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_style_bg_color(card, UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, UiColorForeground(), 0);
    lv_obj_set_style_border_width(card, Hairline(), 0);
    lv_obj_set_style_radius(card, MlD(8), 0);
    lv_obj_set_style_pad_all(card, MlD(pad_du), 0);
    return card;
}

lv_obj_t* MlLabel(lv_obj_t* parent, const char* text, MlText style, lv_coord_t width, lv_label_long_mode_t mode,
                  bool inverse) {
    auto* label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, MlFont(style), 0);
    lv_obj_set_style_text_color(label, inverse ? UiColorBackground() : UiColorForeground(), 0);
    if (width > 0) {
        lv_obj_set_width(label, width);
        lv_label_set_long_mode(label, mode);
    }
    lv_label_set_text(label, text != nullptr ? text : "");
    lv_obj_clear_flag(label, LV_OBJ_FLAG_CLICKABLE);
    return label;
}

lv_obj_t* MlPillButton(lv_obj_t* parent, const char* text, bool filled, int height_du, lv_event_cb_t cb,
                       void* user_data) {
    auto* button = MlBox(parent, filled);
    lv_obj_set_height(button, MlD(height_du));
    lv_obj_set_style_radius(button, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(button, MlD(16), 0);
    if (!filled) {
        lv_obj_set_style_border_color(button, UiColorForeground(), 0);
        lv_obj_set_style_border_width(button, Hairline(), 0);
    }
    auto* label = MlLabel(button, text, height_du >= 44 ? MlText::Title : MlText::MetaBold, 0,
                          LV_LABEL_LONG_DOT, filled);
    lv_obj_center(label);
    lv_obj_set_width(button, LV_SIZE_CONTENT);
    if (cb != nullptr) {
        lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
        HapticAttachClick(button);
        lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, user_data);
    }
    return button;
}

lv_obj_t* MlProgress(lv_obj_t* parent, lv_coord_t width, int height_du, int permille) {
    const lv_coord_t h = std::max<lv_coord_t>(6, MlD(height_du));
    auto* track = MlBox(parent, false);
    lv_obj_set_size(track, width, h);
    lv_obj_set_style_radius(track, h / 2, 0);
    lv_obj_set_style_bg_color(track, lv_color_hex(0xbcbcbc), 0);
    lv_obj_set_style_border_width(track, 0, 0);
    lv_obj_set_style_clip_corner(track, true, 0);
    auto* fill = MlBox(track, true);
    lv_obj_set_height(fill, h);
    lv_obj_set_style_radius(fill, h / 2, 0);
    MlProgressSet(fill, permille);
    return fill;
}

void MlProgressSet(lv_obj_t* fill, int permille) {
    if (fill == nullptr) {
        return;
    }
    lv_obj_t* track = lv_obj_get_parent(fill);
    lv_obj_update_layout(track);
    const lv_coord_t w = lv_obj_get_width(track);
    lv_obj_set_width(fill, static_cast<lv_coord_t>(static_cast<int64_t>(w) * std::clamp(permille, 0, 1000) / 1000));
}

/* ---------- Tab bar ---------- */

static lv_obj_t* CreateLibrary() {
    return MonoleafLibrary_Create();
}

static void RunTab(void* user_data) {
    switch (static_cast<MlTab>(reinterpret_cast<intptr_t>(user_data))) {
        case MlTab::Home:
            ScreenGoHome();
            break;
        case MlTab::Library:
            ScreenNavigateTo(CreateLibrary);
            break;
        case MlTab::Transfer:
            UiOpenApp(UiAppId::Cloud);
            break;
        case MlTab::Settings:
            UiOpenApp(UiAppId::Settings);
            break;
    }
}

void MlOpenTab(MlTab tab) {
    if (lv_async_call(RunTab, reinterpret_cast<void*>(static_cast<intptr_t>(tab))) != LV_RESULT_OK) {
        ESP_LOGW(kTag, "tab navigation could not be queued");
    }
}

static void OnTabClicked(lv_event_t* e) {
    MlOpenTab(static_cast<MlTab>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e))));
}

lv_obj_t* MlPillNav(lv_obj_t* parent, MlTab active) {
    const lv_coord_t button = MlD(48);
    const lv_coord_t pad = MlD(6);
    const lv_coord_t gap = MlD(10);
    auto* nav = MlBox(parent, true);
    lv_obj_set_size(nav, 4 * button + 3 * gap + 2 * pad, button + 2 * pad);
    lv_obj_set_style_radius(nav, LV_RADIUS_CIRCLE, 0);
    lv_obj_add_flag(nav, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_align(nav, LV_ALIGN_BOTTOM_MID, 0, -MlD(14));
    const char* names[] = {"Trang chủ", "Thư viện", "Nhập sách", "Cài đặt"};
    for (int i = 0; i < 4; ++i) {
        const bool on = i == static_cast<int>(active);
        auto* cell = MlBox(nav, !on ? true : false);
        lv_obj_set_size(cell, button, button);
        lv_obj_set_pos(cell, pad + i * (button + gap), pad);
        lv_obj_set_style_radius(cell, LV_RADIUS_CIRCLE, 0);
        lv_obj_add_flag(cell, LV_OBJ_FLAG_CLICKABLE);
        HapticAttachClick(cell);
        lv_obj_add_event_cb(cell, OnTabClicked, LV_EVENT_CLICKED, reinterpret_cast<void*>(static_cast<intptr_t>(i)));
        (void)names;
        const lv_color_t ink = on ? UiColorForeground() : UiColorBackground();
        if (i == static_cast<int>(MlTab::Library)) {
            auto* icon = lv_image_create(cell);
            if (!HomeIconSetFullSource(icon, "A:ic_px_book.spng")) {
                lv_image_set_src(icon, HomeIconSource("A:ic_px_book.spng"));
            }
            lv_obj_set_size(icon, MlD(24), MlD(24));
            lv_image_set_inner_align(icon, LV_IMAGE_ALIGN_CONTAIN);
            lv_obj_set_style_image_recolor(icon, ink, 0);
            lv_obj_set_style_image_recolor_opa(icon, LV_OPA_COVER, 0);
            lv_obj_clear_flag(icon, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_center(icon);
        } else {
            auto* icon = lv_label_create(cell);
            lv_obj_set_style_text_font(icon, &font_awesome_30_1, 0);
            lv_obj_set_style_text_color(icon, ink, 0);
            lv_label_set_text(icon, i == 0 ? FONT_AWESOME_HOUSE : i == 2 ? FONT_AWESOME_DOWNLOAD : FONT_AWESOME_GEAR);
            lv_obj_clear_flag(icon, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_center(icon);
        }
    }
    return nav;
}

/* ---------- Text helpers ---------- */

const char* MlTodayText() {
    static char text[48];
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    if (local.tm_year + 1900 < 2024) {
        text[0] = '\0';
        return text;
    }
    static const char* const kDays[] = {"Chủ Nhật", "Thứ Hai", "Thứ Ba", "Thứ Tư", "Thứ Năm", "Thứ Sáu", "Thứ Bảy"};
    std::snprintf(text, sizeof(text), "%s, %d tháng %d", kDays[local.tm_wday % 7], local.tm_mday, local.tm_mon + 1);
    return text;
}

void MlFormatDuration(uint32_t seconds, char* out, size_t size) {
    const uint32_t minutes = seconds / 60;
    if (minutes >= 60) {
        if (minutes % 60 == 0) {
            std::snprintf(out, size, "%u giờ", static_cast<unsigned>(minutes / 60));
        } else {
            std::snprintf(out, size, "%u giờ %u phút", static_cast<unsigned>(minutes / 60),
                          static_cast<unsigned>(minutes % 60));
        }
    } else {
        std::snprintf(out, size, "%u phút", static_cast<unsigned>(minutes));
    }
}
