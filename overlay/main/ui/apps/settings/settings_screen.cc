#include "sysmgmt/update/firmware_update.h"
#include "ui/home/home_minimal.h"
#include "ui/home/monoleaf_fonts.h"
#include "ui/home/monoleaf_ui.h"
#include "infra/monoleaf_status_prefs.h"
#include "ui/common/drawing/adapter/lv_adapter_display.h"
#include "ui/common/drawing/adapter/monoleaf_frame_hold.h"
#include "infra/monoleaf_version.h"
#include "ui/apps/settings/settings_kosync_tab.h"
#include "business/reader/monoleaf_kosync.h"
#include "business/reader/book_reader_prefs.h"
#include "business/reader/book_home_snapshot.h"
#include "sysmgmt/tasks/task_executor.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include <atomic>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <esp_log.h>
#include <esp_timer.h>
#include <esp_app_desc.h>
#include "wifi_station.h"
#include "ui/common/drawing/ui_scale.h"
#include "business/telephony/ringtone_preferences.h"
#include "ui/common/runtime/page_lifecycle.h"
#include "ui/common/drawing/font/font_awesome.h"
#include "ui/common/drawing/adapter/epd_refresh.h"
#include "boards/common/display/frontlight.h"
#include "boards/common/board/board.h"
#include "boards/common/bluetooth/ble_page_turner.h"
#include "boards/common/storage/sd_log_writer.h"
#include "business/bluetooth/bluetooth_control.h"
#include "business/network/network_settings.h"
#include "infra/storage/sd_paths.h"
#include "assets/lang_screen.h"
#include "assets/lang_bluetooth.h"
#include "assets/lang_cellular.h"
#include "ui/apps/settings/settings_font_tab.h"
#include "ui/apps/settings/settings_datetime_tab.h"
#include "ui/apps/settings/settings_incoming_tab.h"
#include "ui/apps/settings/settings_test/settings_test_tab.h"
#include "ui/apps/settings/settings_screen.h"
#include "ui/apps/settings/settings_keys.h"
#include "assets/lang_charging.h"
#include "assets/lang_config.h"
#include "ui/apps/settings/settings_icons.h"
#include "ui/apps/settings/settings_tabs.h"
#include "ui/apps/settings/settings_common.h"
#include "ui/apps/settings/settings_conversation_tab.h"
#include "ui/apps/settings/settings_frontlight_tab.h"
#include "ui/apps/settings/settings_log_upload.h"
#include "ui/apps/settings/settings_network_tab.h"
#include "ui/apps/settings/network/network_screen.h"
#include "ui/common/drawing/font/ui_fonts.h"
#include "ui/common/runtime/haptic_feedback.h"
#include "ui/apps/settings/bluetooth/bluetooth_screen.h"
#include "ui/common/widgets/screen_common.h"
#include "ui/common/widgets/screen_layout.h"
#include "ui/common/widgets/screen_text.h"
#include "ui/common/runtime/input/vk_key_handler.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/screen_common_nav.h"

#define TAG "SettingsScreen"
LV_FONT_DECLARE(font_awesome_30_1);

static constexpr const char* kScreenId = "settings";
static constexpr int kIconSize = UiSx(34);  // the first page and the pages inside alike

enum class SettingsTab : int {
    kHome = -1,  // 分组首页
    kWifi = 16,  // Wi-Fi 开关及网络列表
    kFont = 14,
    kScreen = 15,
    kCellular = 0,
    kTheme = 1,
    kLanguage = 2,
    kHaptic = 3,
    kIncomingCall = 17,  // 来电与短信通知
    kPower = 4,
    kFrontlight = 5,
    kConversation = 6,
    kBluetooth = 7,
    kPager = 12,  // BLE 翻页器
    kKeys = 13,   // 按键与手势
    kDateTime = 11,  // 日期与时间
    kTest = 8,
    kLog = 9,
    kAbout = 10,     // 关于始终放最后
    kSoftwareUpdate = 19,
    kKosync = 18,    // Monoleaf: KOReader Sync
};

struct SettingsTabEntry {
    SettingsTab id;
    const char* const* name; // 指向语言资源槽，切换语言后按需读取
    void (*build)(lv_obj_t*); // 在当前设置内容区构建控件
    void (*reset)(); // 清理本Tab资源，空表示无需独立清理
};

static void BuildWifiPage(lv_obj_t* page);
static lv_obj_t* CreateCellularSettings();
static lv_obj_t* CreateFontSettings();

static const char* s_keys_tab_name = nullptr;
static const char* s_font_tab_name = nullptr;
static const char* s_screen_tab_name = nullptr;
#if METALIO_MINIMAL_UI
void SettingsSoftwareUpdate_Build(lv_obj_t* page);
static const char* s_software_update_name = "Software update";
#endif
static const char* s_kosync_tab_name = "Sync";  // Monoleaf
static constexpr SettingsTabEntry kTabs[] = {
    {SettingsTab::kWifi, &LangString_COMMON_WIFI, BuildWifiPage, SettingsNetworkTab_Reset},
    {SettingsTab::kFont, &s_font_tab_name, SettingsFontTab_Build, SettingsFontTab_Reset},
    {SettingsTab::kScreen, &s_screen_tab_name, SettingsDisplayTab_Build, SettingsFrontlightTab_Reset},
    {SettingsTab::kCellular, &LangString_CELLULAR_NETWORK, SettingsNetworkTab_BuildCellular, SettingsNetworkTab_Reset},
    {SettingsTab::kTheme, &LangString_SETTINGS_TAB_THEME, SettingsThemeTab_Build, SettingsThemeTab_Reset},
    {SettingsTab::kLanguage, &LangString_SETTINGS_TAB_LANGUAGE, SettingsLanguageTab_Build, SettingsLanguageTab_Reset},
    {SettingsTab::kHaptic, &LangString_SETTINGS_TAB_HAPTIC, SettingsHapticTab_Build, SettingsHapticTab_Reset},
#if BOARD_HAS_CELLULAR_VOICE && !CONFIG_PRODUCT_GLOBAL
    {SettingsTab::kIncomingCall, &LangString_SETTINGS_TAB_INCOMING, SettingsIncomingTab_Build, SettingsIncomingTab_Reset},
#endif
    {SettingsTab::kPower, &LangString_SETTINGS_TAB_POWER, SettingsPowerTab_Build, SettingsPowerTab_Reset},
    {SettingsTab::kFrontlight, &LangString_SETTINGS_TAB_FRONTLIGHT, SettingsFrontlightTab_Build, SettingsFrontlightTab_Reset},
    {SettingsTab::kConversation, &LangString_SETTINGS_TAB_CONVERSATION, SettingsConversationTab_Build, SettingsConversationTab_Reset},
    {SettingsTab::kBluetooth, &LangString_SETTINGS_TAB_BLUETOOTH, BluetoothScreen::BuildInto, BluetoothScreen::ResetUi},
    {SettingsTab::kPager, &LangString_SETTINGS_PAGER, SettingsPagerTab_Build, SettingsPagerTab_Reset},
    {SettingsTab::kKeys, &s_keys_tab_name, SettingsKeysBuild, nullptr},
    {SettingsTab::kDateTime, &LangString_SETTINGS_TAB_DATETIME, SettingsDateTimeTab_Build, SettingsDateTimeTab_Reset},
    {SettingsTab::kTest, &LangString_SETTINGS_TAB_TEST, SettingsTestTab_Build, nullptr},
    {SettingsTab::kLog, &LangString_SETTINGS_TAB_LOG, SettingsLogTab_Build, SettingsLogTab_Reset},
    {SettingsTab::kKosync, &s_kosync_tab_name, SettingsKosyncTab_Build, SettingsKosyncTab_Reset},
#if METALIO_MINIMAL_UI
    {SettingsTab::kSoftwareUpdate, &s_software_update_name, SettingsSoftwareUpdate_Build, SettingsAboutTab_Reset},
#endif
    {SettingsTab::kAbout, &LangString_SETTINGS_TAB_ABOUT, SettingsAboutTab_Build, SettingsAboutTab_Reset},
};
static constexpr int kTabCount = sizeof(kTabs) / sizeof(kTabs[0]);
static_assert(kTabs[kTabCount - 1].id == SettingsTab::kAbout, "about tab must be last");

