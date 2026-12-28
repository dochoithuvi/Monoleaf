#include "ui/apps/book/reader/monoleaf_dictionary_card.h"
#include "ui/apps/book/reader/monoleaf_opening_page.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <vector>
#include <esp_log.h>
#include <esp_timer.h>
#include "boards/common/storage/sd_access.h"
#include "business/reader/monoleaf_font_store.h"
#include "business/reader/monoleaf_stardict.h"
#include "business/reader/monoleaf_word_hints.h"
#include "business/reader/page_text_raster.h"
#include "infra/monoleaf_perf.h"
#include "infra/monoleaf_status_prefs.h"
#include "sysmgmt/tasks/task_executor.h"
#include "ui/apps/book/book_font_runtime.h"
#include "ui/apps/book/book_nav.h"
#include "ui/apps/book/book_screen_priv.h"
#include "ui/common/drawing/font/ui_fonts.h"
#include "ui/common/drawing/ui_scale.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/haptic_feedback.h"
#include "ui/common/runtime/input/screen_gesture.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/common/runtime/modal.h"
#include "ui/common/runtime/page_lifecycle.h"
#include "ui/common/widgets/screen_common.h"

namespace {

constexpr const char* kTag = "Dictionary";
constexpr uint32_t kHoldMs = 600;
constexpr int kMaxLinesOfText = 10;  // of one screen of the card; more is scrolled

struct Lookup final : ScreenUiCompletion {
    uint32_t token = 0;
    int64_t started_us = 0;
    std::string word;
    std::vector<TextWordHit::Line> lines;  // on the screen
    DictionaryResult result = DictionaryResult::kUnreadable;
    DictionaryEntry entry;
    int reads = 0;
};

std::atomic<bool> s_available{false};  // written by the Storage worker

// The Storage worker runs one job at a time, so only one thread is ever here.
StarDict& Dictionary() {
    static StarDict dictionary;
    return dictionary;
}

std::atomic<uint32_t> s_token{0};  // changed by the UI task; an older answer is thrown away
bool s_waiting = false;
UiModal s_modal;
UiPageLifecycle s_picture;  // tells when the card has reached the panel
int64_t s_asked_us = 0;
lv_obj_t* s_root = nullptr;
lv_obj_t* s_viewport = nullptr;
int s_row = 1;    // height of one line of the text
int s_rows = 1;   // lines on one screen of the card

struct Hold {
    lv_point_t point{};
    uint32_t since = 0;
    bool down = false, taken = false;
} s_hold;

// The text of the page is on the screen as TextWordAt will measure it, and nothing is about to replace it.
bool PageCanBeRead() {
    const auto& reader = Book_State().reader;
    return s_available.load() && reader.session && reader.session->IsOpen() && !reader.opening.load() &&
           !OpeningPageShown() && reader.read_chrome == BookUiState::ReadChrome::kReading && reader.read_scr &&
           lv_screen_active() == reader.read_scr && !reader.standby_paused && !reader.deferred_cleanup &&
           !reader.session->VerticalWriting() && !reader.session->IsPageImagesMode() && !reader.text_outdated &&
           reader.text_raster_image && lv_obj_is_valid(reader.text_raster_image) && !reader.layout_again &&
           !reader.prefs_reopen_pending && !BookFontReloadBusy() && !ReaderPageChanging();
}

bool CardScrolls() {
    return s_viewport && lv_obj_get_scroll_y(s_viewport) + lv_obj_get_scroll_bottom(s_viewport) > 0;
}

bool ScrollCard(int direction) {
    if (!s_viewport) {
        return false;
    }
    const int current = lv_obj_get_scroll_y(s_viewport);
    const int last = std::max<int>(0, current + lv_obj_get_scroll_bottom(s_viewport));
    const int target = std::clamp(current + direction * s_rows * s_row, 0, last);
    if (target == current) {
        return false;
    }
    lv_obj_scroll_to_y(s_viewport, target, LV_ANIM_OFF);
    return true;
}

void OnCardClicked(lv_event_t* event) {
    lv_event_stop_bubbling(event);
    CloseDictionaryCard();
}

lv_obj_t* AddLabel(lv_obj_t* parent, const lv_font_t* font, const std::string& text, int width) {
    auto* label = lv_label_create(parent);
    if (label) {
        lv_obj_set_width(label, width);
        lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_font(label, font, 0);
        lv_obj_set_style_text_color(label, UiColorForeground(), 0);
        lv_label_set_text(label, text.c_str());
    }
    return label;
}

std::string ShownIn(const lv_font_t* font, const std::string& text) {
    return stardict::Shown(text, [font](uint32_t cp) {
        lv_font_glyph_dsc_t glyph;
        return cp == ' ' || (lv_font_get_glyph_dsc(font, &glyph, cp, 0) && !glyph.is_placeholder);
    });
}

bool ShowCard(const Lookup& lookup) {
    auto* screen = Book_State().reader.read_scr;
    auto* root = lv_obj_create(screen);
    if (!root) {
        return false;
    }
    s_root = root;
    lv_obj_null_on_delete(&s_root);
    lv_obj_remove_style_all(root);
    const int screen_w = LV_HOR_RES, screen_h = LV_VER_RES;
    lv_obj_set_size(root, screen_w, screen_h);
    lv_obj_set_pos(root, 0, 0);
    lv_obj_clear_flag(root, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_GESTURE_BUBBLE));
    lv_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(root, OnCardClicked, LV_EVENT_CLICKED, nullptr);

