#include "ui/apps/settings/settings_kosync_tab.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <esp_log.h>
#include <esp_app_desc.h>
#include "kosync_client.h"
#include "assets/lang_config.h"
#include "assets/lang_screen.h"
#include "ui/common/drawing/font/ui_fonts.h"
#include "ui/common/widgets/screen_common.h"
#include "ui/common/runtime/haptic_feedback.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "infra/storage/settings.h"

static constexpr const char* TAG = "SettingsKosync";

static lv_obj_t* s_kosync_scr = nullptr;
static lv_obj_t* s_server_input = nullptr;
static lv_obj_t* s_username_input = nullptr;
static lv_obj_t* s_password_input = nullptr;
static lv_obj_t* s_status_label = nullptr;
static lv_obj_t* s_save_btn = nullptr;
static lv_obj_t* s_test_btn = nullptr;
static lv_obj_t* s_sync_btn = nullptr;
static lv_obj_t* s_progress_bar = nullptr;
static lv_obj_t* s_progress_label = nullptr;

static kosync::Client s_kosync_client;
static std::string s_pending_server;
static std::string s_pending_username;
static std::string s_pending_password;

static void OnSaveClicked(lv_event_t* e) {
    const char* server = lv_textarea_get_text(s_server_input);
    const char* username = lv_textarea_get_text(s_username_input);
    const char* password = lv_textarea_get_text(s_password_input);
    
    if (!server || !username || !password || strlen(server) == 0 || strlen(username) == 0 || strlen(password) == 0) {
        lv_label_set_text(s_status_label, "Please fill all fields");
        lv_obj_set_style_text_color(s_status_label, UiColorForeground(), 0);
        return;
    }
    
    s_pending_server = server;
    s_pending_username = username;
    s_pending_password = password;
    
    kosync::AuthConfig config;
    config.server = server;
    config.username = username;
    config.password = password;
    s_kosync_client.SetConfig(config);
    
    // Save to NVS
    Settings settings("kosync", true);
    settings.SetString("server", server);
    settings.SetString("username", username);
    settings.SetString("password", password);
    settings.Commit();
    
    lv_label_set_text(s_status_label, "Saved. Testing connection...");
    lv_obj_set_style_text_color(s_status_label, UiColorForeground(), 0);
    lv_obj_add_flag(s_save_btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_test_btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_progress_bar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_progress_label, LV_OBJ_FLAG_HIDDEN);
    lv_bar_set_value(s_progress_bar, 10, LV_ANIM_ON);
    lv_label_set_text(s_progress_label, "10%");
    
    s_kosync_client.Authenticate(
        [](int progress, const char* msg) {
            ScreenLvAsync([=](void*) {
                lv_bar_set_value(s_progress_bar, progress, LV_ANIM_ON);
                char buf[16];
                snprintf(buf, sizeof(buf), "%d%%", progress);
                lv_label_set_text(s_progress_label, buf);
                if (msg) lv_label_set_text(s_status_label, msg);
            });
        },
        [](const kosync::SyncResult& result) {
            ScreenLvAsync([=](void*) {
                lv_obj_add_flag(s_progress_bar, LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s_progress_label, LV_OBJ_FLAG_HIDDEN);
                lv_obj_clear_flag(s_save_btn, LV_OBJ_FLAG_HIDDEN);
                lv_obj_clear_flag(s_test_btn, LV_OBJ_FLAG_HIDDEN);
                lv_obj_clear_flag(s_sync_btn, LV_OBJ_FLAG_HIDDEN);
                
                if (result.success) {
                    lv_label_set_text(s_status_label, "Connected successfully!");
                    lv_obj_set_style_text_color(s_status_label, 0x00AA00, 0);
                } else {
                    lv_label_set_text(s_status_label, result.error.c_str());
                    lv_obj_set_style_text_color(s_status_label, 0xAA0000, 0);
                }
            });
        }
    );
}

