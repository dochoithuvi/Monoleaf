#include <atomic>
#include <new>
#include <esp_log.h>
#include "ui/apps/book/reader/book_page_work.h"
#include "business/reader/book_reader_prefs.h"
#include "business/reader/monoleaf_word_hints.h"
#include "ui/apps/book/book_font_runtime.h"
#include "ui/apps/book/book_geom.h"
#include "ui/apps/book/book_nav.h"
#include "ui/apps/book/book_screen_priv.h"
#include "ui/apps/book/reader/monoleaf_opening_page.h"
#include "ui/apps/book/settings/book_settings_sheet.h"
#include "ui/common/drawing/font/fontpack_lvgl.h"

static constexpr const char* kTag = "ReaderPageWork";
static std::atomic<ReaderPageResult*> completed{nullptr};
static std::atomic<bool> loading_chapter{false};

bool ReaderChapterLoadPending() {
    return loading_chapter.load();
}

bool StartReaderPageWork(std::unique_ptr<ReaderPageResult> result) {
    auto work = std::unique_ptr<ReaderPageJob>(new (std::nothrow) ReaderPageJob{});
    if (!work) {
        ESP_LOGE(kTag, "page request allocation failed");
        return false;
    }
    loading_chapter.store(false);
    work->loading_chapter = &loading_chapter;
    work->result = std::move(result);
    work->prewarm = PrewarmPageFont;
    work->completed = [](std::unique_ptr<ReaderPageResult> result) {
        completed.store(result.release(), std::memory_order_release);
        BookRequestUiWork();
    };
    const auto& st = Book_State();
    work->font = BookFont();
    work->style = work->result->cursor->Style();
    work->style.underline_offset = BookReaderPrefsTextValue(BookTextOption::UnderlineOffset);
    work->style.aa_strength = BookReaderPrefsTextValue(BookTextOption::AaStrength);
    work->style.weight = BookReaderPrefsTextValue(BookTextOption::Weight);
    work->style.hints = BookReaderPrefsTextValue(BookTextOption::Hints);
    work->style.hint_room = work->result->cursor->HintRoom();
    if (work->style.hint_room > 0) {
        // The letters of the interface, which are in the firmware: no file is read for them.
        const auto size = static_cast<uint16_t>(ml_hints::HintFont(work->font->line_height));
        work->hint_font = fontpack_lv_font_get(size, 2);
        work->hint_list = BookReaderPrefsTextValue(BookTextOption::HintLanguage);
    }
    work->width = st.reader.viewport_w;
    work->height = st.reader.viewport_h;
    work->vertical = st.reader.session->VerticalWriting();
    work->rtl = BookReaderPrefsTextDirection() == kBookReaderTextRightToLeft;
    work->underline = BookReaderPrefsUnderlineMode();
    work->antialias = BookReaderPrefsAntialias() != 0;
    const int background = st.reader.session->IsPageImagesMode() ? 0 : BookReaderPrefsBackground();
    work->result->background_mode = background;
    // Monoleaf: the text that is asked for because of a choice in the Fonts sheet is needed above that sheet only.
    if (work->result->kind == BookSession::NavigationKind::kRefresh && !work->result->prefetch && background == 0 &&
        !work->vertical && !st.reader.text_outdated) {
        // Whole, when it is compared with the kept page that is shown already.
        work->visible_height = OpeningPageShown() ? 0 : ReadingSheetTextAbove();
    }
    const auto background_area = ReadBackgroundArea();
    work->screen_width = lv_area_get_width(&background_area);
    work->screen_height = lv_area_get_height(&background_area);
    const auto area = ReadContentArea();
    work->text_left = area.x1;
    work->text_top = area.y1;
    if (background && st.reader.background_mode == background &&
        st.reader.background_image &&
        st.reader.background_image->width == work->screen_width &&
        st.reader.background_image->height == work->screen_height) {
        work->background_image = st.reader.background_image;
    }
    return ReaderPreparePage(std::move(work));
}

std::unique_ptr<ReaderPageResult> TakeCompletedReaderPageWork() {
    return std::unique_ptr<ReaderPageResult>(completed.exchange(nullptr, std::memory_order_acq_rel));
}
