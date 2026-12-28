/**
 * @file settings_kosync_tab.cc
 * @brief Monoleaf: Settings → KOReader Sync. Server, username and password are typed on the on-screen keyboard.
 */
#include "ui/apps/settings/settings_kosync_tab.h"

#include <atomic>
#include <ctime>
#include <memory>
#include <new>
#include "ui/home/monoleaf_ui.h"
#include "ui/home/home_minimal.h"
#include "business/reader/book_home_snapshot.h"
#include "business/reader/book_library.h"
#include "business/reader/book_progress_cache.h"
#include "business/reader/book_session.h"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include "business/reader/monoleaf_kosync.h"
#include "ui/apps/settings/settings_common.h"
#include "ui/common/drawing/font/ui_fonts.h"
#include "ui/common/drawing/rendering/epd_content_policy.h"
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
    lv_obj_t* last_sync = nullptr;
    lv_obj_t* sync_button = nullptr;
    std::string book_path;
    lv_obj_t* editor = nullptr;    // full-screen text editor panel
    lv_obj_t* keyboard = nullptr;  // on-screen keyboard card
    lv_obj_t* edit_label = nullptr;
    KosyncField field = KosyncField::kServer;
    std::string text;              // text being edited
    lv_obj_t* match_row = nullptr;
    lv_obj_t* bookmarks = nullptr;  // only shown for a CrossPoint Sync server
    bool show_password = false;    // Show/Hide while typing the password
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
    SetRowValue(s_ui.server_row, config.server.empty() ? "Not set" : config.server.c_str());
    SetRowValue(s_ui.user_row, config.username.empty() ? "Not set" : config.username.c_str());
    SetRowValue(s_ui.password_row, config.userkey.empty() ? "Not set" : "Saved");
    SetRowValue(s_ui.match_row, config.match_filename ? "File name" : "File content");
    if (s_ui.bookmarks != nullptr) {
        lv_obj_set_state(s_ui.bookmarks, LV_STATE_CHECKED, config.send_bookmarks);
        lv_obj_set_flag(lv_obj_get_parent(s_ui.bookmarks), LV_OBJ_FLAG_HIDDEN, !KosyncServerTakesBookmarks(config.server));
    }
}

// Same two choices as KOReader: Progress sync -> Document matching method.
void OnMatchClicked(lv_event_t*) {
    KosyncConfig config = KosyncLoadConfig();
    config.match_filename = !config.match_filename;
    if (!KosyncSaveConfig(config)) {
        SetStatus("Could not save the setting.");
        return;
    }
    SetStatus(config.match_filename
                  ? "Books now match by file name. Set KOReader to Filename too."
                  : "Books now match by file content (KOReader default: Binary).");
    Refresh();
}

/* ---------- Text editor with the on-screen keyboard ---------- */

