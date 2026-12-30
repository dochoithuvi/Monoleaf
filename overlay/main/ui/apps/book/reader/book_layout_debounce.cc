
#include <algorithm>
#include <cstring>
#include <utility>
#include <esp_log.h>
#include <esp_timer.h>
#include <lvgl.h>
#include "ui/apps/book/reader/book_layout_debounce.h"
#include "assets/lang_reader.h"
#include "business/reader/reader.h"
#include "infra/monoleaf_perf.h"
#include "infra/monoleaf_picture_first.h"
#include "ui/common/drawing/adapter/epd_refresh.h"
#include "ui/common/drawing/adapter/lv_adapter_display.h"
#include "ui/common/drawing/adapter/monoleaf_frame_hold.h"
#include "ui/apps/book/book_font_runtime.h"
#include "ui/apps/book/book_geom.h"
#include "ui/apps/book/book_nav.h"
#include "ui/apps/book/book_screen_priv.h"
#include "ui/apps/book/reader/book_layout_worker.h"
#include "ui/apps/book/reader/book_reader_body.h"
#include "ui/apps/book/reader/book_toc_footer.h"
#include "ui/apps/book/reader/monoleaf_opening_page.h"
#include "ui/apps/book/reader/monoleaf_step_pace.h"
#include "ui/apps/book/settings/book_settings_sheet.h"
#include "ui/common/widgets/screen_common.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/common/runtime/page_lifecycle.h"

static uint32_t s_layout_delay_ms = kLayoutDebounceMs;
static constexpr uint32_t kLayoutTouchRetryMs = 20;    // the finger is still down
// Then the sheet is shown without the new text. One drawing takes about 0.7 s, so waiting for text that comes within this
// time ends sooner than drawing the sheet first and the text after it.
static constexpr uint32_t kLayoutPictureHoldMs = 1300;
// Counted from the first of several quick taps, that time was over just when the text of the last one was made: the sheet
// went to the panel alone and the text a refresh later, 2.2 s after the finger (1.9.2). Each tap waits this long for its text,
// all of them together no longer than the second time.
static constexpr uint32_t kLayoutTapHoldMs = 800;
static constexpr int64_t kLayoutTapsHoldUs = 2300 * 1000;
static int64_t s_layout_hold_from_us = 0;
// The same for a book that is opened. From memory its first page is there well before this, or it does not come soon.
// From the card it took 0.75 to 1.1 s (1.8.2, six books), and 0.6 s of that was the panel showing "Opening": reading the card
// stands still while the panel is written. Without that picture the page comes in the first one.
static constexpr uint32_t kOpenPictureHoldMs = 700, kReadPictureHoldMs = 1000;
static int64_t s_picture_from_us = 0;                  // a change waits for its picture since then
static const char* s_picture_of = "change";
static UiPageLifecycle s_text_picture;                 // tells when the text has reached the panel
static int64_t s_text_from_us = 0;
static mlperf::Stat s_text_of = mlperf::Stat::TapText;
// Whatever happens to the picture, the other work then goes on. Drawing it takes up to 0.45 s, and it may have to wait for a
// refresh before it; at 0.4 s, until 1.9.3, just the slow ones were made slower by the work they should have had out of the way.
static constexpr int64_t kTextPictureUs = 1200 * 1000;
static int64_t s_text_until_us = 0;
static constexpr int64_t kTextSeenUs = 1500 * 1000;
static int64_t s_text_seen_until_us = 0;               // the picture is not seen yet; 0 when nobody will tell
static uint32_t s_text_frames = 0;                     // frames the panel had been given when the text was ready

void HoldLayoutPicture() {
    s_picture_from_us = esp_timer_get_time();
    s_picture_of = "change";
    picture_first::Coming(kLayoutPictureHoldMs);
    if (frame_hold::Active()) {
        frame_hold::Extend(kLayoutTapHoldMs, s_layout_hold_from_us + kLayoutTapsHoldUs);
        return;
    }
    s_layout_hold_from_us = s_picture_from_us;
    frame_hold::Begin(kLayoutPictureHoldMs);
}

