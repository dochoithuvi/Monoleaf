/**
 * @file monoleaf_opening_page.cc
 * @brief Monoleaf: a book opens with the page it was left on (see monoleaf_opening_page.h).
 */
#include "ui/apps/book/reader/monoleaf_opening_page.h"

#include <cstring>
#include <memory>
#include <new>
#include <utility>
#include <esp_app_desc.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>
#include <lvgl.h>
#include "business/reader/book_reader_prefs.h"
#include "business/reader/monoleaf_last_page.h"
#include "business/reader/reader.h"
#include "infra/monoleaf_status_prefs.h"
#include "infra/tasks/task_create.h"
#include "sysmgmt/power/policy/power_policy.h"
#include "sysmgmt/tasks/task_executor.h"
#include "ui/apps/book/book_font_runtime.h"
#include "ui/apps/book/book_geom.h"
#include "ui/apps/book/book_nav.h"
#include "ui/apps/book/book_screen_priv.h"
#include "ui/apps/book/reader/book_layout_debounce.h"
#include "ui/apps/book/reader/book_open_worker.h"
#include "ui/apps/book/reader/book_reader_body.h"
#include "ui/apps/book/reader/book_reader_overlay.h"
#include "ui/apps/book/reader/book_toc_footer.h"
#include "ui/apps/book/settings/book_font_multi.h"
#include "ui/common/drawing/adapter/monoleaf_quiet_build.h"
#include "ui/common/drawing/rendering/epd_content_policy.h"
#include "ui/common/drawing/rendering/epd_content_role_extra.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"