    int top = screen_h, bottom = 0;
    const int thick = std::max<int>(2, UiSy(2));
    for (const auto& line : lookup.lines) {
        auto* bar = lv_obj_create(root);
        if (!bar) {
            return false;
        }
        lv_obj_remove_style_all(bar);
        lv_obj_set_size(bar, std::max(1, line.x1 - line.x0), thick);
        // Under the letters when the line has room there, else on its last rows.
        lv_obj_set_pos(bar, line.x0, std::min(line.below, line.bottom - thick));
        lv_obj_set_style_bg_color(bar, Book_State().reader.background_mode == 3 ? lv_color_black() : UiColorForeground(), 0);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
        lv_obj_clear_flag(bar, LV_OBJ_FLAG_CLICKABLE);
        top = std::min<int>(top, line.below - lv_font_get_line_height(BookFont()));
        bottom = std::max(bottom, line.bottom);
    }

    // The larger space above or below the word; the word itself stays in sight.
    const int margin = UiSx(12), pad = UiSx(14), gap = UiSy(8), border = UiSx(2);
    const bool below = screen_h - bottom >= top;
    const int space = (below ? screen_h - bottom : top) - 2 * margin;
    const int width = screen_w - 2 * margin, inner = width - 2 * (pad + border);
    auto* card = lv_obj_create(root);
    if (!card) {
        return false;
    }
    lv_obj_remove_style_all(card);
    lv_obj_set_width(card, width);
    ScreenStyleDialogCard(card, pad);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(card, OnCardClicked, LV_EVENT_CLICKED, nullptr);