void RefreshEditLabel() {
    if (s_ui.edit_label == nullptr) {
        return;
    }
    if (s_ui.field == KosyncField::kPassword && !s_ui.show_password) {
        const std::string masked(s_ui.text.size(), '*');
        lv_label_set_text(s_ui.edit_label, masked.c_str());
    } else {
        lv_label_set_text(s_ui.edit_label, s_ui.text.c_str());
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
    s_ui.show_password = false;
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
    SetStatus(saved ? "Saved." : "Could not save.");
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
    const char* title = "Server";
    const char* hint = "Example: https://sync.koreader.rocks";
    switch (field) {
        case KosyncField::kServer:
            s_ui.text = config.server;
            break;
        case KosyncField::kUser:
            title = "Username";
            hint = "Your KOReader sync username.";
            s_ui.text = config.username;
            break;
        case KosyncField::kPassword:
            title = "Password";
            hint = "Only the password MD5 hash is stored, as in KOReader.";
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
    EpdSetContentRole(s_ui.edit_label, EpdContentRole::FastMonochrome);  // typed text must not need the slow grey update
    lv_obj_set_width(s_ui.edit_label, LV_PCT(100));
    lv_label_set_long_mode(s_ui.edit_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(s_ui.edit_label, UiFont(), 0);
    lv_obj_set_style_text_color(s_ui.edit_label, UiColorForeground(), 0);

    lv_obj_t* buttons = lv_obj_create(editor);
    lv_obj_remove_style_all(buttons);
    lv_obj_set_size(buttons, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(buttons, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(buttons, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    MakeButton(buttons, "Cancel", [](lv_event_t*) { CloseEditor(); });
    if (field == KosyncField::kPassword) {
        lv_obj_t* reveal = MakeButton(buttons, "Show", [](lv_event_t* e) {
            s_ui.show_password = !s_ui.show_password;
            lv_obj_t* label = lv_obj_get_child(lv_event_get_current_target_obj(e), 0);
            lv_label_set_text(label, s_ui.show_password ? "Hide" : "Show");
            RefreshEditLabel();
        });
        (void)reveal;
    }
    MakeButton(buttons, "Save", [](lv_event_t*) { SaveEditor(); });

    s_ui.keyboard = ScreenKeyboardCreate(screen, nullptr, OnKeyboard);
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
        SetStatus("Enter server, username and password to start syncing.");
    } else {
        SetStatus(config.enabled ? "Sync enabled." : "Sync disabled.");
    }
}

void OnBookmarksToggle(lv_event_t* e) {
    KosyncConfig config = KosyncLoadConfig();
    config.send_bookmarks = lv_obj_has_state(lv_event_get_current_target_obj(e), LV_STATE_CHECKED);
    if (!KosyncSaveConfig(config)) {
        SetStatus("Could not save the setting.");
        Refresh();
        return;
    }
    SetStatus(config.send_bookmarks ? "Bookmarks go to CrossPoint Sync with the reading position, with the first words of the page."
                                    : "Bookmarks stay on this reader.");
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
        SetStatus("Connected. Account verified.");
        return;
    }
    char text[96];
    if (s_auth_status == 401 || s_auth_status == 403) {
        std::snprintf(text, sizeof(text), "Invalid username or password (HTTP %d).", s_auth_status);
    } else if (s_auth_status == 0) {
        std::snprintf(text, sizeof(text), "Cannot connect. Check Wi-Fi and server address.");
    } else {
        std::snprintf(text, sizeof(text), "Server returned HTTP %d.", s_auth_status);
    }
    SetStatus(text);
}

void OnTestClicked(lv_event_t*) {
    const KosyncConfig config = KosyncLoadConfig();
    if (config.server.empty() || config.username.empty() || config.userkey.empty()) {
        SetStatus("Enter server, username and password first.");
        return;
    }
    SetStatus("Checking...");
    const uint32_t generation = s_generation.load();
    const bool scheduled = KosyncRequestAuth(config, [generation](bool ok, int status) {
        s_auth_ok = ok;
        s_auth_status = status;
        ScreenLvAsync(ShowAuthResult, reinterpret_cast<void*>(static_cast<uintptr_t>(generation)));
    });
    if (!scheduled) {
        SetStatus("Busy. Try again.");
    }
}

void UpdateLastSync(){
    if(!s_ui.last_sync)return;
    const time_t when=static_cast<time_t>(KosyncLastPushTime(s_ui.book_path));
    struct tm local{};
    char text[64]="Not confirmed";
    if(when>1577836800&&localtime_r(&when,&local))std::strftime(text,sizeof(text),"%b %d, %H:%M",&local);
    lv_label_set_text(s_ui.last_sync,text);
}
struct ManualResult{uint32_t generation;std::string message;};
void FinishManual(uint32_t generation,const char* message){
    auto* result=new(std::nothrow) ManualResult{generation,message};
    if(!result)return;
    if(!ScreenLvAsync([](void* arg){
        std::unique_ptr<ManualResult> result(static_cast<ManualResult*>(arg));
        if(result->generation!=s_generation.load())return;
        if(s_ui.sync_button)lv_obj_clear_state(s_ui.sync_button,LV_STATE_DISABLED);
        SetStatus(result->message.c_str());UpdateLastSync();
    },result))delete result;
}
void OnSyncNow(lv_event_t*){
    if(!KosyncReady(KosyncLoadConfig())){SetStatus("Enable sync and set up your account first.");return;}
    const auto path=s_ui.book_path;
    BookSession::ProgressPeek peek{};
    if(path.empty()||!BookProgressCacheTryGet(path.c_str(),peek)||peek.progress_x10<0){
        SetStatus("Open your book first to load its reading position.");return;
    }
    const auto generation=s_generation.load();
    const int local=peek.progress_x10;
    lv_obj_add_state(s_ui.sync_button,LV_STATE_DISABLED);
    SetStatus("Checking remote progress...");
    if(!KosyncRequestPull(path,[generation,path,local](bool ok,const KosyncRemote& remote){
        if(generation!=s_generation.load())return;
        if(!ok){FinishManual(generation,"Could not check remote progress. Nothing uploaded.");return;}
        if(remote.found&&!remote.outdated&&remote.permille>local){
            FinishManual(generation,"Remote position is ahead. Open the book to resume it.");return;
        }
        // The manual screen has percentage only. Do not replace an equal remote XPointer.
        if(remote.found&&remote.permille==local){FinishManual(generation,"Progress already matches.");return;}
        if(!KosyncRequestPush(path,local,-1,[generation](bool saved){
            FinishManual(generation,saved?"Reading progress uploaded.":"Upload failed. Try again.");
        }))FinishManual(generation,"Sync is busy or disabled.");
    }))FinishManual(generation,"Sync could not start.");
}

}  // namespace

void SettingsKosyncTab_Build(lv_obj_t* page) {
    CloseEditor();
    s_ui = {};
    s_generation.fetch_add(1);

    auto* hero=MlBox(page,false);
    lv_obj_set_size(hero,LV_PCT(100),MlD(106));
    if (!UiDecorativeArtHidden()) MlAtelierArt(hero,true,0);
    auto* brand=MlLabel(hero,"monoleaf. sync",MlText::Title);lv_obj_set_pos(brand,MlD(10),MlD(14));
    auto* intro=MlLabel(hero,"Keep your reading position across devices.",MlText::Key,MlD(210),LV_LABEL_LONG_WRAP);lv_obj_set_pos(intro,MlD(10),MlD(38));
    s_ui.book_path=BookHomeSnapshotLoadLatestAbsPath();
    auto* card=MlCard(page,10);
    auto* book=MlRow(card,8);lv_obj_set_width(book,LV_PCT(100));
    auto* cover=MlBox(book,false);lv_obj_set_size(cover,MlD(72),MlD(96));
    if(!HomeMinimal_AttachCachedCover(cover,s_ui.book_path,MlD(72),MlD(96))){
        auto* placeholder=MlLabel(cover,"EPUB",MlText::Meta);lv_obj_center(placeholder);
    }
    auto* detail=MlColumn(book,4);lv_obj_set_width(detail,0);lv_obj_set_flex_grow(detail,1);
    MlLabel(detail,"CURRENT BOOK",MlText::Caps);
    const auto title=s_ui.book_path.empty()?std::string("No book selected"):TitleFromPath(s_ui.book_path.c_str());
    MlLabel(detail,title.c_str(),MlText::Key,LV_PCT(100),LV_LABEL_LONG_DOT);
    BookSession::ProgressPeek peek{};
    const bool known=!s_ui.book_path.empty()&&BookProgressCacheTryGet(s_ui.book_path.c_str(),peek)&&peek.progress_x10>=0;
    char progress[32]="Progress unavailable";
    if(known)std::snprintf(progress,sizeof(progress),"%d%% read",peek.progress_x10/10);
    MlLabel(detail,progress,MlText::Key);
    if(known)MlProgress(detail,MlD(170),5,peek.progress_x10);
    auto* toggle_section = SettingsCreateSection(page, "Reading progress");
    auto* toggle_group = SettingsCreateListGroup(toggle_section);
    auto* last_row = SettingsCreateListRow(toggle_group, "Last upload", "Not confirmed", nullptr, 0, false);
    s_ui.last_sync = RowValueLabel(last_row);
    UpdateLastSync();
    s_ui.toggle = SettingsCreateToggle(toggle_group, "Automatic sync", OnToggle);
    s_ui.sync_button=MlPillButton(page,"Sync now",true,44,OnSyncNow);
    s_ui.status=SettingsCreateSectionHint(page,"Pulls progress when opening a book; saves changed progress while reading (Wi-Fi woken at most every 15 min) and when closing.");
    auto* account = SettingsCreateSection(page, "Account");
    auto* group = SettingsCreateListGroup(account);
    s_ui.server_row = SettingsCreateListRow(group, "Server", "...", OnFieldClicked,
                                            static_cast<intptr_t>(KosyncField::kServer));
    s_ui.bookmarks = SettingsCreateToggle(group, "Send bookmarks to CrossPoint Sync", OnBookmarksToggle);
    s_ui.user_row =
        SettingsCreateListRow(group, "Username", "...", OnFieldClicked, static_cast<intptr_t>(KosyncField::kUser));
    s_ui.password_row = SettingsCreateListRow(group, "Password", "...", OnFieldClicked,
                                              static_cast<intptr_t>(KosyncField::kPassword));
    s_ui.match_row = SettingsCreateListRow(group, "Match books by", "...", OnMatchClicked, 0);
    SettingsCreateListRow(group, "Test connection", "", OnTestClicked, 0);

    SettingsCreateSectionHint(account,
                                            "Create a free KOReader account (Tools → Progress sync → "
                                            "Register), then enter the same credentials here. Position matches by percentage, "
                                            "so KOReader may differ by a few lines. Match books by must be the same on every device: "
                                            "File content = KOReader Binary, File name = KOReader Filename.");
    Refresh();
}

void SettingsKosyncTab_Reset() {
    CloseEditor();
    s_generation.fetch_add(1);
    s_ui = {};
}
