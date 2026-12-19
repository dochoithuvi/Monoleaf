#pragma GCC optimize("O1")

#include <algorithm>
#include <cstdio>
#include "boards/common/bluetooth/ble_page_turner.h"
#include <esp_log.h>
#include <esp_wifi.h>
#include <wifi_station.h>
#include <font_awesome.h>
#include "assets/lang_config.h"
#include "assets/lang_screen.h"
#include "ui/common/runtime/input/input_dispatch.h"
#include "ui/common/widgets/screen_frontlight.h"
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
#include "ui/common/drawing/rendering/quick_control_icons.h"
#include "ui/common/drawing/rendering/epd_content_policy.h"
#include "ui/common/drawing/ui_scale.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/screen_common_nav.h"
#include "ui/common/runtime/input/touch_lock.h"
#include "infra/monoleaf_status_prefs.h"

LV_FONT_DECLARE(font_awesome_30_1);

#define TAG "QuickControls"

static void (*s_changed)() = nullptr;
static void (*s_home_settings)() = nullptr;
void ScreenFrontlightSetHomeSettingsAction(void (*action)()){s_home_settings=action;}
static bool (*s_reader_font_gesture)(bool) = nullptr;
void ScreenSetReaderFontGesture(bool (*handler)(bool)) { s_reader_font_gesture=handler; }
bool ScreenReaderFontGesture(bool open) { return s_reader_font_gesture && s_reader_font_gesture(open); }

static UiModal s_window_modal;

void ScreenFrontlightSetChangedCallback(void (*changed)()) {
    s_changed = changed;
}


enum class ScreenFrontlightWifiState {
    Unknown = -1,  // 尚未绘制
    Switching,     // 开关切换中
    Failed,        // 开关操作失败
    Off,           // Wi-Fi 已关闭或当前为蜂窝网络
    AccessPoint,   // 热点已开启
    Connected,     // 已连接无线网络
    Connecting,    // 正在连接无线网络
    Disconnected,  // 已开启但未连接
};

struct ScreenFrontlightPanelUi {
    lv_obj_t* root = nullptr;                                                   // 全屏触摸遮罩
    EpdStatusBar previous_status;                                               // 原页面状态栏绑定
    lv_obj_t* panel_status_label = nullptr;                                     // 下拉状态栏绑定标识
    lv_obj_t* wifi = nullptr;                                                   // Wi-Fi 用户开关
    lv_obj_t* wifi_icon = nullptr;                                              // Wi-Fi 图标
    lv_obj_t* wifi_title = nullptr;                                             // Wi-Fi 标题
    lv_obj_t* wifi_status = nullptr;                                            // 网络状态
    lv_obj_t* pager = nullptr;
    lv_obj_t* pager_label = nullptr;
    lv_obj_t* pager_icon = nullptr;
    int pager_enabled = -1;
    lv_obj_t* light_values[2] = {};
    lv_obj_t* profiles[3] = {};
    int active_profile = -1;
    lv_obj_t* light_switch = nullptr;                                           // 前光开关
    lv_obj_t* light_title = nullptr;                                            // 前光标题
    lv_obj_t* light_status = nullptr;                                           // 前光开关状态
    lv_obj_t* light_icon = nullptr;                                             // 前光开关图标
    lv_obj_t* brightness = nullptr;                                             // 亮度滑条
    lv_obj_t* warmth = nullptr;                                                 // 色温滑条
    lv_obj_t* refresh_interval = nullptr;  // 当前全刷间隔
    lv_timer_t* timer = nullptr;                                                // 网络状态刷新
    ScreenFrontlightWifiState wifi_state = ScreenFrontlightWifiState::Unknown;  // 已绘制的网络状态
    int light_state = -1;                                                       // 已绘制的前光开关状态
};

static ScreenFrontlightPanelUi s_ui;
static bool s_light_dirty = false;  // 保存请求失败时保留待保存状态

static void SaveLight() {
    if (s_light_dirty && Frontlight::GetInstance().SavePreferences()) {
        s_light_dirty = false;
    }
}

// E-Ink palette for Quick Control. The panel subtree is tagged as an
// application image so these greys survive; QuickEdge stays dark enough to
// read as a line if a refresh mode ever quantizes the panel to 1 bit.
// Monoleaf 1.4.5: black/white only, so dragging a slider uses the fast DU waveform.
static lv_color_t QuickTile() { return lv_color_hex(0xffffff); }
static lv_color_t QuickTrack() { return lv_color_hex(0xffffff); }
static lv_color_t QuickEdge() { return lv_color_hex(0x6a6a6a); }

