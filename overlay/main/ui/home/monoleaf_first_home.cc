/**
 * @file monoleaf_first_home.cc
 * @brief The page a new reader starts on. Settings > Home & library changes the choice later.
 */
#include "ui/home/monoleaf_first_home.h"

#include <cstdint>
#include <memory>
#include <new>
#include <vector>
#include <esp_log.h>
#include <zlib.h>
#include "assets/lang_config.h"
#include "business/reader/book_home_snapshot.h"
#include "infra/image/raster_image.h"
#include "sysmgmt/tasks/task_executor.h"
#include "ui/common/drawing/rendering/epd_content_policy.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/haptic_feedback.h"
#include "ui/common/runtime/input/vk_key_handler.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/common/runtime/screen_common_nav.h"
#include "ui/common/widgets/screen_common.h"
#include "ui/home/home_minimal.h"
#include "ui/home/monoleaf_home_pictures.h"
#include "ui/home/monoleaf_ui.h"

static constexpr const char* kTag = "MlFirstHome";
static constexpr int kMargin = 36, kFirstRowY = 172, kRowPitch = 316, kRowH = 300;
static constexpr int kPictureX = 36, kTextX = 228;

struct FirstHomeRow {
    HomeStyle style;
    const char* const* name;  // in the language of the screens, which may have been chosen on the page before
    const char* const* text;
    const unsigned char* picture;
    size_t picture_size;
};
static constexpr FirstHomeRow kRows[] = {
    {HomeStyle::Minimal, &LangString_SETTINGS_HOME_MINIMAL, &LangString_FIRST_HOME_MINIMAL_HINT, home_pictures::kMinimal,
     sizeof(home_pictures::kMinimal)},
    {HomeStyle::Classic, &LangString_SETTINGS_HOME_CLASSIC, &LangString_FIRST_HOME_CLASSIC_HINT, home_pictures::kClassic,
     sizeof(home_pictures::kClassic)},
    {HomeStyle::OneBook, &LangString_SETTINGS_HOME_ONE_BOOK, &LangString_FIRST_HOME_ONE_BOOK_HINT, home_pictures::kOneBook,
     sizeof(home_pictures::kOneBook)},
};
static bool s_chosen = false;  // UI task only

bool MonoleafFirstHomeDue() {
    return BookHomeSnapshotHomeNeverChosen();
}

// Not saved: the chosen Home is open all the same, and the question comes again at the next start.
static void SaveFailed(void*) {
    ScreenShowToast(LangString_SETTINGS_HOME_SAVE_FAILED);
}
static void Save(HomeStyle style) {
    if (!TaskExecutor::Schedule(
            [style] {
                if (!BookHomeSnapshotSaveHomeStyle(style)) {
                    ESP_LOGW(kTag, "home layout save failed");
                    ScreenLvAsync(SaveFailed, nullptr);
                }
            },
            TaskDomain::Storage)) {
        SaveFailed(nullptr);
    }
}

static void OnRow(lv_event_t* e) {
    if (s_chosen) return;
    s_chosen = true;
    const auto style = static_cast<HomeStyle>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    BookHomeSnapshotUseHomeStyle(style);
    HomeMinimal_OnStyleChanged();
    ScreenGoHome();
    Save(style);
}

// Every way to Home that is not a tap on a row (front key, back, long press) keeps Minimal and does not ask again.
// Leaving for another page keeps the question.
static void OnDeleted(lv_event_t* e) {
    if (lv_event_get_target(e) != lv_event_get_current_target(e) || s_chosen || !ScreenIsHome()) return;
    s_chosen = true;
    Save(HomeStyle::Minimal);
}