void HoldOpeningPicture(bool kept) {
    s_picture_from_us = esp_timer_get_time();
    s_picture_of = "open";
    frame_hold::Restart(kept ? kOpenPictureHoldMs : kReadPictureHoldMs);
}

static void LogTextSeen() {
    s_text_seen_until_us = 0;
    OpeningPageSeen();
    const int64_t took = esp_timer_get_time() - s_text_from_us;
    mlperf::Record(s_text_of, took);
    ESP_LOGI("BookLayout", "perf %s seen_ms=%d render_ms=%d/%d area=%d", s_text_of == mlperf::Stat::TapBook ? "open" : "change",
             static_cast<int>(took / 1000), frame_hold::RenderMs(), frame_hold::CopyMs(), frame_hold::AreaPercent());
}

bool TextPictureUnderWay() {
    return s_text_until_us != 0 && frame_hold::frames.load() == s_text_frames && esp_timer_get_time() < s_text_until_us;
}

bool TextPictureNotSeen() {
    return TextPictureUnderWay() || (s_text_seen_until_us != 0 && esp_timer_get_time() < s_text_seen_until_us);
}

static StepPace s_step_pace;

uint32_t LayoutStepDelay() {
    const auto& reader = Book_State().reader;
    const bool under_way = s_picture_from_us != 0 || reader.layout_debounce_timer || reader.layout_again ||
                           BookFontReloadBusy() || TextPictureNotSeen();
    return s_step_pace.Tap(esp_timer_get_time(), under_way);
}

void ShowLayoutPicture(const char* why) {
    s_text_frames = frame_hold::frames.load();
    s_text_until_us = esp_timer_get_time() + kTextPictureUs;
    picture_first::Coming(picture_first::kDrawMs);
    if (s_picture_from_us == 0) {
        return;
    }
    const bool together = frame_hold::Active();
    ESP_LOGI("BookLayout", "perf %s %s ready_ms=%d together=%d", s_picture_of, why,
             static_cast<int>((esp_timer_get_time() - s_picture_from_us) / 1000), together ? 1 : 0);
    s_text_from_us = std::exchange(s_picture_from_us, 0);
    s_text_of = std::strcmp(s_picture_of, "open") == 0 ? mlperf::Stat::TapBook : mlperf::Stat::TapText;
    if (std::strcmp(why, "text") == 0 || std::strcmp(why, "last_page") == 0) {
        s_text_picture.Bind(Book_State().reader.content, {}, true);
        s_text_picture.DeferDetails(LogTextSeen);
        s_text_seen_until_us = s_text_from_us + kTextSeenUs;
    }
    // What the sheet has to change goes out in the same picture.
    if (Book_State().reader.read_chrome == BookUiState::ReadChrome::kSettings &&
        s_settings_sheet_paint.seq.load() != s_settings_sheet_paint.done.load() &&
        !Book_State().settings.reader_sheet_scrolling && !TouchUiFingerIsDown()) {
        ScreenPaintCoalesceReset(&s_settings_sheet_paint);
        RefreshSettingsSheet();
    }
    if (together) {
        frame_hold::End();
        frame_hold::SetWhole(true);
    }
}

void DrawUncoveredText() {
    const auto& reader = Book_State().reader;
    // A font or layout that is still on its way draws the whole page anyway.
    if (reader.text_outdated && !reader.layout_again && !BookFontReloadBusy() && reader.session &&
        reader.session->IsOpen()) {
        HoldLayoutPicture();
        RenderReaderPage();
    }
}