    const bool found = lookup.result == DictionaryResult::kFound;
    const auto* title_font = UiFont(found ? UiFontRole::TitleEmphasis : UiFontRole::Body);
    const std::string word = ShownIn(title_font, found ? lookup.entry.word : lookup.word);
    auto* title = AddLabel(card, title_font,
                           found ? word
                           : lookup.result == DictionaryResult::kNoEntry ? "No entry for \u201C" + word + "\u201D"
                                                                         : "The dictionary could not be read",
                           inner);
    if (!title) {
        return false;
    }
    lv_obj_update_layout(title);
    int height = lv_obj_get_height(title);
    if (found) {
        const auto* font = UiFont();
        const int line_gap = UiSy(4), left = UiSx(12);
        std::string text = ShownIn(font, lookup.entry.text);
        if (text.empty()) {
            text = "This entry has no text";
        }
        s_viewport = lv_obj_create(card);
        if (!s_viewport) {
            return false;
        }
        lv_obj_null_on_delete(&s_viewport);
        lv_obj_remove_style_all(s_viewport);
        lv_obj_set_width(s_viewport, inner);
        auto* label = AddLabel(s_viewport, font, text, inner - left);  // the bar at the right shows how far it goes
        if (!label) {
            return false;
        }
        lv_obj_set_style_text_line_space(label, line_gap, 0);
        lv_obj_clear_flag(label, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_update_layout(label);
        // Whole lines only, so that no line is cut and each step shows new ones.
        s_row = std::max<int>(1, lv_font_get_line_height(font) + line_gap);
        const int all = std::max(1, (static_cast<int>(lv_obj_get_height(label)) + line_gap) / s_row);
        const int fit = (space - 2 * (pad + border) - height - gap + line_gap) / s_row;
        s_rows = std::clamp(fit, 1, kMaxLinesOfText);
        const int text_h = std::min(all, s_rows) * s_row - line_gap;
        lv_obj_set_height(s_viewport, text_h);
        lv_obj_set_pos(s_viewport, 0, height + gap);
        ScreenConfigurePagedViewport(s_viewport, all > s_rows, [](lv_event_t* event) {
            // A swipe at either end of a long text is still a swipe, not the tap that closes the card.
            ScreenHandlePagedGesture(event, [](void*, int direction) { return ScrollCard(direction) || CardScrolls(); },
                                     nullptr);
        }, root);
        lv_obj_add_event_cb(s_viewport, OnCardClicked, LV_EVENT_CLICKED, nullptr);
        height += gap + text_h;
    }
    height += 2 * (pad + border);
    lv_obj_set_height(card, height);
    lv_obj_set_pos(card, margin, below ? screen_h - margin - height : margin);
    lv_obj_move_foreground(root);
    // Back closes it, and the page keys scroll it. Home closes it and goes on.
    s_modal.Bind(root, [](void*) { CloseDictionaryCard(); }, nullptr, UiModalPolicy::DismissibleWithHome, nullptr,
                 [](void*, int direction) { return ScrollCard(direction); });
    return true;
}

void ApplyLookup(ScreenUiCompletion* completion) {
    const std::unique_ptr<Lookup> lookup(static_cast<Lookup*>(completion));
    if (lookup->token != s_token.load()) {
        return;
    }
    s_waiting = false;
    if (!PageCanBeRead()) {
        return;
    }
    bool shown = false;
    try {
        shown = ShowCard(*lookup);
    } catch (const std::bad_alloc&) {
        ESP_LOGW(kTag, "operation=show result=no_memory");
    }
    if (!shown) {
        CloseDictionaryCard();
    } else {
        s_asked_us = lookup->started_us;
        s_picture.Bind(s_root, {}, true);
        s_picture.DeferDetails([] {
            const int64_t took = esp_timer_get_time() - s_asked_us;
            mlperf::Record(mlperf::Stat::TapWord, took);
            ESP_LOGI(kTag, "perf card seen_ms=%d", static_cast<int>(took / 1000));
        });
    }
    ESP_LOGI(kTag, "operation=lookup result=%d reads=%d text_bytes=%u ms=%lld", static_cast<int>(lookup->result),
             lookup->reads, static_cast<unsigned>(lookup->entry.text.size()),
             static_cast<long long>((esp_timer_get_time() - lookup->started_us) / 1000));
}

void RunLookup(std::unique_ptr<Lookup> lookup) {
    if (lookup->token == s_token.load()) {
        const SdAccessTransaction transaction;
        if (transaction) {
            try {
                lookup->result = Dictionary().Lookup(lookup->word, lookup->entry);
                lookup->reads = Dictionary().IndexReads();
            } catch (const std::bad_alloc&) {
                lookup->entry = {};
                lookup->result = DictionaryResult::kUnreadable;
            }
        }
    }
    lookup->apply = ApplyLookup;
    ScreenCompleteWork(lookup.release());
}

// True when there is a word under the finger and it is being looked up.
bool HoldWord(lv_point_t point) try {
    if (!PageCanBeRead()) {
        return false;
    }
    const auto& reader = Book_State().reader;
    const auto* page = reader.session->CurrentPageData();
    lv_area_t area;
    lv_obj_get_coords(reader.text_raster_image, &area);
    TextWordHit hit;
    auto style = reader.session->Style();
    style.hint_room = reader.session->HintRoom();
    if (!page || !TextWordAt(*page, BookFont(), reader.session->LineSpacingPercent(), reader.session->ParaGap(),
                             lv_area_get_width(&area), reader.viewport_h, point.x - area.x1, point.y - area.y1, hit,
                             style, CopyNeighbourPage)) {
        return false;
    }
    auto lookup = std::make_unique<Lookup>();
    lookup->started_us = esp_timer_get_time();
    lookup->word = std::move(hit.word);
    lookup->lines = std::move(hit.lines);
    for (auto& line : lookup->lines) {
        line.x0 += area.x1;
        line.x1 += area.x1;
        line.below += area.y1;
        line.bottom += area.y1;
    }
    CloseDictionaryCard();
    lookup->token = s_token.load();
    auto* work = lookup.get();
    if (!TaskExecutor::Schedule([work] { RunLookup(std::unique_ptr<Lookup>(work)); }, TaskDomain::Storage)) {
        ESP_LOGW(kTag, "operation=lookup result=queue_failed");
        return false;
    }
    lookup.release();
    s_waiting = true;
    return true;
} catch (const std::bad_alloc&) {
    return false;
}

void OnHold(lv_event_t* event) {
    if (lv_event_get_target(event) != lv_event_get_current_target(event)) {
        return;
    }
    lv_point_t point{};
    if (!ReadEventPoint(event, &point)) {
        return;
    }
    if (lv_event_get_code(event) == LV_EVENT_PRESSED) {
        s_hold = {point, lv_tick_get(), true, false};
        return;
    }
    if (!s_hold.down || lv_tick_elaps(s_hold.since) < kHoldMs) {
        return;
    }
    s_hold.down = false;  // once for each touch
    const int slack = UiSx(12);
    if (std::abs(point.x - s_hold.point.x) > slack || std::abs(point.y - s_hold.point.y) > slack ||
        !HoldWord(s_hold.point)) {
        return;
    }
    s_hold.taken = true;
    HapticPulseIfEnabled();
    if (auto* input = lv_event_get_indev(event)) {
        lv_indev_wait_release(input);
    }
}

}  // namespace

