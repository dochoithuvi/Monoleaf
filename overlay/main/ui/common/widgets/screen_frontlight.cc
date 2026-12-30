#pragma GCC optimize("O1")

#include <algorithm>
#include <cstdio>
#include <array>
#include <memory>
#include <new>
#include "boards/common/bluetooth/ble_page_turner.h"
#include <esp_log.h>
#include "src/misc/cache/instance/lv_image_cache.h"
#include "src/misc/cache/instance/lv_image_header_cache.h"
#include "ui/common/runtime/input/input_dispatch.h"
#include "ui/common/widgets/screen_frontlight.h"
#include "ui/application_ui.h"
#include "boards/common/board/dual_network_board.h"
#include "boards/common/display/frontlight.h"
#include "ui/common/widgets/screen_common.h"
#include "ui/common/runtime/modal.h"
#include "ui/common/widgets/screen_text.h"
#include "business/network/network_settings.h"
#include "ui/common/drawing/adapter/lv_adapter_display.h"
#include "ui/common/drawing/adapter/epd_refresh.h"
#include "ui/common/drawing/font/ui_fonts.h"
#include "ui/common/runtime/haptic_feedback.h"
#include "ui/common/drawing/rendering/home_icon_source.h"
#include "ui/common/drawing/rendering/quick_action_glyphs.h"
#include "ui/common/drawing/rendering/monoleaf_network_view.h"
#include "ui/common/drawing/rendering/epd_content_policy.h"
#include "ui/common/drawing/ui_scale.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/screen_common_nav.h"
#include "ui/common/runtime/input/touch_lock.h"
#include "infra/monoleaf_status_prefs.h"
#include "assets/lang_config.h"

#define TAG "QuickControls"

static void (*s_changed)() = nullptr;
static bool (*s_reader_font_gesture)(bool) = nullptr;
void ScreenSetReaderFontGesture(bool (*handler)(bool)) { s_reader_font_gesture=handler; }
bool ScreenReaderFontGesture(bool open) { return s_reader_font_gesture && s_reader_font_gesture(open); }

static UiModal s_window_modal;

void ScreenFrontlightSetChangedCallback(void (*changed)()) {
    s_changed = changed;
}


struct ScreenFrontlightPanelUi {
    lv_obj_t* root = nullptr;                                                   // 全屏触摸遮罩
    int width = 0, height = 0;
    EpdStatusBar previous_status;                                               // 原页面状态栏绑定
    lv_obj_t* panel_status_label = nullptr;                                     // 下拉状态栏绑定标识
    lv_obj_t* wifi = nullptr;                                                   // Wi-Fi 用户开关
    lv_obj_t* wifi_icon = nullptr;                                              // Wi-Fi 图标
    lv_obj_t* wifi_title = nullptr;                                             // Wi-Fi 标题
    lv_obj_t* pager = nullptr;
    lv_obj_t* pager_label = nullptr;
    lv_obj_t* pager_icon = nullptr;
    int pager_enabled = -1;
    lv_obj_t* light_values[2] = {};
    lv_obj_t* profiles[3] = {};
    int active_profile = -1;
    lv_obj_t* light_switch = nullptr;                                           // 前光开关
    lv_obj_t* light_title = nullptr;                                            // 前光标题
    lv_obj_t* light_icon = nullptr;                                             // 前光开关图标
    lv_obj_t* brightness = nullptr;                                             // 亮度滑条
    lv_obj_t* warmth = nullptr;                                                 // 色温滑条
    lv_obj_t* refresh_interval = nullptr;  // 当前全刷间隔
    monoleaf_network::View network_view{};
    int light_value[2] = {-1,-1};
    int refresh_count = -1;
    int light_state = -1;                                                       // 已绘制的前光开关状态
};

static ScreenFrontlightPanelUi s_ui;
static bool s_light_dirty = false;  // 保存请求失败时保留待保存状态

static void SaveLight() {
    if (s_light_dirty && Frontlight::GetInstance().SavePreferences()) {
        s_light_dirty = false;
    }
}

// High contrast in both light and dark themes, including monochrome DU.
static lv_color_t QuickTile() { return UiColorBackground(); }
static lv_color_t QuickTrack() { return UiColorBackground(); }
static lv_color_t QuickEdge() { return UiColorForeground(); }