namespace {

constexpr const char* kTag = "MlOpeningPage";
constexpr uint32_t kSaveAfterMs = 1200;  // Home or the Library is drawn first, with its covers

struct Opening {
    bool waiting = false;  // the book's own page was not drawn yet
    bool shown = false;    // ... and the kept one is on the screen
    bool seen = false;     // ... and the panel has finished showing it
    uint32_t turn = 0;
    OpeningPageRequest card;
    BookTapZoneAction action = BookTapZoneAction::kNone;
};
Opening s_opening;

struct Drawn {
    uint64_t look = 0;  // 0: a page that cannot be kept
    BookSourcePosition at;
    const char* why = "not_drawn";  // ... and for what reason: a literal, for the log
};
Drawn s_drawn;  // the page of the open book that is on the screen

// A page that is kept as soon as its screen goes away: until then the screen shows this very picture.
std::unique_ptr<LastPage> s_leaving;
const RasterImage* s_leaving_picture = nullptr;
lv_timer_t* s_save_timer = nullptr;

lv_obj_t* s_pane = nullptr;  // over an opening sheet; it cannot be seen

void PlacePane(lv_obj_t* screen) {
    s_pane = lv_obj_create(screen);
    lv_obj_remove_style_all(s_pane);
    lv_obj_set_size(s_pane, LV_PCT(100), LV_PCT(100));
    lv_obj_clear_flag(s_pane, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(
        s_pane,
        [](lv_event_t* event) {
            if (s_pane == lv_event_get_target(event)) {
                s_pane = nullptr;
            }
        },
        LV_EVENT_DELETE, nullptr);
}

void RemovePane() {
    if (s_pane) {
        const QuietBuild quiet(s_pane);  // nothing to draw: there was nothing to see
        lv_obj_delete(s_pane);
    }
}

void EndOpening() {
    RemovePane();
    const uint32_t turn = s_opening.turn + 1;
    s_opening = {};
    s_opening.turn = turn;
}

bool Same(const BookSourcePosition& a, const BookSourcePosition& b) {
    return a.chapter == b.chapter && a.block == b.block && a.offset == b.offset;
}

// Everything a page of text is laid out and drawn with, as one number. The text itself is the book and the place in it.
uint64_t ReaderPageLook() {
    uint64_t hash = 14695981039346656037ull;
    const auto add = [&hash](int value) {
        hash = (hash ^ static_cast<uint32_t>(value)) * 1099511628211ull;
        hash ^= hash >> 31;
    };
    const auto add_text = [&add](const char* text) {
        while (text && *text) add(static_cast<unsigned char>(*text++));
        add(256);
    };
    BookReaderPrefsEnsureLoaded();
    add_text(esp_app_get_description()->version);  // another version may draw the same page in another way
    add_text(BookReaderPrefsFontFile());
    add_text(BookReaderPrefsHyphenationLanguageCode(BookReaderPrefsHyphenationLanguage()));
    const auto area = ReadContentArea();
    for (const int value :
         {BookReaderPrefsFontSize(), BookReaderPrefsLineSpacingPercent(), BookReaderPrefsParaGap(), BookReaderPrefsAntialias(),
          BookReaderPrefsUnderlineMode(), BookReaderPrefsWritingMode(), BookReaderPrefsTextAlign(),
          BookReaderPrefsTextDirection(), BookReaderPrefsInlineImages(), BookReaderPrefsHyphenation(),
          static_cast<int>(area.x1), static_cast<int>(area.y1), static_cast<int>(area.x2), static_cast<int>(area.y2),
          static_cast<int>(LV_HOR_RES), static_cast<int>(LV_VER_RES)}) {
        add(value);
    }
    for (int i = 0; i < static_cast<int>(BookTextOption::Count); ++i) {
        add(BookReaderPrefsTextValue(static_cast<BookTextOption>(i)));
    }
    return hash | 1;
}

bool Show(LastPage& page, const char* from) {
    const auto& reader = Book_State().reader;
    if (!reader.content || reader.standby_paused || reader.read_chrome != BookUiState::ReadChrome::kReading ||
        !ShowReaderPicture(std::move(page.picture))) {
        return false;
    }
    s_opening.shown = true;
    s_opening.card = {};
    ShowOpeningInformation({std::move(page.title), std::move(page.percent), std::move(page.pages), page.at});
    if (reader.settings_resume_after_open) {
        ShowReadSettingsSheet(false);
        PlacePane(reader.read_scr);
    }
    ESP_LOGI(kTag, "operation=show from=%s", from);
    ShowLayoutPicture("last_page");
    return true;
}

struct Found {
    uint32_t turn;
    std::unique_ptr<LastPage> page;
};

void ShowFound(void* data) try {
    const std::unique_ptr<Found> found(static_cast<Found*>(data));
    if (found->turn == s_opening.turn && s_opening.waiting && !s_opening.shown && !Book_State().reader.deferred_cleanup &&
        found->page->look == ReaderPageLook()) {
        Show(*found->page, "card");
    }
} catch (const std::bad_alloc&) {
}

void SaveWhenQuiet(lv_timer_t* timer) {
    // One picture waits in memory at most; a book that is being opened goes first.
    if (Book_State().reader.opening.load() || !TaskExecutor::Schedule([] { SaveLastPage(); }, TaskDomain::Image)) {
        return;
    }
    s_save_timer = nullptr;
    lv_timer_delete(timer);
}

}  // namespace

void OpeningPageBegin(const std::string& path) try {
    EndOpening();
    s_opening.waiting = true;
    s_drawn = {};
    ShowOpeningInformation({});
    if (path.empty() || BookReaderPrefsBackground() != 0) {
        return;
    }
    const uint64_t look = ReaderPageLook();
    if (Book_State().reader.settings_resume_after_open) {
        // Back from another screen. The page and its sheet are one picture, or the sheet waits for the book as well: what has
        // to come from the card first would be a second one. The other sheets say something about the open book.
        const int tab = Book_State().settings.reader_tab;
        if (tab == 3 || (tab == 1 && ReadFontListKept())) {
            if (const auto page = FindLastPage(path, look)) {
                Show(*page, "memory_sheet");
            }
        }
        return;
    }
    if (const auto page = FindLastPage(path, look); !page || !Show(*page, "memory")) {
        s_opening.card = {path, look, s_opening.turn};
    }
} catch (const std::bad_alloc&) {
}

OpeningPageRequest OpeningPageTakeRequest() {
    return std::exchange(s_opening.card, {});
}

void OpeningPageLoad(const OpeningPageRequest& request) {
    if (request.path.empty()) {
        return;
    }
    auto page = LoadLastPage(request.path, request.look);
    if (!page) {
        return;
    }
    std::unique_ptr<Found> found(new (std::nothrow) Found{request.turn, std::move(page)});
    if (found && ScreenLvAsync(ShowFound, found.get())) {
        found.release();
    }
}

void OpeningPageLoadNow() try {
    if (s_opening.card.path.empty()) {
        return;
    }
    auto request = std::make_unique<OpeningPageRequest>(OpeningPageTakeRequest());
    if (FirmwareCreateTask(
            [](void* data) {
                {
                    PowerCpuWorkHold cpu_work;
                    const std::unique_ptr<OpeningPageRequest> wanted(static_cast<OpeningPageRequest*>(data));
                    OpeningPageLoad(*wanted);
                }
                vTaskDeleteWithCaps(nullptr);
            },
            "last_page", kOpenWorkerStack, request.get(), tskIDLE_PRIORITY + 2, nullptr, tskNO_AFFINITY,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS) {
        request.release();
    }
} catch (const std::bad_alloc&) {
}

bool OpeningPageShown() {
    return s_opening.shown;
}

bool OpeningSheetShown() {
    return s_opening.shown && s_pane;
}

void OpeningSheetReady() {
    RemovePane();
}

bool OpeningPageIs(const RasterImage& raster) {
    const auto& reader = Book_State().reader;
    if (!s_opening.shown || !reader.text_raster_image || !lv_obj_is_valid(reader.text_raster_image)) {
        return false;
    }
    const auto* shown = static_cast<const RasterImage*>(lv_obj_get_user_data(reader.text_raster_image));
    return shown && shown->width == raster.width && shown->height == raster.height && !raster.empty() &&
           shown->pixels.size() == raster.pixels.size() &&
           std::memcmp(shown->pixels.data(), raster.pixels.data(), raster.pixels.size()) == 0;
}

void OpeningPageSeen() {
    s_opening.seen = s_opening.shown;
}

void OpeningPageRemember(BookTapZoneAction action) {
    // Before that it is a second tap on the cover of the book, and not meant for what is under the finger now.
    if (!s_opening.seen) {
        return;
    }
    if (action == BookTapZoneAction::kBack) {
        BookLvAsync(LeaveReaderToLibraryAsync);
    } else if (action != BookTapZoneAction::kNone) {
        s_opening.action = action;
    }
}

bool OpeningPageEnd() {
    if (!s_opening.waiting) {
        return false;
    }
    const bool shown = s_opening.shown;
    const auto action = s_opening.action;
    EndOpening();
    if (const auto& session = Book_State().reader.session; session && session->IsOpen()) {
        ForgetLastPage(session->Info().path);  // the reader goes on from here
    }
    if (action != BookTapZoneAction::kNone) {
        s_opening.action = action;
        BookLvAsync([](void*) {
            DispatchTapZoneAction(std::exchange(s_opening.action, BookTapZoneAction::kNone));
        });
    }
    return shown;
}

void OpeningPageDrop() {
    if (!s_opening.waiting) {
        return;
    }
    const bool shown = s_opening.shown;
    EndOpening();
    ShowOpeningInformation({});
    auto& reader = Book_State().reader;
    if (!shown || !reader.content) {
        return;
    }
    if (!reader.session || !reader.session->IsOpen()) {
        for (auto* label : reader.information_labels) {
            if (label) {
                lv_obj_add_flag(label, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }
    EpdSetContentRole(reader.content,
                      MonoleafUiAntialias() ? EpdContentRole::ApplicationImage : EpdContentRole::Monochrome);
}

void ReaderPageDrawn(bool keep) {
    s_drawn = {};
    s_leaving.reset();  // a page that is drawn after all is not the one that was kept
    s_leaving_picture = nullptr;
    const auto& reader = Book_State().reader;
    BookSourcePosition first, end;
    // Not a page on which a setting is still missing that was changed a moment ago.
    s_drawn.why = !keep                                                    ? "pictures"
                  : reader.layout_again || reader.layout_busy.load()       ? "layout"
                  : reader.layout_debounce_timer || reader.prefs_reopen_pending ? "settings"
                  : BookFontReloadBusy()                                   ? "font"
                  : !reader.session->CaptureBookmarkRange(first, end)      ? "place"
                                                                           : nullptr;
    if (!s_drawn.why) {
        s_drawn = {ReaderPageLook(), first, "kept"};
    }
}

void ReaderPageKeep(bool copy) try {
    const bool opening = s_opening.waiting;
    auto information = ReadPageInformation();  // it may still have the page number the book was opened with
    EndOpening();
    ShowOpeningInformation({});
    s_leaving.reset();
    s_leaving_picture = nullptr;
    const Drawn drawn = std::exchange(s_drawn, {});
    const auto& reader = Book_State().reader;
    if (opening || !reader.session || !reader.session->IsOpen()) {
        return;  // the reader did not move on: what is kept of this book still holds
    }
    const auto& info = reader.session->Info();
    BookSourcePosition first, end;
    if (drawn.look == 0 || !reader.text_raster_image || !lv_obj_is_valid(reader.text_raster_image) ||
        !reader.session->CaptureBookmarkRange(first, end) || !Same(first, drawn.at)) {
        // 1.9.0: the next opening then takes 0.2 to 0.3 s longer. A log of 1.8.9 shows such openings, and not the reason.
        ESP_LOGI(kTag, "operation=keep result=skipped reason=%s", drawn.look == 0 ? drawn.why : "moved");
        return;
    }
    auto* picture = static_cast<RasterImage*>(lv_obj_get_user_data(reader.text_raster_image));
    if (!picture || picture->empty()) {
        return;
    }
    auto page = std::make_unique<LastPage>();
    page->path = info.path;
    page->size = info.file_size;
    page->mtime = info.mtime;
    page->look = drawn.look;
    page->at = first;
    page->title = std::move(information.title);
    page->percent = std::move(information.percent);
    page->pages = std::move(information.pages);
    if (copy) {
        page->picture = *picture;
        KeepLastPage(std::move(page));
        return;
    }
    s_leaving = std::move(page);
    s_leaving_picture = picture;
} catch (const std::bad_alloc&) {
}

void ReaderPictureGone(RasterImage& picture) {
    if (&picture != s_leaving_picture) {
        return;
    }
    s_leaving_picture = nullptr;
    s_leaving->picture = std::move(picture);
    KeepLastPage(std::move(s_leaving));
    if (s_save_timer) {
        lv_timer_reset(s_save_timer);
    } else {
        s_save_timer = lv_timer_create(SaveWhenQuiet, kSaveAfterMs, nullptr);
    }
}
