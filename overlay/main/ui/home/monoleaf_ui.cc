/**
 * @file monoleaf_ui.cc
 * @brief Monoleaf option C building blocks.
 */
#include "ui/home/monoleaf_ui.h"
#include "assets/lang_config.h"
#include "assets/lang_plural.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <new>
#include "infra/storage/settings.h"
#include "infra/image/raster_image.h"
#include "ui/common/drawing/rendering/epd_content_policy.h"
#include "business/reader/monoleaf_epub_import.h"
#include "ui/home/monoleaf_opds_ui.h"
#include "ui/apps/cloud/cloud_screen.h"
#include "ui/common/runtime/input/vk_key_handler.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/common/widgets/screen_common.h"
#include "ui/common/widgets/storage_error_text.h"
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

static std::atomic<int> s_decorative_art_hidden{-1};

bool UiDecorativeArtHidden() {
    int hidden = s_decorative_art_hidden.load(std::memory_order_relaxed);
    if (hidden < 0) {
        Settings settings("display");
        hidden = settings.GetBool("art_enabled", true) ? 0 : 1;
        s_decorative_art_hidden.store(hidden, std::memory_order_relaxed);
    }
    return hidden != 0;
}

bool UiSetDecorativeArtHidden(bool hidden) {
    Settings settings("display", true);
    if (!settings.SetBool("art_enabled", !hidden) || !settings.Commit()) return false;
    s_decorative_art_hidden.store(hidden ? 1 : 0, std::memory_order_relaxed);
    return true;
}

