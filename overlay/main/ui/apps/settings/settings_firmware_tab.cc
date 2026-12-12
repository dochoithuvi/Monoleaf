#include "ui/apps/settings/settings_firmware_tab.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <esp_log.h>
#include <esp_app_desc.h>
#include "sysmgmt/update/firmware_update.h"
#include "sysmgmt/update/update_presentation.h"
#include "assets/lang_config.h"
#include "assets/lang_screen.h"
#include "ui/common/drawing/font/ui_fonts.h"
#include "ui/common/widgets/screen_common.h"
#include "ui/common/runtime/haptic_feedback.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"

static constexpr const char* TAG = "SettingsFirmware";

static lv_obj_t* s_firmware_scr = nullptr;
static lv_obj_t* s_version_label = nullptr;
static lv_obj_t* s_status_label = nullptr;
static lv_obj_t* s_check_btn = nullptr;
static lv_obj_t* s_update_btn = nullptr;
static lv_obj_t* s_progress_bar = nullptr;
static lv_obj_t* s_progress_label = nullptr;
static bool s_checking = false;
static bool s_update_available = false;
static std::string s_latest_version;
static std::string s_download_url;

static void OnCheckClicked(lv_event_t* e) {
    if (s_checking) return;
    s_checking = true;
    lv_obj_add_flag(s_check_btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_progress_bar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_progress_label, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s_status_label, LangString_CHECKING_NEW_VERSION);
    lv_obj_set_style_text_color(s_status_label, UiColorForeground(), 0);

    FirmwareUpdate::GetInstance().CheckForUpdate([](bool has_update, const char* version, const char* url) {
        ScreenLvAsync([=](void*) {
            s_checking = false;
            lv_obj_clear_flag(s_check_btn, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_progress_bar, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_progress_label, LV_OBJ_FLAG_HIDDEN);

            if (has_update && version && url) {
                s_update_available = true;
                s_latest_version = version;
                s_download_url = url;
                lv_obj_clear_flag(s_update_btn, LV_OBJ_FLAG_HIDDEN);
                char buf[128];
                std::snprintf(buf, sizeof(buf), LangString_OTA_NEW_VER_FMT, version);
                lv_label_set_text(s_status_label, buf);
                lv_obj_set_style_text_color(s_status_label, UiColorForeground(), 0);
            } else {
                s_update_available = false;
                lv_label_set_text(s_status_label, LangString_OTA_ALREADY_LATEST);
                lv_obj_set_style_text_color(s_status_label, UiColorForeground(), 0);
            }
        });
    });
}

static void OnUpdateClicked(lv_event_t* e) {
    if (!s_update_available || s_download_url.empty()) return;
    
    lv_obj_add_flag(s_update_btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_progress_bar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_progress_label, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s_status_label, LangString_UPGRADING);
    lv_obj_set_style_text_color(s_status_label, UiColorForeground(), 0);

    FirmwareUpdate::GetInstance().StartUpdate(
        s_download_url.c_str(),
        esp_app_get_description()->version,
        s_latest_version.c_str()
    );
}

static void OnScreenDeleted(lv_event_t* e) {
    if (lv_event_get_target(e) == s_firmware_scr) {
        s_firmware_scr = nullptr;
        s_version_label = nullptr;
        s_status_label = nullptr;
        s_check_btn = nullptr;
        s_update_btn = nullptr;
        s_progress_bar = nullptr;
        s_progress_label = nullptr;
    }
}

