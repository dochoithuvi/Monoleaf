#include <algorithm>
#include <cstdio>
#include <cstring>
#include <esp_log.h>
#include "ui/common/widgets/screen_frontlight.h"
#include "ui/apps/settings/settings_frontlight_tab.h"
#include "assets/lang_config.h"
#include "assets/lang_screen.h"
#include "config.h"
#include "ui/common/drawing/adapter/epd_refresh.h"

#if BOARD_HAS_VCOM
#include "business/diagnostics/panel_vcom.h"
#endif
#include "boards/common/display/frontlight.h"
#include "ui/apps/settings/settings_common.h"
#include "ui/common/drawing/font/ui_fonts.h"
#include "ui/common/runtime/haptic_feedback.h"
#include "ui/common/drawing/ui_theme.h"

static constexpr const char* TAG = "SettingsFl";

struct SettingsFrontlightTabSettingsFrontlightUi {
    lv_obj_t* light_options[4] = {};        // 色温与关闭选项
    lv_obj_t* brightness_slider = nullptr;  // 亮度滑条
    lv_obj_t* brightness_label = nullptr;   // 目标亮度
    lv_obj_t* warmth_section = nullptr;     // Monoleaf: only with the Dual light
    lv_obj_t* warmth_slider = nullptr;
    lv_obj_t* warmth_label = nullptr;
    bool warmth_in_use = false;             // moved to 0 or 100 here: the row stays, so the way back stays too
    lv_obj_t* page_effects[2] = {};          // 普通应用切页效果
    lv_obj_t* depth_value = nullptr;        // 校准值，与标题同一行显示
    lv_obj_t* depth_group = nullptr;        // 有校准值时显示的信息外框
    lv_obj_t* depth_label = nullptr;        // 面板 VCOM 校准值标题
    lv_obj_t* depth_title = nullptr;        // 无校准值时的黑色深度分区标题
    lv_obj_t* depth_row = nullptr;          // 无有效校准记录时的档位列表
    lv_obj_t* depths[3] = {};               // 黑色深度选项行
    lv_obj_t* depth_hint = nullptr;         // 非默认档位的风险提示
    int depth_selected = -1;                // 已绘制档位，避免轮询时重复设置样式
    lv_timer_t* depth_timer = nullptr;      // 页面存活期间更新校准值
};

static SettingsFrontlightTabSettingsFrontlightUi s_ui;
static constexpr FrontlightCct kLightModes[] = {
    FrontlightCct::kCool,
    FrontlightCct::kWarm,
    FrontlightCct::kBoth,
    FrontlightCct::kOff,
};

static void RefreshDepth() {
    #if BOARD_HAS_VCOM
    if (!s_ui.depth_label || !s_ui.depth_row || !s_ui.depth_hint) {
        return;
    }
    const auto state = PanelVcomGetState();
    const bool calibrated = state.vcom_mv != 0;
    const bool fallback = !calibrated && state.revision != 0;
    lv_obj_set_flag(s_ui.depth_group, LV_OBJ_FLAG_HIDDEN, fallback);
    const char* section_title = fallback ? LangString_SETTINGS_SCREEN_BLACK_DEPTH_TITLE :
        LangString_SETTINGS_SCREEN_CALIBRATION;
    if (std::strcmp(lv_label_get_text(s_ui.depth_title), section_title) != 0) {
        lv_label_set_text(s_ui.depth_title, section_title);
    }
    const char* title = LangString_SETTINGS_VCOM_CALIBRATION;
    char value[48] = {};
    if (calibrated) {
        std::snprintf(value, sizeof(value), "%d mV", state.vcom_mv);
    } else if (!fallback) {
        std::snprintf(value, sizeof(value), "%s", LangString_SETTINGS_TEST_SIGNAL_READING);
    }
    if (std::strcmp(lv_label_get_text(s_ui.depth_label), title) != 0) {
        lv_label_set_text(s_ui.depth_label, title);
    }
    if (s_ui.depth_value && std::strcmp(lv_label_get_text(s_ui.depth_value), value) != 0) {
        lv_label_set_text(s_ui.depth_value, value);
    }
    if (fallback) {
        lv_obj_clear_flag(s_ui.depth_row, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_ui.depth_row, LV_OBJ_FLAG_HIDDEN);
    }
    const int depth = static_cast<int>(EpdGetBlackDepth());
    if (s_ui.depth_selected != depth) {
        for (int i = 0; i < 3; ++i) {
            if (s_ui.depths[i]) {
                SettingsSetListRowCurrent(s_ui.depths[i], depth == i);
            }
        }
        s_ui.depth_selected = depth;
    }
    if (fallback && depth != 0) {
        lv_obj_clear_flag(s_ui.depth_hint, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_ui.depth_hint, LV_OBJ_FLAG_HIDDEN);
    }
    #endif
}

