/**
 * @file monoleaf_first_language.cc
 * @brief The first question to a new reader, and once to a reader in English after the update that brought the page.
 */
#include "ui/home/monoleaf_first_language.h"

#include <cstdint>
#include "assets/lang_config.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/haptic_feedback.h"
#include "ui/common/runtime/input/vk_key_handler.h"
#include "ui/common/runtime/screen_common_nav.h"
#include "ui/home/monoleaf_first_home.h"
#include "ui/home/monoleaf_ui.h"

static constexpr int kMargin = 36, kGap = 32, kFirstRowY = 190, kRowH = 90;
static bool s_chosen = false;  // UI task only

static void OnLanguage(lv_event_t* e) {
    if (s_chosen) return;
    s_chosen = true;
    LangSetLanguage(static_cast<const char*>(lv_event_get_user_data(e)), true);
    if (MonoleafFirstHomeDue()) {
        ScreenLoadReplace(MonoleafCreateFirstHome());  // already in the chosen language
    } else {
        ScreenGoHome();
    }
}

// Home, Back and a long press keep English and do not ask again. Leaving for another page keeps the question.
static void OnDeleted(lv_event_t* e) {
    if (lv_event_get_target(e) != lv_event_get_current_target(e) || s_chosen || !ScreenIsHome()) return;
    s_chosen = true;
    LangSetLanguage(LangCurrent(), true);
}

lv_obj_t* MonoleafCreateFirstLanguage() {
    s_chosen = false;
    auto* scr = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr, UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    ScreenSetIsHome(false);
    const int width = LV_HOR_RES - 2 * kMargin;
    // English in every case: the page is only there while the screens are in English.
    lv_obj_set_pos(MlLabel(scr, "Choose your language", MlText::Page, width + kMargin), kMargin, 36);
    lv_obj_set_pos(MlLabel(scr, "Change it later in Settings > System > Languages.", MlText::Meta, width), kMargin, 120);
    int count = 0;
    while (LangLanguageAt(count) != nullptr) ++count;
    const int rows = (count + 1) / 2, column = (width - kGap) / 2;
    for (int i = 0; i < count; ++i) {
        const auto* choice = LangLanguageAt(i);
        const int x = kMargin + i / rows * (column + kGap), y = kFirstRowY + i % rows * kRowH;
        auto* row = MlBox(scr, false);
        lv_obj_set_pos(row, x, y);
        lv_obj_set_size(row, column, kRowH - 1);
        lv_obj_align(MlLabel(row, choice->name, MlText::Body, column), LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        HapticAttachClick(row);
        lv_obj_add_event_cb(row, OnLanguage, LV_EVENT_CLICKED, const_cast<char*>(choice->code));
        auto* rule = MlBox(scr, true);
        lv_obj_set_size(rule, column, 1);
        lv_obj_set_pos(rule, x, y + kRowH - 1);
    }
    lv_obj_add_event_cb(scr, OnDeleted, LV_EVENT_DELETE, nullptr);
    VkKeyScreenDesc keys;
    keys.factory = MonoleafCreateFirstLanguage;
    VkKey_AttachScreen(scr, "monoleaf_first_language", keys);
    return scr;
}