void DictionaryLookForFiles() {
    // The choice is read here: a worker may not be allowed to read the flash.
    if (!TaskExecutor::Schedule([chosen = MonoleafDictionary()] {
            const SdAccessTransaction transaction;
            if (!transaction) {
                return;
            }
            try {
                int refused = 0;
                auto files = StarDict::Find(DictionaryFolder(), &refused, chosen);
                const bool found = !files.base.empty();
                if (found || refused > 0) {
                    ESP_LOGI(kTag, "operation=find result=%s index_kb=%u refused=%d", found ? "found" : "none",
                             static_cast<unsigned>(files.index_size / 1024), refused);
                }
                Dictionary().Use(std::move(files));
                s_available.store(found);
                ml_hints::LookForLists();
            } catch (const std::bad_alloc&) {
                ESP_LOGW(kTag, "operation=find result=no_memory");
            }
        }, TaskDomain::Storage)) {
        ESP_LOGW(kTag, "operation=find result=queue_failed");
    }
}

void DictionaryAttachHold(lv_obj_t* content) {
    s_hold = {};
    for (const auto code : {LV_EVENT_PRESSED, LV_EVENT_LONG_PRESSED, LV_EVENT_LONG_PRESSED_REPEAT}) {
        lv_obj_add_event_cb(content, OnHold, code, nullptr);
    }
}

void DictionaryDetachHold(lv_obj_t* content) {
    // One call takes all of them. Never repeat it until nothing is found: while a touch of this object is being handled,
    // LVGL only marks them and finds them again each time, so that the loop never ended and the device froze.
    lv_obj_remove_event_cb(content, OnHold);
}

bool DictionaryTookTouch() {
    return std::exchange(s_hold.taken, false);
}

void CloseDictionaryCard() {
    s_token.fetch_add(1);
    s_waiting = false;
    if (s_root) {
        lv_obj_delete(s_root);
    }
}

bool DictionaryCardActive() {
    return s_waiting || s_root != nullptr;
}