using quick_action_glyphs::Glyph;
struct QuickIconAsset {
    lv_image_dsc_t image{};
    uint8_t* pixels = nullptr;
    ~QuickIconAsset() {
        if(pixels) {
            lv_image_cache_drop(&image);
            lv_image_header_cache_drop(&image);
            lv_free(pixels);
        }
    }
};
using QuickIconPtr = std::shared_ptr<QuickIconAsset>;
// Keep one native-size mask per glyph, plus a separate slider sun size.
// Widgets retain their own reference across a layout/size change.
static std::array<QuickIconPtr,8> s_icon_cache;

static QuickIconPtr GetQuickIcon(Glyph glyph, int size, bool slider_sun) {
    auto& cached=s_icon_cache[slider_sun?7u:static_cast<size_t>(glyph)];
    if(cached && cached->image.header.w==size) return cached;
    auto asset=std::make_shared<QuickIconAsset>();
    const uint32_t stride=lv_draw_buf_width_to_stride(size,LV_COLOR_FORMAT_A8);
    const size_t bytes=size_t(stride)*size;
    asset->pixels=static_cast<uint8_t*>(lv_malloc(bytes));
    if(!asset->pixels) return {};
    quick_action_glyphs::Rasterize(glyph,size,stride,asset->pixels);
    auto& image=asset->image;
    image.header.magic=LV_IMAGE_HEADER_MAGIC;
    image.header.cf=LV_COLOR_FORMAT_A8;
    image.header.w=size; image.header.h=size; image.header.stride=stride;
    image.data_size=bytes; image.data=asset->pixels;
    cached=asset;
    return asset;
}
static void QuickIconColor(lv_obj_t* icon,lv_color_t color) {
    if(!icon) return;
    lv_obj_set_style_image_recolor(icon,color,0);
    lv_obj_set_style_image_recolor_opa(icon,LV_OPA_COVER,0);
}
static lv_obj_t* QuickIcon(lv_obj_t* parent,Glyph glyph,int x,int y,int w,int h,int desired,bool slider_sun=false) {
    const int size=std::max(1,std::min({desired,w,h}));
    auto asset=GetQuickIcon(glyph,size,slider_sun);
    if(!asset) return nullptr;
    auto* owner=new(std::nothrow) QuickIconPtr(std::move(asset));
    if(!owner) return nullptr;
    auto* icon=lv_image_create(parent);
    lv_obj_remove_style_all(icon);
    lv_obj_set_size(icon,size,size);
    lv_image_set_src(icon,&(*owner)->image);
    lv_image_set_inner_align(icon,LV_IMAGE_ALIGN_CENTER);
    lv_image_set_antialias(icon,true);
    lv_obj_clear_flag(icon,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(icon,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(icon,x+(w-size)/2,y+(h-size)/2);
    QuickIconColor(icon,UiColorForeground());
    lv_obj_add_event_cb(icon,[](lv_event_t* e){
        delete static_cast<QuickIconPtr*>(lv_event_get_user_data(e));
    },LV_EVENT_DELETE,owner);
    return icon;
}

static bool LightIsOn() {
    auto& light = Frontlight::GetInstance();
    return light.cct() != FrontlightCct::kOff && light.target_brightness() > 0;
}

static void RefreshLightValues() {
    auto& light = Frontlight::GetInstance();
    const int values[]={light.target_brightness(),light.warmth()};
    for(int i=0;i<2;++i) {
        if(s_ui.light_values[i] && s_ui.light_value[i]!=values[i]) {
            s_ui.light_value[i]=values[i];
            lv_label_set_text_fmt(s_ui.light_values[i],"%d%%",values[i]);
        }
    }
}
static void RefreshLightSwitch() {
    RefreshLightValues();
    if(!s_ui.light_switch) return;
    const bool on = LightIsOn();
    if (s_ui.light_state == static_cast<int>(on)) {
        return;
    }
    s_ui.light_state = static_cast<int>(on);
    lv_obj_set_style_bg_color(s_ui.light_switch, on ? UiColorForeground() : QuickTile(), 0);
    const auto fg=on?UiColorBackground():UiColorForeground();
    lv_obj_set_style_text_color(s_ui.light_title,fg,0);
    QuickIconColor(s_ui.light_icon,fg);
}

static void ApplyLight(lv_obj_t* slider) {
    auto& light = Frontlight::GetInstance();
    const auto value = static_cast<uint8_t>(lv_slider_get_value(slider));
    if (slider == s_ui.brightness) {
        light.SetBrightness(value, false);
        if (light.cct() == FrontlightCct::kOff) {
            light.SetWarmth(light.warmth());
        }
    } else {
        light.SetWarmth(value);
        if (light.target_brightness() == 0) {
            light.SetBrightness(kFrontlightDefaultBrightness, false);
        }
        lv_slider_set_value(s_ui.brightness, light.target_brightness(), LV_ANIM_OFF);
    }
    s_light_dirty = true;
    RefreshLightSwitch();
}

static void LightChanged(lv_event_t* event) {
    const auto code = lv_event_get_code(event);
    if (code == LV_EVENT_VALUE_CHANGED) {
        ApplyLight(static_cast<lv_obj_t*>(lv_event_get_target(event)));
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        SaveLight();
    }
}

// The buttons at both ends of a slider: one step for a press, more while held. ±1 is brightness, ±2 is warmth.
static void LightStep(lv_event_t* event) {
    const auto code = lv_event_get_code(event);
    const int step = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
    if (code == LV_EVENT_PRESSED || code == LV_EVENT_LONG_PRESSED_REPEAT) {
        auto& light = Frontlight::GetInstance();
        const bool warmth = step == 2 || step == -2;
        auto* slider = warmth ? s_ui.warmth : s_ui.brightness;
        const int current = warmth ? light.warmth() : light.target_brightness();
        const int next = std::clamp(current + (step > 0 ? 1 : -1), 0, 100);
        if (next == current && light.cct() != FrontlightCct::kOff) {
            return;
        }
        lv_slider_set_value(slider, next, LV_ANIM_OFF);
        ApplyLight(slider);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        SaveLight();
    }
}

static void ToggleLight(lv_event_t*) {
    auto& light = Frontlight::GetInstance();
    light.SetEnabled(!LightIsOn());
    lv_slider_set_value(s_ui.brightness, light.target_brightness(), LV_ANIM_OFF);
    s_light_dirty = true;
    RefreshLightSwitch();
    SaveLight();
}

static bool WifiNetworkSelected() {
    return NetworkSettingsCurrentType() == NetworkType::WIFI;
}

static void RefreshPager() {
    if(!s_ui.pager) return;
    const bool enabled=BlePageTurnerGetSnapshot().enabled;
    if(s_ui.pager_enabled==static_cast<int>(enabled)) return;
    s_ui.pager_enabled=enabled;
    lv_obj_set_style_bg_color(s_ui.pager,enabled?UiColorForeground():QuickTile(),0);
    lv_obj_set_style_text_color(s_ui.pager_label,enabled?UiColorBackground():UiColorForeground(),0);
    QuickIconColor(s_ui.pager_icon,enabled?UiColorBackground():UiColorForeground());
}
static void TogglePager(lv_event_t*) {
    if(!BlePageTurnerSetEnabled(!BlePageTurnerGetSnapshot().enabled)) ScreenShowToast(LangString_QUICK_PAGER_UNAVAILABLE);
    RefreshPager();
}
void ScreenFrontlightApplyNetworkView(const monoleaf_network::View& view) {
    if (!s_ui.root || !s_ui.wifi_title) return;
    RefreshPager();
    const auto old=s_ui.network_view;
    if(old.phase==view.phase && old.enabled==view.enabled && old.failed==view.failed &&
       old.cellular==view.cellular) return;
    s_ui.network_view=view;
    lv_label_set_text(s_ui.wifi_title,monoleaf_network::Caption(view));
    // Tile fill denotes the user's radio setting, not Internet availability.
    const auto foreground=view.enabled?UiColorBackground():UiColorForeground();
    lv_obj_set_style_bg_color(s_ui.wifi,view.enabled?UiColorForeground():QuickTile(),0);
    lv_obj_set_style_text_color(s_ui.wifi_title,foreground,0);
    QuickIconColor(s_ui.wifi_icon,foreground);
    lv_obj_set_state(s_ui.wifi,LV_STATE_DISABLED,view.Busy());
    if(view.failed && !old.failed) ScreenShowToast(LangString_QUICK_NETWORK_SWITCH_FAILED);
}

static void ToggleWifi(lv_event_t*) {
    if (WifiNetworkSelected()) {
        // What the tile said when it was tapped: "Transfer" or "Hotspot" means that the tap ended one.
        ESP_LOGI(TAG, "operation=wifi_tile from=%d tile=%s", s_ui.network_view.enabled,
                 monoleaf_network::Caption(s_ui.network_view));
        NetworkWifiToggle();
    } else if (!ScreenShowCellularBusy()) {
        NetworkCellularToggle();
    }
    if(auto* display=LVAdapterDisplay::Instance()) display->UpdateStatusBar();
}

static lv_obj_t* Box(lv_obj_t* parent, int x, int y, int width, int height) {
    auto* obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, width, height);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    return obj;
}

static lv_obj_t* Label(lv_obj_t* parent, const char* text) {
    auto* label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, UiFont(), 0);
    lv_obj_set_style_text_color(label, UiColorForeground(), 0);
    lv_obj_clear_flag(label, LV_OBJ_FLAG_CLICKABLE);
    return label;
}

