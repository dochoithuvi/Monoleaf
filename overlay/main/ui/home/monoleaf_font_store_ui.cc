/**
 * @file monoleaf_font_store_ui.cc
 * @brief "Get fonts" (Aa › Font, and Settings › Font) and "Dictionaries" (Settings › Home & library): one paged list.
 *
 * Tap a line to download it to the memory card; tap it again to cancel. One dictionary is used at a time: the one that
 * was downloaded last, or another one on the card after a tap on it. The network and card work runs
 * on worker tasks (monoleaf_font_store.cc). Results come back with ScreenLvAsync; a list for a screen that is gone
 * is dropped (generation counter), and a download goes on when the screen is left.
 */
#include "ui/home/monoleaf_font_store_ui.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include "business/reader/monoleaf_font_store.h"
#include "infra/monoleaf_status_prefs.h"
#include "ui/apps/book/reader/monoleaf_dictionary_card.h"
#include "ui/apps/book/settings/book_font_multi.h"
#include "ui/common/drawing/font/font_awesome.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/haptic_feedback.h"
#include "ui/common/runtime/input/vk_key_handler.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/common/runtime/screen_common_nav.h"
#include "ui/common/widgets/screen_common.h"
#include "ui/home/monoleaf_ui.h"

LV_FONT_DECLARE(font_awesome_30_1);