void OnLayoutHintTick(lv_timer_t* /*t*/) {
    auto& st = Book_State();
    if (st.reader.standby_paused) {
        return;
    }
    if (st.reader.page_label == nullptr || !lv_obj_is_valid(st.reader.page_label)) {
        StopLayoutHintTimer();
        return;
    }
    if (TouchUiFingerIsDown() || TouchUiHasPendingEdges() || ReaderPageWorkPending() ||
        s_reader_paint.seq.load() != s_reader_paint.done.load()) {
        return;
    }
    if (EpdGetStats().busy) {
        return;
    }
    // 沉浸阅读时只接收状态，底栏随翻页绘制，避免周期更新另占一次刷屏。
    if (IsLayoutHintBusy()) {
        return;
    }
    if (st.reader.read_chrome == BookUiState::ReadChrome::kReading) {
        if (esp_timer_get_time() < st.reader.layout_hint_done_until_us) {
            return;
        }
        st.reader.layout_hint_done_until_us = 0;
        StopLayoutHintTimer();
        return;
    }
    if (esp_timer_get_time() < st.reader.layout_hint_done_until_us) {
        UpdateReadFooter();
        return;
    }
    st.reader.layout_hint_done_until_us = 0;
    StopLayoutHintTimer();
    UpdateReadFooter();
}

void OnLayoutDebounceTimer(lv_timer_t* t) {
    auto& st = Book_State();
    if (st.reader.layout_debounce_timer == t) {
        st.reader.layout_debounce_timer = nullptr;
    }
    // 与 ScreenPaintCoalesce 同形：手指未抬 / 边沿未交完则再等一拍，避免连点中途开排版
    if (TouchUiFingerIsDown() || TouchUiHasPendingEdges()) {
        st.reader.layout_debounce_timer = lv_timer_create(OnLayoutDebounceTimer,
                                                          std::max(s_layout_delay_ms, kLayoutTouchRetryMs), nullptr);
        if (st.reader.layout_debounce_timer != nullptr) {
            lv_timer_set_repeat_count(st.reader.layout_debounce_timer, 1);
        }
        return;
    }
    const bool reload = st.reader.layout_debounce_reload_font;
    st.reader.layout_debounce_reload_font = false;
    ApplyReaderLayoutLive(reload);
}

void ApplyReaderLayoutLive(bool reload_font) {
    auto& st = Book_State();
    if (st.reader.standby_paused) {
        st.reader.layout_again = true;
        st.reader.layout_reload_font = st.reader.layout_reload_font || reload_font || BookFontReloadBusy();
        return;
    }
    if (st.reader.prefs_reopen_pending || st.reader.opening.load() || !st.reader.session ||
        !st.reader.session->IsOpen()) {
        return;
    }
    if (st.reader.viewport_w <= 0 || st.reader.viewport_h <= 0) {
        return;
    }
    ShowOpeningInformation({});  // Monoleaf: the page number of the last time was counted with the old layout
    // 先停止旧编排，再应用新参数，避免两个后台任务并行或共享 font_ 被释放。
    if (ReaderWorkersBusy()) {
        CancelReaderPageWork();
        st.reader.layout_again = true;
        st.reader.layout_reload_font = st.reader.layout_reload_font || reload_font || BookFontReloadBusy();

        st.reader.session->AbortChapterLayout();
        st.reader.page_image_abort.store(true);
        return;
    }

    CancelReaderPageWork();
    if (reload_font) {
        if (!StartBookFontReload()) {
            ShowLayoutPicture("font_failed");
            ScreenShowToast(LangString_TTF_APPLY_FAILED);
        }
        return;
    }
    const bool images_changed = st.reader.session->Style().inline_images != (BookReaderPrefsInlineImages() != 0);
    BindSessionLayoutPrefs(*st.reader.session);
    const auto area = ReadContentArea();
    const bool viewport_changed = lv_area_get_width(&area) != st.reader.session->ViewportWidth() ||
                                  lv_area_get_height(&area) != st.reader.session->ViewportHeight();
    // 漫画也需要随底栏显隐及布局变化更新视口和页图尺寸。
    if (!images_changed && !viewport_changed && DeferComicTextSetting()) {
        ShowLayoutPicture("comic");
        return;
    }
    ApplyReaderPageGeometry(ReaderGeomMode::kImmersive);
    st.reader.session->SetViewport(st.reader.viewport_w, st.reader.viewport_h);

    BookSession::LayoutAnchor anchor = st.reader.session->CaptureLayoutAnchor();
    if (!st.reader.session->BeginLiveRelayout(&anchor)) {
        ESP_LOGW(TAG, "live relayout failed, fallback reopen");
        ShowLayoutPicture("reopen");
        st.reader.settings_resume_after_open = (st.reader.read_chrome == BookUiState::ReadChrome::kSettings);
        ReopenReaderAfterPrefsChange();
        return;
    }

    const bool keep_sheet = (st.reader.read_chrome == BookUiState::ReadChrome::kSettings);
    st.reader.text_outdated = false;  // Monoleaf: this text is new and is shown as soon as it is drawn
    RenderReaderPage();
    if (keep_sheet) {
        EnsureSettingsSheetAfterLayout();
    }
}

