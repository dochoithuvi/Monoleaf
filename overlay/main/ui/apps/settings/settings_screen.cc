#include "infra/monoleaf_config.h"
#include "sysmgmt/update/firmware_update.h"
#include "ui/home/home_minimal.h"
#include "ui/home/monoleaf_font_store_ui.h"
#include "ui/home/monoleaf_fonts.h"
#include "ui/home/monoleaf_ui.h"
#include "infra/monoleaf_status_prefs.h"
#include "ui/common/drawing/adapter/lv_adapter_display.h"
#include "infra/monoleaf_perf.h"
#include "ui/common/drawing/adapter/monoleaf_frame_hold.h"
#include "ui/common/drawing/adapter/monoleaf_quiet_build.h"
#include "infra/monoleaf_version.h"
#include "ui/apps/settings/settings_kosync_tab.h"
#include "business/reader/monoleaf_kosync.h"
#include "business/reader/book_reader_prefs.h"
#include "business/reader/book_home_snapshot.h"
#include "business/wallpaper/wallpaper_active.h"
#include "sysmgmt/tasks/task_executor.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include <atomic>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <initializer_list>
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
#include "assets/lang_plural.h"
#include "assets/lang_reader.h"
#include "ui/apps/settings/settings_icons.h"
#include "ui/apps/settings/settings_tabs.h"
#include "ui/apps/settings/settings_common.h"
#include "ui/apps/wallpaper/wallpaper_screen.h"
#include "ui/apps/settings/settings_conversation_tab.h"
#include "ui/apps/settings/settings_frontlight_tab.h"
#include "ui/apps/settings/settings_log_upload.h"
#include "ui/apps/settings/settings_network_tab.h"
#include "ui/apps/settings/network/network_screen.h"
#include "ui/common/drawing/font/monoleaf_glyph_lookup.h"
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
static const char* s_pager_tab_name = nullptr;  // Monoleaf: as in the quick panel
#if METALIO_MINIMAL_UI
void SettingsSoftwareUpdate_Build(lv_obj_t* page);
static const char* s_software_update_name = nullptr;
#endif
static const char* s_kosync_tab_name = nullptr;  // Monoleaf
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
#if !METALIO_MINIMAL_UI
    {SettingsTab::kConversation, &LangString_SETTINGS_TAB_CONVERSATION, SettingsConversationTab_Build, SettingsConversationTab_Reset},
#endif
    {SettingsTab::kBluetooth, &LangString_SETTINGS_TAB_BLUETOOTH, BluetoothScreen::BuildInto, BluetoothScreen::ResetUi},
    {SettingsTab::kPager, &s_pager_tab_name, SettingsPagerTab_Build, SettingsPagerTab_Reset},
    {SettingsTab::kKeys, &s_keys_tab_name, SettingsKeysBuild, nullptr},
    {SettingsTab::kDateTime, &LangString_SETTINGS_TAB_DATETIME, SettingsDateTimeTab_Build, SettingsDateTimeTab_Reset},
#if !METALIO_MINIMAL_UI
    {SettingsTab::kTest, &LangString_SETTINGS_TAB_TEST, SettingsTestTab_Build, nullptr},
#endif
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
    // Monoleaf: values of the first page that change while it is open; valid only while that page is shown.
    struct {
        lv_obj_t* label = nullptr;
        char text[40] = {};
    } live[2];
    int active_tab = -1;  // -1 为设置首页，其余为功能表索引
    bool content_built = false;  // 当前功能已构建，离开时须清理
};

static SettingsShellUi s_ui;
static UiPageLifecycle s_page_lifecycle;
static SettingsTab s_pending_tab = SettingsTab::kHome;
static int s_pending_category = -1;  // Monoleaf: page of rows to open in place of the first one
static lv_obj_t* s_settings_scr = nullptr;
static uint32_t s_language_revision = 0;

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
#if !METALIO_MINIMAL_UI
    if (id == SettingsTab::kTest) {
        return SettingsScreen::CreateTest;
    }
#endif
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