static void OnTestClicked(lv_event_t* e) {
    if (!s_kosync_client.IsConfigured()) {
        lv_label_set_text(s_status_label, "No saved configuration");
        lv_obj_set_style_text_color(s_status_label, 0xAA0000, 0);
        return;
    }
    
    lv_label_set_text(s_status_label, "Testing connection...");
    lv_obj_set_style_text_color(s_status_label, UiColorForeground(), 0);
    lv_obj_add_flag(s_save_btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_test_btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_progress_bar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_progress_label, LV_OBJ_FLAG_HIDDEN);
    lv_bar_set_value(s_progress_bar, 10, LV_ANIM_ON);
    lv_label_set_text(s_progress_label, "10%");
    
    s_kosync_client.Authenticate(
        [](int progress, const char* msg) {
            ScreenLvAsync([=](void*) {
                lv_bar_set_value(s_progress_bar, progress, LV_ANIM_ON);
                char buf[16];
                snprintf(buf, sizeof(buf), "%d%%", progress);
                lv_label_set_text(s_progress_label, buf);
                if (msg) lv_label_set_text(s_status_label, msg);
            });
        },
        [](const kosync::SyncResult& result) {
            ScreenLvAsync([=](void*) {
                lv_obj_add_flag(s_progress_bar, LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s_progress_label, LV_OBJ_FLAG_HIDDEN);
                lv_obj_clear_flag(s_save_btn, LV_OBJ_FLAG_HIDDEN);
                lv_obj_clear_flag(s_test_btn, LV_OBJ_FLAG_HIDDEN);
                lv_obj_clear_flag(s_sync_btn, LV_OBJ_FLAG_HIDDEN);
                
                if (result.success) {
                    lv_label_set_text(s_status_label, "Connected successfully!");
                    lv_obj_set_style_text_color(s_status_label, 0x00AA00, 0);
                } else {
                    lv_label_set_text(s_status_label, result.error.c_str());
                    lv_obj_set_style_text_color(s_status_label, 0xAA0000, 0);
                }
            });
        }
    );
}

static void OnSyncClicked(lv_event_t* e) {
    if (!s_kosync_client.IsConfigured()) {
        lv_label_set_text(s_status_label, "Not configured");
        lv_obj_set_style_text_color(s_status_label, 0xAA0000, 0);
        return;
    }
    
    // Gather local progress changes
    std::vector<kosync::BookProgress> local_changes;
    
    // Get recent books from home snapshot
    std::vector<std::string> recent_paths;
    BookHomeSnapshotLoadRecentAbsPaths(recent_paths);
    
    // Also scan library for more books
    // This is a simplified version - full implementation would scan all books
    for (const auto& path : recent_paths) {
        BookSession::ProgressPeek peek;
        if (BookProgressCacheTryGet(path.c_str(), peek) && peek.progress_x10 >= 0) {
            kosync::BookProgress bp;
            bp.document_hash = ""; // Would need to compute from book
            bp.percentage = peek.progress_x10 / 1000.0f;
            bp.progress = std::to_string(peek.progress_x10);
            bp.timestamp = time(nullptr);
            bp.device_id = "monoleaf-device";
            bp.device_name = "Monoleaf E-Ink 4 Plus";
            local_changes.push_back(std::move(bp));
        }
    }
    
    lv_label_set_text(s_status_label, "Syncing progress...");
    lv_obj_set_style_text_color(s_status_label, UiColorForeground(), 0);
    lv_obj_add_flag(s_save_btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_test_btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_sync_btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_progress_bar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_progress_label, LV_OBJ_FLAG_HIDDEN);
    lv_bar_set_value(s_progress_bar, 20, LV_ANIM_ON);
    lv_label_set_text(s_progress_label, "20%");
    
    s_kosync_client.SyncProgress(local_changes,
        [](int progress, const char* msg) {
            ScreenLvAsync([=](void*) {
                lv_bar_set_value(s_progress_bar, progress, LV_ANIM_ON);
                char buf[16];
                snprintf(buf, sizeof(buf), "%d%%", progress);
                lv_label_set_text(s_progress_label, buf);
                if (msg) lv_label_set_text(s_status_label, msg);
            });
        },
        [](const kosync::SyncResult& result) {
            ScreenLvAsync([=](void*) {
                lv_obj_add_flag(s_progress_bar, LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s_progress_label, LV_OBJ_FLAG_HIDDEN);
                lv_obj_clear_flag(s_save_btn, LV_OBJ_FLAG_HIDDEN);
                lv_obj_clear_flag(s_test_btn, LV_OBJ_FLAG_HIDDEN);
                lv_obj_clear_flag(s_sync_btn, LV_OBJ_FLAG_HIDDEN);
                
                if (result.success) {
                    lv_label_set_text(s_status_label, "Sync complete!");
                    lv_obj_set_style_text_color(s_status_label, 0x00AA00, 0);
                } else {
                    lv_label_set_text(s_status_label, result.error.c_str());
                    lv_obj_set_style_text_color(s_status_label, 0xAA0000, 0);
                }
            });
        }
    );
}

