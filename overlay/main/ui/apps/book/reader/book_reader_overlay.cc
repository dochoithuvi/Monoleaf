#pragma GCC optimize("O1")

#include <cstdio>
#include <lvgl.h>
#include <utility>
#include "ui/apps/book/reader/book_reader_overlay.h"
#include "ui/apps/book/reader/book_auto_turn.h"
#include "ui/apps/book/book_screen_priv.h"
#include "ui/apps/book/settings/book_font_multi.h"
#include "ui/apps/book/book_font_runtime.h"
#include "ui/apps/book/book_geom.h"
#include "ui/apps/book/reader/book_layout_debounce.h"
#include "ui/apps/book/reader/book_layout_worker.h"
#include "ui/apps/book/reader/book_open_worker.h"
#include "business/reader/book_reader_prefs.h"
#include "ui/apps/book/settings/book_ttf_panel.h"
#include "ui/apps/book/reader/book_toc_footer.h"
#include "ui/apps/book/reader/monoleaf_dictionary_card.h"
#include "ui/apps/book/reader/monoleaf_opening_page.h"
#include "ui/apps/book/book_nav.h"
#include "ui/apps/book/reader/book_reader_body.h"
#include "ui/apps/book/settings/book_settings_sheet.h"
#include "ui/common/drawing/adapter/epd_refresh.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"

// Monoleaf: LVGL draws an object again whenever a style or a flag of it is set, also to what it was. These run after every
// change of the text, and had the whole sheet drawn again with it.
static void SetHidden(lv_obj_t* object, bool hidden) {
    if (lv_obj_has_flag(object, LV_OBJ_FLAG_HIDDEN) == hidden) {
        return;
    }
    hidden ? lv_obj_add_flag(object, LV_OBJ_FLAG_HIDDEN) : lv_obj_remove_flag(object, LV_OBJ_FLAG_HIDDEN);
}

static void SetBackgroundOpacity(lv_obj_t* object, lv_opa_t opacity) {
    if (lv_obj_get_style_bg_opa(object, LV_PART_MAIN) != opacity) {
        lv_obj_set_style_bg_opa(object, opacity, 0);
    }
}

void SetReadStatusVisible(bool visible) {
    auto& st = Book_State();
    if (st.reader.status_bar != nullptr && lv_obj_is_valid(st.reader.status_bar)) {
        if (visible) {
            // 盖在正文上时需白底，否则字迹透出
            if (!lv_color_eq(lv_obj_get_style_bg_color(st.reader.status_bar, LV_PART_MAIN), UiColorBackground())) {
                lv_obj_set_style_bg_color(st.reader.status_bar, UiColorBackground(), 0);
            }
            SetBackgroundOpacity(st.reader.status_bar, LV_OPA_COVER);
            SetHidden(st.reader.status_bar, false);
        } else {
            SetHidden(st.reader.status_bar, true);
            SetBackgroundOpacity(st.reader.status_bar, LV_OPA_TRANSP);
        }
    }
    if (st.reader.status_overlay != nullptr && lv_obj_is_valid(st.reader.status_overlay)) {
        // overlay 叠在图标行上，保持透明以免盖住电量/网络
        if (visible) {
            SetBackgroundOpacity(st.reader.status_overlay, LV_OPA_TRANSP);
        }
        SetHidden(st.reader.status_overlay, !visible);
    }
}