#if BOARD_HAS_VCOM
static void OnDepthClicked(lv_event_t* event) {
    const auto depth = static_cast<EpdBlackDepth>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
    if (!EpdSetBlackDepth(depth) && !PanelVcomGetState().vcom_mv) {
        ESP_LOGE(TAG, "black depth change rejected level=%d", static_cast<int>(depth));
    }
    RefreshDepth();
}
#endif

static void RefreshOptions() {
    auto& light = Frontlight::GetInstance();
    for (int i = 0; i < 4; ++i) {
        if (s_ui.light_options[i]) {
            SettingsSetListRowCurrent(s_ui.light_options[i], light.cct() == kLightModes[i]);
        }
    }
    if (s_ui.brightness_slider) {
        lv_slider_set_value(s_ui.brightness_slider, light.target_brightness(), LV_ANIM_OFF);
        char text[48];
        std::snprintf(text, sizeof(text), LangString_SETTINGS_FRONTLIGHT_BRIGHTNESS_FMT,
                      static_cast<int>(light.target_brightness()));
        lv_label_set_text(s_ui.brightness_label, text);
    }
    if (s_ui.warmth_slider) {
        lv_obj_set_flag(s_ui.warmth_section, LV_OBJ_FLAG_HIDDEN,
                        light.cct() != FrontlightCct::kBoth && !s_ui.warmth_in_use);
        lv_slider_set_value(s_ui.warmth_slider, light.warmth(), LV_ANIM_OFF);
        lv_label_set_text_fmt(s_ui.warmth_label, "Warmth: %d", static_cast<int>(light.warmth()));
    }
    #if CONFIG_DISPLAY_BACKEND_EPDIY
    const auto page_effect = EpdGetScreenEffect();
    for (int i = 0; i < 2; ++i) {
        if (s_ui.page_effects[i]) {
            SettingsSetListRowCurrent(s_ui.page_effects[i],
                                      page_effect == (i == 0 ? EpdEffect::Wipe : EpdEffect::None));
        }
    }
    #endif
    RefreshDepth();
}

static lv_obj_t* OptionRow(lv_obj_t* parent) {
    auto* row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, UiSx(12), 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_CLICKABLE);
    return row;
}

#if CONFIG_DISPLAY_BACKEND_EPDIY
static void OnPageEffectClicked(lv_event_t* event) {
    const auto selected = reinterpret_cast<intptr_t>(lv_event_get_user_data(event)) == 0
                              ? EpdEffect::Wipe : EpdEffect::None;
    if (!EpdSetScreenEffect(selected)) {
        ESP_LOGE(TAG, "page effect change failed effect=%d", static_cast<int>(selected));
    }
    RefreshOptions();
}
#endif

static void OnLightOptionClicked(lv_event_t* event) {
    auto& light = Frontlight::GetInstance();
    if (!light.initialized()) {
        return;
    }
    const int index = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
    light.SetCct(kLightModes[index]);
    s_ui.warmth_in_use = false;
    if (kLightModes[index] != FrontlightCct::kOff && light.target_brightness() == 0) {
        light.SetBrightness(kFrontlightDefaultBrightness);
    }
    RefreshOptions();
    Frontlight::GetInstance().SavePreferences();
}

// 0 and 100 are the cool and the warm light alone, as in the quick panel.
static void ApplyWarmth(int value) {
    auto& light = Frontlight::GetInstance();
    s_ui.warmth_in_use = true;
    light.SetWarmth(static_cast<uint8_t>(std::clamp(value, 0, 100)));
    if (light.target_brightness() == 0) {
        light.SetBrightness(kFrontlightDefaultBrightness);
    }
    RefreshOptions();
}