static void FreePicture(lv_event_t* e) {
    delete static_cast<RasterImage*>(lv_event_get_user_data(e));
}
static void AddPicture(lv_obj_t* parent, const FirstHomeRow& row) {
    using namespace home_pictures;
    static_assert((kW & 1) == 0);
    auto image = std::unique_ptr<RasterImage>(new (std::nothrow) RasterImage);
    if (!image) return;
    try {
        std::vector<uint8_t> packed(static_cast<size_t>(kW / 2) * kH);
        uLongf size = packed.size();
        if (uncompress(packed.data(), &size, row.picture, row.picture_size) != Z_OK || size != packed.size()) {
            ESP_LOGW(kTag, "picture %d unreadable", static_cast<int>(row.style));
            return;
        }
        image->pixels.resize(packed.size() * 2);
        for (size_t i = 0; i < packed.size(); ++i) {
            image->pixels[2 * i] = static_cast<uint8_t>((packed[i] & 15) * 17);
            image->pixels[2 * i + 1] = static_cast<uint8_t>((packed[i] >> 4) * 17);
        }
    } catch (const std::bad_alloc&) {
        return;
    }
    image->width = kW;
    image->height = kH;
    image->BindDsc();
    auto* view = lv_image_create(parent);
    lv_image_set_src(view, &image->dsc);
    lv_obj_add_event_cb(view, FreePicture, LV_EVENT_DELETE, image.release());
    EpdSetContentRole(view, EpdContentRole::ApplicationImage);
    lv_obj_clear_flag(view, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(view);
}

lv_obj_t* MonoleafCreateFirstHome() {
    s_chosen = false;
    auto* scr = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr, UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    ScreenSetIsHome(false);
    const lv_coord_t width = LV_HOR_RES - 2 * kMargin;
    lv_point_t size{};
    lv_text_get_size(&size, LangString_FIRST_HOME_TITLE, MlFont(MlText::Page), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const bool large = size.x <= width;  // some languages need more words for it
    lv_obj_set_pos(MlLabel(scr, LangString_FIRST_HOME_TITLE, large ? MlText::Page : MlText::Hero, width), kMargin, large ? 32 : 42);
    lv_obj_set_pos(MlLabel(scr, LangString_FIRST_HOME_TAP, MlText::Body, width), kMargin, 112);
    for (int i = 0; i < 3; ++i) {
        const auto& item = kRows[i];
        const int y = kFirstRowY + i * kRowPitch;
        auto* row = MlBox(scr, false);
        lv_obj_set_pos(row, 0, y);
        lv_obj_set_size(row, LV_HOR_RES, kRowH);
        auto* frame = MlBox(row, false);
        lv_obj_set_size(frame, home_pictures::kW + 4, home_pictures::kH + 4);
        lv_obj_align(frame, LV_ALIGN_LEFT_MID, kPictureX, 0);
        lv_obj_set_style_border_width(frame, 2, 0);
        lv_obj_set_style_border_color(frame, UiColorForeground(), 0);
        AddPicture(frame, item);
        auto* text = MlColumn(row, 4);
        lv_obj_align(text, LV_ALIGN_LEFT_MID, kTextX, 0);
        MlLabel(text, *item.name, MlText::Hero, LV_HOR_RES - kTextX - kMargin);
        MlLabel(text, *item.text, MlText::Meta, LV_HOR_RES - kTextX - kMargin, LV_LABEL_LONG_WRAP);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        HapticAttachClick(row);
        lv_obj_add_event_cb(row, OnRow, LV_EVENT_CLICKED, reinterpret_cast<void*>(static_cast<intptr_t>(item.style)));
        if (i < 2) {
            auto* rule = MlBox(scr, true);
            lv_obj_set_size(rule, width, 1);
            lv_obj_set_pos(rule, kMargin, y + kRowH + (kRowPitch - kRowH) / 2);
        }
    }
    lv_obj_set_pos(MlLabel(scr, LangString_FIRST_HOME_LATER, MlText::Meta, width, LV_LABEL_LONG_WRAP), kMargin,
                   kFirstRowY + 3 * kRowPitch + 6);
    lv_obj_add_event_cb(scr, OnDeleted, LV_EVENT_DELETE, nullptr);
    VkKeyScreenDesc keys;
    keys.factory = MonoleafCreateFirstHome;
    VkKey_AttachScreen(scr, "monoleaf_first_home", keys);
    return scr;
}