struct SettingsShellUi {
    lv_obj_t* wifi_controls = nullptr;  // 仅在 Wi-Fi 列表显示的开关与连接方式
    lv_obj_t* wifi_hint = nullptr;  // 无线网络不可用时的说明
    bool wifi_shown = false;  // Wi-Fi 扫描面板是否已接入
    lv_obj_t* title = nullptr;  // 当前页面的居中标题
    lv_obj_t* back = nullptr;  // 子页返回按钮
    lv_coord_t home_offset = 0;  // 返回设置首页时恢复的位置
    lv_obj_t* content_page = nullptr;  // 首页和独立功能页共用的内容容器
    int atelier_category = -1;
    int active_tab = -1;  // -1 为设置首页，其余为功能表索引
    bool content_built = false;  // 当前功能已构建，离开时须清理
};

static SettingsShellUi s_ui;
static UiPageLifecycle s_page_lifecycle;
static SettingsTab s_pending_tab = SettingsTab::kHome;
static int s_pending_category = -1;  // Monoleaf: page of rows to open in place of the first one
static lv_obj_t* s_settings_scr = nullptr;

static void RefreshWifiPanel() {
    if (s_ui.active_tab < 0 || kTabs[s_ui.active_tab].id != SettingsTab::kWifi || !s_ui.wifi_hint) {
        return;
    }
    const bool wifi = std::strcmp(SettingsNetworkTab_CurrentName(), LangString_COMMON_WIFI) == 0;
    const bool enabled = wifi && WifiStation::GetInstance().IsUserEnabled();
    if (enabled && s_ui.wifi_shown) {
        return;
    }
    if (enabled && NetworkScreen::BuildSettings(s_ui.content_page)) {
        s_ui.wifi_shown = true;
        lv_obj_add_flag(s_ui.wifi_hint, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (!enabled && s_ui.wifi_shown) {
        SettingsScreen::SetWifiDetail(nullptr);
        NetworkScreen::CloseSettings();
        s_ui.wifi_shown = false;
    }
    if (!wifi) {
        lv_obj_add_flag(s_ui.wifi_hint, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    const char* hint = enabled ? (LangString_SETTINGS_PREPARING_NETWORK)
                               : (LangString_SETTINGS_WI_FI_IS_OFF);
    if (std::strcmp(lv_label_get_text(s_ui.wifi_hint), hint) != 0) {
        lv_label_set_text(s_ui.wifi_hint, hint);
    }
    lv_obj_clear_flag(s_ui.wifi_hint, LV_OBJ_FLAG_HIDDEN);
}

static void BuildWifiPage(lv_obj_t* page) {
    auto* controls = SettingsCreateListGroup(page);
    s_ui.wifi_controls = controls;
    SettingsNetworkTab_BuildWifi(controls);
    s_ui.wifi_shown = false;
    s_ui.wifi_hint = lv_label_create(page);
    lv_label_set_text(s_ui.wifi_hint, "");
    lv_obj_set_width(s_ui.wifi_hint, lv_pct(100));
    lv_label_set_long_mode(s_ui.wifi_hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(s_ui.wifi_hint, UiFont(UiFontRole::Caption), 0);
    RefreshWifiPanel();
}

static void ShowHome();

static int TabIndexOf(SettingsTab id) {
    for (int i = 0; i < kTabCount; ++i) {
        if (kTabs[i].id == id) {
            return i;
        }
    }
    return 0;
}

static ScreenFactory FactoryForTab(SettingsTab id) {
    if (id == SettingsTab::kCellular) {
        return CreateCellularSettings;
    }
    if (id == SettingsTab::kFont) {
        return CreateFontSettings;  // Monoleaf: Back from Get fonts
    }
    if (id == SettingsTab::kWifi) {
        return SettingsScreen::CreateNetwork;
    }
    if (id == SettingsTab::kKeys) {
        return SettingsScreen::CreateKeys;
    }
    if (id == SettingsTab::kPager) {
        return SettingsScreen::CreatePager;
    }
    if (id == SettingsTab::kBluetooth) {
        return SettingsScreen::CreateBluetooth;
    }
    if (id == SettingsTab::kSoftwareUpdate) {
        return SettingsScreen::CreateSoftwareUpdate;
    }
    if (id == SettingsTab::kTest) {
        return SettingsScreen::CreateTest;
    }
    return SettingsScreen::Create;
}

static void ResetTab(SettingsTab id) {
    if (id == SettingsTab::kWifi) {
        NetworkScreen::CloseSettings();
        s_ui.wifi_hint = nullptr;
        s_ui.wifi_controls = nullptr;
        s_ui.wifi_shown = false;
    }
    for (const auto& tab : kTabs) {
        if (tab.id == id && tab.reset != nullptr) {
            tab.reset();
            return;
        }
    }
}

static void BuildTab(SettingsTab id) {
    lv_obj_t* page = s_ui.content_page;
    if (page == nullptr) {
        return;
    }
    for (const auto& tab : kTabs) {
        if (tab.id == id) {
            tab.build(page);
            break;
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(page); ++i) {
        auto* child = lv_obj_get_child(page, i);
        if (lv_obj_check_type(child, &lv_label_class)) {
            lv_obj_set_width(child, LV_PCT(100));
            lv_label_set_long_mode(child, LV_LABEL_LONG_WRAP);
        }
    }
    s_ui.content_built = true;
}

static void CancelDisplayRest();

static void TearDownActiveTab() {
    CancelDisplayRest();
    if (s_ui.content_page == nullptr || !s_ui.content_built || s_ui.active_tab < 0 || s_ui.active_tab >= kTabCount) {
        return;
    }
    const SettingsTab id = kTabs[s_ui.active_tab].id;
    if (id == SettingsTab::kBluetooth) {
        BluetoothScreen::OnDeactivated();
    }
    ResetTab(id);
    lv_obj_clean(s_ui.content_page);
    s_ui.content_built = false;
}

static void AtelierTitle(const char* title);

// Monoleaf: from the tap (or from opening the screen) to the page on the panel.
static int64_t s_page_from_us = 0;
static void LogPageSeen() {
    s_page_lifecycle.CancelDetails();
    s_page_lifecycle.DeferDetails([] {
        ESP_LOGI(TAG, "perf page seen_ms=%d render_ms=%d/%d drawn_ms=%d",
                 static_cast<int>((esp_timer_get_time() - s_page_from_us) / 1000), frame_hold::RenderMs(), frame_hold::CopyMs(),
                 static_cast<int>((frame_hold::drawn_us.load() - s_page_from_us) / 1000));
    });
}
static void PageBuilt(const char* name, int64_t started_us) {
    s_page_from_us = started_us;
    ESP_LOGI(TAG, "perf page %s built_ms=%d", name, static_cast<int>((esp_timer_get_time() - started_us) / 1000));
    if (lv_obj_get_screen(s_ui.content_page) == lv_screen_active()) {
        // Within the open screen the page is complete here; the panel need not wait for more of it.
        frame_hold::SetWhole(true);
        LogPageSeen();
    }
}

static void ShowTab(int index) {
    if (index < 0 || index >= kTabCount) {
        return;
    }
    if (s_ui.content_built && s_ui.active_tab == index) {
        return;
    }

    const int64_t started_us = esp_timer_get_time();
    // The landing/category pages are not active tabs: always clear their children too.
    TearDownActiveTab();
    lv_obj_clean(s_ui.content_page);
    SettingsSetPagedRange(s_ui.content_page, 0, 1);
    s_ui.active_tab = index;
    lv_obj_set_style_pad_row(s_ui.content_page, kSettingsSectionGap, 0);

    lv_obj_clear_flag(s_ui.back, LV_OBJ_FLAG_HIDDEN);
#if METALIO_MINIMAL_UI
    AtelierTitle(*kTabs[index].name);
#else
    SettingsScreen::SetTitle(*kTabs[index].name);
#endif
    lv_obj_scroll_to_y(s_ui.content_page, 0, LV_ANIM_OFF);

    const SettingsTab id = kTabs[index].id;
    BuildTab(id);
    lv_obj_update_layout(s_ui.content_page);
    lv_obj_scroll_to_y(s_ui.content_page, 0, LV_ANIM_OFF);
    if (id == SettingsTab::kConversation) {
        SettingsConversationTab_OnActivated();
    }
    if (id == SettingsTab::kBluetooth) {
        BluetoothScreen::OnActivated();
    }
    VkKey_SetScreenFactory(kScreenId, FactoryForTab(id));
    PageBuilt("tab", started_us);
}

static const settings_icons::Stroke* TabIcon(SettingsTab id) {
    using namespace settings_icons;
    switch (id) {
        case SettingsTab::kWifi: return kWifi;
        case SettingsTab::kBluetooth: return kBluetooth;
        case SettingsTab::kCellular: return kSignal;
        case SettingsTab::kPager: return kPager;
        case SettingsTab::kFont: return kFont;
        case SettingsTab::kFrontlight: return kSun;
        case SettingsTab::kHaptic: return kVibrate;
        case SettingsTab::kKeys: return kTap;
        case SettingsTab::kPower: return kPower;
        case SettingsTab::kLanguage: return kGlobe;
        case SettingsTab::kDateTime: return kClock;
        case SettingsTab::kLog: return kLog;
        case SettingsTab::kScreen:
        case SettingsTab::kKosync: return kSync;
        case SettingsTab::kSoftwareUpdate: return kUpdate;
        default: return kInfo;
    }
}

static void DrawIcon(lv_event_t* event) {
    using settings_icons::Stroke;
    lv_area_t area;
    lv_obj_get_coords(lv_event_get_current_target_obj(event), &area);
    auto* layer = lv_event_get_layer(event);
    const int size = lv_area_get_width(&area);
    const int width = std::max(2, size / 15);
    const auto scale = [size](int value) { return (value * size + settings_icons::kGrid / 2) / settings_icons::kGrid; };
    for (const auto* s = static_cast<const Stroke*>(lv_event_get_user_data(event)); s->kind != Stroke::kEnd; ++s) {
        if (s->kind == Stroke::kLine) {
            lv_draw_line_dsc_t line;
            lv_draw_line_dsc_init(&line);
            line.color = UiColorForeground();
            line.width = width;
            line.round_start = line.round_end = true;
            line.p1 = {area.x1 + scale(s->a), area.y1 + scale(s->b)};
            line.p2 = {area.x1 + scale(s->c), area.y1 + scale(s->d)};
            lv_draw_line(layer, &line);
            continue;
        }
        const bool dot = s->kind == Stroke::kDot;
        lv_draw_arc_dsc_t arc;
        lv_draw_arc_dsc_init(&arc);
        arc.color = UiColorForeground();
        arc.center = {area.x1 + scale(s->a), area.y1 + scale(s->b)};
        arc.radius = scale(s->c) + (dot ? 1 : width / 2);  // LVGL draws a stroke inwards from its radius
        arc.width = dot ? arc.radius : width;
        arc.start_angle = dot ? 0 : s->d;
        arc.end_angle = dot ? 360 : s->e;
        arc.rounded = !dot;
        lv_draw_arc(layer, &arc);
    }
}

static void AddIcon(lv_obj_t* row, const settings_icons::Stroke* strokes, int size) {
    auto* icon = lv_obj_create(row);
    lv_obj_remove_style_all(icon);
    lv_obj_set_size(icon, size, size);
    lv_obj_clear_flag(icon, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
    lv_obj_add_event_cb(icon, DrawIcon, LV_EVENT_DRAW_MAIN, const_cast<settings_icons::Stroke*>(strokes));
    lv_obj_move_to_index(icon, 0);
}

static void OnHomeRowClicked(lv_event_t* event) {
    s_ui.home_offset = lv_obj_get_scroll_y(s_ui.content_page);
    const int index = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
    // Defer navigation so the clicked row survives its event dispatch.
    lv_async_call([](void* arg) {
        if (!s_ui.content_page) return;
        ShowTab(static_cast<int>(reinterpret_cast<intptr_t>(arg)));
    }, reinterpret_cast<void*>(static_cast<intptr_t>(index)));
}

static void CreateHomeRow(lv_obj_t* parent, SettingsTab id) {
    if (id == SettingsTab::kCellular && !NetworkSettingsSupportsCellular()) {
        return;
    }
    if (id == SettingsTab::kFrontlight && !BOARD_HAS_FRONTLIGHT) {
        return;
    }
    const int index = TabIndexOf(id);
    const char* name = *kTabs[index].name;
    char summary[SD_FILE_NAME_CAPACITY] = {};
    switch (id) {
        case SettingsTab::kWifi: {
            const auto ssid = WifiStation::GetInstance().GetSsid();
            std::snprintf(summary, sizeof(summary), "%s", !WifiStation::GetInstance().IsConnected() || ssid.empty() ? LangString_SETTINGS_NOT_CONNECTED : ssid.c_str());
            break;
        }
        case SettingsTab::kCellular:
            std::snprintf(summary, sizeof(summary), "%s",
                          NetworkCellularIsEnabled() && Board::GetInstance().IsNetworkReady()
                              ? LangString_QUICK_CONNECTED : LangString_SETTINGS_NOT_CONNECTED);
            break;
        case SettingsTab::kBluetooth: {
            const auto mode = BluetoothCurrentMode();
            const char* text = mode == BtMode::kMode1 ? "Built-in speaker" :
                mode == BtMode::kMode2 ? (BluetoothConnectionState()==ConnState::kConnected?"Connected":"Bluetooth audio") :
                LangString_COMMON_UNKNOWN;
            std::snprintf(summary, sizeof(summary), "%s", text);
            break;
        }
        case SettingsTab::kPager: {
            const auto pager = BlePageTurnerGetSnapshot();
            std::snprintf(summary, sizeof(summary), "%s", pager.state == BlePageTurnerState::kConnected
                ? BlePageTurnerModelName(pager.target_model) : LangString_SETTINGS_NOT_CONNECTED);
            break;
        }
        case SettingsTab::kTheme:
            std::snprintf(summary, sizeof(summary), "%s", SettingsThemeTab_CurrentName());
            break;
        case SettingsTab::kFont:
            std::snprintf(summary, sizeof(summary), "%s", UiFontFile()[0] ? UiFontFile() : LangString_SETTINGS_FONT_DEFAULT_FONT);
            break;
        case SettingsTab::kFrontlight:
            if (Frontlight::GetInstance().cct() == FrontlightCct::kOff) {
                std::snprintf(summary, sizeof(summary), "%s", LangString_SETTINGS_LOG_OFF);
            } else {
                std::snprintf(summary, sizeof(summary), "%u%%", Frontlight::GetInstance().target_brightness());
            }
            break;
        case SettingsTab::kScreen: {
            const char* names[] = {LangString_SETTINGS_SCREEN_REFRESH_CLEAR, LangString_SETTINGS_SCREEN_REFRESH_BALANCED,
                                   LangString_SETTINGS_SCREEN_REFRESH_FAST};
            std::snprintf(summary, sizeof(summary), "%s", names[std::clamp(static_cast<int>(EpdGetRefreshProfile()), 0, 2)]);
            break;
        }
        case SettingsTab::kHaptic:
            std::snprintf(summary, sizeof(summary), "%s", HapticIsEnabled() ? LangString_SETTINGS_LOG_ON : LangString_SETTINGS_LOG_OFF);
            break;
#if BOARD_HAS_CELLULAR_VOICE && !CONFIG_PRODUCT_GLOBAL
        case SettingsTab::kIncomingCall: {
            const std::string selected = RingtoneEffectiveSelected();
            std::snprintf(summary, sizeof(summary), "%s",
                          selected.empty() ? LangString_SETTINGS_INCOMING_NONE
                                           : RingtoneDisplayName(selected).c_str());
            break;
        }
#endif
        case SettingsTab::kLog:
            std::snprintf(summary, sizeof(summary), "%s", SdLogWriter_IsEnabled() ? LangString_SETTINGS_LOG_ON : LangString_SETTINGS_LOG_OFF);
            break;
        case SettingsTab::kLanguage:
            std::snprintf(summary, sizeof(summary), "%s", LangString_SETTINGS_ENGLISH);
            break;
        case SettingsTab::kKosync:
            std::snprintf(summary, sizeof(summary), "%s",
                          KosyncLoadConfig().enabled ? LangString_SETTINGS_LOG_ON : LangString_SETTINGS_LOG_OFF);
            break;
        default:
            break;
    }
    auto* row = SettingsCreateListRow(parent, name, summary, OnHomeRowClicked, index);
    AddIcon(row, TabIcon(id), kIconSize);
}

static void ShowHome();
static void ShowAtelierCategory(int cat);
static const char* const kAtelierCategories[]={"Display","Buttons","Sync","Import","System","Connections","Software update"};
static void OnAtelierCategory(lv_event_t* e) {
    lv_async_call([](void* arg){
        const int cat=static_cast<int>(reinterpret_cast<intptr_t>(arg));
        if(!s_ui.content_page)return;
        if(cat==6){s_ui.atelier_category=-1;ShowTab(TabIndexOf(SettingsTab::kSoftwareUpdate));return;}
        if(cat==3){MlOpenTab(MlTab::Transfer);return;}
        if(cat==2){s_ui.atelier_category=-1;ShowTab(TabIndexOf(SettingsTab::kKosync));return;}
        ShowAtelierCategory(cat);
    },lv_event_get_user_data(e));
}
// The page of rows a setting is on; -1 for the settings that are on the first page.
static int CategoryOfTab(SettingsTab id){
    switch(id){
        case SettingsTab::kScreen: case SettingsTab::kFont: case SettingsTab::kFrontlight: return 0;
        case SettingsTab::kKeys: case SettingsTab::kHaptic: return 1;
        case SettingsTab::kAbout: case SettingsTab::kPower: case SettingsTab::kDateTime: case SettingsTab::kLanguage:
        case SettingsTab::kLog: return 4;
        case SettingsTab::kWifi: case SettingsTab::kBluetooth: case SettingsTab::kPager: case SettingsTab::kCellular: return 5;
        default: return -1;
    }
}
// Back from a screen opened on such a page (Import, Front buttons) returns to that page, not to the first one.
template<int kCategory> static lv_obj_t* CreateOnCategory(){
    s_pending_category=kCategory;
    return SettingsScreen::Create();
}
static constexpr ScreenFactory kCategoryFactories[]={CreateOnCategory<0>,CreateOnCategory<1>,SettingsScreen::Create,
    SettingsScreen::Create,CreateOnCategory<4>,CreateOnCategory<5>};
static void AtelierTitle(const char* title){
    SettingsScreen::SetTitle(title);
    lv_obj_set_style_text_font(s_ui.title,MlFont(MlText::Page),0);
    lv_obj_set_width(s_ui.title,LV_HOR_RES-UiSx(70));
    lv_obj_set_style_text_align(s_ui.title,LV_TEXT_ALIGN_LEFT,0);
    lv_obj_align(s_ui.title,LV_ALIGN_LEFT_MID,UiSx(52),0);
    lv_obj_clear_flag(s_ui.back,LV_OBJ_FLAG_HIDDEN);
}
static void AtelierGroup(lv_obj_t* group){
    lv_obj_set_style_radius(group,0,0);
    lv_obj_set_style_border_width(group,0,0);
}
// Real settings only: do not expose VCOM as a cosmetic contrast slider.
static void DisplayRefreshChoice(lv_event_t* e){
    const auto value=static_cast<EpdRefreshProfile>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if(EpdSetRefreshProfile(value)){
        auto* row=lv_obj_get_parent(lv_event_get_current_target_obj(e));
        for(uint32_t i=0;i<lv_obj_get_child_count(row);++i){
            auto* button=lv_obj_get_child(row,i);
            const bool active=button==lv_event_get_current_target_obj(e);
            lv_obj_set_style_bg_color(button,active?UiColorForeground():UiColorBackground(),0);
            lv_obj_set_style_text_color(lv_obj_get_child(button,0),active?UiColorBackground():UiColorForeground(),0);
        }
    }else ScreenShowToast("Refresh profile unavailable.");
}
static void DisplayFullRefreshChoice(lv_event_t* e){
    const int value=static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if(!EpdSetFullRefreshCount(value)){
        ScreenShowToast("Full refresh interval unavailable.");
        return;
    }
    auto* selected=lv_event_get_current_target_obj(e);
    auto* row=lv_obj_get_parent(selected);
    for(uint32_t i=0;i<lv_obj_get_child_count(row);++i){
        auto* button=lv_obj_get_child(row,i);
        const bool active=button==selected;
        lv_obj_set_style_bg_color(button,active?UiColorForeground():UiColorBackground(),0);
        lv_obj_set_style_text_color(lv_obj_get_child(button,0),active?UiColorBackground():UiColorForeground(),0);
    }
}
// -1 = Crisp (black/white text, short waveform); 0..2 = smooth text with that anti-aliasing strength.
static void DisplayTextLook(lv_event_t* e){
    const int look=static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    BookReaderPrefsSetAntialias(look>=0);
    if(look>=0)BookReaderPrefsSetTextValue(BookTextOption::AaStrength,look);
    auto* selected=lv_event_get_current_target_obj(e);
    auto* row=lv_obj_get_parent(selected);
    for(uint32_t i=0;i<lv_obj_get_child_count(row);++i){
        auto* button=lv_obj_get_child(row,i);
        const bool active=button==selected;
        lv_obj_set_style_bg_color(button,active?UiColorForeground():UiColorBackground(),0);
        lv_obj_set_style_text_color(lv_obj_get_child(button,0),active?UiColorBackground():UiColorForeground(),0);
    }
}
static void DisplayBatteryPercent(lv_event_t* e){
    const bool show=lv_obj_has_state(lv_event_get_current_target_obj(e),LV_STATE_CHECKED);
    MonoleafSetShowBatteryPercent(show);
    if(auto* display=LVAdapterDisplay::Instance()){
        // Apply now on this screen's status bar; other screens pick it up when they open.
        if(auto* label=display->GetBoundStatusBar().battery_pct_label;label&&lv_obj_is_valid(label)){
            if(!show)lv_label_set_text(label,"");
            else{
                int level=0;bool charging=false,discharging=false;
                if(Board::GetInstance().GetBatteryLevel(level,charging,discharging))lv_label_set_text_fmt(label,"%d%%",level);
            }
        }
    }
}
static void DisplayUiAntialias(lv_event_t* e){
    MonoleafSetUiAntialias(lv_obj_has_state(lv_event_get_current_target_obj(e),LV_STATE_CHECKED));
    // Redraw everything: the display picks grey or black/white again at the start of the next frame.
    lv_obj_invalidate(lv_screen_active());
    lv_obj_invalidate(lv_layer_top());
}
static void DisplayImageDither(lv_event_t* e){
    MonoleafSetImageDither(lv_obj_has_state(lv_event_get_current_target_obj(e),LV_STATE_CHECKED));
    // Pictures on this screen and the ones below it are redrawn with the new setting.
    lv_obj_invalidate(lv_screen_active());
    lv_obj_invalidate(lv_layer_top());
}
static void DisplayImages(lv_event_t* e){
    BookReaderPrefsSetInlineImages(lv_obj_has_state(lv_event_get_current_target_obj(e),LV_STATE_CHECKED)?1:0);
}
static lv_obj_t* DisplayChoice(lv_obj_t* row,const char* text,bool active,lv_event_cb_t cb,int value){
    auto* button=MlPillButton(row,text,active,46,cb,reinterpret_cast<void*>(static_cast<intptr_t>(value)));
    lv_obj_set_width(button,0);lv_obj_set_flex_grow(button,1);
    lv_obj_set_style_pad_hor(button,MlD(4),0);
    lv_obj_set_style_text_font(lv_obj_get_child(button,0),MlFont(MlText::BodyBold),0);
    return button;
}
static void SelectLibraryView(lv_event_t* e){
    MonoleafSetLibraryList(reinterpret_cast<intptr_t>(lv_event_get_user_data(e))!=0);
    auto* selected=lv_event_get_current_target_obj(e);
    auto* row=lv_obj_get_parent(selected);
    for(uint32_t i=0;i<lv_obj_get_child_count(row);++i){
        auto* button=lv_obj_get_child(row,i);
        const bool active=button==selected;
        lv_obj_set_style_bg_color(button,active?UiColorForeground():UiColorBackground(),0);
        lv_obj_set_style_text_color(lv_obj_get_child(button,0),active?UiColorBackground():UiColorForeground(),0);
    }
}
static std::atomic<bool> s_home_style_saving{false};
static void SelectHomeStyle(lv_event_t* e){
    const auto style=static_cast<HomeStyle>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if(s_home_style_saving.exchange(true)){ScreenShowToast("Saving. Try again.");return;}
    if(!TaskExecutor::Schedule([style]{
        const bool ok=BookHomeSnapshotSaveHomeStyle(style);
        s_home_style_saving.store(false);
        ScreenLvAsync([](void* arg){
            if(arg)HomeMinimal_OnStyleChanged();
            if(s_ui.content_page&&s_ui.atelier_category==0&&lv_obj_get_screen(s_ui.content_page)==lv_screen_active())
                ShowAtelierCategory(0);
            ScreenShowToast(arg?"Home layout saved":"Could not save Home layout");
        },reinterpret_cast<void*>(static_cast<intptr_t>(ok)));
    },TaskDomain::Storage)){
        s_home_style_saving.store(false);ScreenShowToast("Could not save Home layout");
    }
}
static void DisplayHomeLayout(lv_obj_t* page){
    auto* appearance=SettingsCreateSection(page,"Home layout");
    auto* choices=MlRow(appearance,6);lv_obj_set_width(choices,LV_PCT(100));
    const auto style=BookHomeSnapshotHomeStyle();
    const char* names[]={"Minimal","Classic","One book"};
    for(int i=0;i<3;++i){
        DisplayChoice(choices,names[i],style==static_cast<HomeStyle>(i),SelectHomeStyle,i);
    }
    SettingsCreateSectionHint(page,"Minimal hides the status bar and shows recent covers. Classic keeps the original Atelier Home. One book shows only the current cover. Swipe down from the top for quick settings. Front buttons still work in all three.");
}
static void DisplayLibraryView(lv_obj_t* page){
    auto* library=SettingsCreateSection(page,"Library view");
    auto* views=MlRow(library,6);lv_obj_set_width(views,LV_PCT(100));
    DisplayChoice(views,"Covers",!MonoleafLibraryList(),SelectLibraryView,0);
    DisplayChoice(views,"List",MonoleafLibraryList(),SelectLibraryView,1);
    SettingsCreateSectionHint(page,"List shows titles and authors only. Covers shows the book covers.");
}
static void DisplayPreview(lv_obj_t* page){
    auto* preview=MlBox(page,false);
    lv_obj_set_size(preview,LV_PCT(100),MlD(112));lv_obj_set_style_radius(preview,MlD(7),0);
    lv_obj_set_style_border_width(preview,1,0);lv_obj_set_style_border_color(preview,UiColorForeground(),0);
    MlAtelierArt(preview,true,0);
    auto* sample=MlLabel(preview,"A moment of stillness",MlText::Title,MlD(255));lv_obj_set_pos(sample,MlD(12),MlD(12));
    auto* line=MlLabel(preview,"Read clearly.\nRead at your own pace.",MlText::Body,MlD(210),LV_LABEL_LONG_WRAP);lv_obj_set_pos(line,MlD(12),MlD(41));
}
static void DisplayReadingText(lv_obj_t* page){
    auto* reading=SettingsCreateSection(page,"Reading text");
    auto* looks=MlRow(reading,4);lv_obj_set_width(looks,LV_PCT(100));
    const char* look_names[]={"Crisp","Strong","Medium","Light"};
    const int look=BookReaderPrefsAntialias()?std::clamp(BookReaderPrefsTextValue(BookTextOption::AaStrength),0,2):-1;
    for(int i=0;i<4;++i){
        DisplayChoice(looks,look_names[i],look==i-1,DisplayTextLook,i-1);
    }
    SettingsCreateSectionHint(page,"Crisp is pure black and white and turns pages fastest. Strong, Medium and Light smooth the letter edges with grey, which needs a longer refresh.");
}
static void DisplayRefresh(lv_obj_t* page){
    auto* refresh=SettingsCreateSection(page,"Refresh");
    auto* row=MlRow(refresh,4);lv_obj_set_width(row,LV_PCT(100));
    const char* profiles[]={"Fast","Balanced","Clear"};
    const int values[]={2,1,0};
    for(int i=0;i<3;++i){
        const bool active=static_cast<int>(EpdGetRefreshProfile())==values[i];
        DisplayChoice(row,profiles[i],active,DisplayRefreshChoice,values[i]);
    }
    auto* full=SettingsCreateSection(page,"Full refresh (pages)");
    auto* intervals=MlRow(full,4);lv_obj_set_width(intervals,LV_PCT(100));
    for(int count:kEpdFullRefreshOptions){
        char label[12];std::snprintf(label,sizeof(label),"%d",count);
        DisplayChoice(intervals,label,EpdGetFullRefreshCount()==count,DisplayFullRefreshChoice,count);
    }
}
static void DisplayPictures(lv_obj_t* page){
    auto* images=SettingsCreateListGroup(page);
    auto* sharp=SettingsCreateToggle(images,"Sharp UI text",DisplayUiAntialias);
    lv_obj_set_state(sharp,LV_STATE_CHECKED,MonoleafUiAntialias());
    auto* toggle=SettingsCreateToggle(images,"EPUB images",DisplayImages);
    lv_obj_set_state(toggle,LV_STATE_CHECKED,BookReaderPrefsInlineImages()!=0);
    auto* tones=SettingsCreateToggle(images,"Smooth image tones",DisplayImageDither);
    lv_obj_set_state(tones,LV_STATE_CHECKED,MonoleafImageDither());
    auto* battery=SettingsCreateToggle(images,"Battery percentage",DisplayBatteryPercent);
    lv_obj_set_state(battery,LV_STATE_CHECKED,MonoleafShowBatteryPercent());
    SettingsCreateSectionHint(page,"Clear keeps the sharpest detail. Binary changes still use DU; grey text edges and images use a grey waveform when needed. Sharp UI text preserves smooth menu, status and icon edges. Smooth image tones dithers covers, illustrations and wallpapers to the screen's 16 greys, so gradients do not band and dark areas keep their detail; text is never dithered.");
}
static void DisplayMore(lv_obj_t* page){
    auto* group=SettingsCreateListGroup(page);AtelierGroup(group);
    for(auto id:{SettingsTab::kScreen,SettingsTab::kFont,SettingsTab::kFrontlight})CreateHomeRow(group,id);
}
// The page is several screens long. What the first screen shows is made first; the rest follows while the panel draws it.
static constexpr void (*kDisplaySections[])(lv_obj_t*)={DisplayHomeLayout,DisplayLibraryView,DisplayPreview,
    DisplayReadingText,DisplayRefresh,DisplayPictures,DisplayMore};
static constexpr int kDisplaySectionCount=sizeof(kDisplaySections)/sizeof(kDisplaySections[0]);
static constexpr uint32_t kDisplayRestPollMs=30,kDisplayRestLatestMs=1500;
static lv_timer_t* s_display_rest=nullptr;  // sections are still to come
static lv_obj_t* s_display_space=nullptr;   // keeps their place, so that the scroll bar is right from the start
static int s_display_next=0,s_display_space_h=0;
static uint32_t s_display_frames=0,s_display_opened=0;
static void CancelDisplayRest(){
    if(s_display_rest)lv_timer_delete(s_display_rest);
    s_display_rest=nullptr;s_display_space=nullptr;
}
static void BuildDisplayRest(lv_timer_t* timer){
    // The first picture goes to the panel first; without one the page is completed anyway.
    if(timer&&frame_hold::frames.load()==s_display_frames&&lv_tick_elaps(s_display_opened)<kDisplayRestLatestMs)return;
    auto* page=s_ui.content_page;
    const int64_t started_us=esp_timer_get_time();
    if(s_display_space)lv_obj_delete(s_display_space);
    CancelDisplayRest();
    const uint32_t first=lv_obj_get_child_count(page);
    while(s_display_next<kDisplaySectionCount)kDisplaySections[s_display_next++](page);
    lv_obj_update_layout(page);
    auto* top=lv_obj_get_child(page,first);
    auto* last=lv_obj_get_child(page,-1);
    s_display_space_h=lv_obj_get_y(last)+lv_obj_get_height(last)-lv_obj_get_y(top);
    ESP_LOGI(TAG,"perf display rest ms=%d",static_cast<int>((esp_timer_get_time()-started_us)/1000));
}
static void BuildAtelierDisplay(lv_obj_t* page){
    CancelDisplayRest();
    s_display_next=0;
    int bottom=0;
    const int height=lv_obj_get_height(page);
    do{
        kDisplaySections[s_display_next++](page);
        lv_obj_update_layout(page);
        auto* last=lv_obj_get_child(page,-1);
        bottom=lv_obj_get_y(last)+lv_obj_get_height(last);
    }while(s_display_next<kDisplaySectionCount&&bottom<height);
    if(s_display_next==kDisplaySectionCount)return;
    s_display_space=MlBox(page,false);
    lv_obj_set_size(s_display_space,1,s_display_space_h>0?s_display_space_h:height);
    s_display_frames=frame_hold::frames.load();
    s_display_opened=lv_tick_get();
    s_display_rest=lv_timer_create(BuildDisplayRest,kDisplayRestPollMs,nullptr);
    if(!s_display_rest)BuildDisplayRest(nullptr);
}
static void ShowAtelierCategory(int cat){
    if(cat<0||cat>=6)return;
    const int64_t started_us=esp_timer_get_time();
    TearDownActiveTab();lv_obj_clean(s_ui.content_page);
    SettingsSetPagedRange(s_ui.content_page,0,1);
    s_ui.active_tab=-1;s_ui.atelier_category=cat;
    AtelierTitle(kAtelierCategories[cat]);
    auto* group=SettingsCreateListGroup(s_ui.content_page);AtelierGroup(group);
    switch(cat){
        case 0:
            lv_obj_delete(group);
            BuildAtelierDisplay(s_ui.content_page);
            break;
        case 1:
            AddIcon(SettingsCreateListRow(group,"Front buttons · Home","",[](lv_event_t*){
                lv_async_call([](void*){ScreenNavigateTo(HomeMinimal_CreateKeySettings);},nullptr);
            },0),settings_icons::kButtons,kIconSize);
            for(auto id:{SettingsTab::kKeys,SettingsTab::kHaptic})CreateHomeRow(group,id);
            break;
        case 4:
            for(auto id:{SettingsTab::kAbout,SettingsTab::kPower,SettingsTab::kDateTime,SettingsTab::kLanguage,SettingsTab::kLog})CreateHomeRow(group,id);
            break;
        case 5:
            for(auto id:{SettingsTab::kWifi,SettingsTab::kBluetooth,SettingsTab::kPager,SettingsTab::kCellular})CreateHomeRow(group,id);
            AddIcon(SettingsCreateListRow(group,"USB / monoleaf. Drop","",[](lv_event_t*){MlOpenTab(MlTab::Transfer);},0),
                    settings_icons::kUsb,kIconSize);
            break;
    }
    lv_obj_update_layout(s_ui.content_page);lv_obj_scroll_to_y(s_ui.content_page,0,LV_ANIM_OFF);
    VkKey_SetScreenFactory(kScreenId,kCategoryFactories[cat]);
    PageBuilt(kAtelierCategories[cat],started_us);
}
static void ShowHome(){
#if METALIO_MINIMAL_UI
    const int64_t started_us=esp_timer_get_time();
    TearDownActiveTab();lv_obj_clean(s_ui.content_page);
    s_ui.active_tab=-1;s_ui.atelier_category=-1;
    AtelierTitle("Settings");
    auto* banner=MlBox(s_ui.content_page,false);
    lv_obj_set_size(banner,LV_PCT(100),MlD(86));
    MlAtelierFirmwareArt(banner);
    auto* brand=MlLabel(banner,kMlWordmark,MlText::Hero);
    lv_obj_set_pos(brand,MlD(12),MlD(10));
    char edition[64];
    std::snprintf(edition,sizeof(edition),"Atelier %s",MonoleafDisplayVersion(esp_app_get_description()->version).c_str());
    auto* version=MlLabel(banner,edition,MlText::Meta);
    lv_obj_set_pos(version,MlD(12),MlD(43));
    auto* group=SettingsCreateListGroup(s_ui.content_page);AtelierGroup(group);
    const settings_icons::Stroke* icons[]={settings_icons::kSun,settings_icons::kButtons,settings_icons::kSync,
        settings_icons::kImport,settings_icons::kInfo,settings_icons::kWifi,settings_icons::kUpdate};
    constexpr int order[]={5,0,1,2,3,4,6};
    // The version stays here until it is installed, also after Home stopped mentioning it.
    auto update=FirmwareUpdate::GetInstance().Notice().version;
    if(!update.empty())update="New "+MonoleafDisplayVersion(update.c_str());
    // The rows share the height left by the banner, so that the page needs no scrolling.
    lv_obj_update_layout(s_ui.content_page);
    const int left=lv_obj_get_content_height(s_ui.content_page)-MlD(86)-lv_obj_get_style_pad_row(s_ui.content_page,LV_PART_MAIN);
    const int row_height=std::clamp<int>(left/static_cast<int>(sizeof(order)/sizeof(order[0])),MlD(46),MlD(60));
    for(int i:order){
        auto* row=SettingsCreateListRow(group,kAtelierCategories[i],i==6?update.c_str():"",OnAtelierCategory,i);
        lv_obj_set_style_min_height(row,row_height,0);
        if(i==6&&!update.empty())lv_obj_set_style_text_font(lv_obj_get_child(row,1),MlFont(MlText::MetaBold),0);
        AddIcon(row,icons[i],kIconSize);
    }
    lv_obj_update_layout(s_ui.content_page);lv_obj_scroll_to_y(s_ui.content_page,0,LV_ANIM_OFF);
    VkKey_SetScreenFactory(kScreenId,SettingsScreen::Create);
    PageBuilt("Settings",started_us);
#else

    TearDownActiveTab();
    lv_obj_clean(s_ui.content_page);
    s_ui.active_tab = -1;
    lv_obj_set_style_pad_row(s_ui.content_page, UiSy(8), 0);
    SettingsScreen::SetTitle(LangString_HOME_APP_SETTINGS);
#if METALIO_MINIMAL_UI
    lv_obj_set_style_text_font(s_ui.title, MlFont(MlText::Page), 0);
    lv_obj_set_width(s_ui.title, LV_HOR_RES - UiSx(32));
    lv_obj_set_style_text_align(s_ui.title, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_align(s_ui.title, LV_ALIGN_LEFT_MID, UiSx(16), 0);
#endif
    lv_obj_add_flag(s_ui.back, LV_OBJ_FLAG_HIDDEN);
    SettingsCreateSectionTitle(s_ui.content_page, LangString_SETTINGS_CONNECTIONS);
    auto* connections = SettingsCreateListGroup(s_ui.content_page);
    for (auto id : {SettingsTab::kWifi, SettingsTab::kBluetooth, SettingsTab::kCellular, SettingsTab::kPager}) {
        CreateHomeRow(connections, id);
    }
    SettingsCreateSectionTitle(s_ui.content_page, LangString_SETTINGS_DISPLAY);
    auto* display = SettingsCreateListGroup(s_ui.content_page);
#if METALIO_MINIMAL_UI
    // Monoleaf: bỏ "Theme" (kiểu lưới ứng dụng của trang chủ gốc)
    for (auto id : {SettingsTab::kFont, SettingsTab::kFrontlight, SettingsTab::kScreen}) {
#else
    for (auto id : {SettingsTab::kTheme, SettingsTab::kFont, SettingsTab::kFrontlight, SettingsTab::kScreen}) {
#endif
        CreateHomeRow(display, id);
    }
    SettingsCreateSectionTitle(s_ui.content_page, LangString_SETTINGS_PREFERENCES);
    auto* preferences = SettingsCreateListGroup(s_ui.content_page);
#if METALIO_MINIMAL_UI
    SettingsCreateListRow(preferences, "Home buttons", "Atelier", [](lv_event_t*) {
        lv_async_call([](void*) { ScreenNavigateTo(HomeMinimal_CreateKeySettings); }, nullptr);
    }, 0);
#endif
    for (auto id : {
             SettingsTab::kHaptic,
#if BOARD_HAS_CELLULAR_VOICE && !CONFIG_PRODUCT_GLOBAL
             SettingsTab::kIncomingCall,
#endif
#if METALIO_MINIMAL_UI
             SettingsTab::kKeys, SettingsTab::kPower, SettingsTab::kLanguage}) {  // Monoleaf: bỏ "Chat" (AI)
#else
             SettingsTab::kKeys, SettingsTab::kConversation, SettingsTab::kPower, SettingsTab::kLanguage}) {
#endif
        CreateHomeRow(preferences, id);
    }
    SettingsCreateSectionTitle(s_ui.content_page, LangString_SETTINGS_SYSTEM);
    auto* system = SettingsCreateListGroup(s_ui.content_page);
#if METALIO_MINIMAL_UI
    for (auto id : {SettingsTab::kKosync, SettingsTab::kDateTime, SettingsTab::kLog,
                    SettingsTab::kAbout}) {  // Monoleaf: bỏ "Test" (nhà máy)
#else
    for (auto id : {SettingsTab::kDateTime, SettingsTab::kTest, SettingsTab::kLog, SettingsTab::kAbout}) {
#endif
        CreateHomeRow(system, id);
    }
    for (auto* group : {connections, display, preferences, system}) {
#if METALIO_MINIMAL_UI
        lv_obj_set_style_radius(group, 0, 0);
        lv_obj_set_style_border_width(group, 0, 0);
#endif
        lv_obj_set_style_border_width(lv_obj_get_child(group, -1), 0, 0);
    }
    lv_obj_update_layout(s_ui.content_page);
    lv_obj_scroll_to_y(s_ui.content_page, s_ui.home_offset, LV_ANIM_OFF);
    VkKey_SetScreenFactory(kScreenId, SettingsScreen::Create);

#endif
}

static void OnScreenDeleted(lv_event_t* e) {
    if (lv_event_get_target(e) != s_settings_scr) {
        return;
    }
    SettingsLogUpload_Teardown();
    TearDownActiveTab();
    s_ui = {};
    s_settings_scr = nullptr;
}

static bool HandleSettingsBack() {
    ScreenCommon_CancelPendingNavigation();
    if (BluetoothScreen::DismissOverlay()) {
        return true;
    }
    if (s_ui.active_tab >= 0 && kTabs[s_ui.active_tab].id == SettingsTab::kWifi && NetworkScreen::OnVkKey("vk_home")) {
        return true;
    }
    if (s_ui.active_tab >= 0) {
        if (SettingsFontTab_Back()) {
            return true;
        }
        if (SettingsDateTimeTab_Back()) {
            return true;
        }
#if BOARD_HAS_CELLULAR_VOICE && !CONFIG_PRODUCT_GLOBAL
        if (SettingsIncomingTab_Back()) {
            return true;
        }
#endif
        if (s_ui.atelier_category >= 0) ShowAtelierCategory(s_ui.atelier_category); else ShowHome();
        return true;
    }
    if (s_ui.atelier_category >= 0) { ShowHome(); return true; }
    return false;
}

static bool OnSettingsKey(const char* key) {
    if (!key) {
        return false;
    }
    if (std::strcmp(key, "vk_home") == 0) {
        return HandleSettingsBack();
    }
    if (s_ui.active_tab >= 0 && kTabs[s_ui.active_tab].id == SettingsTab::kWifi && NetworkScreen::OnVkKey(key)) {
        return true;
    }
    if (s_ui.active_tab >= 0 && kTabs[s_ui.active_tab].id == SettingsTab::kFont &&
        (std::strcmp(key, "vk_prev") == 0 || std::strcmp(key, "vk_next") == 0) &&
        SettingsFontTab_Scroll(std::strcmp(key, "vk_next") == 0 ? 1 : -1)) {
        return true;
    }
    if (SettingsHandleScrollKey(s_ui.content_page, key)) {
        return true;
    }
    if (std::strcmp(key, "vk_prev") == 0) {
        return HandleSettingsBack();
    }
    return false;
}

static bool OnSettingsPageKey(const char* key, bool long_press) {
    if (s_ui.active_tab >= 0 && kTabs[s_ui.active_tab].id == SettingsTab::kWifi &&
        NetworkScreen::OnPageKey(key, long_press)) {
        return true;
    }
    if (!s_ui.content_page) {
        return false;
    }
    if (!long_press) {
        const int direction = std::strcmp(key, "vk_next") == 0 ? 1 : -1;
        if (s_ui.active_tab < 0 || kTabs[s_ui.active_tab].id != SettingsTab::kFont ||
            !SettingsFontTab_Scroll(direction)) {
            SettingsHandleScrollKey(s_ui.content_page, key, true);
        }
    }
    return true;
}

static bool OnSettingsLongKey(const char* key) {
    if (key && strcmp(key, "vk_home") == 0 && BluetoothScreen::DismissOverlay()) {
        return true;
    }
    return false;
}

static lv_obj_t* CreateInternal() {
    s_keys_tab_name = LangString_SETTINGS_KEYS_GESTURES;
    s_font_tab_name = LangString_SETTINGS_FONT_SYSTEM_FONT;
    s_screen_tab_name = LangString_SETTINGS_SCREEN;
    CancelDisplayRest();  // of a Settings screen that is still there
    s_ui = {};

    lv_obj_t* scr = lv_obj_create(nullptr);
    s_settings_scr = scr;
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(scr, UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_text_font(scr, UiFont(), 0);
    lv_obj_set_style_text_color(scr, UiColorForeground(), 0);
    lv_obj_add_event_cb(scr, OnScreenDeleted, LV_EVENT_DELETE, nullptr);

    EpdStatusBar status = ScreenCreateStatusBar(scr);

    auto* header = lv_obj_create(scr);
    lv_obj_remove_style_all(header);
    lv_obj_set_size(header, LV_HOR_RES, UiSy(52));
    lv_obj_set_pos(header, 0, status.height);
    lv_obj_clear_flag(header, LV_OBJ_FLAG_SCROLLABLE);
    s_ui.title = lv_label_create(header);
    lv_obj_set_style_text_font(s_ui.title, UiFont(UiFontRole::TitleEmphasis), 0);
    lv_obj_center(s_ui.title);
    s_ui.back = ScreenCreateBackButton(header, nullptr);
    lv_obj_set_size(s_ui.back, UiSx(48), UiSy(48));
    lv_obj_align(s_ui.back, LV_ALIGN_LEFT_MID, UiSx(6), 0);
    lv_obj_add_event_cb(s_ui.back, [](lv_event_t*) {
        if (!HandleSettingsBack()) ScreenGoHome();
    }, LV_EVENT_CLICKED, nullptr);

    auto* content = lv_obj_create(scr);
    lv_obj_remove_style_all(content);
    const int top = status.height + UiSy(52);
    const int side_inset = UiSx(8);
    lv_obj_set_pos(content, side_inset, top);
    lv_obj_set_size(content, LV_HOR_RES - 2 * side_inset, LV_VER_RES - top - UiSy(16));
    lv_obj_set_style_pad_hor(content, UiSx(16) - 6, 0);
    lv_obj_set_style_pad_ver(content, UiSy(16), 0);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(content, UiSy(8), 0);
    SettingsAttachPagedScroll(content);
    s_ui.content_page = content;

    const SettingsTab open_tab = s_pending_tab;
    s_pending_tab = SettingsTab::kHome;
    const int open_category = std::exchange(s_pending_category, -1);

    ScreenSetIsHome(false);
    VkKeyScreenDesc keys{FactoryForTab(open_tab)};
    keys.on_key = OnSettingsKey;
    keys.on_page_key = OnSettingsPageKey;
    keys.on_key_long_press = OnSettingsLongKey;
    VkKey_AttachScreen(scr, kScreenId, keys);
    if (open_tab != SettingsTab::kHome) {
        s_ui.atelier_category = CategoryOfTab(open_tab);
        ShowTab(TabIndexOf(open_tab));
    } else if (open_category >= 0) {
        ShowAtelierCategory(open_category);
    } else {
        ShowHome();
    }
    ESP_LOGI(TAG, "settings ready tabs=%d open=%d haptic=%d", kTabCount, (int)open_tab, HapticIsEnabled() ? 1 : 0);
    s_page_lifecycle.Bind(scr, {[] {
        RefreshWifiPanel();
        SettingsKeysRefresh();
    }, [](UiPagePowerEvent event) {
        if (event == UiPagePowerEvent::PauseViews) {
            SettingsScreen_OnEnterStandby();
        } else if (event == UiPagePowerEvent::ResumeViews) {
            SettingsScreen_OnResumeFromStandby();
        }
    }, nullptr, 200});
    frame_hold::SetWhole(true);  // the page is complete, as in PageBuilt(): nothing is coming that it should wait for
    LogPageSeen();
    return scr;
}

static lv_obj_t* CreateCellularSettings() {
    s_pending_tab = SettingsTab::kCellular;
    return CreateInternal();
}

static lv_obj_t* CreateFontSettings() {
    s_pending_tab = SettingsTab::kFont;
    return CreateInternal();
}

lv_obj_t* SettingsScreen::Create() {
    s_pending_tab = SettingsTab::kHome;
    return CreateInternal();
}

lv_obj_t* SettingsScreen::CreateNetwork() {
    s_pending_tab = SettingsTab::kWifi;
    return CreateInternal();
}

lv_obj_t* SettingsScreen::CreatePager() {
    s_pending_tab = SettingsTab::kPager;
    return CreateInternal();
}

lv_obj_t* SettingsScreen::CreateBluetooth() {
    s_pending_tab = SettingsTab::kBluetooth;
    return CreateInternal();
}

lv_obj_t* SettingsScreen::CreateTest() {
    s_pending_tab = SettingsTab::kTest;
    return CreateInternal();
}

lv_obj_t* SettingsScreen::CreateSoftwareUpdate() {
    s_pending_tab = SettingsTab::kSoftwareUpdate;
    return CreateInternal();
}

lv_obj_t* SettingsScreen::CreateKeys() {
    s_pending_tab = SettingsTab::kKeys;
    return CreateInternal();
}

lv_obj_t* SettingsScreen::CreateCurrent() {
    const auto home_offset = s_ui.home_offset;
    const auto offset = lv_obj_get_scroll_y(s_ui.content_page);
    s_pending_tab = s_ui.active_tab < 0 ? SettingsTab::kHome : kTabs[s_ui.active_tab].id;
    s_pending_category = s_ui.active_tab < 0 ? s_ui.atelier_category : -1;
    TearDownActiveTab();
    auto* screen = CreateInternal();
    s_ui.home_offset = home_offset;
    lv_obj_update_layout(s_ui.content_page);
    lv_obj_scroll_to_y(s_ui.content_page, offset, LV_ANIM_OFF);
    return screen;
}

void SettingsScreen::SetTitle(const char* title) {
    if (s_ui.title && title) {
        lv_label_set_text(s_ui.title, title);
        lv_obj_set_style_text_align(s_ui.title, LV_TEXT_ALIGN_CENTER, 0);
        ScreenFitLabel(s_ui.title, LV_HOR_RES - UiSx(120), UiSy(48), UiFont(UiFontRole::TitleEmphasis));
        lv_obj_center(s_ui.title);
    }
}

void SettingsScreen_OnEnterStandby() {
    SettingsLogUpload_Teardown();
}

void SettingsScreen_OnResumeFromStandby() {
    SettingsFrontlightTab_Refresh();
}

void SettingsScreen::SetWifiDetail(const char* title) {
    if (!s_ui.wifi_controls) {
        return;
    }
    lv_obj_set_flag(s_ui.wifi_controls, LV_OBJ_FLAG_HIDDEN, title != nullptr);
    SetTitle(title ? title : LangString_COMMON_WIFI);
    lv_obj_scroll_to_y(s_ui.content_page, 0, LV_ANIM_OFF);
}