static void OnBrightnessChanged(lv_event_t* event) {
    auto& light = Frontlight::GetInstance();
    if (!light.initialized()) {
        return;
    }
    const auto code = lv_event_get_code(event);
    if (code == LV_EVENT_VALUE_CHANGED && lv_event_get_target(event) == s_ui.warmth_slider) {
        ApplyWarmth(lv_slider_get_value(s_ui.warmth_slider));
    } else if (code == LV_EVENT_VALUE_CHANGED) {
        light.SetBrightness(static_cast<uint8_t>(lv_slider_get_value(s_ui.brightness_slider)));
        if (light.cct() == FrontlightCct::kOff) {
            light.SetWarmth(light.warmth());
        }
        RefreshOptions();
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        Frontlight::GetInstance().SavePreferences();
    }
}

static void OnBrightnessStep(lv_event_t* event) {
    auto& light = Frontlight::GetInstance();
    if (!light.initialized()) {
        return;
    }
    const auto code = lv_event_get_code(event);
    if (code == LV_EVENT_PRESSED || code == LV_EVENT_LONG_PRESSED_REPEAT) {
        const int delta = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
        if (delta == 2 || delta == -2) {  // the warmth row
            ApplyWarmth(light.warmth() + delta / 2);
            return;
        }
        light.SetBrightness(static_cast<uint8_t>(std::clamp<int>(light.target_brightness() + delta, 0, 100)));
        if (light.cct() == FrontlightCct::kOff) {
            light.SetWarmth(light.warmth());
        }
        RefreshOptions();
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        Frontlight::GetInstance().SavePreferences();
    }
}