static void RefreshScreenControls() {
    const int current=static_cast<int>(EpdGetRefreshProfile());
    if(s_ui.active_profile!=current){
        s_ui.active_profile=current;
        for(int i=0;i<3;++i){
            auto* button=s_ui.profiles[i];
            const bool active=i==current;
            lv_obj_set_style_bg_color(button,UiColorForeground(),0);
            lv_obj_set_style_bg_opa(button,active?LV_OPA_COVER:LV_OPA_TRANSP,0);
            lv_obj_set_style_text_color(lv_obj_get_child(button,0),active?UiColorBackground():UiColorForeground(),0);
        }
    }
    const int count=EpdGetFullRefreshCount();
    if(s_ui.refresh_count!=count) {
        s_ui.refresh_count=count;
        lv_label_set_text_fmt(s_ui.refresh_interval,LangString_QUICK_EVERY_FMT,count);
    }
}
static void SelectProfile(lv_event_t* e) {
    if(!EpdSetRefreshProfile(static_cast<EpdRefreshProfile>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)))))
        ScreenShowToast(LangString_QUICK_REFRESH_UNAVAILABLE);
    RefreshScreenControls();
}
static void CycleInterval(lv_event_t*) {
    const int current=EpdGetFullRefreshCount();
    for(int i=0;i<kEpdFullRefreshOptionCount;++i)
        if(kEpdFullRefreshOptions[i]==current){
            EpdSetFullRefreshCount(kEpdFullRefreshOptions[(i+1)%kEpdFullRefreshOptionCount]);
            char msg[48];std::snprintf(msg,sizeof(msg),LangString_QUICK_FULL_REFRESH_PAGES_FMT,EpdGetFullRefreshCount());
            ScreenShowToast(msg);
            break;
        }
    RefreshScreenControls();
}
static lv_obj_t* Tile(lv_obj_t* parent,int x,int y,int w,int h,lv_event_cb_t cb,intptr_t value=0){
    auto* obj=Box(parent,x,y,w,h);
    lv_obj_set_style_bg_color(obj,QuickTile(),0);
    lv_obj_set_style_bg_opa(obj,LV_OPA_COVER,0);
    lv_obj_set_style_border_width(obj,1,0);
    lv_obj_set_style_border_color(obj,QuickEdge(),0);
    lv_obj_set_style_radius(obj,UiSx(14),0);
    lv_obj_add_flag(obj,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(obj,LV_OBJ_FLAG_EVENT_BUBBLE);
    HapticAttachClick(obj);
    lv_obj_add_event_cb(obj,cb,LV_EVENT_CLICKED,reinterpret_cast<void*>(value));
    return obj;
}
// Caption lane at the bottom of a tile; the icon lane keeps a fixed height so
// a caption can never push or overlap the icon.
static lv_obj_t* TileCaption(lv_obj_t* parent,const char* text,int w,int lane){
    auto* label=Label(parent,text);
    const auto* font=UiFont(UiFontRole::CaptionEmphasis);
    lv_obj_set_style_text_font(label,font,0);
    lv_obj_set_width(label,std::max(1,w-8));
    lv_label_set_long_mode(label,LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(label,LV_TEXT_ALIGN_CENTER,0);
    lv_obj_align(label,LV_ALIGN_BOTTOM_MID,0,-std::max<int>(4,(lane-font->line_height)/2));
    return label;
}

static int StepSlack(){return std::max<int>(4,UiSx(5));}
static int KnobPad(int track_h){return std::max(6,track_h*3/4);}
static lv_obj_t* Slider(lv_obj_t* parent,int x,int y,int width,int height,int value,bool warmth) {
    auto* slider=lv_slider_create(parent);
    lv_obj_remove_style_all(slider);
    lv_obj_set_pos(slider,x,y);lv_obj_set_size(slider,width,height);
    lv_slider_set_orientation(slider,LV_SLIDER_ORIENTATION_HORIZONTAL);
    lv_slider_set_range(slider,0,100);lv_slider_set_value(slider,value,LV_ANIM_OFF);
    // Visible track, solid black fill, white knob with a black ring.
    lv_obj_set_style_bg_color(slider,QuickTrack(),LV_PART_MAIN);
    lv_obj_set_style_bg_opa(slider,LV_OPA_COVER,LV_PART_MAIN);
    lv_obj_set_style_border_width(slider,1,LV_PART_MAIN);
    lv_obj_set_style_border_color(slider,QuickEdge(),LV_PART_MAIN);
    lv_obj_set_style_radius(slider,height/2,LV_PART_MAIN);
    lv_obj_set_style_bg_color(slider,UiColorForeground(),LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(slider,LV_OPA_COVER,LV_PART_INDICATOR);
    lv_obj_set_style_radius(slider,height/2,LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(slider,UiColorBackground(),LV_PART_KNOB);
    lv_obj_set_style_bg_opa(slider,LV_OPA_COVER,LV_PART_KNOB);
    lv_obj_set_style_border_color(slider,UiColorForeground(),LV_PART_KNOB);
    lv_obj_set_style_border_width(slider,3,LV_PART_KNOB);
    lv_obj_set_style_radius(slider,LV_RADIUS_CIRCLE,LV_PART_KNOB);
    lv_obj_set_style_pad_all(slider,KnobPad(height),LV_PART_KNOB);
    // A taller hit area than the drawn track.
    lv_obj_set_ext_click_area(slider,std::max<int>(12,UiSy(14)));
    lv_obj_add_flag(slider,LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    lv_obj_clear_flag(slider,LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_clear_flag(slider,LV_OBJ_FLAG_SCROLLABLE);
    for(auto code:{LV_EVENT_VALUE_CHANGED,LV_EVENT_RELEASED,LV_EVENT_PRESS_LOST})
        lv_obj_add_event_cb(slider,LightChanged,code,nullptr);
    (void)warmth;
    return slider;
}

// "−" or "+", drawn as bars like the other quick controls: the same size whatever the font.
static void StepButton(lv_obj_t* row,int x,int size,int step,int row_h) {
    auto* button=Box(row,x,(row_h-size)/2,size,size);
    lv_obj_set_style_bg_color(button,QuickTile(),0);
    lv_obj_set_style_bg_opa(button,LV_OPA_COVER,0);
    lv_obj_set_style_border_width(button,1,0);
    lv_obj_set_style_border_color(button,QuickEdge(),0);
    lv_obj_set_style_radius(button,LV_RADIUS_CIRCLE,0);
    lv_obj_add_flag(button,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(button,LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_ext_click_area(button,StepSlack());
    const int bar=std::max(9,size*2/5)|1, thick=3;
    for(int i=0;i<(step>0?2:1);++i){
        auto* line=Box(button,0,0,i?thick:bar,i?bar:thick);
        lv_obj_set_style_bg_color(line,UiColorForeground(),0);
        lv_obj_set_style_bg_opa(line,LV_OPA_COVER,0);
        lv_obj_clear_flag(line,LV_OBJ_FLAG_CLICKABLE);
        lv_obj_center(line);
    }
    HapticAttachClick(button);
    for(auto code:{LV_EVENT_PRESSED,LV_EVENT_LONG_PRESSED_REPEAT,LV_EVENT_RELEASED,LV_EVENT_PRESS_LOST})
        lv_obj_add_event_cb(button,LightStep,code,reinterpret_cast<void*>(static_cast<intptr_t>(step)));
}

static void QuickSettingsResolutionChanged(lv_event_t* event) {
    if (!s_ui.root) return;
    auto* display = static_cast<lv_display_t*>(lv_event_get_target(event));
    if (s_ui.width == lv_display_get_horizontal_resolution(display) &&
        s_ui.height == lv_display_get_vertical_resolution(display)) return;
    lv_async_call([](void*) {
        if (!s_ui.root) return;
        ScreenFrontlightHide();
        ScreenFrontlightShow();
    }, nullptr);
}

static bool s_resolution_hook_installed = false;
static void EnsureQuickSettingsResolutionHook() {
    if (s_resolution_hook_installed) return;
    auto* display = lv_display_get_default();
    if (!display) return;
    lv_display_add_event_cb(display, QuickSettingsResolutionChanged,
                            LV_EVENT_RESOLUTION_CHANGED, nullptr);
    s_resolution_hook_installed = true;
}

void ScreenFrontlightShow() {
    if (!HomeIconDecoderReady()) {
        return;
    }
    if (UiInputQuickPanelBlocked() || s_ui.root || (BOARD_HAS_FRONTLIGHT && !Frontlight::GetInstance().initialized())) {
        return;
    }
    EnsureQuickSettingsResolutionHook();
    auto* root = Box(lv_layer_top(), 0, 0, LV_HOR_RES, LV_VER_RES);
    s_ui.root = root;
    s_ui.width=LV_HOR_RES; s_ui.height=LV_VER_RES;
    s_window_modal.Bind(root, [](void*) { ScreenFrontlightHide(); });
    lv_obj_add_event_cb(
        root,
        [](lv_event_t*) {
            if (auto* display = LVAdapterDisplay::Instance();
                display && display->GetBoundStatusBar().status_label == s_ui.panel_status_label) {
                auto status = s_ui.previous_status;
                if (status.status_label && !lv_obj_is_valid(status.status_label)) {
                    status = {};
                }
                display->BindStatusBar(status.status_label, status.notification_label, status.network_label,
                                       status.battery_label, status.battery_pct_label, status.mute_label);
            }
            s_ui = {};
        },
        LV_EVENT_DELETE, nullptr);
    lv_obj_add_event_cb(root, [](lv_event_t*) { ScreenFrontlightHide(); }, LV_EVENT_CLICKED, nullptr);
    if (auto* display = LVAdapterDisplay::Instance()) {
        s_ui.previous_status = display->GetBoundStatusBar();
    }
    // 1.0.14 card layout (concept): one white card from the top edge, closed by a
    // solid 2 px rule and rounded bottom corners, so the page below never reads as
    // part of the panel. Grey tiles keep a dark hairline; if a panel ever drops
    // to pure black/white the controls stay outlined instead of disappearing.
    const int width=LV_HOR_RES,status_h=ScreenStatusBarHeight();
    const int gap=std::max<int>(8,UiSx(10)), margin=std::max<int>(16,UiSx(18));
    const int rows=BOARD_HAS_FRONTLIGHT?2:0;
    const int tile_h=std::max<int>(64,std::min<int>(UiSy(74),LV_VER_RES/9));
    const int row_h=std::max<int>(44,UiSy(42));
    const int seg_h=std::max<int>(44,UiSy(40));
    const int handle_h=std::max<int>(18,UiSy(18));
    const int top=status_h+gap;
    const int settings_h=seg_h+gap;
    const int height=top+tile_h+gap+rows*(row_h+gap)+gap+seg_h+settings_h+handle_h+gap;
    auto* panel=Box(root,0,0,width,height);
    lv_obj_set_style_bg_color(panel,UiColorBackground(),0);
    lv_obj_set_style_bg_opa(panel,LV_OPA_COVER,0);
    lv_obj_set_style_radius(panel,UiSx(20),0);
    lv_obj_set_style_border_width(panel,2,0);
    lv_obj_set_style_border_side(panel,LV_BORDER_SIDE_BOTTOM,0);
    lv_obj_set_style_border_color(panel,UiColorForeground(),0);
    lv_obj_clear_flag(panel,LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_flag(panel,LV_OBJ_FLAG_CLICKABLE);  // taps on card gaps must not close it
    // Inherit Sharp UI text, including native A8 icons, rounded edges and captions.
    // The refresh worker selects DU only when the actual pixel changes permit it.
    // The status bar is created after the card so it draws on top of it.
    const auto status = ScreenCreateStatusBar(root, true);
    s_ui.panel_status_label = status.status_label;
    lv_obj_set_style_bg_opa(status.bar, LV_OPA_TRANSP, 0);
    // Keep the normal left-clock/right-network-and-battery layout, including
    // the live network indicator. Do not hide its parent or float the group.
    lv_obj_clear_flag(lv_obj_get_parent(status.network_label),LV_OBJ_FLAG_CLICKABLE);

    // Row 1: five square-cornered tiles, icon above a caption.
    const int w=std::max(1,(width-2*margin-4*gap)/5);
    auto x=[&](int i){return margin+i*(w+gap);};
    const auto* caption=UiFont(UiFontRole::CaptionEmphasis);
    const int caption_lane=caption->line_height+UiSy(8);
    const int icon_lane=std::max(1,tile_h-caption_lane);
    const int icon_px=std::max<int>(1,std::min<int>({icon_lane-UiSy(5),w-8,UiSx(30)}));
    s_ui.wifi=Tile(panel,x(0),top,w,tile_h,ToggleWifi);
    s_ui.wifi_icon=QuickIcon(s_ui.wifi,WifiNetworkSelected()?Glyph::Wifi:Glyph::Signal,0,0,w,icon_lane,icon_px);
    s_ui.wifi_title=TileCaption(s_ui.wifi,WifiNetworkSelected()?"Wi-Fi":LangString_QUICK_MOBILE,w,caption_lane);
    s_ui.pager=Tile(panel,x(1),top,w,tile_h,TogglePager);
    s_ui.pager_icon=QuickIcon(s_ui.pager,Glyph::Bluetooth,0,0,w,icon_lane,icon_px);
    s_ui.pager_label=TileCaption(s_ui.pager,LangString_QUICK_REMOTE,w,caption_lane);
    if(BOARD_HAS_FRONTLIGHT){
        s_ui.light_switch=Tile(panel,x(2),top,w,tile_h,ToggleLight);
        s_ui.light_icon=QuickIcon(s_ui.light_switch,Glyph::Sun,0,0,w,icon_lane,icon_px);
        s_ui.light_title=TileCaption(s_ui.light_switch,LangString_QUICK_LIGHT,w,caption_lane);
    }
    auto* interval=Tile(panel,x(3),top,w,tile_h,CycleInterval);
    QuickIcon(interval,Glyph::Refresh,0,0,w,icon_lane,icon_px);
    s_ui.refresh_interval=TileCaption(interval,"",w,caption_lane);
    // 1.0.16 touch lock: closes the panel; hold the Home key to unlock.
    auto* lock=Tile(panel,x(4),top,w,tile_h,[](lv_event_t*){
        lv_async_call([](void*){ScreenFrontlightHide();TouchLockSet(true);},nullptr);
    });
    QuickIcon(lock,Glyph::Lock,0,0,w,icon_lane,icon_px);
    TileCaption(lock,LangString_QUICK_TOUCH,w,caption_lane);

    // Rows 2-3: brightness and warmth, icon | − | slider | + | value on one baseline.
    int y=top+tile_h+gap;
    if(BOARD_HAS_FRONTLIGHT){
        auto& light=Frontlight::GetInstance();
        const int content_w=width-2*margin;
        const int icon_w=std::max<int>(40,UiSx(34));
        const int value_w=std::max<int>(64,UiSx(52));
        const int track_h=std::max<int>(10,UiSy(9));
        const int step_w=std::min<int>(row_h,UiSx(34));
        // The knob reaches over both ends of the track: it keeps the same distance from the two buttons.
        const int step_x=icon_w+gap/2;
        const int slider_x=step_x+step_w+gap+track_h/2+KnobPad(track_h);
        const int plus_x=content_w-value_w-step_w;
        const int slider_w=std::max(1,plus_x-slider_x-gap-track_h/2-KnobPad(track_h));
        for(int i=0;i<2;++i,y+=row_h+gap){
            auto* row=Box(panel,margin,y,content_w,row_h);
            lv_obj_clear_flag(row,LV_OBJ_FLAG_CLICKABLE);
            QuickIcon(row,i?Glyph::Moon:Glyph::Sun,0,0,icon_w,row_h,
                      std::min<int>(row_h*3/5,UiSx(24)),!i);
            auto* slider=Slider(row,slider_x,(row_h-track_h)/2,slider_w,track_h,
                                i?light.warmth():light.target_brightness(),i!=0);
            if(i)s_ui.warmth=slider;else s_ui.brightness=slider;
            StepButton(row,step_x,step_w,i?-2:-1,row_h);
            StepButton(row,plus_x,step_w,i?2:1,row_h);
            s_ui.light_values[i]=Label(row,"0%");
            lv_obj_set_style_text_font(s_ui.light_values[i],UiFont(UiFontRole::Emphasis),0);
            lv_obj_set_width(s_ui.light_values[i],value_w);
            lv_obj_set_style_text_align(s_ui.light_values[i],LV_TEXT_ALIGN_RIGHT,0);
            lv_obj_align(s_ui.light_values[i],LV_ALIGN_RIGHT_MID,0,0);
        }
        RefreshLightSwitch();
    }

    // Row 4: one segmented control for the refresh profile.
    y+=gap;
    auto* segments=Box(panel,margin,y,width-2*margin,seg_h);
    lv_obj_set_style_bg_color(segments,QuickTile(),0);
    lv_obj_set_style_bg_opa(segments,LV_OPA_COVER,0);
    lv_obj_set_style_radius(segments,seg_h/2,0);
    lv_obj_set_style_border_width(segments,1,0);
    lv_obj_set_style_border_color(segments,QuickEdge(),0);
    lv_obj_clear_flag(segments,LV_OBJ_FLAG_CLICKABLE);
    const int inset=3, pw=std::max(1,(width-2*margin-2*inset)/3);
    const char* names[]={LangString_SETTINGS_REFRESH_CLEAR,LangString_SETTINGS_REFRESH_BALANCED,LangString_SETTINGS_REFRESH_FAST};
    for(int i=0;i<3;++i){
        auto* seg=Tile(segments,inset+i*pw,inset,pw,seg_h-2*inset,SelectProfile,i);
        lv_obj_set_style_radius(seg,(seg_h-2*inset)/2,0);
        lv_obj_set_style_border_width(seg,0,0);
        lv_obj_set_style_bg_opa(seg,LV_OPA_TRANSP,0);
        auto* label=Label(seg,names[i]);
        lv_obj_set_style_text_font(label,UiFont(UiFontRole::CaptionEmphasis),0);
        lv_obj_center(label);
        s_ui.profiles[i]=seg;
    }
    y+=seg_h;
    y+=gap;
    auto* settings=Tile(panel,margin,y,width-2*margin,seg_h,[](lv_event_t*){
        lv_async_call([](void*){ScreenFrontlightHide();UiOpenApp(UiAppId::Settings);},nullptr);
    });
    auto* label=Label(settings,"Settings  >");
    lv_obj_set_style_text_font(label,UiFont(UiFontRole::CaptionEmphasis),0);lv_obj_center(label);
    y+=seg_h;
    // Grab handle: the panel closes with a tap below it or a swipe up.
    auto* handle=Box(panel,(width-UiSx(36))/2,y+(handle_h+gap-5)/2,UiSx(36),5);
    lv_obj_set_style_bg_color(handle,UiColorForeground(),0);
    lv_obj_set_style_bg_opa(handle,LV_OPA_COVER,0);
    lv_obj_set_style_radius(handle,LV_RADIUS_CIRCLE,0);
    lv_obj_clear_flag(handle,LV_OBJ_FLAG_CLICKABLE);

    RefreshScreenControls();
    if(auto* display=LVAdapterDisplay::Instance()) display->UpdateStatusBar();
}

void ScreenFrontlightHide() {
    if (!s_ui.root) {
        return;
    }
    SaveLight();
    // The normal differential renderer restores the underlying screen.
    // Periodic/full recovery cleaning remains owned by the refresh worker.
    lv_obj_delete(s_ui.root);
    if (s_changed != nullptr) {
        s_changed();
    }
}

bool ScreenFrontlightIsVisible() {
    return s_ui.root != nullptr;
}

bool ScreenFrontlightOwnsDrag(int x, int y) {
    for (auto* slider : {s_ui.brightness, s_ui.warmth}) {
        if (!slider) {
            continue;
        }
        lv_area_t area;
        lv_obj_get_coords(slider, &area);
        const int slack = std::max<int>(12, UiSy(14));  // matches the slider's ext click area
        area.y1 -= slack;
        area.y2 += slack;
        if (x >= area.x1 && x <= area.x2 && y >= area.y1 && y <= area.y2) {
            return true;
        }
    }
    return false;
}