// Vector sun (disc + 8 rays). The Font Awesome sun renders like a gear at
// this size on the panel, so draw it from primitives instead.
static void SetSunColor(lv_obj_t* sun, lv_color_t color) {
    if(!sun) return;
    for(uint32_t i=0;i<lv_obj_get_child_count(sun);++i){
        auto* child=lv_obj_get_child(sun,i);
        if(lv_obj_check_type(child,&lv_line_class)) lv_obj_set_style_line_color(child,color,0);
        else lv_obj_set_style_border_color(child,color,0);
    }
}
static lv_obj_t* SunIcon(lv_obj_t* parent, int size) {
    size=std::max(16,size);
    auto* sun=lv_obj_create(parent);
    lv_obj_remove_style_all(sun);
    lv_obj_set_size(sun,size,size);
    lv_obj_clear_flag(sun,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(sun,LV_OBJ_FLAG_SCROLLABLE);
    const int stroke=std::max(2,size/11), disc=size*9/20;
    auto* core=lv_obj_create(sun);
    lv_obj_remove_style_all(core);
    lv_obj_set_size(core,disc,disc);
    lv_obj_set_style_radius(core,LV_RADIUS_CIRCLE,0);
    lv_obj_set_style_border_width(core,stroke,0);
    lv_obj_clear_flag(core,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(core);
    // 8 rays: inner radius just outside the disc, outer radius at the edge.
    const float c=size/2.0f, r0=disc/2.0f+stroke+1, r1=size/2.0f-stroke/2.0f;
    static const float dx[8]={1,0.7071f,0,-0.7071f,-1,-0.7071f,0,0.7071f};
    static const float dy[8]={0,0.7071f,1,0.7071f,0,-0.7071f,-1,-0.7071f};
    for(int i=0;i<8;++i){
        auto* line=lv_line_create(sun);
        auto* pts=static_cast<lv_point_precise_t*>(lv_malloc(sizeof(lv_point_precise_t)*2));
        auto v=[](float f){return static_cast<lv_value_precise_t>(f);};
        pts[0].x=v(c+dx[i]*r0);pts[0].y=v(c+dy[i]*r0);pts[1].x=v(c+dx[i]*r1);pts[1].y=v(c+dy[i]*r1);
        lv_line_set_points(line,pts,2);
        lv_obj_add_event_cb(line,[](lv_event_t* e){lv_free(lv_event_get_user_data(e));},LV_EVENT_DELETE,pts);
        lv_obj_set_style_line_width(line,stroke,0);
        lv_obj_set_style_line_rounded(line,true,0);
        lv_obj_clear_flag(line,LV_OBJ_FLAG_CLICKABLE);
    }
    SetSunColor(sun,UiColorForeground());
    return sun;
}

static bool LightIsOn() {
    auto& light = Frontlight::GetInstance();
    return light.cct() != FrontlightCct::kOff && light.target_brightness() > 0;
}

static void RefreshLightValues() {
    auto& light = Frontlight::GetInstance();
    if(s_ui.light_values[0]) lv_label_set_text_fmt(s_ui.light_values[0], "%u%%", unsigned(light.target_brightness()));
    if(s_ui.light_values[1]) lv_label_set_text_fmt(s_ui.light_values[1], "%u%%", unsigned(light.warmth()));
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
    for (auto* label : {s_ui.light_title, s_ui.light_status}) {
        lv_obj_set_style_text_color(label, on ? UiColorBackground() : UiColorForeground(), 0);
    }
    lv_label_set_text(s_ui.light_status, on ? "On" : "Off");
    SetSunColor(s_ui.light_icon,on?UiColorBackground():UiColorForeground());
}

static void LightChanged(lv_event_t* event) {
    auto& light = Frontlight::GetInstance();
    const auto code = lv_event_get_code(event);
    if (code == LV_EVENT_VALUE_CHANGED) {
        auto* slider = static_cast<lv_obj_t*>(lv_event_get_target(event));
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
    auto* dual = dynamic_cast<DualNetworkBoard*>(&Board::GetInstance());
    return dual == nullptr || dual->GetNetworkType() == NetworkType::WIFI;
}

static void RefreshPager() {
    if(!s_ui.pager) return;
    const bool enabled=BlePageTurnerGetSnapshot().enabled;
    if(s_ui.pager_enabled==static_cast<int>(enabled)) return;
    s_ui.pager_enabled=enabled;
    lv_obj_set_style_bg_color(s_ui.pager,enabled?UiColorForeground():QuickTile(),0);
    lv_obj_set_style_text_color(s_ui.pager_label,enabled?UiColorBackground():UiColorForeground(),0);
    lv_obj_set_style_text_color(s_ui.pager_icon,enabled?UiColorBackground():UiColorForeground(),0);
}
static void TogglePager(lv_event_t*) {
    if(!BlePageTurnerSetEnabled(!BlePageTurnerGetSnapshot().enabled)) ScreenShowToast("Pager unavailable");
    RefreshPager();
}
static void RefreshWifi(lv_timer_t*) {
    if (!s_ui.root) {
        return;
    }
    RefreshPager();
    const bool cellular = !WifiNetworkSelected();
    auto* wifi = cellular ? nullptr : &WifiStation::GetInstance();
    const bool enabled = cellular ? NetworkCellularIsEnabled() : wifi->IsUserEnabled();
    const auto switch_state = cellular ? NetworkCellularGetSwitchState() : NetworkWifiGetSwitchState();
    ScreenFrontlightWifiState state = ScreenFrontlightWifiState::Off;
    if (NetworkSwitchBusy(switch_state)) {
        state = ScreenFrontlightWifiState::Switching;
    } else if (switch_state == NetworkSwitchState::kFailed) {
        state = ScreenFrontlightWifiState::Failed;
    } else if (enabled) {
        if (cellular) {
            const auto status = Board::GetInstance().GetNetworkStatus();
            if (status.phase == NetworkPhase::Ready) {
                state = ScreenFrontlightWifiState::Connected;
            } else if (status.phase == NetworkPhase::Connecting) {
                state = ScreenFrontlightWifiState::Connecting;
            } else {
                state = ScreenFrontlightWifiState::Disconnected;
            }
        } else {
            wifi_mode_t mode = WIFI_MODE_NULL;
            if (esp_wifi_get_mode(&mode) == ESP_OK && (mode & WIFI_MODE_AP) != 0) {
                state = ScreenFrontlightWifiState::AccessPoint;
            } else if (wifi->IsConnected()) {
                state = ScreenFrontlightWifiState::Connected;
            } else {
                state = wifi->IsLinkInProgress() ? ScreenFrontlightWifiState::Connecting
                                                : ScreenFrontlightWifiState::Disconnected;
            }
        }
    }
    // 网络状态不变时不改对象，避免周期性触发墨水屏刷新。
    if (state == s_ui.wifi_state) {
        return;
    }
    s_ui.wifi_state = state;
    const char* status[] = {LangString_QUICK_SWITCHING,   LangString_QUICK_FAILED,    LangString_QUICK_DISABLED,
                            LangString_QUICK_ENABLED,     LangString_QUICK_CONNECTED, LangString_QUICK_CONNECTING,
                            LangString_QUICK_DISCONNECTED};
    lv_label_set_text(s_ui.wifi_status, status[static_cast<int>(state)]);
    // Fixed status lane: text changes must never move or overlap the icon.
    const auto foreground = enabled ? UiColorBackground() : UiColorForeground();
    lv_obj_set_style_bg_color(s_ui.wifi, enabled ? UiColorForeground() : QuickTile(), 0);
    for (auto* label : {s_ui.wifi_icon, s_ui.wifi_title, s_ui.wifi_status}) {
        lv_obj_set_style_text_color(label, foreground, 0);
    }

    lv_obj_set_state(s_ui.wifi, LV_STATE_DISABLED, !cellular && NetworkSwitchBusy(switch_state));
}

static void ToggleWifi(lv_event_t*) {
    if (WifiNetworkSelected()) {
        NetworkWifiToggle();
    } else if (!ScreenShowCellularBusy()) {
        NetworkCellularToggle();
    }
    RefreshWifi(nullptr);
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
    lv_label_set_text_fmt(s_ui.refresh_interval,"Every %d",EpdGetFullRefreshCount());
}
static void SelectProfile(lv_event_t* e) {
    if(!EpdSetRefreshProfile(static_cast<EpdRefreshProfile>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)))))
        ScreenShowToast("Refresh unavailable");
    RefreshScreenControls();
}
static void CycleInterval(lv_event_t*) {
    const int current=EpdGetFullRefreshCount();
    for(int i=0;i<kEpdFullRefreshOptionCount;++i)
        if(kEpdFullRefreshOptions[i]==current){
            EpdSetFullRefreshCount(kEpdFullRefreshOptions[(i+1)%kEpdFullRefreshOptionCount]);
            char msg[48];std::snprintf(msg,sizeof(msg),"Full refresh: %d pages",EpdGetFullRefreshCount());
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
// All four glyphs exist in the bundled Font Awesome font. Use the same
// measured font and a dedicated icon/status lane, not differently sized masks.
static lv_obj_t* QuickGlyph(lv_obj_t* parent,const char* glyph,int x,int y,int w,int h){
    auto* slot=Box(parent,x,y,w,h);
    lv_obj_clear_flag(slot,LV_OBJ_FLAG_CLICKABLE);
    auto* icon=Label(slot,glyph);
    lv_obj_set_style_text_font(icon,&font_awesome_30_1,0);
    lv_obj_set_style_text_color(icon,UiColorForeground(),0);
    const int scale=std::clamp<int>(std::min(w,h)*256/54,256,384);
    lv_obj_set_style_transform_pivot_x(icon,LV_PCT(50),0);
    lv_obj_set_style_transform_pivot_y(icon,LV_PCT(50),0);
    lv_obj_set_style_transform_scale(icon,scale,0);
    lv_obj_center(icon);
    return icon;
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
    lv_obj_set_style_pad_all(slider,std::max(6,height*3/4),LV_PART_KNOB);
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

void ScreenFrontlightShow() {
    if (!HomeIconDecoderReady()) {
        return;
    }
    if (UiInputQuickPanelBlocked() || s_ui.root || (BOARD_HAS_FRONTLIGHT && !Frontlight::GetInstance().initialized())) {
        return;
    }
    auto* root = Box(lv_layer_top(), 0, 0, LV_HOR_RES, LV_VER_RES);
    s_ui.root = root;
    s_window_modal.Bind(root, [](void*) { ScreenFrontlightHide(); });
    lv_obj_add_event_cb(
        root,
        [](lv_event_t*) {
            if (s_ui.timer) {
                lv_timer_delete(s_ui.timer);
            }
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
    const bool home_settings=s_home_settings&&ScreenIsHome()&&LV_VER_RES>LV_HOR_RES;
    const int settings_h=home_settings?seg_h+gap:0;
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
    // Monoleaf 1.5.0: Sharp UI text keeps the panel anti-aliased; off, the whole panel updates in fast black/white.
    EpdSetContentRole(panel, MonoleafUiAntialias() ? EpdContentRole::ApplicationImage : EpdContentRole::FastMonochrome);
    // The status bar is created after the card so it draws on top of it.
    const auto status = ScreenCreateStatusBar(root);
    s_ui.panel_status_label = status.status_label;
    lv_obj_set_style_bg_opa(status.bar, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(lv_obj_get_parent(status.network_label),LV_OBJ_FLAG_HIDDEN);
    auto* battery_group=lv_obj_get_parent(status.battery_label);
    lv_obj_add_flag(battery_group,LV_OBJ_FLAG_FLOATING);
    lv_obj_align(battery_group,LV_ALIGN_RIGHT_MID,-margin,0);
    lv_obj_set_style_text_font(status.status_label,UiFont(UiFontRole::TitleEmphasis),0);
    lv_obj_set_style_text_align(status.status_label,LV_TEXT_ALIGN_LEFT,0);
    lv_obj_align(status.status_label,LV_ALIGN_LEFT_MID,margin,0);
    if (auto* display = LVAdapterDisplay::Instance()) {
        display->UpdateStatusBar(true);
    }

    // Row 1: five square-cornered tiles, icon above a caption.
    const int w=std::max(1,(width-2*margin-4*gap)/5);
    auto x=[&](int i){return margin+i*(w+gap);};
    const auto* caption=UiFont(UiFontRole::CaptionEmphasis);
    const int caption_lane=caption->line_height+UiSy(8);
    const int icon_lane=std::max(1,tile_h-caption_lane);
    const int icon_px=std::min<int>(icon_lane*3/5,UiSx(26));
    s_ui.wifi=Tile(panel,x(0),top,w,tile_h,ToggleWifi);
    s_ui.wifi_icon=QuickGlyph(s_ui.wifi,WifiNetworkSelected()?FONT_AWESOME_WIFI:FONT_AWESOME_SIGNAL,0,UiSy(4),w,icon_lane);
    s_ui.wifi_title=TileCaption(s_ui.wifi,WifiNetworkSelected()?"Wi-Fi":"Mobile",w,caption_lane);
    s_ui.wifi_status=Label(s_ui.wifi,"");
    lv_obj_add_flag(s_ui.wifi_status,LV_OBJ_FLAG_HIDDEN);  // state is shown by the fill
    s_ui.pager=Tile(panel,x(1),top,w,tile_h,TogglePager);
    s_ui.pager_icon=QuickGlyph(s_ui.pager,FONT_AWESOME_BLUETOOTH,0,UiSy(4),w,icon_lane);
    s_ui.pager_label=TileCaption(s_ui.pager,"Remote",w,caption_lane);
    if(BOARD_HAS_FRONTLIGHT){
        s_ui.light_switch=Tile(panel,x(2),top,w,tile_h,ToggleLight);
        s_ui.light_icon=SunIcon(s_ui.light_switch,icon_px);
        lv_obj_align(s_ui.light_icon,LV_ALIGN_TOP_MID,0,UiSy(4)+(icon_lane-icon_px)/2);
        s_ui.light_title=TileCaption(s_ui.light_switch,"Light",w,caption_lane);
        s_ui.light_status=Label(s_ui.light_switch,"");
        lv_obj_add_flag(s_ui.light_status,LV_OBJ_FLAG_HIDDEN);
    }
    auto* interval=Tile(panel,x(3),top,w,tile_h,CycleInterval);
    QuickGlyph(interval,FONT_AWESOME_ARROWS_ROTATE,0,UiSy(4),w,icon_lane);
    s_ui.refresh_interval=TileCaption(interval,"",w,caption_lane);
    // 1.0.16 touch lock: closes the panel; hold the Home key to unlock.
    auto* lock=Tile(panel,x(4),top,w,tile_h,[](lv_event_t*){
        lv_async_call([](void*){ScreenFrontlightHide();TouchLockSet(true);},nullptr);
    });
    QuickGlyph(lock,FONT_AWESOME_LOCK,0,UiSy(4),w,icon_lane);
    TileCaption(lock,"Touch",w,caption_lane);

    // Rows 2-3: brightness and warmth, icon | slider | value on one baseline.
    int y=top+tile_h+gap;
    if(BOARD_HAS_FRONTLIGHT){
        auto& light=Frontlight::GetInstance();
        const int content_w=width-2*margin;
        const int icon_w=std::max<int>(40,UiSx(34));
        const int value_w=std::max<int>(64,UiSx(52));
        const int slider_x=icon_w+gap;
        const int slider_w=std::max(1,content_w-slider_x-value_w-gap);
        const int track_h=std::max<int>(10,UiSy(9));
        for(int i=0;i<2;++i,y+=row_h+gap){
            auto* row=Box(panel,margin,y,content_w,row_h);
            lv_obj_clear_flag(row,LV_OBJ_FLAG_CLICKABLE);
            if(i){
                QuickGlyph(row,FONT_AWESOME_MOON,0,0,icon_w,row_h);
            }else{
                auto* sun=SunIcon(row,std::min<int>(row_h*3/5,UiSx(22)));
                lv_obj_align(sun,LV_ALIGN_LEFT_MID,(icon_w-lv_obj_get_style_width(sun,LV_PART_MAIN))/2,0);
            }
            auto* slider=Slider(row,slider_x,(row_h-track_h)/2,slider_w,track_h,
                                i?light.warmth():light.target_brightness(),i!=0);
            if(i)s_ui.warmth=slider;else s_ui.brightness=slider;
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
    const char* names[]={"Clear","Balanced","Fast"};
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
    if(home_settings){
        y+=gap;
        auto* settings=Tile(panel,margin,y,width-2*margin,seg_h,[](lv_event_t*){
            lv_async_call([](void*){if(!ScreenIsHome()||!s_home_settings)return;ScreenFrontlightHide();s_home_settings();},nullptr);
        });
        auto* label=Label(settings,"Settings  >");
        lv_obj_set_style_text_font(label,UiFont(UiFontRole::CaptionEmphasis),0);lv_obj_center(label);
        y+=seg_h;
    }
    // Grab handle: the panel closes with a tap below it or a swipe up.
    auto* handle=Box(panel,(width-UiSx(36))/2,y+(handle_h+gap-5)/2,UiSx(36),5);
    lv_obj_set_style_bg_color(handle,UiColorForeground(),0);
    lv_obj_set_style_bg_opa(handle,LV_OPA_COVER,0);
    lv_obj_set_style_radius(handle,LV_RADIUS_CIRCLE,0);
    lv_obj_clear_flag(handle,LV_OBJ_FLAG_CLICKABLE);

    RefreshScreenControls();
    RefreshWifi(nullptr);
    s_ui.timer = lv_timer_create(RefreshWifi, 1000, nullptr);
    if (auto* display = LVAdapterDisplay::Instance()) {
        display->RequestFullOnNextCommit();
    }
}

void ScreenFrontlightHide() {
    if (!s_ui.root) {
        return;
    }
    SaveLight();
    if (auto* display = LVAdapterDisplay::Instance()) {
        display->RequestFullOnNextCommit();
    }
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