void CancelLayoutDebounce() {
    auto& st = Book_State();
    if (st.reader.layout_debounce_timer != nullptr) {
        lv_timer_del(st.reader.layout_debounce_timer);
        st.reader.layout_debounce_timer = nullptr;
    }
    st.reader.layout_debounce_reload_font = false;
}

void FlushLayoutDebounce() {
    auto& st = Book_State();
    if (st.reader.layout_debounce_timer == nullptr) {
        return;
    }
    const bool reload = st.reader.layout_debounce_reload_font;
    CancelLayoutDebounce();
    ApplyReaderLayoutLive(reload);
}

void ScheduleLayoutApply(bool reload_font, uint32_t delay_ms) {
    auto& st = Book_State();
    if (st.reader.prefs_reopen_pending || st.reader.opening.load() || !st.reader.session ||
        !st.reader.session->IsOpen()) {
        return;
    }
    // prefs/卡文案已由调用方写好；抬起且停顿后再排版（合并为最后一档）
    st.reader.layout_debounce_reload_font = st.reader.layout_debounce_reload_font || reload_font;
    s_layout_delay_ms = delay_ms != 0 ? delay_ms : kLayoutDebounceMs;
    if (st.reader.layout_debounce_timer != nullptr) {
        lv_timer_set_period(st.reader.layout_debounce_timer, s_layout_delay_ms);
        lv_timer_reset(st.reader.layout_debounce_timer);
        return;
    }
    st.reader.layout_debounce_timer = lv_timer_create(OnLayoutDebounceTimer, s_layout_delay_ms, nullptr);
    if (st.reader.layout_debounce_timer != nullptr) {
        lv_timer_set_repeat_count(st.reader.layout_debounce_timer, 1);
    }
}

bool IsLayoutHintBusy() {
    auto& st = Book_State();
    if (st.reader.layout_busy.load()) {
        return true;
    }
    return st.reader.session && st.reader.session->IsOpen() && st.reader.session->LiveRelayoutPending() &&
           st.reader.session->Error() == BookReadError::kNone;
}

void MarkLayoutHintBusy() {
    auto& st = Book_State();
    st.reader.layout_hint_done_until_us = 0;
    EnsureLayoutHintTimer();
    if (st.reader.read_chrome != BookUiState::ReadChrome::kReading) {
        UpdateReadFooter();
    }
}

void MarkLayoutHintDone() {
    auto& st = Book_State();
    st.reader.layout_hint_done_until_us = esp_timer_get_time() + kLayoutHintDoneUs;
    EnsureLayoutHintTimer();
    if (st.reader.read_chrome != BookUiState::ReadChrome::kReading) {
        UpdateReadFooter();
    }
}

void EnsureLayoutHintTimer() {
    auto& st = Book_State();
    if (st.reader.layout_hint_timer != nullptr) {
        return;
    }
    st.reader.layout_hint_timer = lv_timer_create(OnLayoutHintTick, kLayoutHintTickMs, nullptr);
}

void StopLayoutHintTimer() {
    auto& st = Book_State();
    if (st.reader.layout_hint_timer != nullptr) {
        lv_timer_del(st.reader.layout_hint_timer);
        st.reader.layout_hint_timer = nullptr;
    }
}
