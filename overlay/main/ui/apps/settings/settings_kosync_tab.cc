/**
 * @file settings_kosync_tab.cc
 * @brief Monoleaf: Settings → KOReader Sync. Server, username and password are typed on the on-screen keyboard.
 */
#include "ui/apps/settings/settings_kosync_tab.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include "business/reader/monoleaf_kosync.h"
#include "ui/apps/settings/settings_common.h"
#include "ui/common/drawing/font/ui_fonts.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/common/widgets/screen_keyboard.h"
#include "ui/common/widgets/screen_text.h"

namespace {

enum class KosyncField : int { kServer = 0, kUser = 1, kPassword = 2 };

struct KosyncTabUi {
    lv_obj_t* toggle = nullptr;
    lv_obj_t* server_row = nullptr;
    lv_obj_t* user_row = nullptr;
    lv_obj_t* password_row = nullptr;
    lv_obj_t* status = nullptr;
    lv_obj_t* editor = nullptr;    // full-screen text editor panel
    lv_obj_t* keyboard = nullptr;  // on-screen keyboard card
    lv_obj_t* edit_label = nullptr;
    KosyncField field = KosyncField::kServer;
    std::string text;              // text being edited
};

KosyncTabUi s_ui;
std::atomic<uint32_t> s_generation{0};  // invalidates late network replies after the tab is rebuilt or left
int s_auth_status = 0;
bool s_auth_ok = false;

lv_obj_t* RowValueLabel(lv_obj_t* row) {
    // SettingsCreateListRow: [title, value, (arrow)] — the value label is the second child.
    if (row == nullptr || lv_obj_get_child_count(row) < 2) {
        return nullptr;
    }
    lv_obj_t* value = lv_obj_get_child(row, 1);
    return lv_obj_check_type(value, &lv_label_class) ? value : nullptr;
}

void SetRowValue(lv_obj_t* row, const char* text) {
    if (lv_obj_t* value = RowValueLabel(row)) {
        lv_obj_set_style_max_width(value, LV_PCT(60), 0);
        lv_label_set_long_mode(value, LV_LABEL_LONG_WRAP);
        lv_label_set_text(value, text);
    }
}

void SetStatus(const char* text) {
    if (s_ui.status != nullptr) {
        lv_label_set_text(s_ui.status, text);
    }
}

void Refresh() {
    const KosyncConfig config = KosyncLoadConfig();
    if (s_ui.toggle != nullptr) {
        lv_obj_set_state(s_ui.toggle, LV_STATE_CHECKED, config.enabled);
    }
    SetRowValue(s_ui.server_row, config.server.empty() ? "Chưa nhập" : config.server.c_str());
    SetRowValue(s_ui.user_row, config.username.empty() ? "Chưa nhập" : config.username.c_str());
    SetRowValue(s_ui.password_row, config.userkey.empty() ? "Chưa nhập" : "Đã lưu");
}

/* ---------- Text editor with the on-screen keyboard ---------- */

void RefreshEditLabel() {
    if (s_ui.edit_label == nullptr) {
        return;
    }
    if (s_ui.field == KosyncField::kPassword) {
        std::string masked(s_ui.text.size(), '*');
        masked.push_back('|');
        lv_label_set_text(s_ui.edit_label, masked.c_str());
    } else {
        std::string shown = s_ui.text + "|";
        lv_label_set_text(s_ui.edit_label, shown.c_str());
    }
}

void CloseEditor() {
    if (s_ui.keyboard != nullptr && lv_obj_is_valid(s_ui.keyboard)) {
        lv_obj_delete(s_ui.keyboard);
    }
    if (s_ui.editor != nullptr && lv_obj_is_valid(s_ui.editor)) {
        lv_obj_delete(s_ui.editor);
    }
    s_ui.keyboard = nullptr;
    s_ui.editor = nullptr;
    s_ui.edit_label = nullptr;
    s_ui.text.clear();
}

void SaveEditor() {
    KosyncConfig config = KosyncLoadConfig();
    std::string text = s_ui.text;
    switch (s_ui.field) {
        case KosyncField::kServer:
            while (!text.empty() && text.back() == ' ') {
                text.pop_back();
            }
            if (!text.empty() && text.find("://") == std::string::npos) {
                text = "https://" + text;
            }
            config.server = text;
            break;
        case KosyncField::kUser:
            config.username = text;
            break;
        case KosyncField::kPassword:
            config.userkey = text.empty() ? std::string() : KosyncMd5Hex(text);
            break;
    }
    const bool saved = KosyncSaveConfig(config);
    CloseEditor();
    Refresh();
    SetStatus(saved ? "Đã lưu." : "Không lưu được.");
}

void OnKeyboard(ScreenKeyboardEvent event, const char* text, void*) {
    switch (event) {
        case ScreenKeyboardEvent::kInsert:
            if (text != nullptr && s_ui.text.size() < 120) {
                s_ui.text += text;
            }
            break;
        case ScreenKeyboardEvent::kBackspace:
            if (!s_ui.text.empty()) {
                size_t len = s_ui.text.size();
                do {
                    --len;
                } while (len > 0 && (static_cast<unsigned char>(s_ui.text[len]) & 0xC0) == 0x80);
                s_ui.text.resize(len);
            }
            break;
        case ScreenKeyboardEvent::kClear:
            s_ui.text.clear();
            break;
        case ScreenKeyboardEvent::kConfirm:
            SaveEditor();
            return;
    }
    RefreshEditLabel();
}

lv_obj_t* MakeButton(lv_obj_t* parent, const char* text, lv_event_cb_t cb) {
    lv_obj_t* btn = lv_button_create(parent);
    lv_obj_set_size(btn, UiSx(120), UiSy(44));
    lv_obj_set_style_bg_color(btn, UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(btn, UiColorForeground(), 0);
    lv_obj_set_style_border_width(btn, UiSx(2), 0);
    lv_obj_set_style_radius(btn, UiSx(8), 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_t* label = lv_label_create(btn);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_color(label, UiColorForeground(), 0);
    lv_obj_set_style_text_font(label, UiFont(), 0);
    lv_obj_center(label);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, nullptr);
    return btn;
}

void OpenEditor(lv_obj_t* anchor, KosyncField field) {
    CloseEditor();
    const KosyncConfig config = KosyncLoadConfig();
    s_ui.field = field;
    const char* title = "Máy chủ";
    const char* hint = "Ví dụ: https://sync.koreader.rocks";
    switch (field) {
        case KosyncField::kServer:
            s_ui.text = config.server;
            break;
        case KosyncField::kUser:
            title = "Tên đăng nhập";
            hint = "Tên tài khoản đồng bộ KOReader của anh.";
            s_ui.text = config.username;
            break;
        case KosyncField::kPassword:
            title = "Mật khẩu";
            hint = "Máy chỉ lưu mã băm MD5 của mật khẩu, giống KOReader.";
            s_ui.text.clear();
            break;
    }

    lv_obj_t* screen = lv_obj_get_screen(anchor);
    lv_obj_t* editor = lv_obj_create(screen);
    s_ui.editor = editor;
    lv_obj_remove_style_all(editor);
    lv_obj_set_size(editor, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(editor, UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(editor, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(editor, UiSx(16), 0);
    lv_obj_set_style_pad_row(editor, UiSy(12), 0);
    lv_obj_set_flex_flow(editor, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_flag(editor, LV_OBJ_FLAG_CLICKABLE);  // swallow touches meant for the page below
    lv_obj_clear_flag(editor, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* title_lbl = lv_label_create(editor);
    lv_label_set_text(title_lbl, title);
    lv_obj_set_style_text_font(title_lbl, UiFont(), 0);
    lv_obj_set_style_text_color(title_lbl, UiColorForeground(), 0);

    lv_obj_t* hint_lbl = lv_label_create(editor);
    lv_obj_set_width(hint_lbl, LV_PCT(100));
    lv_label_set_long_mode(hint_lbl, LV_LABEL_LONG_WRAP);
    lv_label_set_text(hint_lbl, hint);
    lv_obj_set_style_text_font(hint_lbl, UiFont(), 0);
    lv_obj_set_style_text_color(hint_lbl, UiColorForeground(), 0);

    lv_obj_t* box = lv_obj_create(editor);
    lv_obj_remove_style_all(box);
    lv_obj_set_width(box, LV_PCT(100));
    lv_obj_set_height(box, LV_SIZE_CONTENT);
    lv_obj_set_style_border_color(box, UiColorForeground(), 0);
    lv_obj_set_style_border_width(box, UiSx(2), 0);
    lv_obj_set_style_radius(box, UiSx(6), 0);
    lv_obj_set_style_pad_all(box, UiSx(10), 0);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    s_ui.edit_label = lv_label_create(box);
    lv_obj_set_width(s_ui.edit_label, LV_PCT(100));
    lv_label_set_long_mode(s_ui.edit_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(s_ui.edit_label, UiFont(), 0);
    lv_obj_set_style_text_color(s_ui.edit_label, UiColorForeground(), 0);

    lv_obj_t* buttons = lv_obj_create(editor);
    lv_obj_remove_style_all(buttons);
    lv_obj_set_size(buttons, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(buttons, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(buttons, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    MakeButton(buttons, "Huỷ", [](lv_event_t*) { CloseEditor(); });
    MakeButton(buttons, "Lưu", [](lv_event_t*) { SaveEditor(); });

    s_ui.keyboard = ScreenKeyboardCreate(screen, OnKeyboard);
    if (s_ui.keyboard != nullptr) {
        ScreenKeyboardReset(s_ui.keyboard);
        lv_obj_move_foreground(s_ui.keyboard);
    }
    RefreshEditLabel();
}

/* ---------- Page events ---------- */

void OnToggle(lv_event_t* e) {
    KosyncConfig config = KosyncLoadConfig();
    config.enabled = lv_obj_has_state(lv_event_get_current_target_obj(e), LV_STATE_CHECKED);
    KosyncSaveConfig(config);
    if (config.enabled && !KosyncReady(config)) {
        SetStatus("Nhập máy chủ, tên đăng nhập và mật khẩu để bắt đầu đồng bộ.");
    } else {
        SetStatus(config.enabled ? "Đã bật đồng bộ." : "Đã tắt đồng bộ.");
    }
}

void OnFieldClicked(lv_event_t* e) {
    const auto field = static_cast<KosyncField>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    OpenEditor(lv_event_get_current_target_obj(e), field);
}

void ShowAuthResult(void* user_data) {
    if (static_cast<uint32_t>(reinterpret_cast<uintptr_t>(user_data)) != s_generation.load()) {
        return;
    }
    if (s_auth_ok) {
        SetStatus("Kết nối được. Tài khoản đúng.");
        return;
    }
    char text[96];
    if (s_auth_status == 401 || s_auth_status == 403) {
        std::snprintf(text, sizeof(text), "Sai tên đăng nhập hoặc mật khẩu (HTTP %d).", s_auth_status);
    } else if (s_auth_status == 0) {
        std::snprintf(text, sizeof(text), "Không kết nối được máy chủ. Kiểm tra Wi-Fi và địa chỉ.");
    } else {
        std::snprintf(text, sizeof(text), "Máy chủ trả về HTTP %d.", s_auth_status);
    }
    SetStatus(text);
}

void OnTestClicked(lv_event_t*) {
    const KosyncConfig config = KosyncLoadConfig();
    if (config.server.empty() || config.username.empty() || config.userkey.empty()) {
        SetStatus("Hãy nhập máy chủ, tên đăng nhập và mật khẩu trước.");
        return;
    }
    SetStatus("Đang kiểm tra...");
    const uint32_t generation = s_generation.load();
    const bool scheduled = KosyncRequestAuth(config, [generation](bool ok, int status) {
        s_auth_ok = ok;
        s_auth_status = status;
        ScreenLvAsync(ShowAuthResult, reinterpret_cast<void*>(static_cast<uintptr_t>(generation)));
    });
    if (!scheduled) {
        SetStatus("Máy đang bận, thử lại sau.");
    }
}

}  // namespace

void SettingsKosyncTab_Build(lv_obj_t* page) {
    CloseEditor();
    s_ui = {};
    s_generation.fetch_add(1);

    auto* toggle_section = SettingsCreateSection(page, "Đồng bộ KOReader");
    auto* toggle_group = SettingsCreateListGroup(toggle_section);
    s_ui.toggle = SettingsCreateToggle(toggle_group, "Đồng bộ tiến độ đọc", OnToggle);
    SettingsCreateSectionHint(toggle_section,
                              "Tự lưu trang đang đọc (khi đóng sách và vài phút một lần lúc đang đọc). Mở sách sẽ tự nhảy "
                              "tới chỗ máy khác đã đọc xa hơn. "
                              "Dùng được với KOReader và các máy Monoleaf khác.");

    auto* account = SettingsCreateSection(page, "Tài khoản");
    auto* group = SettingsCreateListGroup(account);
    s_ui.server_row = SettingsCreateListRow(group, "Máy chủ", "...", OnFieldClicked,
                                            static_cast<intptr_t>(KosyncField::kServer));
    s_ui.user_row =
        SettingsCreateListRow(group, "Tên đăng nhập", "...", OnFieldClicked, static_cast<intptr_t>(KosyncField::kUser));
    s_ui.password_row = SettingsCreateListRow(group, "Mật khẩu", "...", OnFieldClicked,
                                              static_cast<intptr_t>(KosyncField::kPassword));
    SettingsCreateListRow(group, "Kiểm tra kết nối", "", OnTestClicked, 0);

    s_ui.status = SettingsCreateSectionHint(account,
                                            "Tạo tài khoản miễn phí trong KOReader (Tools → Progress sync → "
                                            "Register) rồi nhập giống hệt ở đây. Vị trí khớp theo phần trăm, "
                                            "nên KOReader có thể lệch vài dòng.");
    Refresh();
}

void SettingsKosyncTab_Reset() {
    CloseEditor();
    s_generation.fetch_add(1);
    s_ui = {};
}