// Text above, then − | slider | +. "step_size" is 1 for brightness and 2 for warmth.
static void LightRow(lv_obj_t* section, lv_obj_t*& text, lv_obj_t*& slider, int step_size) {
    text = lv_label_create(section);
    lv_obj_set_width(text, LV_PCT(100));
    lv_label_set_long_mode(text, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(text, UiFont(), 0);
    auto* row = OptionRow(section);
    lv_obj_set_height(row, kSettingsBrightnessButtonH);
    // Monoleaf: at 0 and 100 % half of the knob is outside the track and must not touch the buttons.
    lv_obj_set_style_pad_column(row, kSettingsBrightnessSliderGap + kScreenProgressKnobSize / 2, 0);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    for (int delta : {-step_size, step_size}) {
        auto* step = lv_button_create(row);
        auto* label = lv_label_create(step);
        SettingsStyleBrightnessButton(step);
        lv_obj_set_size(step, kSettingsRoundButtonSize, kSettingsRoundButtonSize);
        lv_obj_set_style_radius(step, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_ext_click_area(step, UiSx(6));
        lv_obj_clear_flag(step, LV_OBJ_FLAG_SCROLLABLE);
        HapticAttachClick(step);
        for (auto code : {LV_EVENT_PRESSED, LV_EVENT_LONG_PRESSED_REPEAT, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST}) {
            lv_obj_add_event_cb(step, OnBrightnessStep, code, reinterpret_cast<void*>(static_cast<intptr_t>(delta)));
        }
        lv_label_set_text(label, delta < 0 ? LangString_SETTINGS_FRONTLIGHT_BRIGHTNESS_DEC
                                           : LangString_SETTINGS_FRONTLIGHT_BRIGHTNESS_INC);
        lv_obj_center(label);
        if (delta > 0) {
            continue;
        }
        slider = lv_slider_create(row);
        lv_obj_set_width(slider, 0);
        lv_obj_set_flex_grow(slider, 1);
        ScreenStyleProgressSlider(slider);
        lv_obj_clear_flag(slider, LV_OBJ_FLAG_SCROLLABLE);
        lv_slider_set_range(slider, 0, 100);
        for (auto code : {LV_EVENT_VALUE_CHANGED, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST}) {
            lv_obj_add_event_cb(slider, OnBrightnessChanged, code, nullptr);
        }
    }
}

void SettingsFrontlightTab_Build(lv_obj_t* page) {
    SettingsFrontlightTab_Reset();
    ScreenFrontlightSetChangedCallback(SettingsFrontlightTab_Refresh);
    if (!BOARD_HAS_FRONTLIGHT) {
        RefreshOptions();
        return;
    }
    auto* color = SettingsCreateSection(page, LangString_SETTINGS_FRONTLIGHT_TITLE);
    const char* light_names[] = {LangString_SETTINGS_FRONTLIGHT_COOL, LangString_SETTINGS_FRONTLIGHT_WARM,
                                 LangString_SETTINGS_FRONTLIGHT_BOTH, LangString_SETTINGS_FRONTLIGHT_OFF};
    auto* light_group = SettingsCreateListGroup(color);
    for (int i = 0; i < 4; ++i) {
        s_ui.light_options[i] = SettingsCreateListRow(light_group, light_names[i], "", OnLightOptionClicked, i, false);
    }
    auto* brightness = SettingsCreateSection(page);
    LightRow(brightness, s_ui.brightness_label, s_ui.brightness_slider, 1);
    s_ui.warmth_section = SettingsCreateSection(page);
    LightRow(s_ui.warmth_section, s_ui.warmth_label, s_ui.warmth_slider, 2);
    RefreshOptions();
}

void SettingsDisplayTab_Build(lv_obj_t* page) {
    SettingsFrontlightTab_Reset();
    ScreenFrontlightSetChangedCallback(SettingsFrontlightTab_Refresh);

    // Monoleaf: Refresh and Full refresh are on the Display page and in the quick panel only.
    #if CONFIG_DISPLAY_BACKEND_EPDIY
    auto* page_effect = SettingsCreateSection(page, LangString_SETTINGS_SCREEN_PAGE_EFFECT);
    auto* page_effect_group = SettingsCreateListGroup(page_effect);
    const char* page_effect_names[] = {LangString_SETTINGS_SCREEN_PAGE_WIPE,
                                      LangString_SETTINGS_SCREEN_PAGE_DIRECT};
    for (int i = 0; i < 2; ++i) {
        s_ui.page_effects[i] = SettingsCreateListRow(page_effect_group, page_effect_names[i], "",
                                                   OnPageEffectClicked, i, false);
    }
    #endif
    #if BOARD_HAS_VCOM
    auto* depth_section = SettingsCreateSection(page);
    SettingsCreateSectionTitle(depth_section, LangString_SETTINGS_SCREEN_BLACK_DEPTH_TITLE);
    s_ui.depth_title = lv_obj_get_child(depth_section, -1);
    s_ui.depth_group = SettingsCreateListGroup(depth_section);
    auto* calibration = SettingsCreateListRow(s_ui.depth_group, LangString_COMMON_VCOM, "—");
    s_ui.depth_label = lv_obj_get_child(calibration, 0);
    s_ui.depth_value = lv_obj_get_child(calibration, 1);
    s_ui.depth_row = SettingsCreateListGroup(depth_section);
    const char* depth_names[] = {LangString_SETTINGS_SCREEN_BLACK_DEPTH_DEFAULT,
                                 LangString_SETTINGS_SCREEN_BLACK_DEPTH_MEDIUM,
                                 LangString_SETTINGS_SCREEN_BLACK_DEPTH_STRONG};
    for (int i = 0; i < 3; ++i) {
        s_ui.depths[i] = SettingsCreateListRow(s_ui.depth_row, depth_names[i], "", OnDepthClicked, i, false);
    }
    lv_obj_add_flag(s_ui.depth_row, LV_OBJ_FLAG_HIDDEN);
    s_ui.depth_hint = lv_label_create(depth_section);
    lv_label_set_text(s_ui.depth_hint, LangString_SETTINGS_SCREEN_BLACK_DEPTH_HINT);
    lv_obj_set_width(s_ui.depth_hint, lv_pct(100));
    lv_label_set_long_mode(s_ui.depth_hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(s_ui.depth_hint, UiFont(UiFontRole::Caption), 0);
    lv_obj_set_style_text_color(s_ui.depth_hint, UiColorForeground(), 0);
    lv_obj_clear_flag(s_ui.depth_hint, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_ui.depth_hint, LV_OBJ_FLAG_HIDDEN);
    s_ui.depth_timer = lv_timer_create([](lv_timer_t*) { RefreshDepth(); }, 500, nullptr);
    lv_obj_add_event_cb(
        s_ui.depth_label,
        [](lv_event_t*) {
            if (s_ui.depth_timer) {
                lv_timer_delete(s_ui.depth_timer);
            }
            s_ui.depth_timer = nullptr;
            s_ui.depth_label = nullptr;
        },
        LV_EVENT_DELETE, nullptr);
    #endif
    RefreshOptions();
}

void SettingsFrontlightTab_Reset() {
    ScreenFrontlightSetChangedCallback(nullptr);
    if (s_ui.depth_timer) {
        lv_timer_delete(s_ui.depth_timer);
    }
    s_ui = {};
}

void SettingsFrontlightTab_Refresh() {
    s_ui.warmth_in_use = false;
    RefreshOptions();
}