// 状态栏中央（时钟位）：有文案则显示，nullptr/空则藏起
void SetReadStatusCenterTitle(const char* title) {
    auto& st = Book_State();
    if (st.reader.status_label == nullptr || !lv_obj_is_valid(st.reader.status_label)) {
        return;
    }
    if (title != nullptr && title[0] != '\0') {
        lv_label_set_text(st.reader.status_label, title);
        lv_obj_clear_flag(st.reader.status_label, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_label_set_text(st.reader.status_label, "");
        lv_obj_add_flag(st.reader.status_label, LV_OBJ_FLAG_HIDDEN);
    }
}

void SetReadSettingsSheetVisible(bool visible) {
    if (ReaderAutoTurnEnabled()) {
        ResetReaderAutoTurnDeadline();
    }
    auto& st = Book_State();
    if (st.settings.settings_sheet == nullptr || !lv_obj_is_valid(st.settings.settings_sheet)) {
        return;
    }
    if (visible) {
        ApplyReaderChromeSize();
        // Monoleaf: a sheet that comes back takes its new place first, or where it was last time is drawn again too.
        if (lv_obj_has_flag(st.settings.settings_sheet, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_update_layout(st.settings.settings_sheet);
        }
        SetHidden(st.settings.settings_sheet, false);
    } else {
        const bool was_visible = lv_obj_is_visible(st.settings.settings_sheet);
        if (was_visible && !st.reader.standby_paused && st.reader.read_scr == lv_screen_active()) {
            EpdRequestContentChange();
        }
        SetHidden(st.settings.settings_sheet, true);
        if (was_visible && !ReaderPageImagesHint()) {
            EpdRequestBlackEqualization();
        }
    }
}

void HideReadChrome() {
    CancelReadFontScan();
    CloseBookmarkMessage();
    ResetBookmarkSelection();
    auto& st = Book_State();
    ScreenPaintCoalesceReset(&s_settings_sheet_paint);
    TtfPanelClose();
    st.settings.font_multi = false;
    st.settings.font_suppress_click_until_us = 0;
    st.settings.font_suppress_click_idx = -1;
    st.settings.font_suppress_next_click = false;
    st.settings.font_selected.clear();
    SetReadStatusCenterTitle(nullptr);
    SetReadStatusVisible(false);
    SetReadSettingsSheetVisible(false);
    const bool was_overlay = IsReadOverlayChrome(st.reader.read_chrome);
    const bool was_settings = (st.reader.read_chrome == BookUiState::ReadChrome::kSettings);
    CancelBookDetails();
    st.reader.settings_resume_after_open = false;
    st.reader.read_chrome = BookUiState::ReadChrome::kReading;
    // 设置卡片盖在正文上：关掉即可，不必重绘；目录整页需恢复正文
    SyncReaderAaForImmersion(true);
    if (was_overlay && !was_settings && st.reader.session && st.reader.session->IsOpen() &&
        st.reader.content != nullptr) {
        ApplyReaderPageGeometry(ReaderGeomMode::kImmersive);
        RenderReaderPage();
    } else if (was_settings) {
        // 仅提交尚未应用的排版；未改设置时保留当前正文。
        FlushLayoutDebounce();
        // 目录与字体列表可持有大量控件，关闭后释放卡片内容。
        ClearSettingsSheetWidgetRefs();
        if (st.settings.settings_sheet && lv_obj_is_valid(st.settings.settings_sheet))
            lv_obj_clean(st.settings.settings_sheet);
        st.settings.reader_sheet_cover.Reset();
        ApplyReaderPageGeometry(ReaderGeomMode::kImmersive);
        // 打开漫画设置时已取消图片解码，关闭后恢复当前页及预取。
        if (ReaderPageImagesHint()) {
            RenderReaderPage();
        } else {
            // Monoleaf: the page behind the Fonts sheet comes back together with the sheet going away.
            DrawUncoveredText();
        }
    }
}

// 设置卡控件已缓存时原地刷；不再因按下推迟整卡 clean（±/翻页不拆树）
void ClearSettingsSheetWidgetRefs() {
    ResetReadingSheetLiveRefs();
    auto& st = Book_State();
    if (st.settings.reader_sheet_scrolling) {
        st.settings.reader_sheet_scrolling = false;
        EpdSetUiScrolling(false);
    }
    st.settings.reader_sheet_body = nullptr;
    st.settings.reader_sheet_scroll = nullptr;
    st.settings.sheet_font_title = nullptr;
    st.settings.sheet_font_multi_bar = nullptr;
    st.ttf.ttf_sheet = nullptr;
    for (int i = 0; i < kFontListPageSize; ++i) {
        st.ttf.ttf_rows[i] = {};
    }
    st.ttf.ttf_bar = nullptr;
    st.ttf.ttf_pct_lbl = nullptr;
    st.ttf.ttf_msg_lbl = nullptr;
    st.ttf.ttf_size_value = nullptr;
    st.ttf.ttf_size_dec = nullptr;
    st.ttf.ttf_size_inc = nullptr;
}

bool SettingsSheetWidgetsReady() {
    auto& st = Book_State();
    return st.settings.reader_sheet_body != nullptr && lv_obj_is_valid(st.settings.reader_sheet_body);
}

void SetSheetBtnEnabled(lv_obj_t* btn, bool enabled) {
    if (btn == nullptr || !lv_obj_is_valid(btn)) {
        return;
    }
    if (enabled) {
        lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_opa(btn, LV_OPA_COVER, 0);
    } else {
        lv_obj_clear_flag(btn, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_opa(btn, LV_OPA_COVER, 0);
    }
}

static bool s_sheet_waits = false;  // Monoleaf: something was to change on it while its book was being opened

// Another task has the book then, and the sheet asks it for its name and its chapters.
bool SheetWaitsForBook() {
    s_sheet_waits = s_sheet_waits || Book_State().reader.opening.load();
    return Book_State().reader.opening.load();
}

void SettingsSheetAfterOpen() {
    if (std::exchange(s_sheet_waits, false)) {
        RequestSettingsSheetPaint();
    }
}

void RefreshSettingsSheet() {
    if (Book_State().reader.standby_paused || SheetWaitsForBook()) {
        return;
    }
    if (Book_State().settings.reader_sheet_scrolling) {
        return;
    }
    if (Book_State().reader.read_chrome == BookUiState::ReadChrome::kSettings && !RefreshReadingSheetInPlace()) {
        RebuildSettingsSheet();
    }
}

// 排版后保卡可见；控件已由 coalesce/Rebuild 就绪则不再叠刷
void EnsureSettingsSheetAfterLayout() {
    SetReadStatusVisible(true);
    SetReadSettingsSheetVisible(true);
    if (!SettingsSheetWidgetsReady()) {
        RebuildSettingsSheet();
    } else if (!ReadingSheetShowsLayout()) {  // Monoleaf: the option that was tapped is marked already
        RequestSettingsSheetPaint();
    }
}

void ShowReadSettingsSheet(bool default_duration) {
    auto& st = Book_State();
    // Monoleaf: or it comes with the kept page, while its book is still closed (see OpeningSheetShown()).
    if (st.reader.read_scr == nullptr || st.reader.opening.load() || !st.reader.session ||
        (!st.reader.session->IsOpen() && !OpeningPageShown())) {
        return;
    }
    if (ReaderPageImagesHint()) {
        CancelPageImageLoad();
    }
    if (default_duration) {
        // A fresh reader tap starts at duration, never resurrecting an import subpanel.
        TtfPanelClose();
        ResetBookmarkSelection();
        st.settings.reader_tab = 4;  // Monoleaf tabs: 0 toc, 1 font, 2 marks, 3 settings, 4 duration
        st.settings.audiobook_voice_picker = false;
        st.settings.audiobook_custom_timer_picker = false;
    }
    if (st.settings.reader_tab == 1) {
        StartReadFontScan(true);
    } else {
        LeaveReadFontList();
        PrepareReadFontList();
    }
    if (st.settings.reader_tab == 0 || st.settings.reader_tab == 1) {
        st.settings.reader_scroll[st.settings.reader_tab] = -1;
    }
    CloseDictionaryCard();
    st.reader.read_chrome = BookUiState::ReadChrome::kSettings;
    SyncReaderAaForImmersion(true);
    SetReadStatusCenterTitle(nullptr);
    SetReadStatusVisible(true);
    SetReadSettingsSheetVisible(true);

    RebuildSettingsSheet();
}

void OpenReadToc() {
    ResetBookmarkSelection();
    Book_State().settings.reader_tab = 0;
    Book_State().settings.audiobook_voice_picker = false;
    Book_State().settings.audiobook_custom_timer_picker = false;
    ShowReadSettingsSheet(false);
}

void OpenReadBookmarks() {
    Book_State().settings.reader_tab = 2;
    Book_State().settings.audiobook_voice_picker = false;
    Book_State().settings.audiobook_custom_timer_picker = false;
    ShowReadSettingsSheet(false);
}

void OpenReadFontSettings() {
    ResetBookmarkSelection();
    Book_State().settings.reader_tab = 1;
    Book_State().settings.audiobook_voice_picker = false;
    Book_State().settings.audiobook_custom_timer_picker = false;
    ShowReadSettingsSheet(false);
}

void OpenReadSettings() {
    ResetBookmarkSelection();
    Book_State().settings.reader_tab = 3;
    Book_State().settings.reader_settings_page = 0;
    Book_State().settings.audiobook_voice_picker = false;
    Book_State().settings.audiobook_custom_timer_picker = false;
    ShowReadSettingsSheet(false);
}