void SettingsFirmwareTab_Build(lv_obj_t* page) {
    lv_obj_clean(page);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(page, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(page, UiSy(16), 0);
    lv_obj_set_style_pad_hor(page, UiSx(16), 0);

    const esp_app_desc_t* app_desc = esp_app_get_description();
    const char* current_version = (app_desc && app_desc->version[0] != '\0') ? app_desc->version : "Unknown";

    // Current version
    auto* version_row = SettingsCreateListGroup(page);
    auto* version_title = lv_label_create(version_row);
    lv_label_set_text(version_title, LangString_OTA_CUR_VER_FMT);
    lv_obj_set_style_text_font(version_title, UiFont(UiFontRole::Body), 0);
    lv_obj_set_style_text_color(version_title, UiColorForeground(), 0);
    lv_obj_set_width(version_title, lv_pct(100));
    lv_label_set_long_mode(version_title, LV_LABEL_LONG_WRAP);

    auto* version_val = lv_label_create(version_row);
    lv_label_set_text_fmt(version_val, LangString_OTA_CUR_VER_FMT, current_version);
    lv_obj_set_style_text_font(version_val, UiFont(UiFontRole::Emphasis), 0);
    lv_obj_set_style_text_color(version_val, UiColorForeground(), 0);
    lv_obj_set_width(version_val, lv_pct(100));
    lv_label_set_long_mode(version_val, LV_LABEL_LONG_WRAP);

    // Status
    s_status_label = lv_label_create(page);
    lv_label_set_text(s_status_label, "");
    lv_obj_set_style_text_font(s_status_label, UiFont(UiFontRole::Body), 0);
    lv_obj_set_style_text_color(s_status_label, UiColorForeground(), 0);
    lv_obj_set_width(s_status_label, lv_pct(100));
    lv_label_set_long_mode(s_status_label, LV_LABEL_LONG_WRAP);

    // Progress
    s_progress_bar = lv_bar_create(page);
    lv_obj_set_size(s_progress_bar, lv_pct(100), UiSy(8));
    lv_obj_set_style_bg_color(s_progress_bar, UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(s_progress_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_indicator_color(s_progress_bar, UiColorForeground(), 0);
    lv_bar_set_range(s_progress_bar, 0, 100);
    lv_bar_set_value(s_progress_bar, 0, LV_ANIM_OFF);
    lv_obj_add_flag(s_progress_bar, LV_OBJ_FLAG_HIDDEN);

    s_progress_label = lv_label_create(page);
    lv_label_set_text(s_progress_label, "0%");
    lv_obj_set_style_text_font(s_progress_label, UiFont(UiFontRole::Caption), 0);
    lv_obj_set_style_text_color(s_progress_label, UiColorForeground(), 0);
    lv_obj_set_style_text_align(s_progress_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_add_flag(s_progress_label, LV_OBJ_FLAG_HIDDEN);

    // Buttons
    auto* btn_group = SettingsCreateListGroup(page);
    
    s_check_btn = lv_obj_create(btn_group);
    lv_obj_remove_style_all(s_check_btn);
    lv_obj_set_size(s_check_btn, lv_pct(100), UiSy(48));
    lv_obj_set_style_bg_color(s_check_btn, UiColorForeground(), 0);
    lv_obj_set_style_bg_opa(s_check_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_check_btn, UiSx(8), 0);
    lv_obj_add_flag(s_check_btn, LV_OBJ_FLAG_CLICKABLE);
    HapticAttachClick(s_check_btn);
    lv_obj_add_event_cb(s_check_btn, OnCheckClicked, LV_EVENT_CLICKED, nullptr);
    auto* check_label = lv_label_create(s_check_btn);
    lv_label_set_text(check_label, LangString_OTA_CHECK_NOW);
    lv_obj_set_style_text_font(check_label, UiFont(UiFontRole::Title), 0);
    lv_obj_set_style_text_color(check_label, UiColorBackground(), 0);
    lv_obj_center(check_label);

    s_update_btn = lv_obj_create(btn_group);
    lv_obj_remove_style_all(s_update_btn);
    lv_obj_set_size(s_update_btn, lv_pct(100), UiSy(48));
    lv_obj_set_style_bg_color(s_update_btn, UiColorForeground(), 0);
    lv_obj_set_style_bg_opa(s_update_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_update_btn, UiSx(8), 0);
    lv_obj_add_flag(s_update_btn, LV_OBJ_FLAG_CLICKABLE);
    HapticAttachClick(s_update_btn);
    lv_obj_add_event_cb(s_update_btn, OnUpdateClicked, LV_EVENT_CLICKED, nullptr);
    auto* update_label = lv_label_create(s_update_btn);
    lv_label_set_text(update_label, LangString_OTA_UPGRADE_NOW);
    lv_obj_set_style_text_font(update_label, UiFont(UiFontRole::Title), 0);
    lv_obj_set_style_text_color(update_label, UiColorBackground(), 0);
    lv_obj_center(update_label);
    lv_obj_add_flag(s_update_btn, LV_OBJ_FLAG_HIDDEN);

    // SD card update hint
    auto* hint = lv_label_create(page);
    lv_label_set_text(hint, "Or copy monoleaf-full-*.bin to SD card root and reboot.");
    lv_obj_set_style_text_font(hint, UiFont(UiFontRole::Caption), 0);
    lv_obj_set_style_text_color(hint, UiColorForeground(), 0);
    lv_obj_set_width(hint, lv_pct(100));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
}

void SettingsFirmwareTab_Reset() {
    // Nothing to clean up
}