static void TearDownActiveTab() {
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
        mlperf::Record(mlperf::Stat::TapSettings, esp_timer_get_time() - s_page_from_us);
        ESP_LOGI(TAG, "perf page seen_ms=%d render_ms=%d/%d drawn_ms=%d letters=%u/%u",
                 static_cast<int>((esp_timer_get_time() - s_page_from_us) / 1000), frame_hold::RenderMs(), frame_hold::CopyMs(),
                 static_cast<int>((frame_hold::drawn_us.load() - s_page_from_us) / 1000),
                 static_cast<unsigned>(g_glyph_lookups.read.exchange(0)), static_cast<unsigned>(g_glyph_lookups.asked.exchange(0)));
    });
}
static void PageBuilt(const char* name, int64_t started_us) {
    s_page_from_us = started_us;
    const int64_t built_us = esp_timer_get_time() - started_us;
    ESP_LOGI(TAG, "perf page %s built_ms=%d", name, static_cast<int>(built_us / 1000));
    if (built_us >= 250000) {
        frame_hold::LogWait(TAG, built_us);  // its settings can only be read when the panel is not being written
    }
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
    QuietBuild quiet(s_ui.content_page);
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
#if !METALIO_MINIMAL_UI
    if (id == SettingsTab::kConversation) {
        SettingsConversationTab_OnActivated();
    }
#endif
    if (id == SettingsTab::kBluetooth) {
        BluetoothScreen::OnActivated();
    }
    VkKey_SetScreenFactory(kScreenId, FactoryForTab(id));
    quiet.Changed(lv_obj_get_screen(s_ui.content_page));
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

// What a row says about its setting; the first page shows some of them too.
static void TabValue(SettingsTab id, char* summary, size_t size) {
    summary[0] = '\0';
    switch (id) {
        case SettingsTab::kWifi: {
            const auto ssid = WifiStation::GetInstance().GetSsid();
            std::snprintf(summary, size, "%s", !WifiStation::GetInstance().IsConnected() || ssid.empty() ? LangString_SETTINGS_NOT_CONNECTED : ssid.c_str());
            break;
        }
        case SettingsTab::kCellular:
            std::snprintf(summary, size, "%s",
                          NetworkCellularIsEnabled() && Board::GetInstance().IsNetworkReady()
                              ? LangString_QUICK_CONNECTED : LangString_SETTINGS_NOT_CONNECTED);
            break;
        case SettingsTab::kBluetooth: {
            const auto mode = BluetoothCurrentMode();
            const char* text = mode == BtMode::kMode1 ? LangString_SETTINGS_BLUETOOTH_SPEAKER :
                mode == BtMode::kMode2 ? (BluetoothConnectionState()==ConnState::kConnected?LangString_SETTINGS_BLUETOOTH_CONNECTED:LangString_SETTINGS_BLUETOOTH_AUDIO) :
                LangString_COMMON_UNKNOWN;
            std::snprintf(summary, size, "%s", text);
            break;
        }
        case SettingsTab::kPager: {
            const auto pager = BlePageTurnerGetSnapshot();
            std::snprintf(summary, size, "%s", pager.state == BlePageTurnerState::kConnected
                ? BlePageTurnerModelName(pager.target_model) : LangString_SETTINGS_NOT_CONNECTED);
            break;
        }
        case SettingsTab::kTheme:
            std::snprintf(summary, size, "%s", SettingsThemeTab_CurrentName());
            break;
        case SettingsTab::kFont:
            std::snprintf(summary, size, "%s", UiFontFile()[0] ? UiFontFile() : LangString_SETTINGS_FONT_DEFAULT_FONT);
            break;
        case SettingsTab::kFrontlight:
            if (Frontlight::GetInstance().cct() == FrontlightCct::kOff) {
                std::snprintf(summary, size, "%s", LangString_SETTINGS_LOG_OFF);
            } else {
                std::snprintf(summary, size, "%u%%", Frontlight::GetInstance().target_brightness());
            }
            break;
        case SettingsTab::kHaptic:
            std::snprintf(summary, size, "%s", HapticIsEnabled() ? LangString_SETTINGS_LOG_ON : LangString_SETTINGS_LOG_OFF);
            break;
#if BOARD_HAS_CELLULAR_VOICE && !CONFIG_PRODUCT_GLOBAL
        case SettingsTab::kIncomingCall: {
            const std::string selected = RingtoneEffectiveSelected();
            std::snprintf(summary, size, "%s",
                          selected.empty() ? LangString_SETTINGS_INCOMING_NONE
                                           : RingtoneDisplayName(selected).c_str());
            break;
        }
#endif
        case SettingsTab::kLog:
            std::snprintf(summary, size, "%s", SdLogWriter_IsEnabled() ? LangString_SETTINGS_LOG_ON : LangString_SETTINGS_LOG_OFF);
            break;
        case SettingsTab::kLanguage:
            std::snprintf(summary, size, "%s", LangCurrentName());
            break;
        case SettingsTab::kKosync:
            std::snprintf(summary, size, "%s",
                          KosyncLoadConfig().enabled ? LangString_SETTINGS_LOG_ON : LangString_SETTINGS_LOG_OFF);
            break;
        default:
            break;
    }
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
    TabValue(id, summary, sizeof(summary));
    auto* row = SettingsCreateListRow(parent, name, summary, OnHomeRowClicked, index);
    AddIcon(row, TabIcon(id), kIconSize);
}

static void ShowHome();
static void ShowAtelierCategory(int cat);
enum AtelierPage:int{kDisplayPage,kButtonsPage,kSyncPage,kImportPage,kSystemPage,kConnectionsPage,kHomePage,kUpdatePage,kAtelierPageCount};
static const char* const* const kAtelierCategories[]={&LangString_SETTINGS_CATEGORY_DISPLAY,&LangString_SETTINGS_CATEGORY_BUTTONS,
    &LangString_SETTINGS_CATEGORY_SYNC,&LangString_SETTINGS_CATEGORY_IMPORT,&LangString_SETTINGS_CATEGORY_SYSTEM,
    &LangString_SETTINGS_CATEGORY_CONNECTIONS,&LangString_SETTINGS_CATEGORY_HOME,&LangString_SETTINGS_CATEGORY_UPDATE};
static_assert(sizeof(kAtelierCategories)/sizeof(kAtelierCategories[0])==kAtelierPageCount);
static void OnAtelierCategory(lv_event_t* e) {
    lv_async_call([](void* arg){
        const int cat=static_cast<int>(reinterpret_cast<intptr_t>(arg));
        if(!s_ui.content_page)return;
        if(cat==kUpdatePage){s_ui.atelier_category=-1;ShowTab(TabIndexOf(SettingsTab::kSoftwareUpdate));return;}
        if(cat==kImportPage){MlOpenTab(MlTab::Transfer);return;}
        if(cat==kSyncPage){s_ui.atelier_category=-1;ShowTab(TabIndexOf(SettingsTab::kKosync));return;}
        ShowAtelierCategory(cat);
    },lv_event_get_user_data(e));
}
// The page of rows a setting is on; -1 for the settings that are on the first page.
static int CategoryOfTab(SettingsTab id){
    switch(id){
        case SettingsTab::kScreen: case SettingsTab::kFont: case SettingsTab::kFrontlight: return kDisplayPage;
        case SettingsTab::kKeys: case SettingsTab::kHaptic: return kButtonsPage;
        case SettingsTab::kAbout: case SettingsTab::kPower: case SettingsTab::kDateTime: case SettingsTab::kLanguage:
        case SettingsTab::kLog: return kSystemPage;
        case SettingsTab::kWifi: case SettingsTab::kBluetooth: case SettingsTab::kPager: case SettingsTab::kCellular: return kConnectionsPage;
        default: return -1;
    }
}
// Back from a screen opened on such a page (the functions of a key) returns to that page, not to the first one.
template<int kCategory> static lv_obj_t* CreateOnCategory(){
    s_pending_category=kCategory;
    return SettingsScreen::Create();
}
static constexpr ScreenFactory kCategoryFactories[]={CreateOnCategory<kDisplayPage>,CreateOnCategory<kButtonsPage>,
    SettingsScreen::Create,SettingsScreen::Create,CreateOnCategory<kSystemPage>,CreateOnCategory<kConnectionsPage>,
    CreateOnCategory<kHomePage>};
static void AtelierTitle(const char* title){
    lv_label_set_text(s_ui.title,title);
    ScreenFitLabel(s_ui.title,LV_HOR_RES-UiSx(70),UiSy(52),MlFont(MlText::Page));
    lv_obj_set_style_text_align(s_ui.title,LV_TEXT_ALIGN_LEFT,0);
    lv_obj_align(s_ui.title,LV_ALIGN_LEFT_MID,UiSx(52),0);
    lv_obj_clear_flag(s_ui.back,LV_OBJ_FLAG_HIDDEN);
}
static void AtelierGroup(lv_obj_t* group){
    lv_obj_set_style_radius(group,0,0);
    lv_obj_set_style_border_width(group,0,0);
}
// The button that was tapped is the chosen one of its row.
static void ShowChosen(lv_event_t* e){
    auto* selected=lv_event_get_current_target_obj(e);
    auto* row=lv_obj_get_parent(selected);
    for(uint32_t i=0;i<lv_obj_get_child_count(row);++i){
        auto* button=lv_obj_get_child(row,i);
        const bool active=button==selected;
        lv_obj_set_style_bg_color(button,active?UiColorForeground():UiColorBackground(),0);
        lv_obj_set_style_text_color(lv_obj_get_child(button,0),active?UiColorBackground():UiColorForeground(),0);
    }
}
// Real settings only: do not expose VCOM as a cosmetic contrast slider.
static void DisplayRefreshChoice(lv_event_t* e){
    const auto value=static_cast<EpdRefreshProfile>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if(EpdSetRefreshProfile(value))ShowChosen(e);
    else ScreenShowToast(LangString_SETTINGS_REFRESH_UNAVAILABLE);
}
static void DisplayFullRefreshChoice(lv_event_t* e){
    const int value=static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if(!EpdSetFullRefreshCount(value)){
        ScreenShowToast(LangString_SETTINGS_FULL_REFRESH_UNAVAILABLE);
        return;
    }
    ShowChosen(e);
}
// -1 = Crisp (black/white text, short waveform); 0..2 = smooth text with that anti-aliasing strength.
static void DisplayTextLook(lv_event_t* e){
    const int look=static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    BookReaderPrefsSetAntialias(look>=0);
    if(look>=0)BookReaderPrefsSetTextValue(BookTextOption::AaStrength,look);
    ShowChosen(e);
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
static void DisplayDecorativeArt(lv_event_t* e){
    const bool enabled=lv_obj_has_state(lv_event_get_current_target_obj(e),LV_STATE_CHECKED);
    if(!UiSetDecorativeArtHidden(!enabled)){
        lv_obj_set_state(lv_event_get_current_target_obj(e),LV_STATE_CHECKED,!enabled);
        ScreenShowToast(LangString_SETTINGS_SYNC_SAVE_FAILED);
        return;
    }
}
static lv_obj_t* DisplayChoice(lv_obj_t* row,const char* text,bool active,lv_event_cb_t cb,int value){
    auto* button=MlPillButton(row,text,active,46,cb,reinterpret_cast<void*>(static_cast<intptr_t>(value)));
    lv_obj_set_width(button,0);lv_obj_set_flex_grow(button,1);
    lv_obj_set_style_pad_hor(button,MlD(4),0);
    // Also the chosen one: ShowChosen only changes the colors, and without it the outline was missing once another was chosen.
    lv_obj_set_style_border_color(button,UiColorForeground(),0);
    lv_obj_set_style_border_width(button,std::max<lv_coord_t>(2,MlD(1)),0);
    auto* label=lv_obj_get_child(button,0);
    lv_obj_set_style_text_font(label,MlFont(MlText::BodyBold),0);
    lv_obj_add_event_cb(button,[](lv_event_t* e){
        auto* button=lv_event_get_current_target_obj(e);
        const auto width=lv_obj_get_content_width(button);
        if(width>0){
            auto* label=lv_obj_get_child(button,0);
            ScreenFitLabel(label,width,lv_obj_get_content_height(button),MlFont(MlText::BodyBold));
        }
    },LV_EVENT_SIZE_CHANGED,nullptr);
    return button;
}
static void SelectLibraryView(lv_event_t* e){
    MonoleafSetLibraryList(reinterpret_cast<intptr_t>(lv_event_get_user_data(e))!=0);
    ShowChosen(e);
}
static std::atomic<bool> s_home_style_saving{false};
static void SelectHomeStyle(lv_event_t* e){
    const auto style=static_cast<HomeStyle>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if(s_home_style_saving.exchange(true)){ScreenShowToast(LangString_SETTINGS_SAVING_RETRY);return;}
    if(!TaskExecutor::Schedule([style]{
        const bool ok=BookHomeSnapshotSaveHomeStyle(style);
        s_home_style_saving.store(false);
        ScreenLvAsync([](void* arg){
            if(arg)HomeMinimal_OnStyleChanged();
            if(s_ui.content_page&&s_ui.atelier_category==kHomePage&&lv_obj_get_screen(s_ui.content_page)==lv_screen_active())
                ShowAtelierCategory(kHomePage);
            ScreenShowToast(arg?LangString_SETTINGS_HOME_SAVED:LangString_SETTINGS_HOME_SAVE_FAILED);
        },reinterpret_cast<void*>(static_cast<intptr_t>(ok)));
    },TaskDomain::Storage)){
        s_home_style_saving.store(false);ScreenShowToast(LangString_SETTINGS_HOME_SAVE_FAILED);
    }
}
static const char* const* const kHomeStyles[]={&LangString_SETTINGS_HOME_MINIMAL,&LangString_SETTINGS_HOME_CLASSIC,&LangString_SETTINGS_HOME_ONE_BOOK};
static void BuildHomePage(lv_obj_t* page){
    auto* layout=SettingsCreateSection(page,LangString_SETTINGS_HOME_LAYOUT);
    auto* choices=MlRow(layout,6);lv_obj_set_width(choices,LV_PCT(100));
    const auto style=BookHomeSnapshotHomeStyle();
    for(int i=0;i<3;++i)DisplayChoice(choices,*kHomeStyles[i],style==static_cast<HomeStyle>(i),SelectHomeStyle,i);
    SettingsCreateSectionHint(layout,LangString_SETTINGS_HOME_LAYOUT_HINT);
    auto* library=SettingsCreateSection(page,LangString_SETTINGS_LIBRARY_VIEW);
    auto* views=MlRow(library,6);lv_obj_set_width(views,LV_PCT(100));
    DisplayChoice(views,LangString_SETTINGS_LIBRARY_COVERS,!MonoleafLibraryList(),SelectLibraryView,0);
    DisplayChoice(views,LangString_SETTINGS_LIBRARY_LIST,MonoleafLibraryList(),SelectLibraryView,1);
    SettingsCreateSectionHint(library,LangString_SETTINGS_LIBRARY_LIST_HINT);
    auto* words=SettingsCreateSection(page,LangString_SETTINGS_DICTIONARY);
    auto* group=SettingsCreateListGroup(words);
    AddIcon(SettingsCreateListRow(group,LangString_SETTINGS_GET_DICTIONARIES,"",[](lv_event_t*){
        ScreenNavigateTo(MonoleafDictionaryStore_Create);
    }),settings_icons::kBook,kIconSize);
    SettingsCreateSectionHint(words,LangString_SETTINGS_DICTIONARY_HINT);
}
static void DisplayRows(lv_obj_t* page,std::initializer_list<SettingsTab> tabs){
    auto* group=SettingsCreateListGroup(page);AtelierGroup(group);
    for(auto id:tabs)CreateHomeRow(group,id);
}
static void DisplayLight(lv_obj_t* page){
    auto* section=SettingsCreateSection(page);
    auto* group=SettingsCreateListGroup(section);AtelierGroup(group);
    CreateHomeRow(group,SettingsTab::kFrontlight);
}
// The page that offers a background for reading as well; it comes back to this one.
static void OpenSleepPictures(lv_event_t*){ScreenNavigateTo(WallpaperScreen::CreateForReading);}
static void SelectSleepScreen(lv_event_t* e){
    const auto mode=static_cast<MlSleepScreen>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    // No picture yet: choosing one there is what makes it the sleep screen.
    if(mode==MlSleepScreen::Picture&&Wallpaper_GetStandbyFilename().empty()){OpenSleepPictures(e);return;}
    if(mode!=MonoleafSleepScreen()){MonoleafSetSleepScreen(mode);HomeMinimal_OnSleepScreenChanged();}
    ShowChosen(e);
}
static void DisplaySleep(lv_obj_t* page){
    auto* sleep=SettingsCreateSection(page,LangString_SETTINGS_SLEEP_SCREEN);
    auto* row=MlRow(sleep,4);lv_obj_set_width(row,LV_PCT(100));
    // Without a chosen picture the usual screen is what is shown.
    const auto mode=Wallpaper_HasStandbySelection()?MlSleepScreen::Picture:
        MonoleafSleepScreen()==MlSleepScreen::Cover?MlSleepScreen::Cover:MlSleepScreen::Monoleaf;
    const char* names[]={LangString_SETTINGS_SLEEP_MONOLEAF,LangString_SETTINGS_SLEEP_COVER,LangString_SETTINGS_SLEEP_PICTURE};
    for(int i=0;i<3;++i)DisplayChoice(row,names[i],static_cast<int>(mode)==i,SelectSleepScreen,i);
    auto* group=SettingsCreateListGroup(sleep);AtelierGroup(group);
    AddIcon(SettingsCreateListRow(group,LangString_SETTINGS_CHOOSE_PICTURE,"",OpenSleepPictures),settings_icons::kPicture,kIconSize);
    SettingsCreateSectionHint(sleep,LangString_SETTINGS_SLEEP_HINT);
}
// Names and order of the choices are the ones of the quick panel and of the reading settings.
static void DisplayRefresh(lv_obj_t* page){
    auto* refresh=SettingsCreateSection(page,LangString_SETTINGS_REFRESH);
    auto* row=MlRow(refresh,4);lv_obj_set_width(row,LV_PCT(100));
    const char* profiles[]={LangString_SETTINGS_REFRESH_CLEAR,LangString_SETTINGS_REFRESH_BALANCED,LangString_SETTINGS_REFRESH_FAST};
    for(int i=0;i<3;++i)
        DisplayChoice(row,profiles[i],static_cast<int>(EpdGetRefreshProfile())==i,DisplayRefreshChoice,i);
    SettingsCreateSectionHint(refresh,LangString_SETTINGS_REFRESH_HINT);
    auto* full=SettingsCreateSection(page,LangString_SETTINGS_FULL_REFRESH);
    auto* intervals=MlRow(full,4);lv_obj_set_width(intervals,LV_PCT(100));
    for(int count:kEpdFullRefreshOptions){
        char label[12];std::snprintf(label,sizeof(label),"%d",count);
        DisplayChoice(intervals,label,EpdGetFullRefreshCount()==count,DisplayFullRefreshChoice,count);
    }
    SettingsCreateSectionHint(full,LangString_SETTINGS_FULL_REFRESH_HINT);
}
static void DisplayTextEdges(lv_obj_t* page){
    auto* edges=SettingsCreateSection(page,LangString_SETTINGS_TEXT_EDGES);
    auto* looks=MlRow(edges,4);lv_obj_set_width(looks,LV_PCT(100));
    const char* look_names[]={LangString_SETTINGS_TEXT_CRISP,LangString_SETTINGS_TEXT_STRONG,LangString_SETTINGS_TEXT_MEDIUM,LangString_SETTINGS_TEXT_LIGHT};
    const int look=BookReaderPrefsAntialias()?std::clamp(BookReaderPrefsTextValue(BookTextOption::AaStrength),0,2):-1;
    for(int i=0;i<4;++i)DisplayChoice(looks,look_names[i],look==i-1,DisplayTextLook,i-1);
    SettingsCreateSectionHint(edges,LangString_SETTINGS_TEXT_EDGES_HINT);
}
static void DisplayPictures(lv_obj_t* page){
    auto* section=SettingsCreateSection(page);
    auto* images=SettingsCreateListGroup(section);
    auto* sharp=SettingsCreateToggle(images,LangString_SETTINGS_SHARP_UI,DisplayUiAntialias);
    lv_obj_set_state(sharp,LV_STATE_CHECKED,MonoleafUiAntialias());
    auto* toggle=SettingsCreateToggle(images,LangString_BOOK_INLINE_IMAGES,DisplayImages);
    lv_obj_set_state(toggle,LV_STATE_CHECKED,BookReaderPrefsInlineImages()!=0);
    auto* tones=SettingsCreateToggle(images,LangString_SETTINGS_SMOOTH_IMAGES,DisplayImageDither);
    lv_obj_set_state(tones,LV_STATE_CHECKED,MonoleafImageDither());
    auto* battery=SettingsCreateToggle(images,LangString_SETTINGS_BATTERY_PERCENT,DisplayBatteryPercent);
    lv_obj_set_state(battery,LV_STATE_CHECKED,MonoleafShowBatteryPercent());
    auto* decorative=SettingsCreateToggle(images,LangString_SETTINGS_DECORATIVE_ART,DisplayDecorativeArt);
    lv_obj_set_state(decorative,LV_STATE_CHECKED,!UiDecorativeArtHidden());
    SettingsCreateSectionHint(section,LangString_SETTINGS_DISPLAY_HINT);
}
static void DisplayMore(lv_obj_t* page){DisplayRows(page,{SettingsTab::kFont,SettingsTab::kScreen});}
// Made whole at once: the lower part takes 20 ms, and a picture of its own for it keeps the panel busy for 0.8 s, just when
// the next tap comes.
static void BuildAtelierDisplay(lv_obj_t* page){
    DisplayLight(page);DisplaySleep(page);DisplayRefresh(page);DisplayTextEdges(page);DisplayPictures(page);DisplayMore(page);
}
static void ShowAtelierCategory(int cat){
    if(cat<0||cat>=kUpdatePage)return;
    const int64_t started_us=esp_timer_get_time();
    QuietBuild quiet(s_ui.content_page);
    TearDownActiveTab();lv_obj_clean(s_ui.content_page);
    SettingsSetPagedRange(s_ui.content_page,0,1);
    s_ui.active_tab=-1;s_ui.atelier_category=cat;
    AtelierTitle(*kAtelierCategories[cat]);
    auto* page=s_ui.content_page;
    lv_obj_set_style_pad_row(page,kSettingsSectionGap,0);
    switch(cat){
        case kDisplayPage: BuildAtelierDisplay(page); break;
        case kButtonsPage:
            // Everything about the buttons: the three front keys on Home, vibration, then each key everywhere else.
            HomeMinimal_BuildKeyRows(page);
            CreateHomeRow(SettingsCreateListGroup(page),SettingsTab::kHaptic);
            SettingsKeysBuild(page);
            break;
        case kSystemPage:
            DisplayRows(page,{SettingsTab::kAbout,SettingsTab::kPower,SettingsTab::kDateTime,SettingsTab::kLanguage,SettingsTab::kLog});
            break;
        case kConnectionsPage:
            DisplayRows(page,{SettingsTab::kWifi,SettingsTab::kBluetooth,SettingsTab::kPager,SettingsTab::kCellular});
            break;
        case kHomePage: BuildHomePage(page); break;
    }
    lv_obj_update_layout(s_ui.content_page);lv_obj_scroll_to_y(s_ui.content_page,0,LV_ANIM_OFF);
    VkKey_SetScreenFactory(kScreenId,kCategoryFactories[cat]);
    quiet.Changed(lv_obj_get_screen(s_ui.content_page));
    PageBuilt(*kAtelierCategories[cat],started_us);
}
// What the first page says about a page, so that the common questions need no tap.
static void AtelierValue(int page,char* text,size_t size){
    text[0]='\0';
    switch(page){
        case kConnectionsPage: TabValue(SettingsTab::kWifi,text,size); break;
        case kDisplayPage:
            if(BOARD_HAS_FRONTLIGHT){
                const auto& light=Frontlight::GetInstance();
                if(light.cct()==FrontlightCct::kOff)std::snprintf(text,size,"%s",LangString_SETTINGS_LIGHT_OFF);
                else std::snprintf(text,size,LangString_SETTINGS_LIGHT_FMT,light.target_brightness());
            }
            break;
        case kHomePage: std::snprintf(text,size,"%s",*kHomeStyles[std::clamp(static_cast<int>(BookHomeSnapshotHomeStyle()),0,2)]); break;
        case kSyncPage: TabValue(SettingsTab::kKosync,text,size); break;
        default: break;
    }
}
static constexpr int kLivePages[]={kConnectionsPage,kDisplayPage};  // Wi-Fi connects and the light changes while the page is open
static void RefreshAtelierValues(){
    if(!s_ui.content_page||s_ui.active_tab>=0||s_ui.atelier_category>=0)return;
    for(int i=0;i<2;++i){
        auto& live=s_ui.live[i];
        char text[sizeof(live.text)]={};
        AtelierValue(kLivePages[i],text,sizeof(text));
        if(!live.label||!std::strcmp(text,live.text))continue;
        // The label itself may hold dots in place of the end of a long name: compare with what it was given.
        std::memcpy(live.text,text,sizeof(text));
        lv_label_set_text(live.label,text);
    }
}
static void ShowHome(){
#if METALIO_MINIMAL_UI
    const int64_t started_us=esp_timer_get_time();
    QuietBuild quiet(s_ui.content_page);
    TearDownActiveTab();lv_obj_clean(s_ui.content_page);
    s_ui.active_tab=-1;s_ui.atelier_category=-1;
    for(auto& live:s_ui.live)live.label=nullptr;
    lv_obj_set_style_pad_row(s_ui.content_page,UiSy(8),0);
    AtelierTitle(LangString_NAV_SETTINGS);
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
        settings_icons::kImport,settings_icons::kInfo,settings_icons::kWifi,settings_icons::kHome,settings_icons::kUpdate};
    static_assert(sizeof(icons)/sizeof(icons[0])==kAtelierPageCount);
    constexpr int order[]={kConnectionsPage,kDisplayPage,kHomePage,kButtonsPage,kSyncPage,kImportPage,kSystemPage,kUpdatePage};
    static_assert(sizeof(order)/sizeof(order[0])==kAtelierPageCount);
    // The version stays here until it is installed, also after Home stopped mentioning it.
    auto update=FirmwareUpdate::GetInstance().Notice().version;
    if(!update.empty())update=LangString_SETTINGS_NEW_VERSION_PREFIX+MonoleafDisplayVersion(update.c_str());
    // The rows share the height left by the banner, so that the page needs no scrolling.
    lv_obj_update_layout(s_ui.content_page);
    const int left=lv_obj_get_content_height(s_ui.content_page)-MlD(86)-lv_obj_get_style_pad_row(s_ui.content_page,LV_PART_MAIN);
    const int row_height=std::clamp<int>(left/static_cast<int>(sizeof(order)/sizeof(order[0])),MlD(46),MlD(60));
    for(int i:order){
        char value[sizeof(s_ui.live[0].text)]={};
        AtelierValue(i,value,sizeof(value));
        auto* row=SettingsCreateListRow(group,*kAtelierCategories[i],i==kUpdatePage?update.c_str():value,OnAtelierCategory,i);
        lv_obj_set_style_min_height(row,row_height,0);
        if(i==kUpdatePage&&!update.empty())lv_obj_set_style_text_font(lv_obj_get_child(row,1),MlFont(MlText::MetaBold),0);
        if(value[0]){
            // One line: a long network name must not push the last row off the page.
            auto* label=lv_obj_get_child(row,1);
            lv_label_set_long_mode(label,LV_LABEL_LONG_DOT);
            lv_obj_set_height(label,lv_font_get_line_height(MlFont(MlText::Key)));
            for(int k=0;k<2;++k)if(kLivePages[k]==i){
                s_ui.live[k].label=label;
                std::memcpy(s_ui.live[k].text,value,sizeof(value));
            }
        }
        AddIcon(row,icons[i],kIconSize);
    }
    lv_obj_update_layout(s_ui.content_page);lv_obj_scroll_to_y(s_ui.content_page,0,LV_ANIM_OFF);
    VkKey_SetScreenFactory(kScreenId,SettingsScreen::Create);
    quiet.Changed(lv_obj_get_screen(s_ui.content_page));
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
    for (auto id : {
             SettingsTab::kHaptic,
#if BOARD_HAS_CELLULAR_VOICE && !CONFIG_PRODUCT_GLOBAL
             SettingsTab::kIncomingCall,
#endif
#if METALIO_MINIMAL_UI
             SettingsTab::kKeys, SettingsTab::kPower}) {  // Monoleaf: bỏ "Chat" (AI)
#else
             SettingsTab::kKeys, SettingsTab::kConversation, SettingsTab::kPower}) {
#endif
        CreateHomeRow(preferences, id);
    }
    SettingsCreateSectionTitle(s_ui.content_page, LangString_SETTINGS_SYSTEM);
    auto* system = SettingsCreateListGroup(s_ui.content_page);
#if METALIO_MINIMAL_UI
    for (auto id : {SettingsTab::kKosync, SettingsTab::kDateTime, SettingsTab::kLanguage, SettingsTab::kLog,
                    SettingsTab::kAbout}) {  // Monoleaf: bỏ "Test" (nhà máy)
#else
    for (auto id : {SettingsTab::kDateTime, SettingsTab::kTest, SettingsTab::kLanguage, SettingsTab::kLog, SettingsTab::kAbout}) {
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
#if !METALIO_MINIMAL_UI
    SettingsLogUpload_Teardown();
#endif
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
    s_language_revision = LangRevision();
    s_keys_tab_name = LangString_SETTINGS_KEYS_GESTURES;
    s_font_tab_name = LangString_SETTINGS_FONT_SYSTEM_FONT;
    s_screen_tab_name = LangString_SETTINGS_ADVANCED_SCREEN;  // what is left of it: menu transition, calibration, black depth
    s_pager_tab_name = LangString_SETTINGS_REMOTE_PAGER;
    s_kosync_tab_name = LangString_SETTINGS_CATEGORY_SYNC;
#if METALIO_MINIMAL_UI
    s_software_update_name = LangString_SETTINGS_CATEGORY_UPDATE;
#endif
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
        RefreshAtelierValues();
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
    return CreateOnCategory<kButtonsPage>();  // Monoleaf: the keys are part of the Buttons page
}

void SettingsScreen::RefreshLanguage() {
    if (s_settings_scr == nullptr || s_language_revision == LangRevision()) {
        return;
    }
    lv_async_call([](void*) {
        if (s_settings_scr != nullptr && s_settings_scr == lv_screen_active() && s_language_revision != LangRevision()) {
            ScreenLoadReplace(CreateCurrent());
        }
    }, nullptr);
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
#if !METALIO_MINIMAL_UI
    SettingsLogUpload_Teardown();
#endif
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