static void OnScreenDeleted(lv_event_t* e) {
    if (lv_event_get_target(e) == s_kosync_scr) {
        s_kosync_scr = nullptr;
        s_server_input = nullptr;
        s_username_input = nullptr;
        s_password_input = nullptr;
        s_status_label = nullptr;
        s_save_btn = nullptr;
        s_test_btn = nullptr;
        s_sync_btn = nullptr;
        s_progress_bar = nullptr;
        s_progress_label = nullptr;
    }
}

static void LoadSavedConfig() {
    Settings settings("kosync", false);
    std::string server = settings.GetString("server", "");
    std::string username = settings.GetString("username", "");
    std::string password = settings.GetString("password", "");
    
    if (!server.empty() && !username.empty() && !password.empty()) {
        s_kosync_client.SetConfig({server, username, password});
    }
}

void SettingsKosyncTab_Build(lv_obj_t* page) {
    lv_obj_clean(page);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(page, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(page, UiSy(16), 0);
    lv_obj_set_style_pad_hor(page, UiSx(16), 0);

    // Load saved config
    LoadSavedConfig();

    // Title
    auto* title = lv_label_create(page);
    lv_label_set_text(title, "Kosync Account");
    lv_obj_set_style_text_font(title, UiFont(UiFontRole::TitleEmphasis), 0);
    lv_obj_set_style_text_color(title, UiColorForeground(), 0);
    lv_obj_set_width(title, lv_pct(100));
    lv_label_set_long_mode(title, LV_LABEL_LONG_WRAP);

    // Server input
    auto* server_group = SettingsCreateListGroup(page);
    auto* server_label = lv_label_create(server_group);
    lv_label_set_text(server_label, "Server URL");
    lv_obj_set_style_text_font(server_label, UiFont(UiFontRole::Body), 0);
    lv_obj_set_style_text_color(server_label, UiColorForeground(), 0);
    lv_obj_set_width(server_label, lv_pct(100));
    
    s_server_input = lv_textarea_create(server_group);
    lv_obj_set_size(s_server_input, lv_pct(100), UiSy(40));
    lv_textarea_set_one_line(s_server_input, true);
    lv_textarea_set_placeholder_text(s_server_input, "https://sync.example.com");
    lv_obj_set_style_text_font(s_server_input, UiFont(), 0);
    if (s_kosync_client.IsConfigured()) {
        // We don't have a getter for server, so just leave placeholder
    }

    // Username input
    auto* user_group = SettingsCreateListGroup(page);
    auto* user_label = lv_label_create(user_group);
    lv_label_set_text(user_label, "Username");
    lv_obj_set_style_text_font(user_label, UiFont(UiFontRole::Body), 0);
    lv_obj_set_style_text_color(user_label, UiColorForeground(), 0);
    lv_obj_set_width(user_label, lv_pct(100));
    
    s_username_input = lv_textarea_create(user_group);
    lv_obj_set_size(s_username_input, lv_pct(100), UiSy(40));
    lv_textarea_set_one_line(s_username_input, true);
    lv_textarea_set_placeholder_text(s_username_input, "your_username");
    lv_obj_set_style_text_font(s_username_input, UiFont(), 0);

    // Password input
    auto* pass_group = SettingsCreateListGroup(page);
    auto* pass_label = lv_label_create(pass_group);
    lv_label_set_text(pass_label, "Password");
    lv_obj_set_style_text_font(pass_label, UiFont(UiFontRole::Body), 0);
    lv_obj_set_style_text_color(pass_label, UiColorForeground(), 0);
    lv_obj_set_width(pass_label, lv_pct(100));
    
    s_password_input = lv_textarea_create(pass_group);
    lv_obj_set_size(s_password_input, lv_pct(100), UiSy(40));
    lv_textarea_set_one_line(s_password_input, true);
    lv_textarea_set_password_mode(s_password_input, true);
    lv_textarea_set_placeholder_text(s_password_input, "your_password");
    lv_obj_set_style_text_font(s_password_input, UiFont(), 0);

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
    
    s_save_btn = lv_obj_create(btn_group);
    lv_obj_remove_style_all(s_save_btn);
    lv_obj_set_size(s_save_btn, lv_pct(100), UiSy(48));
    lv_obj_set_style_bg_color(s_save_btn, UiColorForeground(), 0);
    lv_obj_set_style_bg_opa(s_save_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_save_btn, UiSx(8), 0);
    lv_obj_add_flag(s_save_btn, LV_OBJ_FLAG_CLICKABLE);
    HapticAttachClick(s_save_btn);
    lv_obj_add_event_cb(s_save_btn, OnSaveClicked, LV_EVENT_CLICKED, nullptr);
    auto* save_label = lv_label_create(s_save_btn);
    lv_label_set_text(save_label, "Save & Test");
    lv_obj_set_style_text_font(save_label, UiFont(UiFontRole::Title), 0);
    lv_obj_set_style_text_color(save_label, UiColorBackground(), 0);
    lv_obj_center(save_label);

    s_test_btn = lv_obj_create(btn_group);
    lv_obj_remove_style_all(s_test_btn);
    lv_obj_set_size(s_test_btn, lv_pct(100), UiSy(48));
    lv_obj_set_style_bg_color(s_test_btn, UiColorForeground(), 0);
    lv_obj_set_style_bg_opa(s_test_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_test_btn, UiSx(8), 0);
    lv_obj_add_flag(s_test_btn, LV_OBJ_FLAG_CLICKABLE);
    HapticAttachClick(s_test_btn);
    lv_obj_add_event_cb(s_test_btn, OnTestClicked, LV_EVENT_CLICKED, nullptr);
    auto* test_label = lv_label_create(s_test_btn);
    lv_label_set_text(test_label, "Test Connection");
    lv_obj_set_style_text_font(test_label, UiFont(UiFontRole::Title), 0);
    lv_obj_set_style_text_color(test_label, UiColorBackground(), 0);
    lv_obj_center(test_label);

    s_sync_btn = lv_obj_create(btn_group);
    lv_obj_remove_style_all(s_sync_btn);
    lv_obj_set_size(s_sync_btn, lv_pct(100), UiSy(48));
    lv_obj_set_style_bg_color(s_sync_btn, UiColorForeground(), 0);
    lv_obj_set_style_bg_opa(s_sync_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_sync_btn, UiSx(8), 0);
    lv_obj_add_flag(s_sync_btn, LV_OBJ_FLAG_CLICKABLE);
    HapticAttachClick(s_sync_btn);
    lv_obj_add_event_cb(s_sync_btn, OnSyncClicked, LV_EVENT_CLICKED, nullptr);
    auto* sync_label = lv_label_create(s_sync_btn);
    lv_label_set_text(sync_label, "Sync Now");
    lv_obj_set_style_text_font(sync_label, UiFont(UiFontRole::Title), 0);
    lv_obj_set_style_text_color(sync_label, UiColorBackground(), 0);
    lv_obj_center(sync_label);
    lv_obj_add_flag(s_sync_btn, LV_OBJ_FLAG_HIDDEN);

    // Description
    auto* hint = lv_label_create(page);
    lv_label_set_text(hint, "Kosync syncs reading progress and bookmarks across devices. Enter your server URL, username, and password (MD5 will be sent).");
    lv_obj_set_style_text_font(hint, UiFont(UiFontRole::Caption), 0);
    lv_obj_set_style_text_color(hint, UiColorForeground(), 0);
    lv_obj_set_width(hint, lv_pct(100));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
}

void SettingsKosyncTab_Reset() {
    // Nothing to clean up
}