// Shared native-pixel L8 artwork; no full-screen bitmap and no image assets in flash.
void MlAtelierArt(lv_obj_t* parent, bool header, int y) {
    if (UiDecorativeArtHidden()) return;
    if (LV_HOR_RES >= LV_VER_RES || UiThemeIsDark()) return;
    static RasterImage art[2];
    auto& a = art[header ? 1 : 0];
    if (a.empty()) {
        const int w = 684, h = header ? 220 : 260;
        try { a.pixels.resize(w*h); } catch (const std::bad_alloc&) { return; }
        a.width=w; a.height=h;
        const auto smooth=[](float t){
            t=std::clamp(t,0.0f,1.0f);
            return t*t*(3.0f-2.0f*t);
        };
        // Ordered 4x4 dithering between panel levels, no extra buffer.
        static constexpr uint8_t bayer[4][4]={{0,8,2,10},{12,4,14,6},{3,11,1,9},{15,7,13,5}};
        for(int x=0;x<w;++x) {
            const float u=x/683.0f;
            const float r1=h*(0.85f-0.66f*u+0.085f*std::sin(13*u));
            const float r2=h*(1.12f-0.69f*u+0.075f*std::sin(10*u+1.5f));
            for(int yy=0;yy<h;++yy) {
                float v=255;
                if(header) {
                    const float dx=x-513,dy=yy-102;
                    if(dx*dx+dy*dy<88*88) v=119+102*std::clamp((yy-14)/176.0f,0.0f,1.0f);
                }
                const float d1=yy-r1,d2=yy-r2;
                const float mist1=88.0f*smooth((d1+4.0f)/8.0f)*(1.0f-smooth(d1/(h*0.68f)));
                const float mist2=126.0f*smooth((d2+4.0f)/8.0f)*(1.0f-smooth(d2/(h*0.65f)));
                v=std::min(v,255.0f-std::max(mist1,mist2));
                // Both image edges must meet the white canvas with zero visible seam.
                const float fade=smooth(yy/18.0f)*(1.0f-smooth((yy-h*0.64f)/(h*0.36f-1.0f)));
                v=255.0f-(255.0f-v)*fade;
                const int q=std::clamp(int(v/17.0f+(bayer[yy&3][x&3]+0.5f)/16.0f),0,15);
                a.pixels[yy*w+x]=static_cast<uint8_t>(q*17);
            }
        }
        a.BindDsc();
    }
    auto* image=lv_image_create(parent);
    lv_image_set_src(image,&a.dsc);
    EpdSetContentRole(image,EpdContentRole::ApplicationImage);
    lv_obj_add_flag(image,LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_clear_flag(image,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(image,0,y);
    lv_obj_move_background(image);
}
// Firmware introduction: one right-aligned, compact illustration, fully contained
// within the 86 du banner. The header itself is intentionally undecorated.
void MlAtelierFirmwareArt(lv_obj_t* parent) {
    if (UiDecorativeArtHidden()) return;
    if (LV_HOR_RES >= LV_VER_RES || UiThemeIsDark()) return;
    static RasterImage art;
    constexpr int w = 300, h = 163; // Native 684px panel; 86 du = 163 px.
    if (art.empty()) {
        try { art.pixels.resize(w*h); } catch (const std::bad_alloc&) { return; }
        art.width=w; art.height=h;
        const auto smooth=[](float t){
            t=std::clamp(t,0.0f,1.0f);
            return t*t*(3.0f-2.0f*t);
        };
        static constexpr uint8_t bayer[4][4]={{0,8,2,10},{12,4,14,6},{3,11,1,9},{15,7,13,5}};
        for(int x=0;x<w;++x){
            const float u=x/static_cast<float>(w-1);
            const float r1=112-28*u+12*std::sin(6*u+0.5f);
            const float r2=144-37*u+8*std::sin(8*u+1.3f);
            const float sides=smooth(x/64.0f)*smooth((w-1-x)/14.0f);
            for(int y=0;y<h;++y){
                const float dx=x-204,dy=y-65;
                const float edge=std::clamp(48.0f-std::sqrt(dx*dx+dy*dy)+0.5f,0.0f,1.0f);
                const float tone=136+68*std::clamp((y-17)/96.0f,0.0f,1.0f);
                float v=255-(255-tone)*edge;
                const float d1=y-r1,d2=y-r2;
                const float mist1=78*smooth((d1+4)/8)*(1-smooth(d1/80));
                const float mist2=105*smooth((d2+4)/8)*(1-smooth(d2/62));
                v=std::min(v,255-std::max(mist1,mist2));
                const float fade=sides*smooth(y/12.0f)*smooth((h-1-y)/30.0f);
                v=255-(255-v)*fade;
                const int q=std::clamp(int(v/17.0f+(bayer[y&3][x&3]+0.5f)/16.0f),0,15);
                art.pixels[y*w+x]=static_cast<uint8_t>(q*17);
            }
        }
        art.BindDsc();
    }
    auto* image=lv_image_create(parent);
    lv_image_set_src(image,&art.dsc);
    EpdSetContentRole(image,EpdContentRole::ApplicationImage);
    lv_obj_add_flag(image,LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_clear_flag(image,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(image,LV_ALIGN_RIGHT_MID,0,0);
    lv_obj_move_background(image);
}

// Explicit L8 sun rather than LVGL background gradient: monochrome UI blend
// otherwise thresholds it to white. Source is prequantized to panel grays.
void MlAtelierSun(lv_obj_t* parent,int x,int y) {
    if (UiDecorativeArtHidden()) return;
    if(UiThemeIsDark())return;
    static RasterImage sun;
    constexpr int side=380;
    if(sun.empty()){
        try{sun.pixels.resize(side*side);}catch(const std::bad_alloc&){return;}
        sun.width=side;sun.height=side;
        constexpr float center=(side-1)*0.5f;
        for(int yy=0;yy<side;++yy)for(int xx=0;xx<side;++xx){
            const float dx=xx-center,dy=yy-center;
            const float edge=std::clamp(center-std::sqrt(dx*dx+dy*dy)+0.5f,0.0f,1.0f);
            const float tone=85+136*std::clamp(yy/(side*0.94f),0.0f,1.0f);
            const int v=static_cast<int>(255-(255-tone)*edge+0.5f);
            sun.pixels[yy*side+xx]=static_cast<uint8_t>(std::clamp((v+8)/17,0,15)*17);
        }
        sun.BindDsc();
    }
    auto* image=lv_image_create(parent);
    lv_image_set_src(image,&sun.dsc);
    EpdSetContentRole(image,EpdContentRole::ApplicationImage);
    lv_obj_add_flag(image,LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_clear_flag(image,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(image,x,y);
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

lv_obj_t* MlWordButton(lv_obj_t* parent, const char* text, lv_event_cb_t cb, intptr_t arg) {
    auto* box = MlBox(parent, false);
    lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, 0);
    auto* label = MlLabel(box, text, MlText::Body);
    lv_obj_center(label);
    lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
    HapticAttachClick(box);
    lv_obj_add_event_cb(box, cb, LV_EVENT_CLICKED, reinterpret_cast<void*>(arg));
    return box;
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
    lv_obj_set_style_bg_color(track, lv_color_hex(0x999999), 0);
    EpdSetContentRole(track,EpdContentRole::ApplicationImage);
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
    const lv_coord_t w = lv_obj_get_style_width(track,LV_PART_MAIN);
    lv_obj_set_width(fill, static_cast<lv_coord_t>(static_cast<int64_t>(w) * std::clamp(permille, 0, 1000) / 1000));
}

/* ---------- Tab bar ---------- */

static lv_obj_t* CreateLibrary() {
    return MonoleafLibrary_Create();
}

static lv_obj_t* CreateTransferLanding();
static void TransferOpen(lv_event_t* e) {
    const int mode = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if (mode == 2) {
        if(const char* problem=StorageCardProblemText()){ScreenShowToast(problem);return;}
        const bool queued=MonoleafScheduleEpubImport(0,[](int,int) {
            ScreenLvAsync([](void*){ScreenShowToast(LangString_IMPORT_COMPLETE);});
        });
        ScreenShowToast(queued?LangString_IMPORT_SCAN_REQUESTED:LangString_COMMON_BUSY_RETRY);
        return;
    }
    if (mode == 3) {
        lv_async_call([](void*){ScreenNavigateTo(MonoleafOpds_Create);},nullptr);
        return;
    }
    lv_async_call([](void* arg){
        CloudScreen::SetInitialUsb(reinterpret_cast<intptr_t>(arg)==0);
        UiOpenApp(UiAppId::Cloud);
    },reinterpret_cast<void*>(static_cast<intptr_t>(mode)));
}
static lv_obj_t* CreateTransferLanding() {
    auto* scr=lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr,UiColorBackground(),0);
    lv_obj_set_style_bg_opa(scr,LV_OPA_COVER,0);
    lv_obj_clear_flag(scr,LV_OBJ_FLAG_SCROLLABLE);
    ScreenSetIsHome(false);
    const auto status=ScreenCreateStatusBar(scr);
    auto* root=MlBox(scr,false);
    lv_obj_set_pos(root,0,status.height);
    lv_obj_set_size(root,LV_HOR_RES,LV_VER_RES-status.height);
    MlAtelierArt(root,true,0);
    MlAtelierArt(root,false,LV_VER_RES-status.height-260);
    auto* col=MlColumn(root,16);
    lv_obj_set_pos(col,MlD(18),MlD(18));
    lv_obj_set_width(col,LV_HOR_RES-2*MlD(18));
    // Back to the page that opened Import: Library, Home, Audiobooks or a page of Settings.
    MlPillButton(col,"‹",false,28,[](lv_event_t*){lv_async_call([](void*){ScreenNavigateBack();},nullptr);});
    MlLabel(col,LangString_NAV_IMPORT,MlText::Page);
    auto* rule=MlBox(col,true);lv_obj_set_size(rule,MlD(22),2);
    const char* title[]={LangString_IMPORT_USB,LangString_IMPORT_DROP,LangString_IMPORT_SCAN,LangString_IMPORT_OPDS};
    const char* detail[]={LangString_IMPORT_USB_HINT,LangString_IMPORT_DROP_HINT,LangString_IMPORT_SCAN_HINT,
                          LangString_IMPORT_OPDS_HINT};
    const char* icons[]={FONT_AWESOME_ANGLE_RIGHT,FONT_AWESOME_WIFI,FONT_AWESOME_IMAGE,FONT_AWESOME_GLOBE};
    for(int i=0;i<4;++i){
        auto* card=MlCard(col,14);
        lv_obj_set_height(card,MlD(90));
        lv_obj_set_flex_flow(card,LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(card,LV_FLEX_ALIGN_START,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(card,MlD(14),0);
        auto* icon=lv_label_create(card);
        lv_label_set_text(icon,icons[i]);
        lv_obj_set_style_text_font(icon,&font_awesome_30_1,0);
        lv_obj_set_style_text_color(icon,UiColorForeground(),0);
        lv_obj_set_width(icon,MlD(32));
        auto* text=MlColumn(card,3);
        const int tw=LV_HOR_RES-2*MlD(18+14)-MlD(50);
        MlLabel(text,title[i],MlText::Title,tw);
        MlLabel(text,detail[i],MlText::Meta,tw,LV_LABEL_LONG_WRAP);
        lv_obj_add_flag(card,LV_OBJ_FLAG_CLICKABLE);
        HapticAttachClick(card);
        lv_obj_add_event_cb(card,TransferOpen,LV_EVENT_CLICKED,reinterpret_cast<void*>(static_cast<intptr_t>(i)));
    }
    VkKeyScreenDesc keys;keys.factory=CreateTransferLanding;
    VkKey_AttachScreen(scr,"atelier_transfer",keys);
    return scr;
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
            ScreenNavigateTo(CreateTransferLanding);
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
    const char* names[] = {LangString_NAV_HOME, LangString_NAV_LIBRARY, LangString_NAV_IMPORT, LangString_NAV_SETTINGS};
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
    static const char* const* const kDays[] = {&LangString_DAY_SUNDAY, &LangString_DAY_MONDAY, &LangString_DAY_TUESDAY,
        &LangString_DAY_WEDNESDAY, &LangString_DAY_THURSDAY, &LangString_DAY_FRIDAY, &LangString_DAY_SATURDAY};
    LangFormatDay(*kDays[local.tm_wday % 7], local.tm_mday, local.tm_mon + 1, text, sizeof(text));
    return text;
}

void MlFormatDuration(uint32_t seconds, char* out, size_t size) {
    const uint32_t minutes = seconds / 60;
    if (minutes >= 60) {
        if (minutes % 60 == 0) {
            std::snprintf(out, size, LangString_DURATION_H_FMT, static_cast<unsigned>(minutes / 60));
        } else {
            std::snprintf(out, size, LangString_DURATION_HM_FMT, static_cast<unsigned>(minutes / 60),
                          static_cast<unsigned>(minutes % 60));
        }
    } else {
        std::snprintf(out, size, LangString_DURATION_MIN_FMT, static_cast<unsigned>(minutes));
    }
}