namespace {

struct ShelfText {
    const char* title;
    const char* subtitle;
    const char* ready;    // after the name, when a download is done
    const char* on_card;  // a tap on a font that is there
    const char* screen_id;
};

const ShelfText& Text(Shelf shelf) {
    static constexpr ShelfText fonts{"Get fonts", "The best fonts for reading books", " is ready. Choose it in Aa › Font.",
                                     "Already on the memory card. Choose it in Aa › Font.", "ml_fonts"};
    static constexpr ShelfText dictionaries{"Dictionaries", "Hold a word in a book to look it up",
                                            " is ready. Hold a word in a book.", "", "ml_dictionaries"};
    return shelf == Shelf::kFonts ? fonts : dictionaries;
}

constexpr const char* kHintsReady = " are ready. Turn them on in a book: Aa › Settings › More settings › Word hints.";
constexpr const char* kHintsOnCard = "Turn them on in a book: Aa › Settings › More settings › Word hints.";

struct RowUi {
    lv_obj_t* row = nullptr;
    lv_obj_t* title = nullptr;
    lv_obj_t* meta = nullptr;
    lv_obj_t* icon = nullptr;
    lv_obj_t* text = nullptr;
};

struct Ui {
    Shelf shelf = Shelf::kFonts;
    lv_obj_t* screen = nullptr;
    lv_obj_t* subtitle = nullptr;
    lv_obj_t* status = nullptr;
    lv_obj_t* retry = nullptr;
    lv_obj_t* prev = nullptr;
    lv_obj_t* next = nullptr;
    lv_obj_t* page_label = nullptr;
    std::vector<RowUi> rows;
    FontStorePage list;
    int page = 0;
    bool loading = false;
};

Ui s;
std::atomic<uint32_t> s_generation{0};

// The download outlives the screen: leaving and coming back shows its progress.
Shelf s_family_shelf = Shelf::kFonts;
std::string s_family;  // being downloaded, empty when idle
int s_permille = 0;
Shelf s_failed_shelf = Shelf::kFonts;
std::string s_failed_family;  // the last failure stays on its row
std::string s_failed_reason;

int PageCount() {
    const int per = std::max<int>(1, s.rows.size());
    return std::max<int>(1, (static_cast<int>(s.list.families.size()) + per - 1) / per);
}

bool Downloading(const ml_fonts::Family& family) {
    return s.shelf == s_family_shelf && family.name == s_family;
}

// The dictionary that words are looked up in.
bool Used(int index) {
    return s.shelf == Shelf::kDictionaries && s.list.installed[index] && !s.list.families[index].hints &&
           s.list.families[index].set == s.list.used;
}

void SetEnabled(lv_obj_t* obj, bool enabled) {
    lv_obj_set_style_opa(obj, enabled ? LV_OPA_COVER : LV_OPA_20, 0);
    lv_obj_set_flag(obj, LV_OBJ_FLAG_CLICKABLE, enabled);
}

void RenderRow(RowUi& row, int index) {
    const auto& family = s.list.families[index];
    const bool active = Downloading(family);
    const bool failed = !active && s.shelf == s_failed_shelf && family.name == s_failed_family;
    // A dictionary that is there and not used can be chosen; the check mark is on the one in use.
    const bool choice = s.shelf == Shelf::kDictionaries && s.list.installed[index] && !Used(index) && !family.hints;
    char meta[160];
    if (failed) {
        std::snprintf(meta, sizeof(meta), "Not saved: %s", s_failed_reason.c_str());
    } else {
        const unsigned tenths = (family.Bytes() + 52429) / 104858;  // of a megabyte
        std::snprintf(meta, sizeof(meta), "%s \xC2\xB7 %u.%u MB%s", family.note.c_str(), tenths / 10, tenths % 10,
                      Used(index) ? " \xC2\xB7 In use" : "");
    }
    lv_label_set_text(row.title, family.name.c_str());
    lv_label_set_text(row.meta, meta);
    char percent[16];
    std::snprintf(percent, sizeof(percent), "%d%%", s_permille / 10);
    lv_label_set_text(row.text, active ? percent : choice ? "Use" : "");
    lv_label_set_text(row.icon, active || choice ? "" : s.list.installed[index] ? FONT_AWESOME_CHECK : FONT_AWESOME_DOWNLOAD);
}

void Render() {
    if (s.screen == nullptr) {
        return;
    }
    const bool list = !s.loading && s.list.ok;
    lv_label_set_text(s.subtitle, s.list.offline ? "Only the ones on the memory card could be listed" : Text(s.shelf).subtitle);
    const std::string status = s.loading ? "Loading…" : s.list.ok ? "" : s.list.error;
    lv_label_set_text(s.status, status.c_str());
    lv_obj_set_flag(s.status, LV_OBJ_FLAG_HIDDEN, status.empty());
    lv_obj_set_flag(s.retry, LV_OBJ_FLAG_HIDDEN, s.loading || (s.list.ok && !s.list.offline));
    s.page = std::clamp(s.page, 0, PageCount() - 1);
    const int per = static_cast<int>(s.rows.size());
    for (int i = 0; i < per; ++i) {
        const int index = s.page * per + i;
        const bool show = list && index < static_cast<int>(s.list.families.size());
        lv_obj_set_flag(s.rows[i].row, LV_OBJ_FLAG_HIDDEN, !show);
        if (show) {
            RenderRow(s.rows[i], index);
        }
    }
    SetEnabled(s.prev, list && s.page > 0);
    SetEnabled(s.next, list && s.page + 1 < PageCount());
    char text[32] = "";
    if (list) {
        std::snprintf(text, sizeof(text), "Page %d / %d", s.page + 1, PageCount());
    }
    lv_label_set_text(s.page_label, text);
}

/* ---------- the list ---------- */

struct ListResult {
    uint32_t generation = 0;
    FontStorePage page;
};

void ApplyList(void* data) {
    std::unique_ptr<ListResult> result(static_cast<ListResult*>(data));
    if (s.screen == nullptr || result->generation != s_generation.load()) {
        return;
    }
    s.loading = false;
    s.list = std::move(result->page);
    Render();
}

struct ListDone {
    uint32_t generation;
    void operator()(FontStorePage page) const {
        auto* result = new (std::nothrow) ListResult{generation, std::move(page)};
        if (result != nullptr && !ScreenLvAsync(ApplyList, result)) {
            delete result;
        }
    }
};

void Load() {
    const uint32_t generation = s_generation.fetch_add(1) + 1;
    s.list = {};
    s.loading = FontStoreFetch(s.shelf, s.shelf == Shelf::kDictionaries ? MonoleafDictionary() : std::string(),
                               ListDone{generation});
    if (!s.loading) {
        s.list.error = "The device is busy. Try again in a moment.";
    }
    Render();
}

/* ---------- a download ---------- */

/** Words are looked up in this one from now on, also in a book that is open. */
void UseDictionary(const std::string& set) {
    if (MonoleafDictionary() != set) {
        MonoleafSetDictionary(set);
    }
    DictionaryLookForFiles();
    if (s.shelf == Shelf::kDictionaries) {
        s.list.used = set;
    }
}

struct InstallEvent {
    Shelf shelf = Shelf::kFonts;
    std::string family;
    std::string set;
    int permille = 0;
    bool done = false;
    FontStoreResult result;
};

void ApplyInstall(void* data) {
    std::unique_ptr<InstallEvent> event(static_cast<InstallEvent*>(data));
    if (event->done && event->shelf == Shelf::kFonts) {
        ForgetReadFontList();  // also after a failure: some of the family's files may be there
    }
    if (event->shelf != s_family_shelf || event->family != s_family) {
        return;
    }
    s_permille = event->permille;
    if (event->done) {
        const auto& result = event->result;
        s_family.clear();
        if (result.ok) {
            const bool hints = event->shelf == Shelf::kDictionaries && event->set.empty();
            if (hints) {
                DictionaryLookForFiles();  // finds the lists of word hints as well
            } else if (event->shelf == Shelf::kDictionaries) {
                UseDictionary(event->set);
            }
            const std::string text = event->family + (hints ? kHintsReady : Text(event->shelf).ready);
            ScreenShowToast(text.c_str());
        } else if (result.cancelled) {
            ScreenShowToast("Download cancelled");
        } else {
            s_failed_shelf = event->shelf;
            s_failed_family = event->family;
            s_failed_reason = result.error;
            ScreenShowToast(result.error.c_str());
        }
    }
    if (s.screen == nullptr || s.loading || !s.list.ok || s.shelf != event->shelf) {
        return;
    }
    // Only the family's own row changes: one small partial E-Ink update.
    const int per = static_cast<int>(s.rows.size());
    for (int index = 0; index < static_cast<int>(s.list.families.size()); ++index) {
        if (s.list.families[index].name != event->family) {
            continue;
        }
        if (event->done && event->result.ok) {
            s.list.installed[index] = 1;
        }
        if (index / per == s.page) {
            RenderRow(s.rows[index % per], index);
        }
    }
    if (event->done && event->result.ok && s.shelf == Shelf::kDictionaries) {
        Render();  // the one used before loses its mark
    }
}

void Post(InstallEvent&& event) {
    auto* copy = new (std::nothrow) InstallEvent(std::move(event));
    if (copy != nullptr && !ScreenLvAsync(ApplyInstall, copy)) {
        delete copy;
    }
}

// E-Ink friendly progress: at most every 5 %.
struct ProgressSink {
    Shelf shelf;
    std::string family;
    int last = 0;
    void operator()(int permille) {
        if (permille - last >= 50) {
            last = permille;
            Post({shelf, family, {}, permille, false, {}});
        }
    }
};

struct DoneSink {
    Shelf shelf;
    std::string family;
    std::string set;
    void operator()(FontStoreResult result) const {
        Post({shelf, family, set, 1000, true, std::move(result)});
    }
};

/* ---------- events ---------- */

void OnRow(lv_event_t* e) {
    const int slot = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    const int index = s.page * static_cast<int>(s.rows.size()) + slot;
    if (s.loading || !s.list.ok || index >= static_cast<int>(s.list.families.size())) {
        return;
    }
    if (!FontStoreBusy()) {
        s_family.clear();  // also when the end of an earlier download could not be posted
    }
    const auto& family = s.list.families[index];
    if (Downloading(family)) {
        FontStoreCancelInstall();
        ScreenShowToast("Cancelling download…");
        return;
    }
    if (s.list.installed[index]) {
        if (family.hints) {
            ScreenShowToast(kHintsOnCard);
        } else if (s.shelf == Shelf::kFonts) {
            ScreenShowToast(Text(s.shelf).on_card);
        } else if (!Used(index)) {
            UseDictionary(family.set);
            Render();
        }
        return;
    }
    if (FontStoreBusy()) {
        ScreenShowToast("One download at a time. Tap the one that is running to cancel it.");
        return;
    }
    const std::string failed = std::move(s_failed_family);
    s_failed_family.clear();
    s_family_shelf = s.shelf;
    s_family = family.name;
    s_permille = 0;
    if (!FontStoreInstall(s.shelf, family, ProgressSink{s.shelf, family.name},
                          DoneSink{s.shelf, family.name, family.set})) {
        s_family.clear();
        s_failed_family = failed;
        ScreenShowToast("The device is busy. Try again in a moment.");
        return;
    }
    Render();
}

bool Turn(int direction) {
    if (!s.loading && s.list.ok && s.page + direction >= 0 && s.page + direction < PageCount()) {
        s.page += direction;
        Render();
    }
    return true;
}

bool OnKey(const char* key) {
    if (key == nullptr) {
        return false;
    }
    if (std::strcmp(key, "vk_home") == 0) {
        ScreenNavigateBack();
        return true;
    }
    if (std::strcmp(key, "vk_next") == 0) {
        return Turn(1);
    }
    if (std::strcmp(key, "vk_prev") == 0) {
        return Turn(-1);
    }
    return false;
}

lv_obj_t* PagerButton(lv_obj_t* parent, const char* symbol, lv_event_cb_t cb) {
    auto* button = MlBox(parent, false);
    lv_obj_set_size(button, MlD(44), MlD(40));
    lv_obj_set_style_radius(button, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_color(button, UiColorForeground(), 0);
    lv_obj_set_style_border_width(button, std::max<lv_coord_t>(2, MlD(1)), 0);
    lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
    HapticAttachClick(button);
    lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, nullptr);
    auto* icon = lv_label_create(button);
    lv_obj_set_style_text_font(icon, &font_awesome_30_1, 0);
    lv_obj_set_style_text_color(icon, UiColorForeground(), 0);
    lv_label_set_text(icon, symbol);
    lv_obj_center(icon);
    return button;
}

lv_obj_t* Create(Shelf shelf, ScreenFactory factory) {
    s = Ui{};
    s.shelf = shelf;
    lv_obj_t* scr = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr, UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    s.screen = scr;
    lv_obj_add_event_cb(
        scr,
        [](lv_event_t* e) {
            if (lv_event_get_target(e) == s.screen) {
                FontStoreCancelFetch();  // a running download continues; it reports with a toast
                s_generation.fetch_add(1);
                s = Ui{};
            }
        },
        LV_EVENT_DELETE, nullptr);
    ScreenSetIsHome(false);
    const EpdStatusBar status = ScreenCreateStatusBar(scr);

    auto* root = MlBox(scr, false);
    const lv_coord_t root_h = LV_VER_RES - status.height;
    lv_obj_set_pos(root, 0, status.height);
    lv_obj_set_size(root, LV_HOR_RES, root_h);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(root, MlD(16), 0);
    lv_obj_set_style_pad_top(root, MlD(6), 0);
    lv_obj_set_style_pad_bottom(root, MlD(10), 0);
    lv_obj_set_style_pad_row(root, MlD(6), 0);
    const lv_coord_t inner_w = LV_HOR_RES - 2 * MlD(16);

    auto* header = MlRow(root, 10);
    lv_obj_set_size(header, LV_PCT(100), MlD(50));
    MlPillButton(header, "\xE2\x80\xB9", false, 36,
                 [](lv_event_t*) { lv_async_call([](void*) { ScreenNavigateBack(); }, nullptr); });
    auto* title = MlLabel(header, Text(shelf).title, MlText::Hero, 0, LV_LABEL_LONG_DOT);
    lv_obj_set_width(title, 0);
    lv_obj_set_flex_grow(title, 1);
    s.subtitle = MlLabel(root, "", MlText::Meta, inner_w, LV_LABEL_LONG_DOT);
    lv_obj_set_style_pad_left(s.subtitle, MlD(4), 0);
    auto* rule = MlBox(root, true);
    lv_obj_set_size(rule, MlD(22), 2);

    // Paged list sized to the space left above the pager.
    const lv_coord_t row_h = MlD(64);
    const lv_coord_t pager_h = MlD(48);
    const lv_coord_t used = MlD(6) + MlD(50) + lv_font_get_line_height(MlFont(MlText::Meta)) + 2 + pager_h +
                            MlD(10) + 5 * MlD(6) + MlD(8);
    const int per_page = std::clamp<int>((root_h - used) / row_h, 2, 9);
    auto* list = MlColumn(root, 0);
    lv_obj_set_size(list, LV_PCT(100), per_page * row_h + MlD(8));
    lv_obj_set_style_pad_top(list, MlD(4), 0);
    const lv_coord_t action_w = MlD(56);
    const lv_coord_t text_w = inner_w - action_w - MlD(8);
    s.rows.resize(per_page);
    for (int i = 0; i < per_page; ++i) {
        RowUi& row = s.rows[i];
        row.row = MlRow(list, 8);
        lv_obj_set_size(row.row, LV_PCT(100), row_h);
        lv_obj_set_style_border_side(row.row, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_color(row.row, UiColorForeground(), 0);
        lv_obj_set_style_border_width(row.row, 1, 0);
        lv_obj_add_flag(row.row, LV_OBJ_FLAG_CLICKABLE);
        HapticAttachClick(row.row);
        lv_obj_add_event_cb(row.row, OnRow, LV_EVENT_SHORT_CLICKED, reinterpret_cast<void*>(static_cast<intptr_t>(i)));
        auto* text = MlColumn(row.row, 2);
        lv_obj_set_width(text, text_w);
        row.title = MlLabel(text, "", MlText::Title, text_w, LV_LABEL_LONG_DOT);
        lv_obj_set_height(row.title, lv_font_get_line_height(MlFont(MlText::Title)));
        row.meta = MlLabel(text, "", MlText::Meta, text_w, LV_LABEL_LONG_DOT);
        lv_obj_set_height(row.meta, lv_font_get_line_height(MlFont(MlText::Meta)));
        auto* action = MlBox(row.row, false);
        lv_obj_set_size(action, action_w, row_h - MlD(8));
        row.icon = lv_label_create(action);
        lv_obj_set_style_text_font(row.icon, &font_awesome_30_1, 0);
        lv_obj_set_style_text_color(row.icon, UiColorForeground(), 0);
        lv_obj_center(row.icon);
        row.text = MlLabel(action, "", MlText::MetaBold);
        lv_obj_center(row.text);
        lv_obj_add_flag(row.row, LV_OBJ_FLAG_HIDDEN);
    }
    s.status = MlLabel(list, "", MlText::Body, inner_w, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_pad_ver(s.status, MlD(14), 0);
    s.retry = MlPillButton(list, "Try again", false, 36,
                           [](lv_event_t*) { lv_async_call([](void*) { if (s.screen != nullptr) Load(); }, nullptr); });

    auto* pager = MlRow(root, 12);
    lv_obj_set_size(pager, LV_PCT(100), pager_h);
    lv_obj_set_flex_align(pager, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s.prev = PagerButton(pager, FONT_AWESOME_ANGLE_LEFT, [](lv_event_t*) { Turn(-1); });
    s.page_label = MlLabel(pager, "", MlText::MetaBold);
    s.next = PagerButton(pager, FONT_AWESOME_ANGLE_RIGHT, [](lv_event_t*) { Turn(1); });

    VkKeyScreenDesc desc;
    desc.factory = factory;
    desc.on_key = OnKey;
    desc.on_page_key = [](const char* key, bool long_press) { return long_press || OnKey(key); };
    VkKey_AttachScreen(scr, Text(shelf).screen_id, desc);
    Load();
    return scr;
}

}  // namespace

lv_obj_t* MonoleafFontStore_Create() {
    return Create(Shelf::kFonts, MonoleafFontStore_Create);
}

lv_obj_t* MonoleafDictionaryStore_Create() {
    return Create(Shelf::kDictionaries, MonoleafDictionaryStore_Create);
}
