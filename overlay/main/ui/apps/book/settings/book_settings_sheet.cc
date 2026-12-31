#include <algorithm>
#include <cmath>
#include <cctype>
#include "infra/monoleaf_config.h"
#include "infra/monoleaf_perf.h"
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <new>
#include <array>
#include <memory>
#include <string>
#include <utility>
#include "src/misc/cache/instance/lv_image_cache.h"
#include "src/misc/cache/instance/lv_image_header_cache.h"
#include <vector>
#include <strings.h>
#include <dirent.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lvgl.h>
#include <font_awesome.h>
LV_FONT_DECLARE(font_awesome_30_1);
#include "ui/common/widgets/storage_error_text.h"
#include "ui/common/widgets/fixed_footer.h"
#include "assets/lang_screen.h"
#include "ui/apps/standby/standby_screen.h"
#include "ui/apps/book/settings/book_settings_sheet.h"
#include "assets/lang_reader.h"
#include "boards/common/bus/flash_access.h"
#include "business/reader/txt_chapter.h"
#include "ui/common/drawing/adapter/epd_refresh.h"
#include "ui/common/drawing/adapter/monoleaf_frame_hold.h"
#include "ui/common/drawing/adapter/monoleaf_quiet_build.h"
#include "ui/common/drawing/rendering/epd_content_policy.h"
#include "ui/common/drawing/adapter/lv_adapter_display.h"
#include "ui/common/drawing/display_orient.h"
#include "ui/common/drawing/font/monoleaf_glyph_lookup.h"
#include "ui/common/drawing/font/ui_fonts.h"
#include "ui/common/drawing/screen_draw.h"
#include "ui/common/runtime/haptic_feedback.h"
#include "ui/common/runtime/input/screen_gesture.h"
#include "ui/apps/book/book_font_runtime.h"
#include "ui/apps/book/book_geom.h"
#include "ui/apps/book/book_nav.h"
#include "ui/apps/book/book_screen_priv.h"
#include "ui/apps/book/book_text_util.h"
#include "ui/apps/book/cover/book_cover_cell.h"
#include "ui/apps/book/cover/book_cover_style.h"
#include "ui/apps/book/cover/book_cover_workers.h"
#include "ui/apps/book/reader/book_auto_turn.h"
#include "ui/apps/book/reader/book_layout_debounce.h"
#include "ui/apps/book/reader/book_layout_worker.h"
#include "ui/apps/book/reader/book_reader_body.h"
#include "ui/apps/book/reader/book_reader_orient.h"
#include "ui/apps/book/reader/book_reader_overlay.h"
#include "ui/apps/book/reader/book_toc_footer.h"
#include "ui/apps/book/reader/monoleaf_kosync_reader.h"
#include "ui/apps/book/settings/book_bookmark_art.h"
#include "ui/apps/book/settings/book_font_multi.h"
#include "ui/apps/book/settings/book_sheet_icons.h"
#include "ui/apps/book/settings/book_sheet_glyphs.h"
#include "ui/apps/book/settings/book_tap_ui.h"
#include "business/reader/book_tap_zones.h"
#include "ui/apps/book/settings/book_ttf_actions.h"
#include "ui/apps/book/settings/book_ttf_panel.h"
#include "ui/common/widgets/screen_layout.h"
#include "ui/common/widgets/screen_text.h"
#include "ui/common/widgets/screen_options.h"
#include "ui/common/drawing/ui_theme.h"
#include "assets/lang_config.h"
#include "business/reader/book_reader_prefs.h"
#include "business/reader/hyphenation.h"
#include "business/reader/monoleaf_word_hints.h"
#include "business/reader/book_bookmark_jobs.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/common/runtime/page_lifecycle.h"
#include "ui/common/widgets/screen_common.h"
#include "ui/common/widgets/screen_scrollbar.h"
#include "infra/monoleaf_status_prefs.h"

static void OnSheetFooterLayout(lv_event_t* event);
static void OnReadingPreset(lv_event_t* event);
static int ReadingPreset();
static void ApplyInformationGeometry(const lv_area_t& previous_area);
static void SetLiveSheetButton(lv_obj_t* button, bool active);

static constexpr int kDurationTab = 4;
static constexpr int kReadingCardSideInset = 4;    // 主卡片左右内收的物理像素
static constexpr int kReadingCardBorderWidth = 2;  // 顶部及导航横向分隔线宽度

struct BookSettingsSheetSheetBinding {
    lv_obj_t* button;
    lv_event_cb_t event;
    int value;
    bool mask;
};

static std::vector<BookSettingsSheetSheetBinding> s_sheet_bindings;
static std::string s_live_font_file; // Monoleaf: the font marked on the open Fonts sheet
static int s_toc_count = 0;
static constexpr int kSheetProgressBase = 10000;  // 进度跳转编码起点，与目录索引区分
static int s_toc_items = 0;                       // 包含各页首页入口的显示项总数
static bool s_toc_home = false;                   // 目录页是否为首页入口预留一行
static bool s_toc_building = false;
static lv_obj_t *s_live_header = nullptr, *s_live_body = nullptr;
static lv_obj_t* s_tab_nav = nullptr;
static lv_obj_t* s_tab_selection = nullptr;
static lv_obj_t *s_bookmark_button = nullptr, *s_bookmark_icon = nullptr, *s_duration_value = nullptr,
                *s_progress_value = nullptr, *s_progress_slider = nullptr, *s_chapter_prev = nullptr,
                *s_chapter_next = nullptr;
static int s_live_tab = -1, s_live_width = 0, s_live_height = 0;
static int s_live_settings_page = -1;
static uint32_t s_live_font_revision = 0; // 现有字体控件对应的目录内容代次

// 1.0.14: the sheet subtree is tagged as an application image so these greys
// reach the panel. AtelierEdge is dark enough to stay a visible line if a
// refresh path ever quantizes the sheet to 1 bit.
// Monoleaf 1.4.5: the reader panel is pure black/white so every update can use the fast
// two-level (DU) waveform; former grey fills are white and states are drawn with borders.
static lv_color_t AtelierMuted(){return lv_color_hex(0xffffff);}
static lv_color_t AtelierTrack(){return lv_color_hex(0xffffff);}
static lv_color_t AtelierEdge(){return lv_color_hex(0x6e6e6e);}
static void StepGlyphColor(lv_obj_t* button,lv_color_t color);
static void AddStepGlyph(lv_obj_t* button,int delta,int box_h);
// Small vector chevron button (no font glyph): direction -1 = left, 1 = right.
static lv_obj_t* AtelierChevron(lv_obj_t* parent,int w,int h,lv_event_cb_t cb,intptr_t value,int direction,bool enabled){
    auto* btn=lv_obj_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_set_size(btn,w,h);
    lv_obj_clear_flag(btn,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(btn,LV_OBJ_FLAG_CLICKABLE);
    HapticAttachClick(btn);
    lv_obj_add_event_cb(btn,cb,LV_EVENT_CLICKED,reinterpret_cast<void*>(value));
    static const lv_point_precise_t left[]={{9,0},{0,9},{9,18}};
    static const lv_point_precise_t right[]={{0,0},{9,9},{0,18}};
    auto* line=lv_line_create(btn);
    lv_line_set_points(line,direction<0?left:right,3);
    lv_obj_set_style_line_width(line,3,0);
    lv_obj_set_style_line_rounded(line,true,0);
    lv_obj_set_style_line_color(line,enabled?UiColorForeground():AtelierTrack(),0);
    lv_obj_clear_flag(line,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(line);
    SetSheetBtnEnabled(btn,enabled);
    return btn;
}
static void AtelierChevronEnable(lv_obj_t* btn,bool enabled){
    if(!btn||!lv_obj_is_valid(btn))return;
    SetSheetBtnEnabled(btn,enabled);
    if(auto* line=lv_obj_get_child(btn,0))lv_obj_set_style_line_color(line,enabled?UiColorForeground():AtelierTrack(),0);
}

static lv_coord_t SheetNavHeight() { return std::min<int>(UiSy(48),LV_VER_RES/7); }

static int ReadingSheetTabHeaderHeight() {
    const int tab = Book_State().settings.reader_tab;
    if (tab == kDurationTab) {
        return 0;
    }
    const auto& settings=Book_State().settings;
    if(!settings.font_multi && !settings.bookmark_multi && !Book_State().ttf.ttf_multi && (tab==0 || tab==1 || tab==2 || (tab==3 && settings.reader_settings_page==0))) return UiSy(30);
    if (tab == 2 && LV_HOR_RES > LV_VER_RES) {
        return std::min<int>(UiSy(56), UiFont(UiFontRole::TitleEmphasis)->line_height + 12);
    }
    return ReadingSheetHeaderHeight();
}

static int ReadingSheetBodyPadding() {
    const int tab = Book_State().settings.reader_tab;
    return tab == 0 || (tab == 2 && LV_HOR_RES > LV_VER_RES) ? 0 : UiSy(4);
}

static int SettingsRowHeight() {
    return std::max<int>(UiSy(70), ScreenTextHeight(Book_ItemFont()) + UiSy(28) + 4);
}

static int SettingsCardHeight() {
    return std::max<int>(UiSy(82), ScreenTextHeight(Book_ItemFont(), 2) + UiSy(21) + 4);
}

static int SettingsGridContentHeight() {
    // 阅读设置首页 3×3 的内容高度，触摸分区沿用同一块区域。
    return 3 * SettingsCardHeight() + 2 * UiSy(9);
}

static int SettingsPreviewButtonHeight() {
    return std::max<int>(UiSy(150), ScreenTextHeight(Book_ItemFont(), 4) + UiSy(12) + 4);
}

static int ReadingSummaryHeight() {
    return std::max<int>(UiSy(80), 2 * Book_ItemFont()->line_height + UiSy(22 + 5 + 4));
}

static int ReadingProgressControlsHeight() {
    return std::max<int>(UiSy(44), Book_ItemFont()->line_height + UiSy(16));
}

static lv_obj_t* SheetLabel(lv_obj_t* parent, const char* text, const lv_font_t* font = nullptr) {
    auto* label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font ? font : Book_ItemFont(), 0);
    lv_obj_set_style_text_color(label, UiColorForeground(), 0);
    lv_obj_clear_flag(label, LV_OBJ_FLAG_CLICKABLE);
    return label;
}

static lv_obj_t* SheetBox(lv_obj_t* parent, int w, int h) {
    auto* box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, w, h);
    Book_DisableScroll(box);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_CLICKABLE);
    return box;
}

static lv_obj_t* SheetButton(lv_obj_t* parent, const char* text, int w, int h, lv_event_cb_t cb, intptr_t value = 0,
                             bool active = false, lv_coord_t radius = LV_RADIUS_CIRCLE, bool align_left = false) {
    auto* btn = SheetBox(parent, w, h);
    lv_obj_set_style_radius(btn, radius, 0);
    lv_obj_set_style_border_width(btn, 2, 0);
    lv_obj_set_style_border_color(btn, UiColorForeground(), 0);
    lv_obj_set_style_bg_color(btn, active ? UiColorForeground() : UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    HapticAttachClick(btn);
    if (cb) {
        lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, reinterpret_cast<void*>(value));
    } else {
        lv_obj_clear_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    }
    auto* label = SheetLabel(btn, text);
    const int inset = align_left ? UiSx(12) : 6;
    ScreenFitLabel(label, std::max<int>(1, w - static_cast<int>(inset) * 2), h - 6,
                   active ? UiFont(UiFontRole::Emphasis) : Book_ItemFont());
    lv_obj_set_style_text_color(label, active ? UiColorBackground() : UiColorForeground(), 0);
    if (align_left) {
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_LEFT, 0);
        lv_obj_align(label, LV_ALIGN_LEFT_MID, inset, 0);
    } else {
        lv_obj_center(label);
    }
    return btn;
}

// Each glyph is one native-size A8 image, never a scaled 16x16 mask.
// Cache one recent size per toolbar glyph plus the small bookmark ribbon.
// Live widgets hold their source across rotation or a sheet rebuild.
using book_sheet_glyphs::SheetGlyph;
struct SheetGlyphAsset {
    lv_image_dsc_t image{};
    uint8_t* pixels = nullptr;
    ~SheetGlyphAsset() {
        if (pixels) {
            lv_image_cache_drop(&image);
            lv_image_header_cache_drop(&image);
            lv_free(pixels);
        }
    }
};
using SheetGlyphAssetPtr = std::shared_ptr<SheetGlyphAsset>;
static std::array<SheetGlyphAssetPtr,5> s_glyph_cache;

static SheetGlyphAssetPtr GetSheetGlyph(SheetGlyph glyph, int size) {
    const size_t index = glyph == SheetGlyph::Bookmark && size <= UiSx(16)
        ? 4u : static_cast<size_t>(glyph);
    auto& cached = s_glyph_cache[index];
    if (cached && cached->image.header.w == size) return cached;
    auto asset = std::make_shared<SheetGlyphAsset>();
    const uint32_t stride = lv_draw_buf_width_to_stride(size, LV_COLOR_FORMAT_A8);
    const size_t bytes = size_t(stride) * size;
    asset->pixels = static_cast<uint8_t*>(lv_malloc(bytes));
    if (!asset->pixels) return {};
    book_sheet_glyphs::Rasterize(glyph, size, stride, asset->pixels);
    auto& image = asset->image;
    image.header.magic = LV_IMAGE_HEADER_MAGIC;
    image.header.cf = LV_COLOR_FORMAT_A8;
    image.header.w = size;
    image.header.h = size;
    image.header.stride = stride;
    image.data_size = bytes;
    image.data = asset->pixels;
    cached = asset;
    return asset;
}

static void SheetIconColor(lv_obj_t* icon, lv_color_t fg) {
    if (!icon || !lv_obj_check_type(icon, &lv_image_class)) return;
    lv_obj_set_style_image_recolor(icon, fg, 0);
    lv_obj_set_style_image_recolor_opa(icon, LV_OPA_COVER, 0);
}

static lv_obj_t* SheetVectorIcon(lv_obj_t* parent, SheetGlyph glyph, int size, lv_color_t fg) {
    size = std::max(1, size);
    auto asset = GetSheetGlyph(glyph, size);
    if (!asset) return SheetBox(parent, size, size);
    auto* owner = new (std::nothrow) SheetGlyphAssetPtr(std::move(asset));
    if (!owner) return SheetBox(parent, size, size);
    auto* icon = lv_image_create(parent);
    lv_obj_remove_style_all(icon);
    lv_obj_set_size(icon, size, size);
    lv_image_set_src(icon, &(*owner)->image);
    lv_image_set_inner_align(icon, LV_IMAGE_ALIGN_CENTER);
    lv_image_set_antialias(icon, true);
    lv_obj_clear_flag(icon, LV_OBJ_FLAG_CLICKABLE);
    Book_DisableScroll(icon);
    lv_obj_add_event_cb(icon, [](lv_event_t* event) {
        delete static_cast<SheetGlyphAssetPtr*>(lv_event_get_user_data(event));
    }, LV_EVENT_DELETE, owner);
    SheetIconColor(icon, fg);
    EpdSetContentRole(icon, EpdContentRole::ApplicationImage);
    return icon;
}

static void SheetTabEvent(lv_event_t* e) {
    lv_event_stop_bubbling(e);
    SelectReadingSheetTab(static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e))));
}

static void SheetClose(lv_event_t* e) {
    lv_event_stop_bubbling(e);
    const auto& st = Book_State();
    if (st.ttf.ttf_multi) {
        OnTtfMultiCancel(e);
    } else if (st.settings.font_multi) {
        ExitFontMultiMode(true);
    } else if (st.settings.bookmark_multi) {
        ResetBookmarkSelection();
        RequestSettingsSheetPaint();
    } else {
        BookLvAsync(AsyncHideReadChrome);
    }
}

static void SheetScrollBegin(lv_event_t* e) {
    auto& settings = Book_State().settings;
    if (lv_event_get_target(e) != settings.reader_sheet_scroll) {
        return;
    }
    settings.reader_scroll_last = lv_obj_get_scroll_y(settings.reader_sheet_scroll);
    settings.reader_sheet_scrolling = true;
    EpdSetUiScrolling(true);
}

static void SheetScrollMove(lv_event_t* e) {
    auto& settings = Book_State().settings;
    auto* list = static_cast<lv_obj_t*>(lv_event_get_target(e));
    static bool adjusting = false;
    if (adjusting || !settings.reader_sheet_scrolling || list != settings.reader_sheet_scroll ||
        !TouchUiFingerIsDown()) {
        return;
    }
    // 仅加速当前输入设备实际拖动的列表，恢复位置和按钮翻页不参与加速。
    auto* indev = lv_indev_active();
    if (!indev || lv_indev_get_scroll_obj(indev) != list) {
        return;
    }
    const int current = lv_obj_get_scroll_y(list);
    const int delta = current - settings.reader_scroll_last;
    if (delta) {
        const int maximum = std::max<int>(0, current + lv_obj_get_scroll_bottom(list));
        const int target = std::max<int>(0, std::min<int>(maximum, current + delta * 2));
        adjusting = true;
        lv_obj_scroll_to_y(list, target, LV_ANIM_OFF);
        adjusting = false;
    }
    settings.reader_scroll_last = lv_obj_get_scroll_y(list);
}

static void SheetScrollEnd(lv_event_t* e) {
    auto& settings = Book_State().settings;
    auto* target = static_cast<lv_obj_t*>(lv_event_get_target(e));
    const int tab = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if (target == settings.reader_sheet_scroll && tab >= 0 && tab < 5) {
        settings.reader_scroll[tab] = lv_obj_get_scroll_y(target);
    }
    if (target == settings.reader_sheet_scroll && settings.reader_sheet_scrolling) {
        settings.reader_sheet_scrolling = false;
        EpdSetUiScrolling(false);
        const auto& session = Book_State().reader.session;
        if (tab == 0 && session &&
            (s_toc_count != session->TocCount() || s_toc_building != session->LiveRelayoutPending() ||
             s_toc_home != session->TocStartsAfterFirstPage())) {
            RequestSettingsSheetPaint();
        }
    }
}

static bool SheetNavigationReady() {
    const auto& st = Book_State();
    if (!st.reader.session || !st.reader.session->IsOpen() || st.reader.prefs_reopen_pending ||
        st.reader.layout_again || st.reader.opening.load()) {
        return false;
    }
    return !st.reader.deferred_cleanup && !st.reader.standby_paused;
}

static void SheetJumpAsync(void* data) {
    if (!SheetNavigationReady()) {
        return;
    }
    const int encoded = static_cast<int>(reinterpret_cast<intptr_t>(data));
    const bool progress = encoded >= kSheetProgressBase;
    const auto kind = progress ? BookSession::NavigationKind::kProgress : BookSession::NavigationKind::kToc;
    const int target = progress ? encoded - kSheetProgressBase : encoded;
    const bool ok = RequestReaderNavigation(kind, target);
    if (ok) {
        HideReadChrome();
        RequestRenderReaderPage();
    }
}

static void SheetTocJump(lv_event_t* e) {
    lv_event_stop_bubbling(e);
    BookLvAsync(SheetJumpAsync, lv_event_get_user_data(e));
}

static void SheetChapterAsync(void* data) {
    auto& st = Book_State();
    if (!SheetNavigationReady() || st.reader.read_chrome != BookUiState::ReadChrome::kSettings) {
        return;
    }
    const int delta = static_cast<int>(reinterpret_cast<intptr_t>(data));
    const auto kind = st.reader.session->IsPageImagesMode() ? BookSession::NavigationKind::kDelta
                                                            : BookSession::NavigationKind::kChapterDelta;
    if (RequestReaderNavigation(kind, delta)) {
        RequestRenderReaderPage();
        RequestSettingsSheetPaint();
    }
}

static void SheetChapter(lv_event_t* e) {
    lv_event_stop_bubbling(e);
    BookLvAsync(SheetChapterAsync, lv_event_get_user_data(e));
}

static void SheetSeek(lv_event_t* e) {
    const int value = lv_slider_get_value(static_cast<lv_obj_t*>(lv_event_get_target(e)));
    BookLvAsync(SheetJumpAsync, reinterpret_cast<void*>(static_cast<intptr_t>(kSheetProgressBase + value)));
}

static lv_obj_t* SheetSlider(lv_obj_t* parent, int value, int max, int w) {
    auto* slider = lv_slider_create(parent);
    lv_obj_set_width(slider, w);
    ScreenStyleProgressSlider(slider);
    lv_slider_set_range(slider, 0, max);
    lv_slider_set_value(slider, value, LV_ANIM_OFF);
    return slider;
}

static void ConfigureSheetScroll(lv_obj_t* list) {
    auto& settings = Book_State().settings;
    settings.reader_sheet_scroll = list;
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_clear_flag(list, LV_OBJ_FLAG_SCROLL_ELASTIC);
    lv_obj_clear_flag(list, LV_OBJ_FLAG_SCROLL_MOMENTUM);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_bg_color(list, UiColorForeground(), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(list, LV_OPA_COVER, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(list, UiSx(5), LV_PART_SCROLLBAR);
    lv_obj_add_event_cb(list, SheetScrollMove, LV_EVENT_SCROLL, nullptr);
    lv_obj_add_event_cb(list, SheetScrollBegin, LV_EVENT_SCROLL_BEGIN, nullptr);
    lv_obj_add_event_cb(list, SheetScrollEnd, LV_EVENT_SCROLL_END,
                        reinterpret_cast<void*>(static_cast<intptr_t>(settings.reader_tab)));
}

static int SettingsColumn(lv_obj_t* parent, std::initializer_list<const char*> captions) {
    const auto* font = Book_ItemFont();
    int text = static_cast<int>(UiSx(72));
    if (font) {
        for (const char* caption : captions) {
            if (caption && *caption) {
                text = std::max<int>(
                    text, static_cast<int>(ScreenMeasureTextWidth(font, caption)) + static_cast<int>(UiSx(8)));
            }
        }
    }
    lv_obj_update_layout(parent);
    const int row = std::max<int>(1, static_cast<int>(lv_obj_get_content_width(parent)));
    const int cap = std::max<int>(static_cast<int>(UiSx(88)), row - static_cast<int>(UiSx(180)));
    return std::min<int>(text, cap);
}

// Monoleaf 1.4.2 detail pages: every setting is a caption line above full-width controls.
static int SettingsCaptionHeight() {
    return UiFont(UiFontRole::Emphasis)->line_height + UiSy(8);
}
static lv_obj_t* SettingsTopCaption(lv_obj_t* row, const char* title) {
    auto* caption = SheetLabel(row, title, UiFont(UiFontRole::Emphasis));
    lv_label_set_long_mode(caption, LV_LABEL_LONG_DOT);
    lv_obj_set_width(caption, lv_obj_get_style_width(row, LV_PART_MAIN));
    lv_obj_align(caption, LV_ALIGN_TOP_LEFT, 0, 0);
    return caption;
}

static lv_obj_t* SettingsRow(lv_obj_t* parent, const char* title, int count, const char* const* names,
                             lv_event_cb_t event, const int* values, int selected, bool mask = false, int slots = 0,
                             int column = 0, int row_height = 0, int first_row_count = 0) {
    const int w = ScreenContentSize(parent).width;
    const int h = std::max<int>(row_height, SettingsRowHeight());
    (void)column;
    const bool has_title = title && *title;
    const int caption_h = has_title ? SettingsCaptionHeight() : 0;
    const int gap = UiSx(10);
    int minimum_width = Book_ItemFont()->line_height * 2;
    for (int i = 0; i < count; ++i) {
        minimum_width = std::max<int>(minimum_width, ScreenMeasureTextWidth(Book_ItemFont(), names[i]) + UiSx(20));
    }
    const int wanted = slots > 0 ? slots : count;
    const int columns = UiLayoutCount(w, minimum_width, gap, wanted);
    const int rows = first_row_count > 0 ? 2 : (count + columns - 1) / columns;
    auto* row = SheetBox(parent, w, caption_h + h * rows);
    if (has_title) {
        SettingsTopCaption(row, title);
    }
    for (int i = 0; i < count; ++i) {
        const int row_index = first_row_count > 0 ? (i < first_row_count ? 0 : 1) : i / columns;
        const int row_columns = first_row_count > 0 ? (row_index == 0 ? first_row_count : count - first_row_count)
                                                    : columns;
        const int row_item = first_row_count > 0 ? (row_index == 0 ? i : i - first_row_count) : i % columns;
        const int bw = std::max<int>(1, (w - gap * (row_columns - 1)) / row_columns);
        const bool on = mask ? (selected & values[i]) != 0 : selected == values[i];
        const int button_h = h - UiSy(10);
        auto* btn = SheetButton(row, names[i], bw, button_h, event, values[i], on, UiSx(12));
        lv_obj_set_pos(btn, row_item * (bw + gap), caption_h + row_index * h + (h - button_h) / 2);
        s_sheet_bindings.push_back({btn, event, values[i], mask});
    }
    return row;
}

enum BookSettingsSheetSettingsPage {
    kSettingsHome,
    kSettingsRotation,
    kSettingsFooter,
    kSettingsTapZones,
    kSettingsBackground,
    kSettingsWriting,
    kSettingsSpacing,
    kSettingsUnderline,
    kSettingsTurning,
    kSettingsHints,
    kSettingsFooterCustom,
    kAtelierAdvanced,
};

static constexpr int kAdjustFont = 100;
static constexpr int kAtelierMarginSlider = 199;
static constexpr int kAdjustAutoTurn = 101;
static constexpr int kAdjustShake = 102;
static BookTextOption s_margin_option = BookTextOption::MarginTop;  // 当前选中的阅读边距

static uint32_t s_custom_footer_draft = 0; // 仅应用后提交阅读偏好
static int s_custom_footer_selected = -1; // 当前正在编辑的信息，-1 为未选中

struct BookSettingsFooterWidgets {
    lv_obj_t* owner = nullptr; // 所属面板，删除时清空控件引用
    lv_obj_t* items[kBookInformationCount] = {};
    lv_obj_t* positions[6] = {};
    lv_obj_t* board = nullptr; // 在主绘制阶段绘制连接，避免浅灰线在单色屏消失
    BookInformationView preview;
};

static BookSettingsFooterWidgets s_custom_footer_widgets;

struct BookSettingsSheetNumericRow {
    int option = 0, value = 0, original = 0, minimum = 0, maximum = 0, step = 1;  // 手势内的参数快照
    lv_obj_t* label = nullptr;                                                    // 数值显示，重建前清理
    bool active = false;                                                          // 按住期间不重建控件
    lv_obj_t *unit = nullptr, *decrease = nullptr, *increase = nullptr;           // 数值单位和调节按钮
    bool adjustable = true;                                                       // EF 字体不允许改变字号
};

static std::vector<BookSettingsSheetNumericRow> s_numeric_rows;
static bool s_numeric_refresh_pending = false; // 数值调节结束后补做同页后台刷新

static bool NumericAdjustmentActive() {
    return std::any_of(s_numeric_rows.begin(), s_numeric_rows.end(), [](const auto& row) { return row.active; });
}

static void UpdateNumericValue(BookSettingsSheetNumericRow& row) {
    char text[24];
    std::snprintf(text, sizeof(text), "%d", row.value);
    const char* previous = row.label ? lv_label_get_text(row.label) : nullptr;
    const bool changed = !previous || std::strcmp(previous, text) != 0;
    if (!changed) {
        return;
    }
    lv_label_set_text(row.label, text);
    EpdRequestBlackEqualization();
    if (!row.unit) {
        return;
    }
    auto* box = lv_obj_get_parent(row.label);
    const auto* number_font = UiFont(UiFontRole::LargeEmphasis);
    const auto* unit_font = Book_ItemFont();
    lv_obj_set_style_text_font(row.label, number_font, 0);
    lv_obj_set_style_text_font(row.unit, unit_font, 0);
    lv_obj_set_size(row.label, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_size(row.unit, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_update_layout(box);
    const int gap = UiSx(2), number_width = lv_obj_get_width(row.label);
    const int left = (lv_obj_get_content_width(box) - number_width - lv_obj_get_width(row.unit) - gap) / 2;
    lv_obj_align(row.label, LV_ALIGN_LEFT_MID, left, 0);
    const int baseline =
        (number_font->line_height - unit_font->line_height) / 2 - number_font->base_line + unit_font->base_line;
    lv_obj_align(row.unit, LV_ALIGN_LEFT_MID, left + number_width + gap, baseline);
}

static void UpdateNumericBounds(BookSettingsSheetNumericRow& row) {
    if (!row.decrease || !row.increase) {
        return;
    }
    for (auto* button : {row.decrease, row.increase}) {
        const bool enabled =
            row.adjustable && (button == row.decrease ? row.value > row.minimum : row.value < row.maximum);
        SetSheetBtnEnabled(button, enabled);
        lv_obj_set_style_border_color(button, UiColorForeground(), 0);
        lv_obj_set_style_border_width(button, enabled ? 2 : 1, 0);
        StepGlyphColor(button, UiColorForeground());
        if (enabled) {
            lv_obj_remove_state(button, LV_STATE_DISABLED);
        } else {
            lv_obj_add_state(button, LV_STATE_DISABLED);
        }
    }
}

static const char* SettingsPageTitle(int page) {
    switch (page) {
        case kAtelierAdvanced:
            return LangString_BOOK_MORE_SETTINGS;
        case kSettingsRotation:
            return LangString_BOOK_ORIENT_TITLE;
        case kSettingsFooter:
            return LangString_BOOK_INFO_BAR;
        case kSettingsFooterCustom:
            return LangString_BOOK_CUSTOM_LAYOUT;
        case kSettingsTapZones:
            return LangString_BOOK_TAP_ZONES_TITLE;
        case kSettingsBackground:
            return LangString_BOOK_BACKGROUND_TITLE;
        case kSettingsWriting:
            return LangString_BOOK_WRITING_TITLE;
        case kSettingsSpacing:
            return LangString_BOOK_SPACING;
        case kSettingsUnderline:
            return LangString_BOOK_UNDERLINE;
        case kSettingsTurning:
            return LangString_BOOK_TURN_TITLE;
        case kSettingsHints:
            return LangString_BOOK_WORD_HINTS;
        default:
            return LangString_BOOK_READING_SETTINGS;
    }
}

// The language the hints are in: the chosen one, or the one that is on the card.
static int HintLanguage() {
    return ml_hints::Shown(BookReaderPrefsTextValue(BookTextOption::HintLanguage), ml_hints::ListsOnCard());
}

static int TextValue(BookTextOption option) {
    const int value = BookReaderPrefsTextValue(option);
    if (value >= 0) {
        return value;
    }
    switch (option) {
        case BookTextOption::ParaGap:
            return BookReaderPrefsParaGap();
        case BookTextOption::LineGap:
            return (BookFont()->line_height * BookReaderPrefsLineSpacingPercent() + 50) / 100;
        case BookTextOption::Margin:
            return BookReaderPrefsMarginLeft();
        case BookTextOption::MarginTop:
            return BookReaderPrefsMarginTop();
        case BookTextOption::MarginBottom:
            return BookReaderPrefsMarginBottom();
        case BookTextOption::MarginLeft:
            return BookReaderPrefsMarginLeft();
        case BookTextOption::MarginRight:
            return BookReaderPrefsMarginRight();
        default:
            return value;
    }
}

static void RedrawReadingText() {
    if (DeferComicTextSetting()) {
        return;
    }
    CancelReaderPageWork();
    RequestRenderReaderPage();
}

static void CommitNumeric(BookSettingsSheetNumericRow& row) {
    if (!row.active) {
        return;
    }
    row.active = false;
    if (row.value == row.original) {
        return;
    }
    if (row.option == kAdjustFont) {
        if (BookReaderPrefsFontSize() > 0 && PrepareBookFont(BookReaderPrefsFontFile(), row.value)) {
            ScheduleLayoutApply(true);
        }
    } else if (row.option == kAdjustShake) {
        BookReaderPrefsSetShakeLevel(row.value);
    } else if (row.option == kAdjustAutoTurn) {
        BookReaderPrefsSetAutoTurnSeconds(row.value);
        ResetReaderAutoTurnDeadline();
    } else {
        BookReaderPrefsSetTextValue(static_cast<BookTextOption>(row.option), row.value);
        if (row.option == static_cast<int>(BookTextOption::UnderlineOffset)) {
            RedrawReadingText();
        } else {
            ScheduleLayoutApply(false);
        }
    }
}

static void NumericEvent(lv_event_t* event) {
    lv_event_stop_bubbling(event);
    const int encoded = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
    const size_t index = static_cast<size_t>(std::abs(encoded) - 1);
    if (index >= s_numeric_rows.size()) {
        return;
    }
    auto& row = s_numeric_rows[index];
    const auto code = lv_event_get_code(event);
    auto* button = static_cast<lv_obj_t*>(lv_event_get_target(event));
    if (code == LV_EVENT_PRESSED) {
        row.original = row.value;
        row.active = true;
        lv_obj_set_style_bg_color(button, UiColorForeground(), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(button, 0), UiColorBackground(), 0);
        StepGlyphColor(button, UiColorBackground());
        EpdRequestBlackEqualization();
    }
    if (row.active && (code == LV_EVENT_PRESSED || code == LV_EVENT_LONG_PRESSED_REPEAT)) {
        row.value = std::clamp(row.value + (encoded > 0 ? row.step : -row.step), row.minimum, row.maximum);
        UpdateNumericValue(row);
    }
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        lv_obj_set_style_bg_color(button, UiColorBackground(), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(button, 0), UiColorForeground(), 0);
        StepGlyphColor(button, UiColorForeground());
        CommitNumeric(row);
        UpdateNumericBounds(row);
        EpdRequestBlackEqualization();
        if (s_numeric_refresh_pending && !NumericAdjustmentActive()) {
            s_numeric_refresh_pending = false;
            RequestSettingsSheetPaint();
        }
    }
}

static void AddNumericRow(lv_obj_t* parent, const char* title, int option, int value, int minimum, int maximum,
                          int step, bool enabled = true, int column = 0, int row_height = 0) {
    // Caption on top; below it a big [ - ]   value   [ + ] row.
    (void)column;
    lv_obj_update_layout(parent);
    const int width = lv_obj_get_content_width(parent);
    const bool has_title = title && *title;
    const int caption_h = has_title ? SettingsCaptionHeight() : 0;
    const int control_h = std::max<int>(std::max<int>(UiSy(64), row_height - UiSy(6)),
                                        UiFont(UiFontRole::LargeEmphasis)->line_height + UiSy(16));
    const int gap = UiSx(12), button_w = std::min<int>(UiSx(110), width / 3);
    auto* row = SheetBox(parent, width, caption_h + control_h);
    if (has_title) {
        SettingsTopCaption(row, title);
    }
    const int index = static_cast<int>(s_numeric_rows.size());
    auto* dec = SheetButton(row, "", button_w, control_h, NumericEvent, -index - 1, false, UiSx(14));
    auto* val = SheetButton(row, "", std::max(1, width - 2 * button_w - 2 * gap), control_h, nullptr, 0, false, UiSx(14));
    lv_obj_set_style_border_width(val, 0, 0);
    lv_obj_clear_flag(val, LV_OBJ_FLAG_CLICKABLE);
    auto* inc = SheetButton(row, "", button_w, control_h, NumericEvent, index + 1, false, UiSx(14));
    lv_obj_set_pos(dec, 0, caption_h);
    lv_obj_set_pos(val, button_w + gap, caption_h);
    lv_obj_set_pos(inc, width - button_w, caption_h);
    AddStepGlyph(dec, -1, control_h);
    AddStepGlyph(inc, 1, control_h);
    auto* label = lv_obj_get_child(val, 0);
    const char* unit_text = "px";
    if (option == kAdjustShake) {
        unit_text = "";
    } else if (option == kAdjustAutoTurn) {
        unit_text = "s";
    }
    auto* unit = SheetLabel(val, unit_text, Book_ItemFont());
    lv_obj_set_style_text_color(unit, UiColorForeground(), 0);
    s_numeric_rows.push_back({option, value, value, minimum, maximum, step, label, false, unit, dec, inc, enabled});
    UpdateNumericValue(s_numeric_rows.back());
    for (auto* button : {dec, inc}) {
        lv_obj_remove_event_cb(button, NumericEvent);
        const intptr_t binding = button == dec ? -index - 1 : index + 1;
        lv_obj_add_event_cb(button, NumericEvent, LV_EVENT_ALL, reinterpret_cast<void*>(binding));
    }
    UpdateNumericBounds(s_numeric_rows.back());
}

static void OnMarginSide(lv_event_t* event) {
    lv_event_stop_bubbling(event);
    const auto option = static_cast<BookTextOption>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
    if (option == s_margin_option) {
        return;
    }
    s_margin_option = option;
    RequestSettingsSheetPaint();
}

static void SettingsNavigate(lv_event_t* event) {
    lv_event_stop_bubbling(event);
    auto& st = Book_State();
    st.settings.reader_settings_page = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
    st.tap.tap_zone_pick_cell = -1;
    st.settings.reader_scroll[3] = 0;
    RebuildSettingsSheet();
}

// Monoleaf: one level up inside the settings tab (detail page -> More settings -> quick panel).
// Returns false on the quick panel, where "back" closes the sheet.
bool ReadingSettingsPageBack() {
    auto& st = Book_State();
    if (st.settings.reader_tab != 3 || st.settings.reader_settings_page == kSettingsHome) {
        return false;
    }
    if (st.settings.reader_settings_page == kSettingsTapZones && TapZonePickOpen()) {
        st.tap.tap_zone_pick_cell = -1;
    } else if (st.settings.reader_settings_page == kSettingsFooterCustom) {
        st.settings.reader_settings_page = kSettingsFooter;
    } else if (st.settings.reader_settings_page != kAtelierAdvanced) {
        // Every detail page opens from More settings: go back there, not to the quick panel.
        st.settings.reader_settings_page = kAtelierAdvanced;
        st.tap.tap_zone_pick_cell = -1;
    } else {
        st.settings.reader_settings_page = kSettingsHome;
        st.tap.tap_zone_pick_cell = -1;
    }
    st.settings.reader_scroll[3] = 0;
    RebuildSettingsSheet();
    return true;
}

static void SettingsBack(lv_event_t* event) {
    lv_event_stop_bubbling(event);
    if (!ReadingSettingsPageBack()) {
        SheetClose(event);
    }
}

static void SettingsReset(lv_event_t* event) {
    lv_event_stop_bubbling(event);
    if (Book_State().settings.reader_tab == 1) {
        if (PrepareBookFont(kBookReaderDefaultFontFile, 0)) {
            HoldLayoutPicture();
            ScheduleLayoutApply(true, kLayoutNowMs);
        }
        return;  // the sheet follows once the font is in use
    } else {
        SetReaderAutoTurnEnabled(false);
        BookTapZonesResetDefaults();
        BookReaderPrefsResetReading();
        EpdSetReaderEffect(EpdEffect::None);
        SyncReaderAutoOrient();
        if (DisplayUiGetOrient() != kBookReaderOrientPortrait) {
            ApplyReaderOrient(kBookReaderOrientPortrait);
        } else {
            ScheduleLayoutApply(false);
        }
        SyncFooterClockTimer();
    }
    RequestSettingsSheetPaint();
}

static void TextChoice(lv_event_t* event) {
    lv_event_stop_bubbling(event);
    BookReaderPrefsSetTextValue(BookTextOption::Indent,
                                static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event))));
    RequestSettingsSheetPaint();
    ScheduleLayoutApply(false);
}

static void SheetShakeTurnToggle(lv_event_t* e) {
    lv_event_stop_bubbling(e);
    BookReaderPrefsSetShakeTurn(!BookReaderPrefsShakeTurn());
    SyncReaderAutoOrient();
    RequestSettingsSheetPaint();
}

static void SheetAutoTurnToggle(lv_event_t* e) {
    lv_event_stop_bubbling(e);
    SetReaderAutoTurnEnabled(!ReaderAutoTurnEnabled());
    RequestSettingsSheetPaint();
}

static void SheetTextAlign(lv_event_t* e) {
    lv_event_stop_bubbling(e);
    const int align = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if (align == BookReaderPrefsTextAlign()) {
        return;
    }
    BookReaderPrefsSetTextAlign(align);
    RequestSettingsSheetPaint();
    if (DeferComicTextSetting()) {
        return;
    }
    ScheduleLayoutApply(false);
}

static void SheetWritingMode(lv_event_t* e) {
    lv_event_stop_bubbling(e);
    const int mode = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if (mode == BookReaderPrefsWritingMode()) {
        return;
    }
    BookReaderPrefsSetWritingMode(mode);
    RequestSettingsSheetPaint();
    if (DeferComicTextSetting()) {
        return;
    }
    ScheduleLayoutApply(false);
}

static void SheetPageTurn(lv_event_t* e) {
    lv_event_stop_bubbling(e);
    const int mode = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if (mode == BookReaderPrefsPageTurn()) {
        return;
    }
    BookReaderPrefsSetPageTurn(mode);
    EpdSetReaderEffect(mode == kBookReaderPageTurnWipe     ? EpdEffect::Wipe
                       : mode == kBookReaderPageTurnRipple ? EpdEffect::Ripple
                                                           : EpdEffect::None);
    RequestSettingsSheetPaint();
}

static void SheetTextDirection(lv_event_t* e) {
    lv_event_stop_bubbling(e);
    const int direction = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if (direction == BookReaderPrefsTextDirection()) {
        return;
    }
    BookReaderPrefsSetTextDirection(direction);
    RequestSettingsSheetPaint();
    if (DeferComicTextSetting()) {
        return;
    }
    RequestRenderReaderPage();
}

static void SheetBackground(lv_event_t* e) {
    lv_event_stop_bubbling(e);
    const int mode = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if (mode == 3) {
        OpenReadingWallpaper();
        return;
    }
    BookReaderPrefsSetBackground(BookReaderPrefsBackground() == mode ? 0 : mode);
    RequestSettingsSheetPaint();
    if (DeferComicTextSetting()) {
        return;
    }
    CancelReaderPageWork();
    RequestRenderReaderPage();
}

static void SheetInlineImagesToggle(lv_event_t* e) {
    lv_event_stop_bubbling(e);
    BookReaderPrefsSetInlineImages(!BookReaderPrefsInlineImages());
    RequestSettingsSheetPaint();
    const auto& session = Book_State().reader.session;
    if (session && session->Info().format == BookFormat::kTxt) {
        return;
    }
    ScheduleLayoutApply(false);
}

// Monoleaf 1.5.0: hyphenation is Off, the book's own language (EPUB dc:language), or a forced pattern language
// (value = index into BookReaderPrefsHyphenationLanguageCode), for TXT files and books with wrong metadata.
static constexpr int kHyphenationOff = -1;
static int HyphenationChoice() {
    return BookReaderPrefsHyphenation() ? BookReaderPrefsHyphenationLanguage() : kHyphenationOff;
}

static void SheetHyphenation(lv_event_t* e) {
    lv_event_stop_bubbling(e);
    const int choice = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if (choice == HyphenationChoice()) {
        return;
    }
    BookReaderPrefsSetHyphenation(choice != kHyphenationOff);
    if (choice != kHyphenationOff) {
        BookReaderPrefsSetHyphenationLanguage(choice);
    }
    RequestSettingsSheetPaint();
    if (BookReaderPrefsWritingMode() == kBookReaderWritingVertical || DeferComicTextSetting()) {
        return;
    }
    ScheduleLayoutApply(false);
}

// First page of the reading settings: on or off; the language chosen in Text layout stays.
static void SheetHyphenationSwitch(lv_event_t* e) {
    lv_event_stop_bubbling(e);
    const int on = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if (on == (BookReaderPrefsHyphenation() ? 1 : 0)) {
        return;
    }
    BookReaderPrefsSetHyphenation(on != 0);
    RequestSettingsSheetPaint();
    if (BookReaderPrefsWritingMode() == kBookReaderWritingVertical || DeferComicTextSetting()) {
        return;
    }
    ScheduleLayoutApply(false);
}

struct BookSettingsSheetSwitchRow {
    lv_obj_t* button = nullptr;
    lv_obj_t* knob = nullptr;
    lv_event_cb_t event = nullptr;
    int button_w = 0;
    int displayed = -1;
};

static std::vector<BookSettingsSheetSwitchRow> s_switch_rows;

static void PlaceSwitchCaption(lv_obj_t* caption, int button_w) {
    const int toggle_space = static_cast<int>(UiSx(12)) + static_cast<int>(UiSx(46)) + static_cast<int>(UiSx(8));
    const int text_w = std::max<int>(1, button_w - toggle_space);
    lv_label_set_long_mode(caption, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(caption, text_w);
    lv_obj_set_height(caption, LV_SIZE_CONTENT);
    lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(caption, LV_ALIGN_LEFT_MID, 0, 0);
}

static bool SettingsSwitchOn(lv_event_cb_t event) {
    if (event == SheetInlineImagesToggle) {
        return BookReaderPrefsInlineImages() != 0;
    }
    if (event == SheetShakeTurnToggle) {
        return BookReaderPrefsShakeTurn() != 0;
    }
    return ReaderAutoTurnEnabled();
}

static void RefreshSwitchRows() {
    for (auto& row : s_switch_rows) {
        const bool on = SettingsSwitchOn(row.event);
        auto* caption = lv_obj_get_child(row.button, 0);
        const char* text = on ? LangString_COMMON_ON : LangString_COMMON_OFF;
        if (row.displayed == static_cast<int>(on)) {
            continue;
        }
        row.displayed = on;
        lv_label_set_text(caption, text);
        PlaceSwitchCaption(caption, row.button_w);
        lv_obj_set_style_bg_color(row.button, UiColorBackground(), 0);
        lv_obj_set_style_text_color(caption, UiColorForeground(), 0);
        auto* track = lv_obj_get_parent(row.knob);
        lv_obj_set_style_bg_color(track, on ? UiColorForeground() : UiColorBackground(), 0);
        lv_obj_set_style_bg_color(row.knob, on ? UiColorBackground() : UiColorForeground(), 0);
        lv_obj_set_style_border_color(track, UiColorForeground(), 0);
        lv_obj_align(row.knob, on ? LV_ALIGN_RIGHT_MID : LV_ALIGN_LEFT_MID, on ? -2 : 2, 0);
        lv_obj_move_foreground(track);
        if (on) {
            EpdRequestBlackEqualization();
        }
    }
}

static void AddSwitchRow(lv_obj_t* body, const char* title, lv_event_cb_t event, int column = 0) {
    // Caption on the left, a large On/Off switch on the right.
    (void)column;
    lv_obj_update_layout(body);
    const int button_height = std::max<int>(UiSy(60), ScreenTextHeight(Book_ItemFont()) + UiSy(24));
    const int width = lv_obj_get_content_width(body), height = button_height + UiSy(8);
    const int button_w = std::min<int>(UiSx(190), width / 2);
    const bool on = SettingsSwitchOn(event);
    auto* row = SheetBox(body, width, height);
    auto* label = SheetLabel(row, title, UiFont(UiFontRole::Emphasis));
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_width(label, width - button_w - UiSx(12));
    lv_obj_align(label, LV_ALIGN_LEFT_MID, 0, 0);
    auto* button = SheetButton(row, on ? LangString_COMMON_ON : LangString_COMMON_OFF, button_w, button_height, event,
                               0, false, UiSx(14));
    lv_obj_align(button, LV_ALIGN_RIGHT_MID, 0, 0);
    PlaceSwitchCaption(lv_obj_get_child(button, 0), button_w);
    auto* track = SheetBox(button, UiSx(46), UiSx(26));
    lv_obj_set_style_radius(track, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(track, 2, 0);
    lv_obj_set_style_border_color(track, UiColorForeground(), 0);
    lv_obj_set_style_bg_color(track, UiColorForeground(), 0);
    lv_obj_set_style_bg_opa(track, LV_OPA_COVER, 0);
    lv_obj_align(track, LV_ALIGN_RIGHT_MID, -UiSx(12), 0);
    auto* knob = SheetBox(track, UiSx(18), UiSx(18));
    lv_obj_set_style_radius(knob, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(knob, UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(knob, LV_OPA_COVER, 0);
    lv_obj_set_y(knob, UiSx(2));
    s_switch_rows.push_back({button, knob, event, button_w});
    RefreshSwitchRows();
}

static const char* SheetTurnSummary() {
    if (ReaderAutoTurnEnabled()) {
        return LangString_BOOK_AUTO_TURN;
    }
    if (BookReaderPrefsShakeTurn()) {
        return LangString_BOOK_SHAKE_TURN;
    }
    if (BookReaderPrefsPageTurn() == kBookReaderPageTurnWipe) {
        return LangString_BOOK_TURN_PUSH;
    }
    return LangString_SETTINGS_SCREEN_PAGE_DIRECT;
}

static void DrawFooterConnections(lv_event_t* event) {
    auto& widgets = s_custom_footer_widgets;
    auto* layer = lv_event_get_layer(event);
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = UiColorForeground();
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < kBookInformationCount; ++i) {
            const int position = BookInformationPosition(s_custom_footer_draft, i) - 1;
            const bool active = s_custom_footer_selected == i;
            if (position < 0 || position >= 6 || active != (pass == 1)) {
                continue;
            }
            lv_area_t from, to;
            lv_obj_get_coords(widgets.items[i], &from);
            lv_obj_get_coords(widgets.positions[position], &to);
            const int x = from.x2 + 1, y = (from.y1 + from.y2) / 2;
            const int dx = to.x1 - x, dy = (to.y1 + to.y2) / 2 - y;
            const int distance = std::max(std::abs(dx), std::abs(dy));
            if (!distance) {
                continue;
            }
            line.width = active ? 3 : 1;
            // 单色面板以稀疏短线表现淡连接，斜线不依赖仅支持横纵线的虚线样式。
            const int step = active ? distance : UiSx(8);
            const int length = active ? distance : UiSx(3);
            for (int offset = 0; offset < distance; offset += step) {
                const int end = std::min(offset + length, distance);
                line.p1 = {x + dx * offset / distance, y + dy * offset / distance};
                line.p2 = {x + dx * end / distance, y + dy * end / distance};
                lv_draw_line(layer, &line);
            }
        }
    }
}

static void RefreshFooterCustom() {
    auto& widgets = s_custom_footer_widgets;
    if (!widgets.owner) {
        return;
    }
    for (int i = 0; i < kBookInformationCount; ++i) {
        const bool active = s_custom_footer_selected == i;
        SetLiveSheetButton(widgets.items[i], active);
    }
    for (int position = 0; position < 6; ++position) {
        const bool active = s_custom_footer_selected >= 0 &&
            BookInformationPosition(s_custom_footer_draft, s_custom_footer_selected) == position + 1;
        SetLiveSheetButton(widgets.positions[position], active);
    }
    lv_obj_invalidate(widgets.board);
    const char* sample[] = {LangString_BOOK_FOOTER_TITLE, "36.5%", "128 / 350", "12:30", "82%"};
    const auto* font = Book_ListFont();
    UpdateBookInformationView(widgets.preview, s_custom_footer_draft, sample, font,
                              UiSx(8), UiSx(8));
}

static void FooterCustomSelect(lv_event_t* event) {
    lv_event_stop_bubbling(event);
    const int item = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
    s_custom_footer_selected = s_custom_footer_selected == item ? -1 : item;
    RefreshFooterCustom();
    EpdRequestBlackEqualization();
}

static void FooterCustomPlace(lv_event_t* event) {
    lv_event_stop_bubbling(event);
    if (s_custom_footer_selected < 0) {
        return;
    }
    const int position = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
    const int next = BookInformationPosition(s_custom_footer_draft, s_custom_footer_selected) == position ? 0 : position;
    s_custom_footer_draft = BookInformationPlace(s_custom_footer_draft, s_custom_footer_selected, next);
    RefreshFooterCustom();
    EpdRequestBlackEqualization();
}

static void FooterCustomApply(lv_event_t* event) {
    lv_event_stop_bubbling(event);
    const auto area = ReadContentArea();
    const bool applied = BookReaderPrefsSetFooterPositions(s_custom_footer_draft);
    if (applied) {
        ApplyInformationGeometry(area);
    }
    ScreenShowToast(applied ? LangString_BOOK_APPLY_SUCCEEDED : LangString_BOOK_APPLY_FAILED);
}

static void BuildFooterCustom(lv_obj_t* body, int width) {
    s_custom_footer_widgets = {};
    auto& widgets = s_custom_footer_widgets;
    widgets.owner = body;
    lv_obj_add_event_cb(body, [](lv_event_t* event) {
        if (s_custom_footer_widgets.owner == lv_event_get_target_obj(event)) {
            s_custom_footer_widgets = {};
        }
    }, LV_EVENT_DELETE, nullptr);
    const auto* preview_font = Book_ListFont();
    const int row_height = std::max<int>(UiSy(42), ScreenTextHeight(Book_ItemFont()) + UiSy(16));
    const int row_gap = UiSy(10), button_width = width * 36 / 100;
    const int section_gap = UiSy(16);
    const int preview_height = preview_font->line_height * 4 + UiSy(32);
    auto* preview = SheetBox(body, width, preview_height);
    lv_obj_set_style_border_width(preview, 1, 0);
    lv_obj_set_style_border_color(preview, UiColorForeground(), 0);
    lv_obj_set_style_radius(preview, UiSx(7), 0);
    for (int row = 0; row < 2; ++row) {
        widgets.preview.rows[row] = SheetBox(preview, width - 2, preview_font->line_height);
        lv_obj_set_pos(widgets.preview.rows[row], 1, row == 0 ? UiSy(8) : preview_height - preview_font->line_height - UiSy(8));
    }
    CreateBookInformationLabels(widgets.preview);
    for (int i = 0; i < kBookInformationCount; ++i) {
        auto* label = widgets.preview.labels[i];
        lv_obj_add_flag(label, LV_OBJ_FLAG_CLICKABLE);
        HapticAttachClick(label);
        lv_obj_add_event_cb(label, FooterCustomSelect, LV_EVENT_CLICKED, reinterpret_cast<void*>(i));
    }
    auto* sample_body = SheetLabel(preview, LangString_BOOK_PREVIEW_BODY, preview_font);
    lv_obj_set_size(sample_body, width - UiSx(32), preview_font->line_height * 2);
    lv_label_set_long_mode(sample_body, LV_LABEL_LONG_WRAP);
    lv_obj_set_pos(sample_body, UiSx(16), preview_font->line_height + UiSy(16));
    const int heading_height = ScreenTextHeight(Book_ItemFont());
    auto* headings = SheetBox(body, width, section_gap + heading_height + UiSy(8));
    auto* info_title = SheetLabel(headings, LangString_BOOK_INFO_SELECT, UiFont(UiFontRole::Emphasis));
    auto* position_title = SheetLabel(headings, LangString_BOOK_POSITION_SELECT, UiFont(UiFontRole::Emphasis));
    lv_obj_set_width(info_title, button_width);
    lv_obj_set_width(position_title, button_width);
    lv_obj_set_style_text_align(info_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_align(position_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(info_title, 0, section_gap);
    lv_obj_set_pos(position_title, width - button_width, section_gap);
    const int board_height = 6 * row_height + 5 * row_gap;
    auto* board = SheetBox(body, width, board_height);
    widgets.board = board;
    lv_obj_add_event_cb(board, DrawFooterConnections, LV_EVENT_DRAW_MAIN, nullptr);
    const char* items[] = {LangString_BOOK_FOOTER_TITLE, LangString_BOOK_INFO_PERCENT, LangString_BOOK_INFO_PAGES,
                           LangString_COMMON_TIME, LangString_BOOK_FOOTER_BATTERY};
    const char* positions[] = {LangString_BOOK_POSITION_TOP_LEFT, LangString_BOOK_POSITION_TOP_CENTER,
                               LangString_BOOK_POSITION_TOP_RIGHT, LangString_BOOK_POSITION_BOTTOM_LEFT,
                               LangString_BOOK_POSITION_BOTTOM_CENTER, LangString_BOOK_POSITION_BOTTOM_RIGHT};
    for (int i = 0; i < kBookInformationCount; ++i) {
        const int y = i * (board_height - row_height) / (kBookInformationCount - 1);
        widgets.items[i] = SheetButton(board, items[i], button_width, row_height, FooterCustomSelect, i, false, UiSx(7));
        lv_obj_set_pos(widgets.items[i], 0, y);
    }
    for (int i = 0; i < 6; ++i) {
        widgets.positions[i] = SheetButton(board, positions[i], button_width, row_height, FooterCustomPlace, i + 1,
                                           false, UiSx(7));
        lv_obj_set_pos(widgets.positions[i], width - button_width, i * (row_height + row_gap));
    }
    auto* actions = SheetBox(body, width, row_height + section_gap);
    auto* apply = SheetButton(actions, LangString_BOOK_APPLY_SETTINGS, button_width, row_height, FooterCustomApply, 0,
                              true, UiSx(7));
    lv_obj_set_pos(apply, width - button_width, section_gap);
    RefreshFooterCustom();
}

// Atelier quick controls: preview slider values during drag, commit only on release.
// Do not repaginate or reload a font continuously as the user's finger moves.
static void AtelierFormatValue(char* buf,size_t len,int option,int value){
    if(option==kAtelierMarginSlider){int left=0;BookReaderPrefsMarginBox(value,&left,nullptr,nullptr,nullptr);std::snprintf(buf,len,"%d",left);}
    else std::snprintf(buf,len,"%d",value);
}
// The lines stay where they are: only the page is drawn again, and of it only what is above the sheet for now.
static void DrawTextAgain(){
    if(DeferComicTextSetting())return;
    auto& reader=Book_State().reader;
    CancelReaderPageWork();
    if(reader.layout_again||reader.layout_debounce_timer||BookFontReloadBusy()){
        reader.text_outdated=true;  // the font or size that is on its way draws the page with this weight
        return;
    }
    HoldLayoutPicture();  // the number and the text come in one picture
    reader.text_outdated=false;
    RequestRenderReaderPage();
}
static void ApplyTextWeight(int value){
    if(value==TextValue(BookTextOption::Weight))return;
    BookReaderPrefsSetTextValue(BookTextOption::Weight,value);
    DrawTextAgain();
}
// Monoleaf: one commit path for the slider and its - / + buttons.
static void AtelierApply(int option,int value){
    if(option==kAdjustFont) {
        if(BookReaderPrefsFontSize()>0&&value!=BookReaderPrefsFontSize()&&PrepareBookFont(BookReaderPrefsFontFile(),value)){
            HoldLayoutPicture();
            ScheduleLayoutApply(true,kLayoutNowMs);
        }
    }else if(option==kAtelierMarginSlider){
        if(value!=BookReaderPrefsMarginPreset()){BookReaderPrefsSetMarginPreset(value);ScheduleLayoutApply(false);}
    }else if(option==static_cast<int>(BookTextOption::Weight)){
        ApplyTextWeight(value);
    }else if(value!=TextValue(static_cast<BookTextOption>(option))){
        BookReaderPrefsSetTextValue(static_cast<BookTextOption>(option),value);
        ScheduleLayoutApply(false);
    }
}
// Monoleaf: short meanings above rare words. Turning them on or off gives each line another height; how many there are and
// their language change only what is drawn.
static const char* const* HintAmounts(){
    static const char* names[]={nullptr,nullptr,nullptr,nullptr};
    static_assert(sizeof(names)/sizeof(names[0])==ml_hints::kMostHints+1);
    names[0]=LangString_COMMON_OFF;
    names[1]=LangString_BOOK_HINT_FEW;
    names[2]=LangString_BOOK_HINT_MEDIUM;
    names[3]=LangString_BOOK_HINT_MOST;
    return names;
}
static void SheetHintAmount(lv_event_t* event){
    lv_event_stop_bubbling(event);
    const int amount=static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
    const int before=TextValue(BookTextOption::Hints);
    if(amount==before)return;
    if(amount>0&&ml_hints::ListsOnCard()==0){
        ScreenShowToast(LangString_BOOK_HINTS_GET_LIST);
        return;
    }
    BookReaderPrefsSetTextValue(BookTextOption::Hints,amount);
    RequestSettingsSheetPaint();
    const auto& session=Book_State().reader.session;
    if(!session||!session->IsOpen())return;
    if((amount==0)==(before==0)){
        if(session->HintRoom()>0)DrawTextAgain();
        return;
    }
    ScheduleLayoutApply(false);
}
static void SheetHintLanguage(lv_event_t* event){
    lv_event_stop_bubbling(event);
    const int language=static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
    if(language==HintLanguage())return;
    if((ml_hints::ListsOnCard()>>language&1)==0){
        ScreenShowToast(LangString_BOOK_HINTS_NOT_ON_CARD);
        return;
    }
    BookReaderPrefsSetTextValue(BookTextOption::HintLanguage,language);
    RequestSettingsSheetPaint();
    const auto& session=Book_State().reader.session;
    if(session&&session->IsOpen()&&session->HintRoom()>0)DrawTextAgain();
}
static int AtelierValue(int option){
    return option==kAdjustFont?BookReaderPrefsFontSize():option==kAtelierMarginSlider?BookReaderPrefsMarginPreset()
                                                        :TextValue(static_cast<BookTextOption>(option));
}
static void AtelierSyncRow(lv_obj_t* row,int option,int value);
static void AtelierSliderEvent(lv_event_t* event) {
    auto* slider=lv_event_get_current_target_obj(event);
    auto* label=lv_obj_get_child(lv_obj_get_parent(slider),1);
    const int option=static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
    const int value=lv_slider_get_value(slider);
    if(lv_event_get_code(event)==LV_EVENT_VALUE_CHANGED) {
        char buf[20];AtelierFormatValue(buf,sizeof(buf),option,value);lv_label_set_text(label,buf);
        return;
    }
    if(lv_event_get_code(event)!=LV_EVENT_RELEASED&&lv_event_get_code(event)!=LV_EVENT_PRESS_LOST)return;
    AtelierApply(option,value);
    AtelierSyncRow(lv_obj_get_parent(slider),option,value);
}
static int AtelierSliderHeight(){
    // Font tab: one line [-] track [+] value, sized for a fingertip.
    return std::max<int>(UiSy(56),UiFont(UiFontRole::Emphasis)->line_height+UiSy(20));
}
static int AtelierStackCaptionHeight(){
    return UiFont(UiFontRole::Emphasis)->line_height+UiSy(8);
}
static int AtelierStackControlHeight(){
    return std::max<int>(UiSy(60),UiFont(UiFontRole::Emphasis)->line_height+UiSy(24));
}
// Minus / plus drawn from solid bars (no font glyph, no lv_line): crisp and centred on E-Ink.
static constexpr intptr_t kStepBarTag=0x53544550;  // "STEP"
static void StepGlyphColor(lv_obj_t* button,lv_color_t color){
    for(uint32_t i=0;i<lv_obj_get_child_count(button);++i){
        auto* child=lv_obj_get_child(button,i);
        if(reinterpret_cast<intptr_t>(lv_obj_get_user_data(child))==kStepBarTag)lv_obj_set_style_bg_color(child,color,0);
    }
}
static void AddStepGlyph(lv_obj_t* button,int delta,int box_h){
    const int len=std::clamp<int>(box_h*2/5,14,30),thick=std::max<int>(3,len/7);
    for(int k=0;k<(delta>0?2:1);++k){
        auto* bar=SheetBox(button,k?thick:len,k?len:thick);
        lv_obj_set_style_bg_color(bar,UiColorForeground(),0);
        lv_obj_set_style_bg_opa(bar,LV_OPA_COVER,0);
        lv_obj_set_style_radius(bar,thick/2,0);
        lv_obj_set_user_data(bar,reinterpret_cast<void*>(kStepBarTag));
        lv_obj_center(bar);
    }
}
static void StepButtonEnable(lv_obj_t* button,bool enabled){
    SetSheetBtnEnabled(button,enabled);
    lv_obj_set_style_border_color(button,UiColorForeground(),0);
    lv_obj_set_style_border_width(button,enabled?2:1,0);  // at the end of the range: a thin frame, the sign stays
    StepGlyphColor(button,UiColorForeground());
}
// The row shows `value`: slider, number and which of its two buttons can still be used.
static void AtelierSyncRow(lv_obj_t* row,int option,int value){
    auto* slider=lv_obj_get_child(row,2);
    if(lv_slider_get_value(slider)!=value)lv_slider_set_value(slider,value,LV_ANIM_OFF);
    char buf[20];AtelierFormatValue(buf,sizeof(buf),option,value);
    auto* label=lv_obj_get_child(row,1);
    if(std::strcmp(lv_label_get_text(label),buf)!=0)lv_label_set_text(label,buf);
    const int minimum=lv_slider_get_min_value(slider),maximum=lv_slider_get_max_value(slider);
    for(uint32_t i=3;i<lv_obj_get_child_count(row);++i){
        auto* btn=lv_obj_get_child(row,i);
        const int d=static_cast<int>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(btn)));
        const bool enabled=d<0?value>minimum:value<maximum;
        // Setting its styles draws it again, also when they are what they were.
        if(d&&lv_obj_has_flag(btn,LV_OBJ_FLAG_CLICKABLE)!=enabled)StepButtonEnable(btn,enabled);
    }
}
// The slider row of `option` on the open sheet, or null. In landscape two of them share one row of the sheet.
static lv_obj_t* AtelierFindRow(lv_obj_t* parent,int option,int depth){
    for(uint32_t i=0;i<lv_obj_get_child_count(parent);++i){
        auto* row=lv_obj_get_child(parent,i);
        auto* slider=lv_obj_get_child_count(row)>2?lv_obj_get_child(row,2):nullptr;
        if(slider&&lv_obj_check_type(slider,&lv_slider_class)){
            if(static_cast<int>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(row)))==option)return row;
        }else if(depth>0){
            if(auto* found=AtelierFindRow(row,option,depth-1))return found;
        }
    }
    return nullptr;
}
static lv_obj_t* AtelierLiveRow(int option){
    return AtelierFindRow(s_live_body,option,1);
}
static void AtelierStep(lv_event_t* event){
    lv_event_stop_bubbling(event);
    auto* row=lv_obj_get_parent(lv_event_get_current_target_obj(event));
    auto* slider=lv_obj_get_child(row,2);
    if(!slider||!lv_obj_check_type(slider,&lv_slider_class))return;
    const int option=static_cast<int>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(row)));
    const int delta=static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
    const int minimum=lv_slider_get_min_value(slider),maximum=lv_slider_get_max_value(slider);
    const int value=std::clamp<int>(lv_slider_get_value(slider)+delta,minimum,maximum);
    if(value==lv_slider_get_value(slider))return;
    if(option==kAdjustFont&&(BookReaderPrefsFontSize()<=0||!PrepareBookFont(BookReaderPrefsFontFile(),value)))return;
    // Same preference/layout path as the slider, without synthetic input events.
    AtelierSyncRow(row,option,value);
    if(option==kAdjustFont){
        const uint32_t delay=LayoutStepDelay();  // before the picture of this step is waited for
        // The number, the button and the text in the new size come in one picture.
        HoldLayoutPicture();
        ScheduleLayoutApply(true,delay);
    }else AtelierApply(option,value);
}
static lv_obj_t* AtelierStepButton(lv_obj_t* row,int w,int h,int delta,bool enabled){
    auto* btn=SheetButton(row,"",w,h,AtelierStep,delta,false,UiSx(14));
    lv_obj_set_style_border_width(btn,2,0);
    lv_obj_set_user_data(btn,reinterpret_cast<void*>(static_cast<intptr_t>(delta)));
    AddStepGlyph(btn,delta,h);
    StepButtonEnable(btn,enabled);
    return btn;
}
static void StyleAtelierSlider(lv_obj_t* slider,int knob_pad){
    lv_obj_clear_flag(slider,LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_flag(slider,LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    lv_obj_set_style_bg_color(slider,AtelierTrack(),LV_PART_MAIN);
    lv_obj_set_style_bg_opa(slider,LV_OPA_COVER,LV_PART_MAIN);
    lv_obj_set_style_border_width(slider,1,LV_PART_MAIN);
    lv_obj_set_style_border_color(slider,AtelierEdge(),LV_PART_MAIN);
    lv_obj_set_style_radius(slider,LV_RADIUS_CIRCLE,LV_PART_MAIN);
    lv_obj_set_style_bg_color(slider,UiColorForeground(),LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(slider,LV_OPA_COVER,LV_PART_INDICATOR);
    lv_obj_set_style_radius(slider,LV_RADIUS_CIRCLE,LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(slider,UiColorBackground(),LV_PART_KNOB);
    lv_obj_set_style_bg_opa(slider,LV_OPA_COVER,LV_PART_KNOB);
    lv_obj_set_style_border_color(slider,UiColorForeground(),LV_PART_KNOB);
    lv_obj_set_style_border_width(slider,3,LV_PART_KNOB);
    lv_obj_set_style_radius(slider,LV_RADIUS_CIRCLE,LV_PART_KNOB);
    lv_obj_set_style_pad_all(slider,knob_pad,LV_PART_KNOB);
    lv_obj_set_style_shadow_width(slider,0,LV_PART_KNOB);
}
// stacked=true (settings tab): caption and value on top, then [ - ] track [ + ] full width.
// stacked=false (font tab):    caption value [ - ] track [ + ] on one line.
// Child order is part of the event contract: 0 caption, 1 value, 2 slider, then the buttons.
static void AtelierSlider(lv_obj_t* body,const char* title,int option,int value,int minimum,int maximum,bool enabled=true,
                          bool stacked=false){
    const int width=lv_obj_get_content_width(body);
    const int caption_h=stacked?AtelierStackCaptionHeight():0;
    const int control_h=stacked?AtelierStackControlHeight():AtelierSliderHeight();
    auto* row=SheetBox(body,width,caption_h+control_h);
    lv_obj_set_user_data(row,reinterpret_cast<void*>(static_cast<intptr_t>(option)));
    const auto* font=UiFont(UiFontRole::Emphasis);
    const int button_w=stacked?UiSx(72):std::min<int>(UiSx(60),control_h);
    const int button_h=stacked?control_h:control_h-UiSy(6);
    const int gap=UiSx(12);
    // The same for every slider of the tab, so that their tracks are below each other.
    const int caption_w=stacked?0:std::max(ScreenMeasureTextWidth(font,LangString_BOOK_SIZE),
                                          ScreenMeasureTextWidth(font,LangString_BOOK_WEIGHT))+UiSx(8);
    const int value_w=stacked?UiSx(60):ScreenMeasureTextWidth(font,"88")+2;
    const int left=stacked?0:caption_w+value_w+gap;
    auto* caption=SheetLabel(row,title,font);
    auto* label=SheetLabel(row,"",font);
    char buf[20];AtelierFormatValue(buf,sizeof(buf),option,value);
    lv_label_set_text(label,buf);
    lv_obj_set_width(label,value_w);
    lv_obj_set_style_text_align(label,LV_TEXT_ALIGN_RIGHT,0);
    if(stacked){
        lv_obj_align(caption,LV_ALIGN_TOP_LEFT,0,0);
        lv_obj_align(label,LV_ALIGN_TOP_RIGHT,0,0);
    }else{
        lv_obj_align(caption,LV_ALIGN_LEFT_MID,0,0);
        lv_obj_align(label,LV_ALIGN_LEFT_MID,caption_w,0);
    }
    auto* slider=lv_slider_create(row);
    const int track_h=std::max<int>(10,UiSy(9)),knob_pad=std::max(7,track_h*3/4);
    // The knob is wider than the track: at either end it still keeps its distance from the buttons.
    const int inset=button_w+gap+track_h/2+knob_pad;
    const int track_x=left+inset;
    const int track_w=std::max(1,width-left-2*inset);
    lv_obj_set_size(slider,track_w,track_h);
    lv_obj_set_pos(slider,track_x,caption_h+(control_h-track_h)/2);
    lv_obj_set_ext_click_area(slider,std::max<int>(12,(control_h-track_h)/2));
    StyleAtelierSlider(slider,knob_pad);
    lv_slider_set_range(slider,minimum,maximum);
    const int clamped=std::clamp(value,minimum,maximum);
    lv_slider_set_value(slider,clamped,LV_ANIM_OFF);
    if(!enabled)lv_obj_add_state(slider,LV_STATE_DISABLED);
    for(auto code:{LV_EVENT_VALUE_CHANGED,LV_EVENT_RELEASED,LV_EVENT_PRESS_LOST})
        lv_obj_add_event_cb(slider,AtelierSliderEvent,code,reinterpret_cast<void*>(static_cast<intptr_t>(option)));
    auto* minus=AtelierStepButton(row,button_w,button_h,-1,enabled&&clamped>minimum);
    auto* plus=AtelierStepButton(row,button_w,button_h,1,enabled&&clamped<maximum);
    lv_obj_set_pos(minus,left,caption_h+(control_h-button_h)/2);
    lv_obj_set_pos(plus,width-button_w,caption_h+(control_h-button_h)/2);
    if(!enabled)lv_obj_set_style_text_color(caption,AtelierEdge(),0);
}
static int TextLook(){
    return BookReaderPrefsAntialias()?std::clamp(TextValue(BookTextOption::AaStrength),0,2):-1;
}
static void SheetTextLook(lv_event_t* event){
    lv_event_stop_bubbling(event);
    const int look=static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
    if(look==TextLook())return;
    BookReaderPrefsSetAntialias(look>=0);
    if(look>=0)BookReaderPrefsSetTextValue(BookTextOption::AaStrength,look);
    RequestSettingsSheetPaint();
    RedrawReadingText();
}
static void AtelierQuickSettings(lv_obj_t* body){
    const int width=lv_obj_get_content_width(body);
    lv_obj_set_style_pad_row(body,UiSy(18),0);
    AtelierSlider(body,LangString_BOOK_LINE_GAP,static_cast<int>(BookTextOption::LineGap),TextValue(BookTextOption::LineGap),
                  BOARD_READER_LINE_GAP_MIN,BOARD_READER_LINE_GAP_MAX,true,true);
    AtelierSlider(body,LangString_BOOK_MARGIN,kAtelierMarginSlider,BookReaderPrefsMarginPreset(),0,
                  kBookReaderMarginPresetCount-1,true,true);
    const int row_h=AtelierStackControlHeight(),caption_h=AtelierStackCaptionHeight();
    {
        // Two short choices share a row: Alignment | Hyphenation.
        auto* pair=SheetBox(body,width,caption_h+row_h);
        const int gap=UiSx(8),middle=UiSx(24),chip_w=std::max<int>(1,(width-middle-2*gap)/4);
        const auto choice=[&](int x,const char* title,const char* const (&names)[2],const int (&values)[2],
                              lv_event_cb_t event,int current){
            auto* caption=SheetLabel(pair,title,UiFont(UiFontRole::Emphasis));
            lv_label_set_long_mode(caption,LV_LABEL_LONG_DOT);
            lv_obj_set_size(caption,2*chip_w+gap,UiFont(UiFontRole::Emphasis)->line_height);
            lv_obj_set_pos(caption,x,0);
            for(int i=0;i<2;++i){
                auto* chip=SheetButton(pair,names[i],chip_w,row_h,event,values[i],current==values[i],UiSx(14));
                lv_obj_set_pos(chip,x+i*(chip_w+gap),caption_h);
                s_sheet_bindings.push_back({chip,event,values[i],false});
            }
        };
        const char* aligns[]={LangString_BOOK_TEXT_ALIGN_LEFT,LangString_BOOK_TEXT_ALIGN_JUSTIFY};
        const int align_values[]={kBookReaderTextAlignLeft,kBookReaderTextAlignJustify};
        choice(0,LangString_BOOK_TEXT_ALIGN,aligns,align_values,SheetTextAlign,BookReaderPrefsTextAlign());
        const char* switches[]={LangString_COMMON_OFF,LangString_COMMON_ON};
        const int switch_values[]={0,1};
        choice(2*chip_w+gap+middle,LangString_BOOK_HYPHENATION,switches,switch_values,SheetHyphenationSwitch,
               BookReaderPrefsHyphenation()?1:0);
    }
    // "Info bar": one-tap reading information without opening More settings.
    // Off = nothing, Minimal = pages + %, Full = chapter title + page in chapter + overall %, Classic = all, two sides.
    {
        // Crisp = black/white text and the short waveform; the other three keep grey edges and the long one.
        auto* look=SheetBox(body,width,caption_h+row_h);
        lv_obj_align(SheetLabel(look,LangString_BOOK_TEXT_EDGES_FAST,UiFont(UiFontRole::Emphasis)),LV_ALIGN_TOP_LEFT,0,0);
        const char* looks[]={LangString_SETTINGS_TEXT_CRISP,LangString_SETTINGS_TEXT_STRONG,LangString_SETTINGS_TEXT_MEDIUM,LangString_SETTINGS_TEXT_LIGHT};
        const int look_gap=UiSx(8),look_w=std::max<int>(1,(width-3*look_gap)/4);
        for(int i=0;i<4;++i){
            auto* chip=SheetButton(look,looks[i],look_w,row_h,SheetTextLook,i-1,TextLook()==i-1,UiSx(14));
            lv_obj_set_pos(chip,i*(look_w+look_gap),caption_h);
            s_sheet_bindings.push_back({chip,SheetTextLook,i-1,false});
        }
    }
    {
        auto* info=SheetBox(body,width,caption_h+row_h);
        auto* title=SheetLabel(info,LangString_BOOK_INFO_BAR,UiFont(UiFontRole::Emphasis));
        lv_obj_align(title,LV_ALIGN_TOP_LEFT,0,0);
        const int gap=UiSx(8);
        const int chip_w=std::max<int>(1,(width-3*gap)/4);
        const char* names[]={LangString_BOOK_INFO_OFF,LangString_BOOK_INFO_MINIMAL,LangString_BOOK_INFO_FULL,LangString_BOOK_INFO_CLASSIC};
        const int values[]={1,0,3,2};
        const int current=ReadingPreset();
        for(int i=0;i<4;++i){
            auto* chip=SheetButton(info,names[i],chip_w,row_h,OnReadingPreset,values[i],current==values[i],UiSx(14));
            lv_obj_set_pos(chip,i*(chip_w+gap),caption_h);
            s_sheet_bindings.push_back({chip,OnReadingPreset,values[i],false});
        }
    }
    // "More settings": one big row with a chevron.
    auto* more=SheetButton(body,LangString_BOOK_MORE_SETTINGS,width,row_h,SettingsNavigate,kAtelierAdvanced,false,UiSx(14),true);
    lv_obj_set_style_text_font(lv_obj_get_child(more,0),UiFont(UiFontRole::Emphasis),0);
    lv_obj_align(lv_obj_get_child(more,0),LV_ALIGN_LEFT_MID,UiSx(16),0);
    auto* go=SheetLabel(more,">",UiFont(UiFontRole::LargeEmphasis));
    lv_obj_align(go,LV_ALIGN_RIGHT_MID,-UiSx(16),0);
}
static void BuildSheetSettings(lv_obj_t* body) {
    auto& settings = Book_State().settings;
    const int page = settings.reader_settings_page;
    lv_obj_update_layout(body);
    const int width = lv_obj_get_content_width(body);
    if (page == kSettingsFooterCustom) {
        ConfigureSheetScroll(body);
        BuildFooterCustom(body, width);
        return;
    }
    if (page == kSettingsTapZones) {
        BuildTapZoneSettings(body, SettingsGridContentHeight());
        return;
    }
    lv_obj_set_style_pad_row(body, page == kSettingsHome ? 0 : UiSy(16), 0);
    if(page==kSettingsHome){
        ConfigureSheetScroll(body);
        AtelierQuickSettings(body);
        return;
    }
    if (page == kSettingsHome || page == kAtelierAdvanced) {
        ConfigureSheetScroll(body);  // in landscape the last cards are below the edge
        const int pages[] = {kSettingsRotation, kSettingsFooter,  kSettingsTapZones,  kSettingsBackground,
                             kSettingsWriting,  kSettingsSpacing, kSettingsUnderline, kSettingsTurning,
                             kSettingsHints};
        const char* bars[] = {LangString_BOOK_INFO_MINIMAL, LangString_COMMON_OFF, LangString_BOOK_INFO_CLASSIC, LangString_BOOK_INFO_FULL};
        const int bar = ReadingPreset();
        const char* orientation =
            BookReaderPrefsOrient() == kBookReaderOrientAuto        ? LangString_BOOK_ORIENT_AUTO
            : BookReaderPrefsOrient() == kBookReaderOrientLandLeft  ? LangString_BOOK_ORIENT_LAND_LEFT
            : BookReaderPrefsOrient() == kBookReaderOrientLandRight ? LangString_BOOK_ORIENT_LAND_RIGHT
                                                                    : LangString_BOOK_ORIENT_PORTRAIT;
        const int bg = BookReaderPrefsBackground();
        const char* values[] = {
            orientation,
            bar < 0 ? LangString_BOOK_CUSTOM : bars[bar],
            BookTapZonesIsDefault() ? LangString_BOOK_DEFAULT : LangString_BOOK_CUSTOM,
            bg == 0   ? LangString_COMMON_OFF
            : bg == 1 ? LangString_BOOK_BACKGROUND_GRID
            : bg == 2 ? LangString_BOOK_BACKGROUND_DOTS
                      : LangString_BOOK_CUSTOM,
            BookReaderPrefsWritingMode() ? LangString_BOOK_WRITING_VERTICAL : LangString_BOOK_WRITING_HORIZONTAL,
            LangString_BOOK_PARAGRAPHS_LETTERS,
            BookReaderPrefsUnderlineMode() == 0   ? LangString_BOOK_TAP_ZONE_NONE
            : BookReaderPrefsUnderlineMode() == 1 ? LangString_BOOK_UNDERLINE_SOLID
                                                  : LangString_BOOK_UNDERLINE_DASHED,
            SheetTurnSummary(),
            HintAmounts()[std::clamp(TextValue(BookTextOption::Hints), 0, ml_hints::kMostHints)]};
        // Two wide cards per row: full titles, large type, easy to hit.
        const int gap = UiSx(12), card_w = (width - gap) / 2;
        const int card_h = std::max<int>(UiSy(104), UiFont(UiFontRole::Emphasis)->line_height +
                                                        Book_ItemFont()->line_height + UiSy(36));
        lv_obj_set_layout(body, LV_LAYOUT_NONE);
        for (int i = 0; i < static_cast<int>(sizeof(pages) / sizeof(pages[0])); ++i) {
            auto* card = SheetButton(body, "", card_w, card_h, SettingsNavigate, pages[i], false, UiSx(14));
            lv_obj_set_pos(card, (i % 2) * (card_w + gap), (i / 2) * (card_h + gap));
            auto* title = lv_obj_get_child(card, 0);
            lv_label_set_text(title, SettingsPageTitle(pages[i]));
            lv_obj_set_style_text_font(title, UiFont(UiFontRole::Emphasis), 0);
            lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
            lv_obj_set_size(title, card_w - UiSx(28), UiFont(UiFontRole::Emphasis)->line_height);
            lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_LEFT, 0);
            lv_obj_align(title, LV_ALIGN_TOP_LEFT, UiSx(14), UiSy(14));
            auto* value = SheetLabel(card, values[i], Book_ItemFont());
            lv_label_set_long_mode(value, LV_LABEL_LONG_DOT);
            lv_obj_set_size(value, card_w - UiSx(54), Book_ItemFont()->line_height);
            lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_LEFT, 0);
            lv_obj_align(value, LV_ALIGN_BOTTOM_LEFT, UiSx(14), -UiSy(14));
            auto* arrow = SheetLabel(card, ">", UiFont(UiFontRole::LargeEmphasis));
            lv_obj_align(arrow, LV_ALIGN_BOTTOM_RIGHT, -UiSx(14), -UiSy(10));
        }
        return;
    }
    ConfigureSheetScroll(body);
    if (page == kSettingsRotation || page == kSettingsBackground) {
        const bool background = page == kSettingsBackground;
        const char* orientation_labels[] = {LangString_BOOK_ORIENT_PORTRAIT, LangString_BOOK_ORIENT_LAND_LEFT,
                                            LangString_BOOK_ORIENT_LAND_RIGHT, LangString_BOOK_ORIENT_AUTO};
        const int orientation_values[] = {kBookReaderOrientPortrait, kBookReaderOrientLandLeft,
                                          kBookReaderOrientLandRight, kBookReaderOrientAuto};
        const char* background_labels[] = {LangString_COMMON_OFF, LangString_BOOK_BACKGROUND_GRID,
                                           LangString_BOOK_BACKGROUND_DOTS, LangString_BOOK_CUSTOM};
        const int background_values[] = {0, 1, 2, 3};
        const auto* labels = background ? background_labels : orientation_labels;
        const auto* values = background ? background_values : orientation_values;
        const auto event = background ? SheetBackground : OnSheetOrientMode;
        const int selected = background ? BookReaderPrefsBackground() : BookReaderPrefsOrient();
        const int gap = UiSx(8), w = (width - 3 * gap) / 4;
        auto* row = SheetBox(body, width, SettingsPreviewButtonHeight() + UiSy(20));
        for (int i = 0; i < 4; ++i) {
            auto* button = SheetButton(row, labels[i], w, SettingsPreviewButtonHeight(), event, values[i],
                                       selected == values[i], UiSx(7));
            lv_obj_set_pos(button, i * (w + gap), UiSy(10));
            s_sheet_bindings.push_back({button, event, values[i], false});
        }
    } else if (page == kSettingsFooter) {
        const int column = SettingsColumn(body, {LangString_BOOK_SHOW, LangString_BOOK_FOOTER_LAYOUT});
        const char* fields[] = {LangString_BOOK_FOOTER_TITLE, LangString_BOOK_INFO_PERCENT, LangString_BOOK_INFO_PAGES,
                                LangString_COMMON_TIME, LangString_BOOK_FOOTER_BATTERY};
        const int bits[] = {kBookReaderFooterTitle, kBookReaderFooterPercent, kBookReaderFooterPages,
                            kBookReaderFooterTime, kBookReaderFooterBattery};
        SettingsRow(body, LangString_BOOK_SHOW, 5, fields, OnSheetFooterBitToggle, bits,
                    BookReaderPrefsFooterMask(), true, 2, column, 0, 2);
        const char* layouts[] = {LangString_BOOK_FOOTER_BOTTOM, LangString_BOOK_FOOTER_SPLIT, LangString_BOOK_CUSTOM_LAYOUT};
        const int values[] = {kBookReaderFooterBottom, kBookReaderFooterSplit, kBookReaderFooterCustom};
        SettingsRow(body, LangString_BOOK_FOOTER_LAYOUT, 3, layouts, OnSheetFooterLayout, values,
                    BookReaderPrefsFooterLayout(), false, 2, column, 0, 2);
    } else if (page == kSettingsWriting) {
        const int column = SettingsColumn(body, {LangString_BOOK_WRITING_TITLE, LangString_BOOK_TEXT_DIRECTION,
                                                 LangString_BOOK_INLINE_IMAGES});
        const char* labels[] = {LangString_BOOK_WRITING_HORIZONTAL, LangString_BOOK_WRITING_VERTICAL};
        const int values[] = {0, 1};
        SettingsRow(body, LangString_BOOK_WRITING_TITLE, 2, labels, SheetWritingMode, values,
                    BookReaderPrefsWritingMode(), false, 0, column);
        if (BookReaderPrefsWritingMode()) {
            const char* directions[] = {LangString_BOOK_TEXT_LEFT_TO_RIGHT, LangString_BOOK_TEXT_RIGHT_TO_LEFT};
            SettingsRow(body, LangString_BOOK_TEXT_DIRECTION, 2, directions, SheetTextDirection, values,
                        BookReaderPrefsTextDirection(), false, 0, column);
        }
        if (!BookReaderPrefsWritingMode()) {
            // Choosing a language also turns hyphenation on; the switch is on the first page.
            std::vector<const char*> hyph_labels = {LangString_BOOK_HYPHENATION_BOOK_LANGUAGE, "EN", "IT", "FR", "ES", "PT"};
            std::vector<int> hyph_values = {0, 1, 2, 3, 4, 5};
            // RU, UK and SV use the existing external SD-card loader. Expose a choice only when its trie is usable.
            if (ReaderHyphPatternsFor("ru", "").valid()) {
                hyph_labels.push_back("RU");
                hyph_values.push_back(6);
            }
            if (ReaderHyphPatternsFor("uk", "").valid()) {
                hyph_labels.push_back("UA");
                hyph_values.push_back(7);
            }
            if (ReaderHyphPatternsFor("sv", "").valid()) {
                hyph_labels.push_back("SV");
                hyph_values.push_back(8);
            }
            static_assert(kBookHyphLangCount == 9, "hyphenation values follow kHyphLangCodes");
            const int selected = HyphenationChoice();
            SettingsRow(body, LangString_BOOK_HYPHENATION_LANGUAGE, static_cast<int>(hyph_labels.size()), hyph_labels.data(),
                        SheetHyphenation, hyph_values.data(), selected, false, 5, column, 0, 1);
        }
        AddSwitchRow(body, LangString_BOOK_INLINE_IMAGES, SheetInlineImagesToggle, column);
    } else if (page == kSettingsSpacing) {
        const int row_height = SettingsRowHeight();
        const int column =
            SettingsColumn(body, {LangString_BOOK_PARA_GAP_TITLE, LangString_BOOK_LETTER_GAP, LangString_BOOK_WORD_SPACING,
                                  LangString_BOOK_MARGIN_SIDE, LangString_BOOK_INDENT});
        AddNumericRow(body, LangString_BOOK_PARA_GAP_TITLE, static_cast<int>(BookTextOption::ParaGap),
                      TextValue(BookTextOption::ParaGap), BOARD_READER_PARA_GAP_MIN, BOARD_READER_PARA_GAP_MAX, 2, true,
                      column, row_height);
        AddNumericRow(body, LangString_BOOK_LETTER_GAP, static_cast<int>(BookTextOption::LetterGap),
                      TextValue(BookTextOption::LetterGap), -2, 12, 1, true, column, row_height);
        if (!BookReaderPrefsWritingMode()) {  // a column of vertical text has no word spaces to widen
            AddNumericRow(body, LangString_BOOK_WORD_SPACING, static_cast<int>(BookTextOption::WordGap),
                          TextValue(BookTextOption::WordGap), kReaderWordGapMin, kReaderWordGapMax, 1, true, column,
                          row_height);
        }
        const char* sides[] = {LangString_BOOK_MARGIN_TOP, LangString_BOOK_MARGIN_BOTTOM, LangString_BOOK_MARGIN_LEFT,
                               LangString_BOOK_MARGIN_RIGHT};
        const int options[] = {
            static_cast<int>(BookTextOption::MarginTop), static_cast<int>(BookTextOption::MarginBottom),
            static_cast<int>(BookTextOption::MarginLeft), static_cast<int>(BookTextOption::MarginRight)};
        auto* margin = SheetBox(body, width, row_height * 2);
        lv_obj_set_height(margin, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(margin, LV_FLEX_FLOW_COLUMN);
        SettingsRow(margin, LangString_BOOK_MARGIN_SIDE, 4, sides, OnMarginSide, options, static_cast<int>(s_margin_option),
                    false, 0, column, row_height);
        AddNumericRow(margin, "", static_cast<int>(s_margin_option), TextValue(s_margin_option),
                      BOARD_READER_MARGIN_MIN, BOARD_READER_MARGIN_MAX, 2, true, column, row_height);
        const char* labels[] = {LangString_BOOK_TAP_ZONE_NONE, LangString_BOOK_INDENT_ONE, LangString_BOOK_INDENT_TWO,
                                LangString_BOOK_INDENT_THREE};
        const int values[] = {0, 1, 2, 3};
        SettingsRow(body, LangString_BOOK_INDENT, 4, labels, TextChoice, values, TextValue(BookTextOption::Indent),
                    false, 0, column, row_height);
    } else if (page == kSettingsUnderline) {
        const int column = SettingsColumn(body, {LangString_BOOK_UNDERLINE, LangString_BOOK_UNDERLINE_POSITION});
        const char* labels[] = {LangString_BOOK_TAP_ZONE_NONE, LangString_BOOK_UNDERLINE_SOLID,
                                LangString_BOOK_UNDERLINE_DASHED};
        const int values[] = {0, 1, 2};
        SettingsRow(body, LangString_BOOK_UNDERLINE, 3, labels, OnSheetUnderlineMode, values,
                    BookReaderPrefsUnderlineMode(), false, 0, column);
        AddNumericRow(body, LangString_BOOK_UNDERLINE_POSITION, static_cast<int>(BookTextOption::UnderlineOffset),
                      TextValue(BookTextOption::UnderlineOffset), -12, 12, 2, true, column);
    } else if (page == kSettingsTurning) {
        const int column = SettingsColumn(body, {LangString_BOOK_TURN_TITLE, LangString_BOOK_AUTO_TURN,
                                                 LangString_BOOK_TURN_INTERVAL, LangString_BOOK_SHAKE_TURN,
                                                 LangString_BOOK_SHAKE_LEVEL});
        const char* labels[] = {LangString_SETTINGS_SCREEN_PAGE_DIRECT, LangString_BOOK_TURN_PUSH};
        const int values[] = {kBookReaderPageTurnSlide, kBookReaderPageTurnWipe};
        SettingsRow(body, LangString_BOOK_TURN_TITLE, BOARD_SUPPORTS_PAGE_WIPE ? 2 : 1, labels, SheetPageTurn, values,
                    BookReaderPrefsPageTurn(), false, 0, column);
        AddSwitchRow(body, LangString_BOOK_SHAKE_TURN, SheetShakeTurnToggle, column);
        AddNumericRow(body, LangString_BOOK_SHAKE_LEVEL, kAdjustShake, BookReaderPrefsShakeLevel(), 1, 5, 1, true,
                      column);
        AddSwitchRow(body, LangString_BOOK_AUTO_TURN, SheetAutoTurnToggle, column);
        AddNumericRow(body, LangString_BOOK_TURN_INTERVAL, kAdjustAutoTurn, BookReaderPrefsAutoTurnSeconds(),
                      BOARD_READER_AUTO_TURN_MIN_SECONDS, BOARD_READER_AUTO_TURN_MAX_SECONDS, 1, true, column);
    } else if (page == kSettingsHints) {
        const int amounts[] = {0, 1, 2, 3};
        static_assert(std::size(amounts) == ml_hints::kMostHints + 1);
        SettingsRow(body, LangString_BOOK_HINTS_PAGE, ml_hints::kMostHints + 1, HintAmounts(), SheetHintAmount, amounts, TextValue(BookTextOption::Hints));
        const char* languages[] = {"English", "Vietnamese", "Spanish"};
        const int values[] = {0, 1, 2};
        static_assert(std::size(languages) == ml_hints::kLists && std::size(values) == ml_hints::kLists);
        SettingsRow(body, LangString_BOOK_HINTS_LANGUAGE, ml_hints::kLists, languages, SheetHintLanguage, values, HintLanguage());
        const auto& session = Book_State().reader.session;
        const bool other = session && session->IsOpen() && !session->TakesHints();
        auto* note = SheetLabel(body, other ? LangString_BOOK_HINTS_UNSUPPORTED : LangString_BOOK_HINTS_DESCRIPTION,
                                Book_ItemFont());
        lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(note, width);
    }
}

static int s_settings_body_height = 0;  // 当前设置页完成换行后的实际高度

// Only viewport rows exist; a one-pixel extent preserves the full scroll range.
static lv_obj_t* s_toc_list = nullptr;
static std::vector<lv_obj_t*> s_toc_rows;
static int s_toc_page_rows = BOARD_READER_TOC_ROWS;  // 当前目录内容区可容纳的行数
static int s_toc_height = 1, s_toc_first = -1;
static bool s_toc_binding = false;
static void BindTocRows();

static void TocScroll(lv_event_t*) {
    BindTocRows();
}

static ScreenFixedFooter s_toc_frame;
static lv_obj_t* s_toc_previous = nullptr;
static lv_obj_t* s_toc_next = nullptr;
static lv_obj_t* s_toc_page_label = nullptr;
static void AtelierChevronEnable(lv_obj_t* btn,bool enabled);

static void SheetListPageState(lv_event_t* e) {
    auto* list = static_cast<lv_obj_t*>(lv_event_get_target(e));
    if (!s_toc_frame.Root() || !s_toc_previous || !s_toc_next) {
        return;
    }
    const int current = lv_obj_get_scroll_y(list);
    const bool previous = current > 0;
    const bool next = current + lv_obj_get_height(list) < s_toc_items * s_toc_height;
    AtelierChevronEnable(s_toc_previous, previous);
    AtelierChevronEnable(s_toc_next, next);
    if (s_toc_page_label && lv_obj_is_valid(s_toc_page_label) && s_toc_height > 0) {
        const int per_page = std::max(1, static_cast<int>(lv_obj_get_height(list)) / s_toc_height);
        const int pages = std::max(1, (s_toc_items + per_page - 1) / per_page);
        const int page = std::clamp(current / std::max(1, per_page * s_toc_height), 0, pages - 1);
        lv_label_set_text_fmt(s_toc_page_label, "%d / %d", page + 1, pages);
    }
}

struct BookSettingsSheetSheetPageGesture {
    lv_obj_t* list = nullptr;
    int stride = 1;
    int pages = 1;
};

static BookSettingsSheetSheetPageGesture s_font_pages, s_toc_pages;
#if METALIO_MINIMAL_UI
static std::pair<std::string,std::string> MlFontName(const std::string& file) {
    std::string stem=file.substr(file.find_last_of('/')+1);
    const auto dot=stem.rfind('.');
    if(dot!=std::string::npos) stem.resize(dot);
    // "Bitter-Italic-VariableFont_wght", "Lora[wght]" and a second download "Literata (2)" belong to their family.
    std::string copy;
    if(IsTtfFileName(file.c_str())){
        const auto open=stem.rfind(" (");
        if(open!=std::string::npos&&open>0&&stem.back()==')'&&stem.size()-open>=4&&stem.size()-open<=5&&
           stem.find_first_not_of("0123456789",open+2)==stem.size()-1){copy=stem.substr(open);stem.resize(open);}
        for(const char* mark:{"-VariableFont","_VariableFont","["}){
            const auto at=stem.find(mark);
            if(at!=std::string::npos&&at>0)stem.resize(at);
        }
    }
    std::string low=stem;
    for(char& c:low)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    // Only vector fonts: bitmap filenames also encode a fixed size.
    if(IsTtfFileName(file.c_str())){
        struct Style {const char* suffix;const char* label;};
        static constexpr Style styles[]={{"semibolditalic","Semibold Italic"},{"bolditalic","Bold Italic"},
            {"mediumitalic","Medium Italic"},{"regularitalic","Regular Italic"},{"extrabold","Extra Bold"},
            {"semibold","Semibold"},{"demibold","Semibold"},{"regular","Regular"},{"medium","Medium"},
            {"italic","Italic"},{"light","Light"},{"bold","Bold"},{"thin","Thin"},{"black","Black"}};
        for(const auto& style:styles){
            const size_t n=std::strlen(style.suffix);
            if(low.size()<=n || low.compare(low.size()-n,n,style.suffix)!=0)continue;
            size_t end=low.size()-n;
            if(low[end-1]!='-' && low[end-1]!='_' && low[end-1]!=' ')continue;
            while(end&&(stem[end-1]=='-'||stem[end-1]=='_'||stem[end-1]==' '))--end;
            if(end)return {stem.substr(0,end),style.label+copy};
        }
        // Short style codes used by some packs: Readerly_R, Readerly_B, Readerly_I, Readerly_BI.
        static constexpr Style codes[]={{"bi","Bold Italic"},{"r","Regular"},{"b","Bold"},{"i","Italic"}};
        for(const auto& code:codes){
            const size_t n=std::strlen(code.suffix);
            if(low.size()<=n+1||low.compare(low.size()-n,n,code.suffix)!=0)continue;
            const char sep=low[low.size()-n-1];
            if(sep!='_'&&sep!='-')continue;
            return {stem.substr(0,low.size()-n-1),code.label+copy};
        }
    }
    return {stem,IsTtfFileName(file.c_str())?"Regular"+copy:""};
}
// File-style family name -> readable label: "BeVietnamPro" -> "Be Vietnam Pro",
// "my_font-name" -> "My font name", "bevietnampro" -> "Bevietnampro".
static std::string MlFamilyLabel(const std::string& name){
    std::string out;
    for(size_t i=0;i<name.size();++i){
        char c=name[i];
        if(c=='_'||c=='-')c=' ';
        const unsigned char u=static_cast<unsigned char>(c);
        if(i>0&&std::isupper(u)&&std::islower(static_cast<unsigned char>(name[i-1])))out+=' ';
        if(c==' '&&(out.empty()||out.back()==' '))continue;
        out+=c;
    }
    while(!out.empty()&&out.back()==' ')out.pop_back();
    if(!out.empty())out[0]=static_cast<char>(std::toupper(static_cast<unsigned char>(out[0])));
    return out.empty()?name:out;
}
#endif

static void ChangeSheetListPage(BookSettingsSheetSheetPageGesture& pages, int direction) {
    if(pages.list) ScreenScrollbarShow(pages.list);
    if (&pages == &s_font_pages) {
        auto& settings = Book_State().settings;
        if (settings.font_scan_loading) {
            return;
        }
        const int page = settings.font_list_page + direction;
        if (page < 0 || page >= FontListPageCount()) {
            return;
        }
        settings.font_list_page = page;
        settings.reader_scroll[1] = 0;
        StartReadFontScan();
        RequestSettingsSheetPaint();
        return;
    }
    if (!pages.list || pages.pages <= 1) {
        return;
    }
    const int current = lv_obj_get_scroll_y(pages.list) / pages.stride;
    const int target = std::clamp(current + direction, 0, pages.pages - 1);
    if (target == current) {
        return;
    }
    lv_obj_scroll_to_y(pages.list, target * pages.stride, LV_ANIM_OFF);
    auto& settings = Book_State().settings;
    settings.reader_scroll[settings.reader_tab] = lv_obj_get_scroll_y(pages.list);
}

static void SheetListGesture(lv_event_t* event) {
    ScreenHandlePagedGesture(event, [](void* context, int direction) {
        auto* pages = static_cast<BookSettingsSheetSheetPageGesture*>(context);
        if (!pages) {
            return false;
        }
        ChangeSheetListPage(*pages, direction);
        return true;
    }, lv_event_get_user_data(event));
}

static void DrawSheetPageIndicator(lv_event_t* event) {
    const auto* pages = static_cast<const BookSettingsSheetSheetPageGesture*>(lv_event_get_user_data(event));
    if (!pages) {
        return;
    }
    const int count = std::max(1, pages == &s_font_pages ? FontListPageCount() : pages->pages);
    const int page = pages == &s_font_pages
                         ? Book_State().settings.font_list_page
                         : std::clamp<int>(lv_obj_get_scroll_y(pages->list) / pages->stride, 0, count - 1);
    ScreenScrollbarDrawRange(event, page, count - 1, 1, {UiSx(5), 1, UiSy(12)});
}

static void ConfigureSheetPaging(lv_obj_t* list, BookSettingsSheetSheetPageGesture& pages, int stride, int count) {
    pages = {list, std::max(1, stride), std::max(1, count)};
    lv_obj_remove_event_cb(list, SheetScrollBegin);
    lv_obj_remove_event_cb(list, SheetScrollMove);
    lv_obj_remove_event_cb(list, SheetScrollEnd);
    ScreenConfigurePagedViewport(list, pages.pages > 1);
    if (pages.pages > 1) {
        lv_obj_add_event_cb(list, SheetListGesture, LV_EVENT_GESTURE, &pages);
        lv_obj_add_event_cb(list, DrawSheetPageIndicator, LV_EVENT_DRAW_POST_END, &pages);
        ScreenScrollbarAttach(list);
    }
}

static void SheetListPage(lv_event_t* event) {
    lv_event_stop_bubbling(event);
    ChangeSheetListPage(s_toc_pages, reinterpret_cast<intptr_t>(lv_event_get_user_data(event)) > 0 ? 1 : -1);
}

static int TocNavigationHeight() {
    return std::max<int>(UiSy(44), ScreenTextHeight() + UiSy(16));
}

static lv_obj_t* SheetPagedList(lv_obj_t* parent, int width, int height) {
    const int nav = TocNavigationHeight();
    s_toc_frame.Create(parent, width, std::max(1, height - 6), nav, UiColorForeground());
    lv_obj_set_style_radius(s_toc_frame.Root(), 0, 0);
    lv_obj_set_style_border_width(s_toc_frame.Root(),0,0);
    lv_obj_set_style_clip_corner(s_toc_frame.Root(), true, 0);
    auto* list = s_toc_frame.Content();
    auto* footer = s_toc_frame.Footer();
    ConfigureSheetScroll(list);
    // Footer: hairline on top, then < 2 / 7 > centred as one compact group.
    lv_obj_set_style_border_side(footer, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(footer, 1, 0);
    lv_obj_set_style_border_color(footer, AtelierEdge(), 0);
    const int button_width = std::min<int>(UiSx(56), lv_obj_get_content_width(footer) / 3);
    const int button_height = lv_obj_get_content_height(footer);
    s_toc_page_label = SheetLabel(footer, "1 / 1", UiFont(UiFontRole::CaptionEmphasis));
    lv_obj_set_width(s_toc_page_label, UiSx(90));
    lv_obj_set_style_text_align(s_toc_page_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(s_toc_page_label);
    s_toc_previous = AtelierChevron(footer, button_width, button_height, SheetListPage, -1, -1, false);
    s_toc_next = AtelierChevron(footer, button_width, button_height, SheetListPage, 1, 1, true);
    lv_obj_align_to(s_toc_previous, s_toc_page_label, LV_ALIGN_OUT_LEFT_MID, 0, 0);
    lv_obj_align_to(s_toc_next, s_toc_page_label, LV_ALIGN_OUT_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(list, SheetListPageState, LV_EVENT_SCROLL, nullptr);
    return list;
}

static int FontGridCardHeight() {
    const auto* font=UiFont(UiFontRole::Caption);
    return std::max<int>(UiSy(46),2*font->line_height+UiSy(8));
}

#if METALIO_MINIMAL_UI
static void FontFamilyPage(lv_event_t* e){
    lv_event_stop_bubbling(e);
    ChangeSheetListPage(s_font_pages,static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e))));
}
static const char* FontStyleLabel(const std::string& name){
    return name=="Regular"?LangString_BOOK_FONT_STYLE_REGULAR:name=="Bold"?LangString_BOOK_FONT_STYLE_BOLD:
        name=="Italic"?LangString_BOOK_FONT_STYLE_ITALIC:name=="Bold Italic"?LangString_BOOK_FONT_STYLE_BOLD_ITALIC:name.c_str();
}
struct AtelierFontCards {
    std::vector<std::string> files, styles;  // one per card in the order of the cards; the styles of the font in use
    std::vector<std::vector<int>> members;   // the entries of the family on each card
    lv_obj_t *list = nullptr, *style_row = nullptr;
    int columns = 1, pitch = 1;              // cards in a row, pixels from one row to the next
    bool vector = false;                     // the font in use has a size of its own
};
static AtelierFontCards s_font_cards;
static bool FontIsOneOf(const std::vector<int>& members,int current){
    return std::find(members.begin(),members.end(),current)!=members.end();
}
// The card of a family stands for the font in use when that is one of it, otherwise for its regular style.
static int FontOfCard(const std::vector<int>& members,int current){
    if(FontIsOneOf(members,current))return current;
    for(int i:members)if(MlFontName(Book_State().settings.font_entries[i].file).second=="Regular")return i;
    return members.front();
}
static void MarkFontCard(lv_obj_t* card,int entry,bool active){
    lv_obj_set_user_data(card,reinterpret_cast<void*>(static_cast<intptr_t>(entry)));
    lv_obj_set_style_bg_color(card,active?UiColorForeground():UiColorBackground(),0);
    lv_obj_set_style_border_width(card,active?0:1,0);
    auto* label=lv_obj_get_child(card,0);
    lv_obj_set_style_text_font(label,UiFont(active?UiFontRole::CaptionEmphasis:UiFontRole::Caption),0);
    lv_obj_set_style_text_color(label,active?UiColorBackground():UiColorForeground(),0);
}
// The row below the cards: the styles of the family in use, or its only one.
static void FillFontStyles(const std::vector<int>* family,int current){
    const auto& settings=Book_State().settings;
    auto* styles=s_font_cards.style_row;
    const int width=lv_obj_get_style_width(styles,LV_PART_MAIN),row_h=lv_obj_get_style_height(styles,LV_PART_MAIN);
    const auto* font=UiFont(UiFontRole::Caption);
    const auto* emphasis=UiFont(UiFontRole::CaptionEmphasis);
    s_font_cards.styles.clear();
    // As it was before the styles of another family were in it.
    lv_obj_clean(styles);
    lv_obj_remove_event_cb(styles,OnSheetFontLongPressed);
    lv_obj_set_user_data(styles,nullptr);
    lv_obj_clear_flag(styles,LV_OBJ_FLAG_CLICKABLE);
    Book_DisableScroll(styles);
    lv_obj_scroll_to_x(styles,0,LV_ANIM_OFF);
    lv_obj_set_style_border_width(styles,1,0);
    if(family && family->size()==1){
        const int index = family->front();
        const auto name = MlFontName(settings.font_entries[index].file).second;
        lv_obj_set_style_border_width(styles,0,0);
        auto* key = SheetLabel(styles,LangString_BOOK_STYLE,emphasis);
        lv_obj_align(key,LV_ALIGN_LEFT_MID,0,0);
        auto* value = SheetLabel(styles,FontStyleLabel(name),font);
        lv_obj_set_size(value,width*2/3,font->line_height);
        lv_label_set_long_mode(value,LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(value,LV_TEXT_ALIGN_RIGHT,0);
        lv_obj_align(value,LV_ALIGN_RIGHT_MID,-UiSx(6),0);
        lv_obj_add_flag(styles,LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(styles,reinterpret_cast<void*>(static_cast<intptr_t>(index)));
        lv_obj_add_event_cb(styles,OnSheetFontLongPressed,LV_EVENT_LONG_PRESSED,nullptr);
    }else if(family){
        auto members=*family;
        auto rank=[&](int i){const auto name=MlFontName(settings.font_entries[i].file).second;
            return name=="Regular"?0:name=="Bold"?1:name=="Italic"?2:name=="Bold Italic"?3:4;};
        std::stable_sort(members.begin(),members.end(),[&](int a,int b){return rank(a)<rank(b);});
        const int visible=std::max<int>(1,std::min<int>(members.size(),4));
        const int inset=3,style_w=std::max<int>(1,(width-2*inset)/visible);
        for(int slot=0;slot<static_cast<int>(members.size());++slot){
            const int i=members[slot];const auto name=MlFontName(settings.font_entries[i].file).second;
            const bool on=i==current;
            if(!on)s_font_cards.styles.push_back(settings.font_entries[i].file);
            auto* style=SheetButton(styles,FontStyleLabel(name),style_w,row_h-2*inset,OnSheetFontSelect,0,on,(row_h-2*inset)/2);
            lv_obj_set_style_border_width(style,0,0);
            lv_obj_set_style_bg_opa(style,on?LV_OPA_COVER:LV_OPA_TRANSP,0);
            auto* text=lv_obj_get_child(style,0);
            lv_obj_set_style_text_font(text,UiFont(UiFontRole::CaptionEmphasis),0);
            lv_obj_set_size(text,style_w-UiSx(8),emphasis->line_height);lv_label_set_long_mode(text,LV_LABEL_LONG_DOT);
            lv_obj_set_style_text_align(text,LV_TEXT_ALIGN_CENTER,0);lv_obj_center(text);
            lv_obj_set_user_data(style,reinterpret_cast<void*>(static_cast<intptr_t>(i)));
            lv_obj_add_event_cb(style,OnSheetFontLongPressed,LV_EVENT_LONG_PRESSED,nullptr);
            lv_obj_set_pos(style,inset+slot*style_w,inset);
        }
        if(static_cast<int>(members.size())>visible){
            lv_obj_add_flag(styles,LV_OBJ_FLAG_SCROLLABLE);lv_obj_set_scroll_dir(styles,LV_DIR_HOR);
            lv_obj_clear_flag(styles,LV_OBJ_FLAG_SCROLL_ELASTIC);lv_obj_clear_flag(styles,LV_OBJ_FLAG_SCROLL_MOMENTUM);
        }
    }else{
        lv_obj_set_style_border_width(styles,0,0);
    }
}
static void BuildAtelierFontFamilies(lv_obj_t* body){
    s_font_cards={};
    auto& settings = Book_State().settings;
    const bool landscape = LV_HOR_RES > LV_VER_RES;
    const int width = lv_obj_get_content_width(body);
    const int gap = UiSx(8);
    const int lane_gap = UiSy(landscape ? 3 : 8);
    lv_obj_set_style_pad_row(body, lane_gap, 0);
    const auto* font = UiFont(UiFontRole::Caption);
    const auto* emphasis = UiFont(UiFontRole::CaptionEmphasis);
    const int line = std::max<int>(font->line_height, emphasis->line_height);
    const int batch_count = FontListPageCount();
    // With several pages of fonts the buttons get a finger-sized lane, taken from the height of the cards.
    const int pager_h = std::max<int>(UiSy(batch_count > 1 && !landscape ? 54 : 34), line + UiSy(6));
    const int row_h = std::max<int>(UiSy(40), line + UiSy(12));
    // Reserve separate lanes even when the active family is on another page.
    const int list_h = std::max<int>(1, lv_obj_get_content_height(body) - pager_h -
                                     row_h - (landscape ? 1 : 2) * AtelierSliderHeight() -
                                     (landscape ? 3 : 4) * lane_gap);
    const int rows = std::clamp((list_h + gap) / (row_h + gap), 1, landscape ? 2 : 3);
    const int card_h = std::max(row_h, (list_h + gap) / rows - gap);
    auto* section=SheetBox(body,width,pager_h);
    auto* get=SheetButton(section,LangString_BOOK_GET_FONTS,UiSx(120),pager_h,[](lv_event_t* e){
        lv_event_stop_bubbling(e);
        if(!Book_State().reader.opening.load())OpenReadingFontStore();
    },0,false);
    lv_obj_set_style_border_width(get,1,0);
    ScreenFitLabel(lv_obj_get_child(get,0),UiSx(100),pager_h-4,font);
    lv_obj_center(lv_obj_get_child(get,0));
    lv_obj_align(get,batch_count>1?LV_ALIGN_LEFT_MID:LV_ALIGN_RIGHT_MID,0,0);
    if(batch_count<=1){
        auto* heading=SheetLabel(section,LangString_BOOK_TYPEFACE,UiFont(UiFontRole::CaptionEmphasis));
        lv_obj_align(heading,LV_ALIGN_LEFT_MID,0,0);
    }else{
        // Get fonts          [  <  ]  2 / 3  [  >  ]
        const int aw=std::max<int>(UiSx(76),pager_h);
        const auto frame=[](lv_obj_t* button,bool enabled){
            lv_obj_set_style_border_width(button,2,0);lv_obj_set_style_radius(button,UiSx(8),0);
            lv_obj_set_style_border_color(button,enabled?UiColorForeground():AtelierTrack(),0);
        };
        const bool more=!settings.font_scan_loading&&settings.font_list_page+1<batch_count;
        const bool less=!settings.font_scan_loading&&settings.font_list_page>0;
        auto* next=AtelierChevron(section,aw,pager_h,FontFamilyPage,1,1,more);
        frame(next,more);
        lv_obj_align(next,LV_ALIGN_RIGHT_MID,0,0);
        char page[24];std::snprintf(page,sizeof(page),"%d / %d",settings.font_list_page+1,batch_count);
        auto* count=SheetLabel(section,page,emphasis);
        lv_obj_align_to(count,next,LV_ALIGN_OUT_LEFT_MID,-UiSx(12),0);
        auto* prev=AtelierChevron(section,aw,pager_h,FontFamilyPage,-1,-1,less);
        frame(prev,less);
        lv_obj_align_to(prev,count,LV_ALIGN_OUT_LEFT_MID,-UiSx(12),0);
    }
    auto* list=SheetBox(body,width,list_h);
    struct Family{std::string name;std::vector<int> members;};
    std::vector<Family> families;
    int current=-1;
    for(int i=0;i<static_cast<int>(settings.font_entries.size());++i){
        const auto& e=settings.font_entries[i];
        auto parts=MlFontName(e.file);
        if(!IsTtfFileName(e.file.c_str()))parts.first+=" "+std::to_string(e.size_px);
        auto it=std::find_if(families.begin(),families.end(),[&](const Family& f){return strcasecmp(f.name.c_str(),parts.first.c_str())==0;});
        if(it==families.end())families.push_back({parts.first,{i}});
        else it->members.push_back(i);
        if(e.file==BookReaderPrefsFontFile())current=i;
    }
    std::sort(families.begin(),families.end(),[](const Family& a,const Family& b){return strcasecmp(a.name.c_str(),b.name.c_str())<0;});
    const int columns=landscape ? 4 : 2;
    s_font_cards.columns=columns;s_font_cards.pitch=card_h+gap;
    const int cell_w=std::max<int>(1,(width-UiSx(6)-(columns-1)*gap)/columns);
    const Family* active_family=nullptr;
    if(settings.font_scan_loading||settings.font_scan_failed||families.empty()){
        Book_ShowMessage(list,settings.font_scan_loading?LangString_BOOK_FONT_LOADING:settings.font_scan_failed?StorageErrorText(settings.font_scan_error):LangString_BOOK_FONT_EMPTY,font);
    }else{
        for(int slot=0;slot<static_cast<int>(families.size());++slot){
            auto& family=families[slot];
            const bool active=FontIsOneOf(family.members,current);
            if(active)active_family=&family;
            const int i=FontOfCard(family.members,current);
            s_font_cards.files.push_back(settings.font_entries[i].file);
            s_font_cards.members.push_back(family.members);
            auto* card=SheetButton(list,MlFamilyLabel(family.name).c_str(),cell_w,card_h,OnSheetFontSelect,0,active,UiSx(8));
            lv_obj_set_style_border_color(card,AtelierEdge(),0);
            MarkFontCard(card,i,active);
            lv_obj_add_event_cb(card,OnSheetFontLongPressed,LV_EVENT_LONG_PRESSED,nullptr);
            lv_obj_set_pos(card,(slot%columns)*(cell_w+gap),(slot/columns)*(card_h+gap));
            auto* label=lv_obj_get_child(card,0);
            lv_obj_set_size(label,cell_w-UiSx(12),line);
            lv_label_set_long_mode(label,LV_LABEL_LONG_DOT);
            lv_obj_set_style_text_align(label,LV_TEXT_ALIGN_CENTER,0);
            lv_obj_center(label);
            if(active&&settings.reader_scroll[1]<0)settings.reader_scroll[1]=(slot/columns)*(card_h+gap);
        }
        ConfigureSheetScroll(list);
        s_font_cards.list=list;
    }
    s_font_pages.list=nullptr;s_font_pages.pages=batch_count;
    // Only show a segmented selector when there is a choice.
    auto* styles=SheetBox(body,width,row_h);
    lv_obj_set_style_bg_color(styles,AtelierMuted(),0);lv_obj_set_style_bg_opa(styles,LV_OPA_COVER,0);
    lv_obj_set_style_radius(styles,row_h/2,0);
    lv_obj_set_style_border_color(styles,AtelierEdge(),0);
    s_font_cards.style_row=styles;
    FillFontStyles(active_family?&active_family->members:nullptr,current);
    const bool vector=BookReaderPrefsFontSize()>0;
    s_font_cards.vector=vector;
    const int size=vector?BookReaderPrefsFontSize():current>=0?settings.font_entries[current].size_px:BookFont()->line_height;
    lv_obj_t *left=body,*right=body;
    if(landscape){  // Size | Weight
        const int half=(width-UiSx(24))/2;
        auto* both=SheetBox(body,width,AtelierSliderHeight());
        left=SheetBox(both,half,AtelierSliderHeight());
        right=SheetBox(both,half,AtelierSliderHeight());
        lv_obj_set_pos(right,width-half,0);
        lv_obj_update_layout(both);
    }
    AtelierSlider(left,LangString_BOOK_SIZE,kAdjustFont,size,BOARD_READER_FONT_MIN,BOARD_READER_FONT_MAX,vector);
    AtelierSlider(right,LangString_BOOK_WEIGHT,static_cast<int>(BookTextOption::Weight),TextValue(BookTextOption::Weight),0,
                  kReaderWeightMax);
}
#endif
static void BuildSheetFonts(lv_obj_t* body) {
    auto& st = Book_State();
    s_live_font_revision = st.settings.font_list_revision;
    s_live_font_file = BookReaderPrefsFontFile();
    ReadFontListShown();
    lv_obj_update_layout(body);
#if METALIO_MINIMAL_UI
    if(!st.settings.font_multi){BuildAtelierFontFamilies(body);return;}
#endif
    const int width=lv_obj_get_content_width(body),gap=UiSx(5);
    const int batch_count=FontListPageCount();
    const int adjust_height=st.settings.font_multi?0:AtelierSliderHeight();
    const int pager_height=batch_count>1?std::max<int>(UiSy(28),UiFont(UiFontRole::Caption)->line_height+4):0;
    const int height=std::max<int>(1,lv_obj_get_content_height(body)-adjust_height-pager_height-UiSy(4));
    // Reserve the list, batch footer and size control as separate flex children.
    // Nothing is allowed to sit on top of a font tile.
    auto* list=SheetBox(body,width,height);
    lv_obj_set_style_pad_all(list,0,0);
    lv_obj_set_style_pad_right(list,UiSx(8),0);
    Book_DisableScroll(list);
    lv_obj_remove_flag(list, LV_OBJ_FLAG_SCROLL_ELASTIC);
    lv_obj_remove_flag(list, LV_OBJ_FLAG_SCROLL_MOMENTUM);
    lv_obj_update_layout(list);
    const int columns = LV_HOR_RES > LV_VER_RES ? 6 : 3;
    const int card_w=std::max<int>(1,(lv_obj_get_content_width(list)-(columns-1)*gap)/columns);
    const int card_h=FontGridCardHeight();
    const auto* picker_font=UiFont(UiFontRole::Caption);
    const int text_height=std::max<int>(1,(card_h-UiSy(8))/2);
    const bool show_loading =
        st.settings.font_scan_loading &&
        (st.settings.font_entries.empty() || esp_timer_get_time() - st.settings.font_requested_us >= 180000);
    if (show_loading || st.settings.font_scan_failed || st.settings.font_entries.empty()) {
        Book_DisableScroll(list);
        Book_ShowMessage(list,
                         st.settings.font_scan_loading  ? LangString_BOOK_FONT_LOADING
                         : st.settings.font_scan_failed ? StorageErrorText(st.settings.font_scan_error)
                                                        : LangString_BOOK_FONT_EMPTY,
                         Book_ItemFont());
    } else {
        std::vector<int> order;
        order.reserve(st.settings.font_entries.size());
        for (int i = 0; i < static_cast<int>(st.settings.font_entries.size()); ++i) order.push_back(i);
#if METALIO_MINIMAL_UI
        std::sort(order.begin(), order.end(), [&](int a, int b) {
            const auto& left = st.settings.font_entries[a].file;
            const auto& right = st.settings.font_entries[b].file;
            const int cmp = strcasecmp(left.c_str(), right.c_str());
            return cmp != 0 ? cmp < 0 : left < right;
        });
#endif
        for (int slot = 0; slot < static_cast<int>(order.size()); ++slot) {
            const int i = order[slot];
            const auto& entry = st.settings.font_entries[i];
            const bool active = st.settings.font_multi ? FontItemSelected(i) : entry.file == BookReaderPrefsFontFile();
            auto* card = SheetButton(list, "", card_w, card_h, OnSheetFontSelect, 0, active, UiSx(7));
            lv_obj_set_style_border_width(card,0,0);
            lv_obj_set_style_bg_opa(card,LV_OPA_COVER,0);
            lv_obj_set_user_data(card, reinterpret_cast<void*>(static_cast<intptr_t>(i)));
            lv_obj_add_event_cb(card, OnSheetFontLongPressed, LV_EVENT_LONG_PRESSED, nullptr);
            lv_obj_set_pos(card, (slot % columns) * (card_w + gap), (slot / columns) * (card_h + gap));
            lv_obj_remove_flag(card,LV_OBJ_FLAG_SNAPPABLE);
            auto* label = lv_obj_get_child(card, 0);
            char name[SD_FILE_NAME_CAPACITY];
            const std::string basename = entry.file.substr(entry.file.find_last_of('/') + 1);
            FormatFontListName(basename, name, sizeof(name));
#if METALIO_MINIMAL_UI
            const auto parts = MlFontName(entry.file);
            lv_label_set_text(label, parts.first.c_str());
#else
            lv_label_set_text(label, name);
#endif
            lv_obj_set_width(label, card_w - UiSx(12));
            lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
            ScreenFitLabel(label,card_w-UiSx(8),text_height,picker_font);
            lv_obj_set_style_text_color(label,active?UiColorBackground():UiColorForeground(),0);
            lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
            lv_obj_set_height(label, lv_obj_get_style_text_font(label, LV_PART_MAIN)->line_height);
            lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_align(label, LV_ALIGN_TOP_MID, 0, UiSy(4));
            char meta[32];
            if (IsTtfFileName(entry.file.c_str())) {
#if METALIO_MINIMAL_UI
                std::snprintf(meta, sizeof(meta), "%s%s", parts.second.c_str(),
                              st.settings.font_multi && active ? " *" : "");
#else
                std::snprintf(meta, sizeof(meta), "%s%s",
                              strcasecmp(entry.file.c_str() + entry.file.size() - 4, ".otf") == 0 ? "OTF" : "TTF",
                              st.settings.font_multi && active ? " *" : "");
#endif
            } else {
                std::snprintf(meta, sizeof(meta), "EF %dpx%s", entry.size_px,
                              st.settings.font_multi && active ? " *" : "");
            }
            auto* info=SheetLabel(card,meta,picker_font);
            lv_obj_set_style_text_color(info, active ? UiColorBackground() : UiColorForeground(), 0);
            ScreenFitLabel(info,card_w-UiSx(8),text_height,picker_font);
            lv_label_set_long_mode(info,LV_LABEL_LONG_DOT);
            lv_obj_set_height(info, lv_obj_get_style_text_font(info, LV_PART_MAIN)->line_height);
            lv_obj_align(info, LV_ALIGN_BOTTOM_MID, 0, -UiSy(4));
        }
        ConfigureSheetScroll(list);
        // Locate the selected font on first open; subsequent drags keep their offset.
        if(st.settings.reader_scroll[1]<0){
            const auto current=std::find_if(order.begin(),order.end(),[&](int i){
                return st.settings.font_entries[i].file==BookReaderPrefsFontFile();
            });
            st.settings.reader_scroll[1]=current==order.end()?0:
                (static_cast<int>(current-order.begin())/columns)*(card_h+gap);
        }
        s_font_pages.list=nullptr;
        s_font_pages.pages=batch_count;
    }
    if(batch_count>1){
        auto* footer=SheetBox(body,width,pager_height);
        const int arrow_w=UiSx(54);
        auto* prev=SheetButton(footer,"<",arrow_w,pager_height,[](lv_event_t* e){
            lv_event_stop_bubbling(e);ChangeSheetListPage(s_font_pages,-1);
        },0,false,UiSx(5));
        auto* next=SheetButton(footer,">",arrow_w,pager_height,[](lv_event_t* e){
            lv_event_stop_bubbling(e);ChangeSheetListPage(s_font_pages,1);
        },0,false,UiSx(5));
        lv_obj_align(prev,LV_ALIGN_LEFT_MID,0,0);lv_obj_align(next,LV_ALIGN_RIGHT_MID,0,0);
        SetSheetBtnEnabled(prev,!st.settings.font_scan_loading&&st.settings.font_list_page>0);
        SetSheetBtnEnabled(next,!st.settings.font_scan_loading&&st.settings.font_list_page+1<batch_count);
        char page[24];std::snprintf(page,sizeof(page),"%d / %d",st.settings.font_list_page+1,batch_count);
        lv_obj_center(SheetLabel(footer,page,picker_font));
    }
    if (!st.settings.font_multi) {
        const bool vector = BookReaderPrefsFontSize() > 0;
        const int index = CurrentFontIndex();
        const int size = vector       ? BookReaderPrefsFontSize()
                         : index >= 0 ? st.settings.font_entries[index].size_px
                                      : BookFont()->line_height;
        AtelierSlider(body,LangString_BOOK_SIZE,kAdjustFont,size,BOARD_READER_FONT_MIN,BOARD_READER_FONT_MAX,vector);
    }
}

// Monoleaf: when the sheet that was just built has reached the panel.
static UiPageLifecycle s_sheet_picture;
static int64_t s_sheet_from_us = 0;
static void LogSheetSeen() {
    mlperf::Record(mlperf::Stat::TapSheet, esp_timer_get_time() - s_sheet_from_us);
    ESP_LOGI("BookSheet", "perf seen tab=%d page=%d ms=%d render=%d/%d area=%d drawn=%d letters=%u/%u", Book_State().settings.reader_tab,
             Book_State().settings.reader_settings_page,
             static_cast<int>((esp_timer_get_time() - s_sheet_from_us) / 1000), frame_hold::RenderMs(), frame_hold::CopyMs(), frame_hold::AreaPercent(),
             static_cast<int>((frame_hold::drawn_us.load() - s_sheet_from_us) / 1000),
             static_cast<unsigned>(g_glyph_lookups.read.exchange(0)), static_cast<unsigned>(g_glyph_lookups.asked.exchange(0)));
}

#if METALIO_MINIMAL_UI
// Another font or size is in use: only the two cards, the styles and the numbers change. False: the sheet has to be built.
static bool RefreshAtelierFontFamilies() {
    auto& st = Book_State();
    auto& settings = st.settings;
    auto& cards = s_font_cards;
    auto* size_row = AtelierLiveRow(kAdjustFont);
    auto* weight_row = AtelierLiveRow(static_cast<int>(BookTextOption::Weight));
    if (st.ttf.ttf_mode != BookUiState::TtfMode::kNone || settings.font_multi || settings.font_scan_loading ||
        settings.font_scan_failed || s_live_font_revision != settings.font_list_revision ||
        s_font_pages.pages != FontListPageCount() || !cards.list || cards.files.empty() ||
        lv_obj_get_child_count(cards.list) != cards.files.size() || !cards.vector || BookReaderPrefsFontSize() <= 0 ||
        !size_row || !weight_row) {
        return false;
    }
    const int64_t started_us = esp_timer_get_time();
    int current = -1;
    for (size_t i = 0; i < settings.font_entries.size(); ++i) {
        if (settings.font_entries[i].file == BookReaderPrefsFontFile()) {
            current = static_cast<int>(i);
        }
    }
    if (s_live_font_file != BookReaderPrefsFontFile()) {
        const std::vector<int>* family = nullptr;
        for (size_t slot = 0; slot < cards.files.size(); ++slot) {
            const auto& members = cards.members[slot];
            auto* card = lv_obj_get_child(cards.list, static_cast<int32_t>(slot));
            const bool active = FontIsOneOf(members, current);
            const int entry = FontOfCard(members, current);
            if (active) {
                family = &members;
            }
            const bool was_active = lv_color_eq(lv_obj_get_style_bg_color(card, LV_PART_MAIN), UiColorForeground());
            if (active != was_active || cards.files[slot] != settings.font_entries[entry].file) {
                cards.files[slot] = settings.font_entries[entry].file;
                MarkFontCard(card, entry, active);
            }
        }
        FillFontStyles(family, current);
        s_live_font_file = BookReaderPrefsFontFile();
        EpdRequestBlackEqualization();  // the card that turned black, as when the sheet is built
    }
    AtelierSyncRow(size_row, kAdjustFont, BookReaderPrefsFontSize());
    AtelierSyncRow(weight_row, static_cast<int>(BookTextOption::Weight), TextValue(BookTextOption::Weight));
    ESP_LOGI("BookSheet", "perf marks ms=%d", static_cast<int>((esp_timer_get_time() - started_us) / 1000));
    s_sheet_from_us = started_us;
    s_sheet_picture.Bind(settings.settings_sheet, {}, true);
    s_sheet_picture.DeferDetails(LogSheetSeen);
    return true;
}
#endif

static bool RefreshSheetFontControls() {
#if METALIO_MINIMAL_UI
    return RefreshAtelierFontFamilies();
#endif
    auto& st = Book_State();
    auto& settings = st.settings;
    if (st.ttf.ttf_mode != BookUiState::TtfMode::kNone || settings.font_multi ||
        settings.font_scan_loading || settings.font_scan_failed ||
        s_live_font_revision != settings.font_list_revision || !s_font_pages.list ||
        !lv_obj_is_valid(s_font_pages.list) || s_font_pages.pages != FontListPageCount() ||
        lv_obj_get_child_count(s_font_pages.list) != settings.font_entries.size() || s_numeric_rows.size() != 1) {
        return false;
    }
    for (size_t i = 0; i < settings.font_entries.size(); ++i) {
        auto* card = lv_obj_get_child(s_font_pages.list, i);
        const bool selected = settings.font_entries[i].file == BookReaderPrefsFontFile();
        const auto background = selected ? UiColorForeground() : UiColorBackground();
        if (!lv_color_eq(lv_obj_get_style_bg_color(card, LV_PART_MAIN), background)) {
            lv_obj_set_style_bg_color(card, background, 0);
            for (uint32_t child = 0; child < lv_obj_get_child_count(card); ++child) {
                lv_obj_set_style_text_color(lv_obj_get_child(card, child),
                                             selected ? UiColorBackground() : UiColorForeground(), 0);
            }
        }
    }
    if (BookFontReloadBusy() || st.reader.layout_debounce_reload_font || st.reader.layout_reload_font) {
        return true;
    }
    auto& row = s_numeric_rows.front();
    row.adjustable = BookReaderPrefsFontSize() > 0;
    const int index = CurrentFontIndex();
    row.value = row.adjustable ? BookReaderPrefsFontSize()
                : index >= 0 ? settings.font_entries[index].size_px
                             : BookFont()->line_height;
    UpdateNumericValue(row);
    UpdateNumericBounds(row);
    return true;
}

// The page of the contents with the chapter that is being read, unless a place in the list is asked for.
static void ScrollTocToCurrent() {
    auto& st = Book_State();
    if (st.settings.reader_scroll[0] < 0) {
        const int current = std::max(0, st.reader.session->CurrentTocIndex());
        const int display = s_toc_home ? current / (s_toc_page_rows - 1) * s_toc_page_rows : current;
        st.settings.reader_scroll[0] = display * s_toc_height;
    }
}

static void BuildSheetToc(lv_obj_t* body) {
    auto& st = Book_State();
    auto& session = *st.reader.session;
    // Chapter metadata is already loaded. Submit the complete card once;
    // flushing a transient hint starts panel power-up during row allocation.
    lv_obj_update_layout(body);
    const int body_w = lv_obj_get_content_width(body), body_h = lv_obj_get_content_height(body);
    const int minimum_row = std::max<int>(UiSy(58), UiFont(UiFontRole::Body)->line_height + UiSy(24));
    auto* list=SheetPagedList(body,body_w,body_h);
    s_toc_list = list;
    s_toc_count = session.TocCount();
    s_toc_home = session.TocStartsAfterFirstPage();
    lv_obj_set_layout(list, LV_LAYOUT_NONE);
    lv_obj_set_style_pad_bottom(list, 0, 0);
    const int list_height = ScreenContentSize(list).height;
    s_toc_page_rows = std::max(2, UiLayoutCount(list_height, minimum_row, 0, 40));
    const int chapters_per_page = s_toc_page_rows - (s_toc_home ? 1 : 0);
    const int home_rows = s_toc_home ? (s_toc_count + chapters_per_page - 1) / chapters_per_page : 0;
    s_toc_items = s_toc_count + home_rows;
    s_toc_building = session.LiveRelayoutPending();
    s_toc_first = -1;
    s_toc_height = std::max(1, list_height / s_toc_page_rows);
    if (!s_toc_count) {
        Book_ShowMessage(list, session.LiveRelayoutPending() ? LangString_BOOK_TOC_BUILDING : LangString_BOOK_TOC_EMPTY,
                         Book_ItemFont());
        return;
    }
    const int viewport = s_toc_page_rows * s_toc_height;
    lv_obj_set_flex_grow(list, 0);
    lv_obj_set_height(list, viewport);
    lv_obj_set_height(s_toc_frame.Root(), viewport + TocNavigationHeight() + 4);
    lv_obj_update_layout(s_toc_frame.Root());
    auto* extent = SheetBox(list, 1, 1);
    lv_obj_set_pos(extent, 0, (s_toc_items - 1) * s_toc_height + viewport - 1);
    const int pool = std::min(s_toc_items, (viewport + s_toc_height - 1) / s_toc_height + 2);
    for (int slot = 0; slot < pool; ++slot) {
        auto* row = SheetButton(list, "", ScreenContentSize(list).width, s_toc_height, SheetTocJump, 0);
        SheetLabel(row, "");
        static const lv_point_precise_t tick[]={{0,7},{6,13},{17,0}};
        auto* mark=lv_line_create(row);lv_line_set_points(mark,tick,3);
        lv_obj_set_style_line_width(mark,2,0);lv_obj_set_style_line_color(mark,UiColorForeground(),0);
        lv_obj_clear_flag(mark,LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(mark,LV_ALIGN_RIGHT_MID,-UiSx(5),0);
        lv_obj_add_flag(mark,LV_OBJ_FLAG_HIDDEN);
        // Right-hand lane: chapter number, or reading progress on the current row.
        auto* tail=SheetLabel(row,"",UiFont(UiFontRole::Caption));
        lv_obj_set_width(tail,UiSx(56));
        lv_obj_set_style_text_align(tail,LV_TEXT_ALIGN_RIGHT,0);
        lv_obj_align(tail,LV_ALIGN_RIGHT_MID,-UiSx(10),0);
        s_toc_rows.push_back(row);
    }
    ScrollTocToCurrent();
    const int rows = std::max(1, viewport / s_toc_height);
    ConfigureSheetPaging(list, s_toc_pages, rows * s_toc_height, (s_toc_items + rows - 1) / rows);
    lv_obj_add_event_cb(list, TocScroll, LV_EVENT_SCROLL, nullptr);
    BindTocRows();
    lv_obj_send_event(list, LV_EVENT_SCROLL, nullptr);
}

static void BindTocRows() {
    if (!s_toc_list || s_toc_binding || !s_toc_count) {
        return;
    }
    const int first = std::clamp<int>(lv_obj_get_scroll_y(s_toc_list) / s_toc_height, 0,
                                      std::max(0, s_toc_items - int(s_toc_rows.size())));
    if (first == s_toc_first) {
        return;
    }
    s_toc_binding = true;
    s_toc_first = first;
    auto& session = *Book_State().reader.session;
    const int width = ScreenContentSize(s_toc_list).width;
    const int current_chapter = session.CurrentTocIndex();
    const bool at_home = s_toc_home && session.ChapterIndex() == 0 && session.CurrentPage() == 0;
    const char* home_title = s_toc_home ? session.TocHomeTitle() : nullptr;
    for (size_t slot = 0; slot < s_toc_rows.size(); ++slot) {
        const int display = first + static_cast<int>(slot);
        const int page = display / s_toc_page_rows;
        const int page_row = display % s_toc_page_rows;
        const bool home = s_toc_home && page_row == 0;
        const int i = s_toc_home ? page * (s_toc_page_rows - 1) + page_row - 1 : display;
        const auto* entry = home ? nullptr : session.TocAt(i);
        if (!home && !entry) {
            continue;
        }
        const char* title = home ? home_title : entry->title.c_str();
        std::string ordinal, name;
        const bool split = !home && SplitChapterHeading(entry->title, ordinal, name);
        const bool current = home ? at_home : !at_home && i == current_chapter;
        const auto* font = current ? UiFont(UiFontRole::Emphasis) : UiFont(UiFontRole::Body);
        const int ordinal_w =
            split
                ? std::min(width / 2, std::max<int>(UiSx(90), ScreenMeasureTextWidth(font, ordinal.c_str()) + UiSx(12)))
                : 0;
        const int text_w = width - ordinal_w - UiSx(80);
        auto* row = s_toc_rows[slot];
        lv_obj_remove_flag(row, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_y(row, display * s_toc_height);
        lv_obj_remove_event_cb(row, SheetTocJump);
        const int target = home ? kSheetProgressBase : i;
        lv_obj_add_event_cb(row, SheetTocJump, LV_EVENT_CLICKED,
                            reinterpret_cast<void*>(static_cast<intptr_t>(target)));
        // Current chapter: grey band + bold; every other row: hairline below.
        lv_obj_set_style_bg_color(row,current?AtelierMuted():UiColorBackground(),0);
        lv_obj_set_style_bg_opa(row,LV_OPA_COVER,0);
        lv_obj_set_style_radius(row, current ? UiSx(8) : 0, 0);
        lv_obj_set_style_border_width(row,current?2:1,0);
        lv_obj_set_style_border_color(row,current?UiColorForeground():AtelierEdge(),0);
        lv_obj_set_style_border_side(row, current?LV_BORDER_SIDE_FULL:page_row==s_toc_page_rows-1?LV_BORDER_SIDE_NONE:LV_BORDER_SIDE_BOTTOM,0);
        if (auto* tail = lv_obj_get_child(row, 3)) {
            char right[16] = "";
            if (current && !home) {
                std::snprintf(right, sizeof(right), "%d%%", std::clamp(session.ReadingProgressX10() / 10, 0, 100));
            }
            lv_label_set_text(tail, right);
            lv_obj_set_style_text_font(tail, current ? UiFont(UiFontRole::Emphasis) : UiFont(UiFontRole::Body), 0);
        }
        auto* text = lv_obj_get_child(row, 0);
        lv_obj_set_style_text_font(text, font, 0);
        lv_obj_set_style_text_color(text,UiColorForeground(),0);
        lv_obj_set_size(text, text_w, font->line_height);
        lv_label_set_long_mode(text, LV_LABEL_LONG_DOT);
        lv_label_set_text(text, split ? name.c_str() : title);
        lv_obj_set_style_text_align(text, LV_TEXT_ALIGN_LEFT, 0);
        lv_obj_align(text, LV_ALIGN_LEFT_MID, ordinal_w + UiSx(8), 0);
        lv_obj_add_flag(lv_obj_get_child(row, 1), LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_text_decor(text, LV_TEXT_DECOR_NONE, 0);
        lv_obj_add_flag(lv_obj_get_child(row,2),LV_OBJ_FLAG_HIDDEN);
        if (split) {
            auto* number = lv_obj_get_child(row, 1);
            lv_obj_remove_flag(number, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_text_font(number, font, 0);
            lv_obj_set_style_text_color(number,UiColorForeground(),0);
            lv_label_set_text(number, ordinal.c_str());
            lv_obj_set_size(number, ordinal_w, font->line_height);
            lv_label_set_long_mode(number, LV_LABEL_LONG_DOT);
            lv_obj_set_style_text_align(number, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_align(number, LV_ALIGN_LEFT_MID, 0, 0);
        }
    }
    s_toc_binding = false;
}

enum BookSettingsSheetBookmarkAction {
    kBookmarkAdd,
    kBookmarkNext,
    kBookmarkCancel,
    kBookmarkAll,
    kBookmarkRemove,
    kBookmarkClick,
    kBookmarkLong,
    kBookmarkPrevious,
    kBookmarkRemoveOne
};

struct BookSettingsSheetBookmarkRequest {
    BookSettingsSheetBookmarkAction action;
    uint32_t id;
    std::string path;
};

static lv_obj_t* s_bookmark_message = nullptr;

static void BookmarkMessage(const std::string& text) {
    if (StandbyPresentation::IsActive()) {
        return;
    }
    CloseBookmarkMessage();
    auto* box = lv_msgbox_create(nullptr);
    s_bookmark_message = box;
    lv_obj_add_event_cb(
        box,
        [](lv_event_t* event) {
            if (lv_event_get_target(event) == s_bookmark_message) {
                s_bookmark_message = nullptr;
            }
        },
        LV_EVENT_DELETE, nullptr);
    auto* title = lv_msgbox_add_title(box, LangString_BOOK_BOOKMARKS);
    auto* label = lv_msgbox_add_text(box, text.c_str());
    lv_obj_set_style_text_font(title, Book_ListFont(), 0);
    lv_obj_set_style_text_font(label, Book_ItemFont(), 0);
    lv_msgbox_add_close_button(box);
}

struct BookBookmarkUiResult : ScreenUiCompletion {
    BookInfo info;
    BookNotes notes;  // the bookmarks as they are after this change, for the Markdown file
    BookBookmarkRequest request;
};
static BookBookmarkUiResult* s_bookmark_write = nullptr; // 完成交付前不接纳第二次修改

static void ApplyBookmarkSave(ScreenUiCompletion* completion) {
    auto* result = static_cast<BookBookmarkUiResult*>(completion);
    auto& state = Book_State();
    auto* session = state.reader.session.get();
    if (state.reader.opening.load()) {
        ScreenCompleteWork(result, true);
        return;
    }
    std::unique_ptr<BookBookmarkUiResult> owner(result);
    s_bookmark_write = nullptr;
    if (result->request->ok) {
        // Before the checks below: the file belongs to the book, also when it was closed meanwhile.
        BookNotesSave(std::move(result->notes));
    }
    if (!session || !session->IsOpen() || session->Info().path != result->info.path ||
        session->Info().file_size != result->info.file_size || session->Info().mtime != result->info.mtime) {
        return;
    }
    if (result->request->ok) {
        session->AdoptBookmarks(std::move(result->request->store));
        MonoleafKosyncOnBookmarksChanged();
        if (state.reader.content && !state.reader.standby_paused) {
            ResetBookmarkSelection();
            RequestSettingsSheetPaint();
        }
    } else if (state.reader.content && !state.reader.standby_paused) {
        BookmarkMessage(result->request->error.empty() ? LangString_COMMON_MEMORY_RETRY
                                                       : result->request->error.c_str());
    }
}

static bool SaveBookmarkChange(BookSession& session, std::vector<uint32_t> remove) {
    if (s_bookmark_write) {
        BookmarkMessage(LangString_BOOK_LAYOUT_WAIT);
        return false;
    }
    BookBookmark entry;
    std::string error;
    if (remove.empty() && !session.CaptureCurrentPageBookmark(entry, error)) {
        BookmarkMessage(error);
        return false;
    }
    auto result = std::make_unique<BookBookmarkUiResult>();
    result->info = session.Info();
    try {
        auto after = session.BookmarkStore().Entries();
        if (remove.empty()) {
            after.push_back(entry);
        } else {
            after.erase(std::remove_if(after.begin(), after.end(), [&](const BookBookmark& item) {
                return std::find(remove.begin(), remove.end(), item.id) != remove.end();
            }), after.end());
        }
        result->notes = session.DescribeBookmarks(after);
    } catch (const std::bad_alloc&) {
        result->notes = {};  // the bookmark is worth more than its text: the next change writes the file
    }
    result->apply = ApplyBookmarkSave;
    auto* context = result.get();
    result->request = BookBookmarkSubmit(session.BookmarkStore(), std::move(entry), std::move(remove),
                                         [context]() { ScreenCompleteWork(context, true); });
    if (!result->request) {
        BookmarkMessage(LangString_COMMON_MEMORY_RETRY);
        return false;
    }
    s_bookmark_write = result.release();
    return true;
}

static void BookmarkRequestAsync(void* data) {
    std::unique_ptr<BookSettingsSheetBookmarkRequest> request(static_cast<BookSettingsSheetBookmarkRequest*>(data));
    auto& st = Book_State();
    auto* session = st.reader.session.get();
    if (StandbyPresentation::IsActive() || !session || !session->IsOpen() || session->Info().path != request->path ||
        st.reader.read_chrome != BookUiState::ReadChrome::kSettings) {
        return;
    }
    try {
        auto& selected = st.settings.bookmark_selected;
        if (request->action == kBookmarkCancel) {
            ResetBookmarkSelection();
        } else if (request->action == kBookmarkNext || request->action == kBookmarkPrevious) {
            const int groups = std::max<int>(1, (session->BookmarkStore().Entries().size() + 5) / 6);
            const int delta = request->action == kBookmarkNext ? 1 : -1;
            st.settings.bookmark_group = std::max(0, std::min(groups - 1, st.settings.bookmark_group + delta));
            st.settings.reader_scroll[2] = 0;
        } else if (request->action == kBookmarkAll) {
            selected.clear();
            for (const auto& entry : session->BookmarkStore().Entries()) {
                selected.push_back(entry.id);
            }
        } else if (request->action == kBookmarkLong ||
                   (request->action == kBookmarkClick && st.settings.bookmark_multi)) {
            const auto& entries = session->BookmarkStore().Entries();
            if (std::none_of(entries.begin(), entries.end(),
                             [&](const BookBookmark& entry) { return entry.id == request->id; })) {
                return;
            }
            const auto found = std::find(selected.begin(), selected.end(), request->id);
            if (request->action == kBookmarkLong) {
                st.settings.bookmark_multi = true;
                if (found == selected.end()) {
                    selected.push_back(request->id);
                }
            } else if (found == selected.end()) {
                selected.push_back(request->id);
            } else {
                selected.erase(found);
            }
        } else {
            if (!SheetNavigationReady()) {
                BookmarkMessage(LangString_BOOK_LAYOUT_WAIT);
                return;
            }
            if (request->action == kBookmarkAdd) {
                const uint32_t current = session->CurrentPageBookmarkId();
                if (current) {
                    const std::string path = session->Info().path;
                    ScreenConfirmDelete(lv_screen_active(), [path, current] {
                        auto* active = Book_State().reader.session.get();
                        if (active && active->Info().path == path) {
                            SaveBookmarkChange(*active, {current});
                        }
                    });
                } else {
                    SaveBookmarkChange(*session, {});
                }
                return;
            } else if(request->action==kBookmarkRemoveOne){
                const auto& entries=session->BookmarkStore().Entries();
                if(std::any_of(entries.begin(),entries.end(),[&](const BookBookmark& e){return e.id==request->id;})) SaveBookmarkChange(*session,{request->id});
                return;
            } else if (request->action == kBookmarkRemove) {
                if (selected.empty()) {
                    return;
                }
                SaveBookmarkChange(*session, selected);
                return;
            } else if (request->action == kBookmarkClick) {
                if (!RequestReaderNavigation(BookSession::NavigationKind::kBookmark, request->id)) {
                    BookmarkMessage(LangString_BOOK_BOOKMARK_LOCATE_FAILED);
                    return;
                }
                HideReadChrome();
                RequestRenderReaderPage();
                return;
            }
        }
        RequestSettingsSheetPaint();
    } catch (const std::bad_alloc&) {
        BookmarkMessage(LangString_COMMON_MEMORY_RETRY);
    }
}

static void QueueBookmarkAction(BookSettingsSheetBookmarkAction action, uint32_t id = 0) {
    auto& st = Book_State();
    if (!st.reader.session) {
        return;
    }
    try {
        auto* request = new (std::nothrow) BookSettingsSheetBookmarkRequest{action, id, st.reader.session->Info().path};
        if (request && !BookLvAsync(BookmarkRequestAsync, request)) {
            delete request;
        }
    } catch (const std::bad_alloc&) {
        BookmarkMessage(LangString_COMMON_MEMORY_RETRY);
    }
}

static void BookmarkActionEvent(lv_event_t* event) {
    lv_event_stop_bubbling(event);
    const auto action =
        static_cast<BookSettingsSheetBookmarkAction>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
    if (action == kBookmarkRemove) {
        if (!Book_State().settings.bookmark_selected.empty()) {
            ScreenConfirmDelete(lv_screen_active(), [] { QueueBookmarkAction(kBookmarkRemove); });
        }
    } else {
        QueueBookmarkAction(action);
    }
}

static void BookmarkContentEvent(lv_event_t* event) {
    lv_event_stop_bubbling(event);
    QueueBookmarkAction(lv_event_get_code(event) == LV_EVENT_LONG_PRESSED ? kBookmarkLong : kBookmarkClick,
                        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(lv_event_get_user_data(event))));
}

static void BindBookmarkContent(lv_obj_t* object, uint32_t id) {
    lv_obj_add_flag(object, LV_OBJ_FLAG_CLICKABLE);
    HapticAttachClick(object);
    // SHORT_CLICKED never follows LONG_PRESSED, so release cannot undo selection.
    lv_obj_add_event_cb(object, BookmarkContentEvent, LV_EVENT_SHORT_CLICKED,
                        reinterpret_cast<void*>(static_cast<uintptr_t>(id)));
    lv_obj_add_event_cb(object, BookmarkContentEvent, LV_EVENT_LONG_PRESSED,
                        reinterpret_cast<void*>(static_cast<uintptr_t>(id)));
}

static void BookmarkDeleteOne(lv_event_t* event){
    lv_event_stop_bubbling(event);
    const uint32_t id=static_cast<uint32_t>(reinterpret_cast<uintptr_t>(lv_event_get_user_data(event)));
    auto* session=Book_State().reader.session.get();if(!session)return;
    const std::string path=session->Info().path;
    ScreenConfirmDelete(lv_screen_active(),[id,path]{
        auto* active=Book_State().reader.session.get();
        if(active&&active->Info().path==path)QueueBookmarkAction(kBookmarkRemoveOne,id);
    });
}
static void BuildSheetBookmarks(lv_obj_t* body) {
    auto& st=Book_State();auto& session=*st.reader.session;
    const auto& entries=session.BookmarkStore().Entries();
    lv_obj_update_layout(body);
    const int width=lv_obj_get_content_width(body),height=lv_obj_get_content_height(body);
    const int action_h=std::max<int>(UiSy(42),Book_ItemFont()->line_height+8);
    const bool marked=session.CurrentPageBookmarkId()!=0;
    // Primary action: black pill to add, outlined pill to remove; ribbon icon before the words.
    auto* add=SheetButton(body,marked?LangString_BOOK_REMOVE_BOOKMARK:LangString_BOOK_BOOKMARK_THIS_PAGE,width,action_h,BookmarkActionEvent,kBookmarkAdd,!marked,action_h/2);
    lv_obj_set_style_border_width(add,marked?1:0,0);
    lv_obj_set_style_border_color(add,AtelierEdge(),0);
    {
        auto* text=lv_obj_get_child(add,0);
        lv_obj_set_style_text_font(text,UiFont(UiFontRole::CaptionEmphasis),0);
        lv_obj_update_layout(add);
        const lv_color_t fg=marked?UiColorForeground():UiColorBackground();
        auto* ribbon=SheetVectorIcon(add,SheetGlyph::Bookmark,UiSx(16),fg);
        lv_obj_align_to(ribbon,text,LV_ALIGN_OUT_LEFT_MID,-UiSx(8),0);
    }
    SetSheetBtnEnabled(add,SheetNavigationReady()&&session.BookmarkStore().Error().empty());
    const int groups=std::max<int>(1,(entries.size()+5)/6);
    st.settings.bookmark_group=std::clamp(st.settings.bookmark_group,0,groups-1);
    auto* list=SheetBox(body,width,std::max<int>(1,height-action_h-(groups>1?action_h:0)-4));
    ConfigureSheetScroll(list);lv_obj_set_flex_flow(list,LV_FLEX_FLOW_COLUMN);
    const auto* caption=UiFont(UiFontRole::Caption);
    const int row_h=std::max<int>(UiSy(57),2*caption->line_height+UiSy(7));
    if(entries.empty())Book_ShowMessage(list,LangString_BOOK_BOOKMARKS_EMPTY,Book_ItemFont());
    for(int i=0;i<6;++i){
        const size_t index=st.settings.bookmark_group*6+i;if(index>=entries.size())break;
        const auto& entry=entries[index];
        const bool selected=std::find(st.settings.bookmark_selected.begin(),st.settings.bookmark_selected.end(),entry.id)!=st.settings.bookmark_selected.end();
        const int rw=width-UiSx(8),remove_w=UiSx(42),left=UiSx(26);
        auto* row=SheetBox(list,rw,row_h);
        lv_obj_set_style_border_width(row,1,0);lv_obj_set_style_border_side(row,LV_BORDER_SIDE_BOTTOM,0);lv_obj_set_style_border_color(row,AtelierEdge(),0);
        auto* content=SheetBox(row,rw-remove_w,row_h);
        BindBookmarkContent(content,entry.id);
        lv_obj_set_style_bg_color(content,selected?AtelierMuted():UiColorBackground(),0);lv_obj_set_style_bg_opa(content,LV_OPA_COVER,0);
        lv_obj_set_style_border_width(content,selected?2:0,0);lv_obj_set_style_border_color(content,UiColorForeground(),0);lv_obj_set_style_radius(content,UiSx(8),0);
        auto* mark=SheetVectorIcon(content,SheetGlyph::Bookmark,UiSx(16),UiColorForeground());
        lv_obj_align(mark,LV_ALIGN_LEFT_MID,0,0);
        char title[48];
        if(entry.page>0)std::snprintf(title,sizeof(title),LangString_BOOK_CHAPTER_PAGE_FMT,unsigned(entry.start.chapter+1),unsigned(entry.page+1));
        else std::snprintf(title,sizeof(title),LangString_BOOK_CHAPTER_NUMBER_FMT,unsigned(entry.start.chapter+1));
        auto* heading=SheetLabel(content,title,UiFont(UiFontRole::CaptionEmphasis));
        lv_obj_set_pos(heading,left,UiSy(2));
        auto* label=SheetLabel(content,entry.excerpt.c_str(),caption);
        lv_obj_set_width(label,rw-remove_w-left-UiSx(5));lv_obj_set_height(label,caption->line_height);
        lv_label_set_long_mode(label,LV_LABEL_LONG_DOT);lv_obj_set_pos(label,left,caption->line_height+UiSy(4));
        if(!st.settings.bookmark_multi){
            auto* del=SheetButton(row,FONT_AWESOME_TRASH,remove_w,row_h,BookmarkDeleteOne,static_cast<intptr_t>(entry.id),false,0);
            lv_obj_set_style_border_width(del,0,0);lv_obj_set_pos(del,rw-remove_w,0);
            auto* glyph=lv_obj_get_child(del,0);lv_label_set_text(glyph,FONT_AWESOME_TRASH);
            lv_obj_set_style_text_font(glyph,&font_awesome_30_1,0);lv_obj_center(glyph);
        }
    }
    if(groups>1){
        auto* nav=SheetBox(body,width,action_h);
        char count[24];std::snprintf(count,sizeof(count),"%d / %d",st.settings.bookmark_group+1,groups);
        auto* label=SheetLabel(nav,count,UiFont(UiFontRole::CaptionEmphasis));
        lv_obj_set_width(label,UiSx(90));lv_obj_set_style_text_align(label,LV_TEXT_ALIGN_CENTER,0);lv_obj_center(label);
        auto* prev=AtelierChevron(nav,UiSx(56),action_h,BookmarkActionEvent,kBookmarkPrevious,-1,st.settings.bookmark_group>0);
        auto* next=AtelierChevron(nav,UiSx(56),action_h,BookmarkActionEvent,kBookmarkNext,1,st.settings.bookmark_group+1<groups);
        lv_obj_align_to(prev,label,LV_ALIGN_OUT_LEFT_MID,0,0);lv_obj_align_to(next,label,LV_ALIGN_OUT_RIGHT_MID,0,0);
    }
}

static void BuildSheetDuration(lv_obj_t* body) {
    auto& session = *Book_State().reader.session;
    lv_obj_update_layout(body);
    const int width = lv_obj_get_content_width(body);
    auto* bookmark = SheetButton(body, "", UiSx(34), UiSy(34), BookmarkActionEvent, kBookmarkAdd,
                                 session.CurrentPageBookmarkId() != 0);
    lv_obj_add_flag(bookmark, LV_OBJ_FLAG_FLOATING);
    lv_obj_align(bookmark, LV_ALIGN_TOP_RIGHT, -UiSx(4), 6);
    lv_obj_set_style_radius(bookmark, LV_RADIUS_CIRCLE, 0);
    s_bookmark_button = bookmark;
    s_bookmark_icon = lv_image_create(bookmark);
    lv_image_set_src(s_bookmark_icon, SheetBookmarkIcon());
    lv_obj_set_style_image_recolor_opa(s_bookmark_icon, LV_OPA_COVER, 0);
    lv_obj_set_style_image_recolor(s_bookmark_icon,
                                   session.CurrentPageBookmarkId() ? UiColorBackground() : UiColorForeground(), 0);
    lv_obj_center(s_bookmark_icon);
    lv_obj_clear_flag(s_bookmark_icon, LV_OBJ_FLAG_CLICKABLE);
    const int summary_h = ReadingSummaryHeight();
    auto* row = SheetBox(body, width, summary_h);
    const uint32_t seconds = session.ReadingSeconds();
    char duration[64];
    std::snprintf(duration, sizeof(duration), LangString_BOOK_DURATION_HM_FMT, seconds / 3600, seconds % 3600 / 60);
    char progress[64];
    const int pct = session.ReadingProgressX10();
    std::snprintf(progress, sizeof(progress), "%.2f%%", session.ReadingProgressX10() / 10.0);
    const char* titles[] = {LangString_BOOK_READ_DURATION, LangString_BOOK_READING_PROGRESS};
    const char* values[] = {duration, progress};
    for (int i = 0; i < 2; ++i) {
        auto* column = SheetBox(row, width / 2, summary_h);
        lv_obj_set_pos(column, i * width / 2, 0);
        auto* title = SheetLabel(column, titles[i]);
        lv_obj_align(title, LV_ALIGN_TOP_MID, 0, UiSy(22));
        auto* value = SheetLabel(column, values[i], Book_ItemFont());
        if (i == 0) {
            s_duration_value = value;
        } else {
            s_progress_value = value;
        }
        lv_obj_align(value, LV_ALIGN_BOTTOM_MID, 0, -UiSy(5));
    }
    auto* line = SheetBox(row, 1, UiSy(44));
    lv_obj_set_style_bg_color(line, UiColorForeground(), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    lv_obj_center(line);
    const int controls_h = ReadingProgressControlsHeight();
    auto* controls = SheetBox(body, width, controls_h);
    const bool comic = session.IsPageImagesMode();
    const char* previous_title = comic ? LangString_BOOK_PAGE_PREV : LangString_BOOK_CHAPTER_PREV;
    const char* next_title = comic ? LangString_BOOK_PAGE_NEXT : LangString_BOOK_CHAPTER_NEXT;
    lv_point_t previous_size, next_size;
    lv_text_get_size(&previous_size, previous_title, Book_ItemFont(), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_text_get_size(&next_size, next_title, Book_ItemFont(), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const int chapter_w = std::min<int>(width / 3, std::max(previous_size.x, next_size.x) + 16);
    auto* prev = SheetButton(controls, previous_title, chapter_w, controls_h - UiSy(8), SheetChapter, -1);
    lv_obj_align(prev, LV_ALIGN_LEFT_MID, 0, 0);
    auto* next = SheetButton(controls, next_title, chapter_w, controls_h - UiSy(8), SheetChapter, 1);
    s_chapter_prev = prev;
    s_chapter_next = next;
    lv_obj_align(next, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_border_width(prev, 0, 0);
    lv_obj_set_style_border_width(next, 0, 0);
    auto* slider = SheetSlider(controls, pct, 1000, width - 2 * chapter_w - UiSx(24));
    lv_obj_center(slider);
    s_progress_slider = slider;
    lv_obj_add_event_cb(slider, SheetSeek, LV_EVENT_RELEASED, nullptr);
    const bool ready = SheetNavigationReady();
    SetSheetBtnEnabled(prev, ready && (comic ? session.HasPrevPage() : session.CurrentTocIndex() > 0));
    SetSheetBtnEnabled(next,
                       ready && (comic ? session.HasNextPage() : session.CurrentTocIndex() + 1 < session.TocCount()));
    if (!ready) {
        lv_obj_add_state(slider, LV_STATE_DISABLED);
    }
}

static void SetLiveSheetButton(lv_obj_t* button, bool active) {
    const bool was_active = lv_color_eq(lv_obj_get_style_bg_color(button, LV_PART_MAIN), UiColorForeground());
    if (was_active == active) {
        return;
    }
    lv_obj_set_style_bg_color(button, active ? UiColorForeground() : UiColorBackground(), 0);
    auto* label = lv_obj_get_child(button, 0);
    if (label) {
        ScreenFitLabel(label, std::max<int>(1, lv_obj_get_width(button) - 12), lv_obj_get_height(button) - 6,
                       active ? UiFont(UiFontRole::Emphasis) : Book_ItemFont());
        lv_obj_center(label);
        lv_obj_set_style_text_color(label, active ? UiColorBackground() : UiColorForeground(), 0);
    }
    if (active) {
        EpdRequestBlackEqualization();
    }
}

static void UpdateReadingSheetTabSelection(int previous, int selected) {
    if (!s_tab_nav || previous == selected) return;
    // Only the previous and newly active tabs change; leave other objects untouched.
    for (int i : {previous, selected}) {
        if (i < 0 || i >= 4) continue;
        auto* button = lv_obj_get_child(s_tab_nav, i);
        if (!button) continue;
        auto* chip = lv_obj_get_child(button, 0);
        if (!chip) continue;
        const bool active = i == selected;
        lv_obj_set_style_bg_opa(chip, active ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        SheetIconColor(lv_obj_get_child(chip, 0), active ? UiColorBackground() : UiColorForeground());
    }
}

// Monoleaf: the contents, the fonts and the first page of the settings are built once while the menu is open. Another tab
// only hides them, and coming back marks what has changed. The other pages are built as before: what is on them changes
// with every visit. Closing the menu or turning the screen deletes the sheet, and all that is kept with it.
struct KeptSheetTab {
    lv_obj_t *header = nullptr, *body = nullptr, *scroll = nullptr;
    int sheet_height = 0, body_height = 0;
    std::vector<BookSettingsSheetSheetBinding> bindings;
    // contents
    BookSettingsSheetSheetPageGesture toc_pages;
    lv_obj_t *toc_list = nullptr, *toc_previous = nullptr, *toc_next = nullptr, *toc_label = nullptr;
    std::vector<lv_obj_t*> toc_rows;
    int toc_count = 0, toc_items = 0;
    bool toc_home = false, toc_building = false;
    // fonts
    BookSettingsSheetSheetPageGesture font_pages;
#if METALIO_MINIMAL_UI
    AtelierFontCards font_cards;
#endif
    std::vector<ReadFontEntry> fonts;  // what the cards were made from
    int font_page = 0;
    std::string font_file;
};
static std::array<KeptSheetTab, 3> s_kept_tabs;
static bool s_shown_again = false;  // the last page of the sheet was not built

static int KeptTabSlot(int tab, int settings_page) {
    if (tab == 1) {
        return METALIO_MINIMAL_UI ? 1 : -1;
    }
    return tab == 0 ? 0 : tab == 3 && settings_page == kSettingsHome ? 2 : -1;
}

static void OnKeptTabDeleted(lv_event_t* event) {
    for (auto& kept : s_kept_tabs) {
        if (kept.body == lv_event_get_target(event)) {
            kept = {};
        }
    }
}

static bool IsKeptTab(const lv_obj_t* object) {
    return std::any_of(s_kept_tabs.begin(), s_kept_tabs.end(),
                       [object](const auto& kept) { return object == kept.header || object == kept.body; });
}

// The sheet goes over to another page: the one it shows stays, hidden. Its widgets are not the live ones from here on.
static void KeepSheetTab() try {
    const auto& settings = Book_State().settings;
    const int slot = KeptTabSlot(s_live_tab, s_live_settings_page);
    if (slot < 0 || slot == KeptTabSlot(settings.reader_tab, settings.reader_settings_page) || s_kept_tabs[slot].body ||
        !s_live_header || !s_live_body || s_live_body != settings.reader_sheet_body || !s_numeric_rows.empty() ||
        !s_switch_rows.empty()) {
        return;
    }
    KeptSheetTab kept;
    if (slot == 0) {
        if (s_toc_rows.empty()) {
            return;
        }
        kept.toc_rows = s_toc_rows;
    }
#if METALIO_MINIMAL_UI
    if (slot == 1) {
        if (!s_font_cards.list || s_live_font_revision != settings.font_list_revision) {
            return;
        }
        kept.font_cards = s_font_cards;
        kept.fonts = settings.font_entries;
        kept.font_page = settings.font_list_page;
        kept.font_file = s_live_font_file;
    }
#endif
    kept.bindings = s_sheet_bindings;
    kept.header = s_live_header;
    kept.body = s_live_body;
    kept.scroll = settings.reader_sheet_scroll;
    kept.sheet_height = lv_obj_get_style_height(settings.settings_sheet, LV_PART_MAIN);
    kept.body_height = s_settings_body_height;
    kept.toc_pages = s_toc_pages;
    kept.toc_list = s_toc_list;
    kept.toc_previous = s_toc_previous;
    kept.toc_next = s_toc_next;
    kept.toc_label = s_toc_page_label;
    kept.toc_count = s_toc_count;
    kept.toc_items = s_toc_items;
    kept.toc_home = s_toc_home;
    kept.toc_building = s_toc_building;
    kept.font_pages = s_font_pages;
    s_kept_tabs[slot] = std::move(kept);
    lv_obj_add_event_cb(s_live_body, OnKeptTabDeleted, LV_EVENT_DELETE, nullptr);
    lv_obj_add_flag(s_live_header, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_live_body, LV_OBJ_FLAG_HIDDEN);
} catch (const std::bad_alloc&) {
    // it is built again next time
}

static bool SameFonts(const KeptSheetTab& kept) {
    const auto& settings = Book_State().settings;
    return !settings.font_scan_loading && !settings.font_scan_failed && settings.font_list_page == kept.font_page &&
           std::equal(kept.fonts.begin(), kept.fonts.end(), settings.font_entries.begin(), settings.font_entries.end(),
                      [](const auto& a, const auto& b) { return a.file == b.file && a.size_px == b.size_px; });
}

// The page that is asked for, when it is still there and right. What does not fit any more is deleted here.
static bool ShowKeptTab() {
    auto& st = Book_State();
    const int slot = KeptTabSlot(st.settings.reader_tab, st.settings.reader_settings_page);
    if (slot < 0 || !s_kept_tabs[slot].body) {
        return false;
    }
    auto kept = std::exchange(s_kept_tabs[slot], KeptSheetTab{});
    lv_obj_remove_event_cb(kept.body, OnKeptTabDeleted);
    lv_obj_remove_flag(kept.header, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(kept.body, LV_OBJ_FLAG_HIDDEN);
    s_live_header = kept.header;
    s_live_body = st.settings.reader_sheet_body = kept.body;
    s_live_tab = st.settings.reader_tab;
    s_live_settings_page = st.settings.reader_settings_page;
    st.settings.reader_sheet_scroll = kept.scroll;
    s_settings_body_height = kept.body_height;
    s_sheet_bindings.swap(kept.bindings);
    s_toc_pages = kept.toc_pages;
    s_toc_list = kept.toc_list;
    s_toc_previous = kept.toc_previous;
    s_toc_next = kept.toc_next;
    s_toc_page_label = kept.toc_label;
    s_toc_rows.swap(kept.toc_rows);
    s_toc_count = kept.toc_count;
    s_toc_items = kept.toc_items;
    s_toc_home = kept.toc_home;
    s_toc_building = kept.toc_building;
    s_font_pages = kept.font_pages;
    bool right = kept.sheet_height == lv_obj_get_style_height(st.settings.settings_sheet, LV_PART_MAIN);
    if (slot == 0) {
        right = right && s_toc_building == st.reader.session->LiveRelayoutPending();
    }
#if METALIO_MINIMAL_UI
    if (slot == 1) {
        s_font_cards = std::move(kept.font_cards);
        s_live_font_file = kept.font_file;
        s_live_font_revision = st.settings.font_list_revision;
        right = right && SameFonts(kept);
    }
#endif
    if (!right || !RefreshReadingSheetInPlace()) {
        ClearSettingsSheetWidgetRefs();
        lv_obj_delete(kept.header);
        lv_obj_delete(kept.body);
        return false;
    }
    if (slot == 0) {
        ScrollTocToCurrent();
    }
#if METALIO_MINIMAL_UI
    if (slot == 1) {
        ReadFontListShown();
        const auto& files = s_font_cards.files;
        const auto used = std::find(files.begin(), files.end(), std::string(BookReaderPrefsFontFile()));
        if (st.settings.reader_scroll[1] < 0 && used != files.end()) {
            st.settings.reader_scroll[1] =
                static_cast<int>(used - files.begin()) / s_font_cards.columns * s_font_cards.pitch;
        }
    }
#endif
    return true;
}

static void BuildReadingBottomSheet() {
    auto& st = Book_State();
    auto* sheet = st.settings.settings_sheet;
    if (!sheet || !lv_obj_is_valid(sheet) || !st.reader.session) {
        return;
    }
    const int64_t guard_us = esp_timer_get_time();
    FlashCacheGuard display_guard;
    frame_hold::LogWait("BookSheet", esp_timer_get_time() - guard_us);
    if (st.settings.bookmark_ui_path != st.reader.session->Info().path) {
        ResetBookmarkSelection();
        st.settings.bookmark_group = 0;
        st.settings.reader_scroll[2] = 0;
        st.settings.bookmark_ui_path = st.reader.session->Info().path;
    }
    CancelBookDetails();
    const int previous_tab = s_live_tab;
    const bool bookmark_multi = st.settings.reader_tab == 2 && st.settings.bookmark_multi;
    const bool font_multi = st.settings.reader_tab == 1 && (st.settings.font_multi || st.ttf.ttf_multi);
    const int nav_h = ReadingSheetNavReserve();
    const bool reuse_tabs = !bookmark_multi && !font_multi && s_tab_nav && lv_obj_get_parent(s_tab_nav) == sheet &&
                            s_live_width == LV_HOR_RES && s_live_height == LV_VER_RES &&
                            lv_obj_get_style_height(s_tab_nav, LV_PART_MAIN) == nav_h;
    if (!reuse_tabs || previous_tab != st.settings.reader_tab ||
        s_live_settings_page != st.settings.reader_settings_page) {
        s_settings_body_height = 0;
    }
    if (reuse_tabs) {
        KeepSheetTab();
    }
    ClearSettingsSheetWidgetRefs();
    if (reuse_tabs) {
        for (int i = static_cast<int>(lv_obj_get_child_count(sheet)) - 1; i >= 0; --i) {
            auto* child = lv_obj_get_child(sheet, i);
            if (child != s_tab_nav && !IsKeptTab(child)) {
                lv_obj_delete(child);
            }
        }
    } else {
        lv_obj_clean(sheet);
        lv_obj_remove_style_all(sheet);
        lv_obj_set_style_bg_color(sheet, UiColorBackground(), 0);
        lv_obj_set_style_bg_opa(sheet, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(sheet, kReadingCardBorderWidth, 0);
        lv_obj_set_style_border_color(sheet, UiColorForeground(), 0);
        lv_obj_set_style_border_post(sheet, true, 0);
        Book_DisableScroll(sheet);
        lv_obj_add_flag(sheet, LV_OBJ_FLAG_CLICKABLE);
    }
    // Match the UI AA preference without overriding explicit image/icon roles in child widgets.
    EpdSetContentRole(sheet, MonoleafUiAntialias() ? EpdContentRole::ApplicationImage : EpdContentRole::Monochrome);
    s_sheet_bindings.reserve(40);
    st.settings.reader_sheet_cover.Reset();
    ResizeReadingBottomSheet();
    lv_obj_update_layout(sheet);
    const int sheet_width = lv_obj_get_content_width(sheet);
    const bool duration = st.settings.reader_tab == kDurationTab;
    const int header_h = ReadingSheetTabHeaderHeight();
    const bool shown_again = s_shown_again = reuse_tabs && ShowKeptTab();
    lv_obj_t* header = shown_again ? s_live_header : nullptr;
    if (!duration && !shown_again) {
        header = SheetBox(sheet, sheet_width, header_h);
        const char* titles[] = {LangString_BOOK_TOC, LangString_BOOK_FONT_SELECT, LangString_BOOK_BOOKMARKS,
                                LangString_BOOK_READING_SETTINGS};
        char font_selection[32];
        const bool tap_pick =
            st.settings.reader_tab == 3 && st.settings.reader_settings_page == kSettingsTapZones && TapZonePickOpen();
        const char* header_title = tap_pick ? LangString_BOOK_TAP_ZONES_PICK
                                   : st.settings.reader_tab == 3
                                       ? SettingsPageTitle(st.settings.reader_settings_page)
                                       : titles[st.settings.reader_tab];
        if (st.settings.reader_tab == 1 && st.settings.font_multi) {
            std::snprintf(font_selection, sizeof(font_selection), LangString_BOOK_SELECTED_FMT, FontSelectedCount());
            header_title = font_selection;
        }
        lv_event_cb_t reset = nullptr;
        if ((st.settings.reader_tab == 1 && !st.settings.font_multi) ||
            (st.settings.reader_tab == 3 && st.settings.reader_settings_page == kAtelierAdvanced)) {
            reset = SettingsReset;
        } else if (st.settings.reader_tab == 3 && st.settings.reader_settings_page == kSettingsTapZones && !tap_pick) {
            reset = OnTapZoneReset;
        }
        const bool simple=!font_multi&&!bookmark_multi&&(st.settings.reader_tab!=3||st.settings.reader_settings_page==kSettingsHome);
        if(simple){
            auto* close=SheetButton(header,"",UiSx(50),header_h,SettingsBack,0,false,0);
            lv_obj_set_style_border_width(close,0,0);lv_obj_align(close,LV_ALIGN_RIGHT_MID,0,0);
            static const lv_point_precise_t chevron[]={{0,0},{10,8},{20,0}};
            auto* arrow=lv_line_create(close);lv_line_set_points(arrow,chevron,3);
            lv_obj_set_style_line_width(arrow,3,0);lv_obj_set_style_line_color(arrow,UiColorForeground(),0);
            lv_obj_clear_flag(arrow,LV_OBJ_FLAG_CLICKABLE);lv_obj_center(arrow);
            auto* grip=SheetBox(header,UiSx(48),UiSy(3));
            lv_obj_set_style_bg_color(grip,UiColorForeground(),0);lv_obj_set_style_bg_opa(grip,LV_OPA_COVER,0);lv_obj_center(grip);
        }else BuildReadingSheetHeader(header,header_title,SettingsBack,
                                 st.settings.reader_tab == 3 && st.settings.reader_settings_page != kSettingsHome,reset);
        if (st.settings.reader_tab == 2 && st.settings.bookmark_multi) {
            char count[32];
            std::snprintf(count, sizeof(count), LangString_BOOK_SELECTED_ITEMS_FMT,
                          static_cast<unsigned>(st.settings.bookmark_selected.size()));
            auto* label = SheetLabel(header, count, Book_ListFont());
            lv_obj_set_style_bg_color(label, UiColorBackground(), 0);
            lv_obj_set_style_bg_opa(label, LV_OPA_COVER, 0);
            lv_obj_center(label);
        }
    }
    lv_obj_update_layout(sheet);
    auto* body = shown_again ? s_live_body
                             : SheetBox(sheet, sheet_width,
                                        std::max<int>(1, lv_obj_get_content_height(sheet) - header_h - nav_h));
    st.settings.reader_sheet_body = body;
    if (!shown_again) {
        lv_obj_set_pos(body, 0, header_h);
        lv_obj_set_style_pad_hor(body, UiSx(16), 0);
        lv_obj_set_style_pad_ver(body, ReadingSheetBodyPadding(), 0);
        lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(body, 0, 0);
    }
    if (st.settings.reader_tab == kDurationTab) {
        ConfigureSheetScroll(body);
    }
    if (duration) {
        lv_obj_set_scrollbar_mode(body, LV_SCROLLBAR_MODE_OFF);
    }
    lv_obj_update_layout(body);
    if (shown_again) {
        // it is all there
    } else if (st.settings.reader_tab == 0) {
        BuildSheetToc(body);
    } else if (st.settings.reader_tab == 1) {
        BuildSheetFonts(body);
    } else if (st.settings.reader_tab == kDurationTab) {
        BuildSheetDuration(body);
    } else if (st.settings.reader_tab == 2) {
        BuildSheetBookmarks(body);
    } else {
        BuildSheetSettings(body);
        lv_obj_set_height(body, LV_SIZE_CONTENT);
        lv_obj_update_layout(body);
        s_settings_body_height = lv_obj_get_height(body);
        ResizeReadingBottomSheet();
        lv_obj_update_layout(sheet);
        const int available = std::max<int>(1, lv_obj_get_content_height(sheet) - header_h - nav_h);
        lv_obj_set_height(body, available);
        if (s_settings_body_height <= available) {
            Book_DisableScroll(body);
            lv_obj_set_scrollbar_mode(body, LV_SCROLLBAR_MODE_OFF);
        }
    }
    auto* nav = s_tab_nav;
    if (!reuse_tabs) {
        nav = SheetBox(sheet, sheet_width, nav_h);
        lv_obj_align(nav, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_set_style_border_side(nav, LV_BORDER_SIDE_TOP, 0);
        lv_obj_set_style_border_width(nav, kReadingCardBorderWidth, 0);
        lv_obj_set_style_border_color(nav, UiColorForeground(), 0);
    }
    const int bottom_gap = LV_HOR_RES > LV_VER_RES ? 8 : UiSy(10); // 导航控件与内容区底边的间距
    if (reuse_tabs) {
        UpdateReadingSheetTabSelection(previous_tab, st.settings.reader_tab);
    } else if (bookmark_multi) {
        const char* actions[] = {LangString_COMMON_CANCEL, LangString_COMMON_SELECT_ALL, LangString_COMMON_REMOVE};
        const BookSettingsSheetBookmarkAction codes[] = {kBookmarkCancel, kBookmarkAll, kBookmarkRemove};
        for (int i = 0; i < 3; ++i) {
            auto* button = SheetButton(nav, actions[i], sheet_width / 3 - UiSx(16),
                                       std::min<int>(UiSy(34), nav_h - bottom_gap - 6), BookmarkActionEvent, codes[i]);
            lv_obj_set_pos(button, sheet_width * i / 3 + UiSx(8), UiSy(16));
            if (i == 2) {
                SetSheetBtnEnabled(button, !st.settings.bookmark_selected.empty());
            }
        }
    } else if (font_multi) {
        const bool ttf_multi = st.ttf.ttf_multi;
        const char* actions[] = {LangString_COMMON_CANCEL, LangString_COMMON_SELECT_ALL, LangString_COMMON_REMOVE};
        const lv_event_cb_t callbacks[] = {ttf_multi ? OnTtfMultiCancel : OnFontMultiCancel,
                                           ttf_multi ? OnTtfMultiSelectAll : OnFontMultiSelectAll,
                                           ttf_multi ? OnTtfMultiRemove : OnFontMultiRemove};
        for (int i = 0; i < 3; ++i) {
            auto* button = SheetButton(nav, actions[i], sheet_width / 3 - UiSx(16),
                                       std::min<int>(UiSy(34), nav_h - bottom_gap - 6), callbacks[i]);
            lv_obj_set_pos(button, sheet_width * i / 3 + UiSx(8), UiSy(16));
            if (i == 2) {
                SetSheetBtnEnabled(button, (ttf_multi ? TtfSelectedCount() : FontSelectedCount()) > 0 &&
                                               (ttf_multi || !ReaderWorkersBusy()));
            }
        }
    } else {
        s_tab_nav = nav;
        lv_obj_add_event_cb(
            nav,
            [](lv_event_t* event) {
                if (lv_event_get_target(event) == s_tab_nav) {
                    s_tab_nav = s_tab_selection = nullptr;
                }
            },
            LV_EVENT_DELETE, nullptr);
        // Icon-only tabs; the active one sits on a black rounded square.
        const SheetGlyph glyphs[]={SheetGlyph::Contents,SheetGlyph::Fonts,SheetGlyph::Bookmark,SheetGlyph::Settings};
        const auto geometry = book_sheet_glyphs::FitToolbar(
            sheet_width / 4, nav_h, UiSx(56), UiSx(32), UiSx(18), UiSy(6), UiSy(10));
        const int normal_edge = std::min<int>(geometry.edge, UiSx(28));
        for(int i=0;i<4;++i){
            auto* btn=SheetBox(nav,sheet_width/4,nav_h-4);lv_obj_set_pos(btn,i*sheet_width/4,2);
            lv_obj_add_flag(btn,LV_OBJ_FLAG_CLICKABLE);HapticAttachClick(btn);
            lv_obj_add_event_cb(btn,SheetTabEvent,LV_EVENT_CLICKED,reinterpret_cast<void*>(static_cast<intptr_t>(i)));
            auto* chip=SheetBox(btn,geometry.chip_width,geometry.cell);
            lv_obj_center(chip);
            lv_obj_set_style_radius(chip,UiSx(12),0);
            lv_obj_set_style_bg_color(chip,UiColorForeground(),0);
            const bool active=st.settings.reader_tab==i;
            lv_obj_set_style_bg_opa(chip,active?LV_OPA_COVER:LV_OPA_TRANSP,0);
            const lv_color_t fg=active?UiColorBackground():UiColorForeground();
            // Aa and the narrow ribbon need more optical area than the list/sliders.
            const int edge = (glyphs[i] == SheetGlyph::Fonts || glyphs[i] == SheetGlyph::Bookmark)
                ? geometry.edge : normal_edge;
            auto* icon=SheetVectorIcon(chip,glyphs[i],edge,fg);
            lv_obj_center(icon);
        }
    }
    lv_obj_update_layout(body);
    if (st.settings.reader_sheet_scroll) {
        int offset = st.settings.reader_scroll[st.settings.reader_tab];
        const auto& pages = st.settings.reader_tab == 1 ? s_font_pages : s_toc_pages;
        if (pages.list == st.settings.reader_sheet_scroll) {
            offset = std::clamp(std::max(0, offset) / pages.stride, 0, pages.pages - 1) * pages.stride;
        }
        lv_obj_scroll_to_y(st.settings.reader_sheet_scroll, offset, LV_ANIM_OFF);
        if (st.settings.reader_tab == 0 || st.settings.reader_tab == 1) {
            lv_obj_send_event(st.settings.reader_sheet_scroll, LV_EVENT_SCROLL, nullptr);
        }
    }
    s_live_header = header;
    s_live_body = body;
    s_live_tab = st.settings.reader_tab;
    s_live_width = LV_HOR_RES;
    s_live_height = LV_VER_RES;
    s_live_settings_page = st.settings.reader_settings_page;
    if (st.ttf.ttf_mode != BookUiState::TtfMode::kNone) {
        TtfEnsurePanel();
    }
    if (st.reader.read_chrome == BookUiState::ReadChrome::kSettings) {
        SetReadStatusVisible(true);
    }
}

bool DeferComicTextSetting() {
    if (!ReaderPageImagesHint()) {
        return false;
    }
    ScreenShowToast(LangString_BOOK_COMIC_SETTING_SAVED);
    return true;
}

void RebuildSettingsSheet() {
    if (Book_State().reader.standby_paused || SheetWaitsForBook()) {
        return;
    }
    const int64_t started_us = esp_timer_get_time();
    const auto& reader = Book_State().reader;
    auto* sheet = Book_State().settings.settings_sheet;
    if (sheet && lv_obj_is_valid(sheet)) {
        // A sheet that stays where it was is drawn again itself; one that moves or brings the status bar uncovers the page.
        const auto place = [&] {
            lv_area_t area;
            lv_obj_get_coords(sheet, &area);
            const bool status = reader.status_overlay && lv_obj_is_visible(reader.status_overlay);
            return std::array<int, 5>{static_cast<int>(area.x1), static_cast<int>(area.y1), static_cast<int>(area.x2),
                                      static_cast<int>(area.y2), status};
        };
        const auto before = place();
        QuietBuild quiet(sheet);
        BuildReadingBottomSheet();
        lv_obj_update_layout(sheet);
        quiet.Changed(place() == before ? sheet : lv_obj_get_screen(sheet));
    }
    const int64_t built_us = esp_timer_get_time();
    ESP_LOGI("BookSheet", "perf build tab=%d page=%d ms=%d kept=%d", Book_State().settings.reader_tab,
             Book_State().settings.reader_settings_page, static_cast<int>((built_us - started_us) / 1000),
             s_shown_again ? 1 : 0);
    // Monoleaf: the whole sheet is there: nothing is coming that its first picture should wait for.
    if (!frame_hold::Active()) {
        frame_hold::SetWhole(true);
    }
    s_sheet_from_us = started_us;
    s_sheet_picture.Bind(Book_State().settings.settings_sheet, {}, true);
    s_sheet_picture.DeferDetails(LogSheetSeen);
}

void ResizeReadingBottomSheet() {
    auto& st = Book_State();
    auto* sheet = st.settings.settings_sheet;
    if (!sheet || !lv_obj_is_valid(sheet)) {
        return;
    }
    const bool compact = st.settings.reader_tab == kDurationTab;
    const bool full = st.settings.reader_tab == 3 && st.settings.reader_settings_page != kSettingsHome;
    const int header_h = ReadingSheetTabHeaderHeight();
    const int nav_h = ReadingSheetNavReserve();
    int desired = compact ? ReadingSummaryHeight() + ReadingProgressControlsHeight() + 2 * ReadingSheetBodyPadding() +
                                nav_h + 2 * kReadingCardBorderWidth
                  : full  ? LV_VER_RES
                  : st.settings.reader_tab == 3
                      ? header_h + (s_settings_body_height > 0 ? s_settings_body_height : LV_VER_RES) + nav_h +
                            2 * kReadingCardBorderWidth
                      : UiSy(430);
    const bool standard=st.settings.reader_tab>=0&&st.settings.reader_tab<=3&&!full&&!st.settings.font_multi&&!st.settings.bookmark_multi&&!st.ttf.ttf_multi;
    // Monoleaf 1.4.2: only the font tab stays a half sheet (to watch the text change);
    // contents, bookmarks and settings use the whole screen.
    // 1.7.9: in portrait it is higher by the Weight row, so that the list of fonts keeps its place.
    if(standard) desired=st.settings.reader_tab!=1?LV_VER_RES
                         :LV_HOR_RES>LV_VER_RES?LV_VER_RES*72/100:LV_VER_RES/2+AtelierSliderHeight()+UiSy(8);
    else if(st.settings.reader_tab==1||st.settings.reader_tab==2) desired=LV_VER_RES;
    const int limit = compact ? LV_VER_RES * 3 / 5
                      : full || st.settings.reader_tab == 1
                          ? LV_VER_RES
                          : LV_VER_RES - (st.reader.status_h > 0 ? st.reader.status_h : 40);
    const int status_h = st.reader.status_h > 0 ? st.reader.status_h : 40;
    const int available = std::max<int>(1, LV_VER_RES - status_h);
    const int height = std::min<int>(desired, std::min(limit, available));
    // Monoleaf: the sheet reaches the edges of the screen, with the same room for what is on it, and has no round corners when
    // it has the whole height. LVGL then knows that nothing behind it can be seen; before, the page of the book was drawn
    // first, in every picture of the sheet, and covered. Nothing on the sheet reaches into a corner, so none has to be cut off
    // either. The Fonts sheet lets the page be seen above it: there this holds below its corners.
    const bool covers = height == available;
    const int side = kReadingCardSideInset;
    if (lv_obj_get_style_pad_left(sheet, LV_PART_MAIN) != side || lv_obj_get_style_pad_right(sheet, LV_PART_MAIN) != side) {
        lv_obj_set_style_pad_hor(sheet, side, 0);
    }
    const int radius = covers ? 0 : UiSx(12);
    if (lv_obj_get_style_radius(sheet, LV_PART_MAIN) != radius) {
        lv_obj_set_style_radius(sheet, radius, 0);
    }
    const int width = LV_HOR_RES;
    if (lv_obj_get_style_width(sheet, LV_PART_MAIN) != width || lv_obj_get_style_height(sheet, LV_PART_MAIN) != height) {
        lv_obj_set_size(sheet, width, height);
    }
    const auto border = covers ? LV_BORDER_SIDE_NONE : LV_BORDER_SIDE_TOP;
    if (lv_obj_get_style_border_side(sheet, LV_PART_MAIN) != border) {
        lv_obj_set_style_border_side(sheet, border, 0);
    }
    if (lv_obj_get_style_align(sheet, LV_PART_MAIN) != LV_ALIGN_BOTTOM_MID) {
        lv_obj_align(sheet, LV_ALIGN_BOTTOM_MID, 0, 0);
    }
}

void SelectReadingSheetTab(int tab) {
    if (tab < 0 || tab > 3) {
        return;
    }
    const auto& settings = Book_State().settings;
    if (tab != 1 && !(tab == 3 && settings.reader_settings_page != kSettingsHome) && tab == settings.reader_tab &&
        s_live_tab == tab && s_live_body && s_live_body == settings.reader_sheet_body && lv_obj_is_valid(s_live_body) &&
        s_live_width == LV_HOR_RES && s_live_height == LV_VER_RES) {
        return;
    }
    if (!Book_State().reader.standby_paused && settings.settings_sheet && lv_obj_is_visible(settings.settings_sheet)) {
        EpdRequestContentChange();
        // Do not clean on every tap. Normal DU updates and periodic ghost
        // cleanup are handled by the display worker.
    }
    if (tab != 2) {
        ResetBookmarkSelection();
    }
    TtfPanelClose();
    Book_State().tap.tap_zone_pick_cell = -1;
    Book_State().settings.reader_tab = tab;
    if (tab == 3) {
        Book_State().settings.reader_settings_page = kSettingsHome;
    }
    if (tab == 1) {
        StartReadFontScan(true);
    } else {
        LeaveReadFontList();
    }
    if (tab == 0 || tab == 1) {
        Book_State().settings.reader_scroll[tab] = -1;
    }
    RebuildSettingsSheet();
    if (tab != 1) {
        PrepareReadFontList();
    }
}

bool CancelBookmarkMultiSelection() {
    if (!Book_State().settings.bookmark_multi) {
        return false;
    }
    ResetBookmarkSelection();
    RequestSettingsSheetPaint();
    return true;
}

void ResetBookmarkSelection() {
    Book_State().settings.bookmark_multi = false;
    Book_State().settings.bookmark_selected.clear();
}

bool BookmarkMessageVisible() {
    return s_bookmark_message != nullptr;
}

bool CloseBookmarkMessage() {
    if (!s_bookmark_message) {
        return false;
    }
    auto* box = s_bookmark_message;
    s_bookmark_message = nullptr;
    lv_msgbox_close(box);
    return true;
}

lv_obj_t* MakeSheetIconBtn(lv_obj_t* parent, const char* txt, lv_event_cb_t cb, bool enabled) {
    lv_obj_t* btn = lv_obj_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_set_size(btn, kSheetIconBtn, kSheetIconBtn);
    lv_obj_set_style_bg_color(btn, UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(btn, kSheetBorderW, 0);
    lv_obj_set_style_border_color(btn, UiColorForeground(), 0);
    lv_obj_set_style_radius(btn, kSheetIconBtn / 2, 0);
    Book_DisableScroll(btn);
    // 始终挂事件，原地 SetSheetBtnEnabled 切换可点态（勿依赖重建）
    HapticAttachClick(btn);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_add_event_cb(btn, [](lv_event_t* ev) { lv_event_stop_bubbling(ev); }, LV_EVENT_CLICKED, nullptr);
    SetSheetBtnEnabled(btn, enabled);
    lv_obj_t* lbl = lv_label_create(btn);
    lv_label_set_text(lbl, txt);
    lv_obj_set_style_text_font(lbl, Book_ListFont(), 0);
    lv_obj_center(lbl);
    lv_obj_clear_flag(lbl, LV_OBJ_FLAG_CLICKABLE);
    return btn;
}

static void ApplyInformationGeometry(const lv_area_t& previous_area) {
    RequestSettingsSheetPaint();
    SyncFooterClockTimer();
    const auto area = ReadContentArea();
    if (area.y1 != previous_area.y1 || area.y2 != previous_area.y2) {
        if (Book_State().reader.layout_debounce_timer != nullptr) {
            FlushLayoutDebounce();
        } else {
            ApplyReaderLayoutLive(false);
        }
        return;
    }
    ApplyReaderChromeSize();
    UpdateReadFooter();
}

static int ReadingPreset(){
    const int mask=BookReaderPrefsFooterMask(),layout=BookReaderPrefsFooterLayout();
    if(layout==kBookReaderFooterBottom){
        if(mask==(kBookReaderFooterPages|kBookReaderFooterPercent))return 0;
        if(mask==0)return 1;
        if(mask==(kBookReaderFooterTitle|kBookReaderFooterPages|kBookReaderFooterPercent))return 3;
    }
    if(layout==kBookReaderFooterSplit&&mask==kBookReaderFooterAll)return 2;
    return -1;
}
static void OnReadingPreset(lv_event_t* event){
    lv_event_stop_bubbling(event);
    const int preset=static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
    if(preset<0||preset>3||preset==ReadingPreset())return;
    const auto area=ReadContentArea();
    const int masks[]={kBookReaderFooterPages|kBookReaderFooterPercent,0,kBookReaderFooterAll,
                       kBookReaderFooterTitle|kBookReaderFooterPages|kBookReaderFooterPercent};
    BookReaderPrefsSetFooterMask(masks[preset]);
    BookReaderPrefsSetFooterLayout(preset==2?kBookReaderFooterSplit:kBookReaderFooterBottom);
    ApplyInformationGeometry(area);
}
static void OnSheetFooterLayout(lv_event_t* event) {
    lv_event_stop_bubbling(event);
    const int layout = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
    if (layout == kBookReaderFooterCustom) {
        Book_State().settings.reader_settings_page = kSettingsFooterCustom;
        Book_State().settings.reader_scroll[3] = 0;
        s_custom_footer_draft = BookReaderPrefsFooterPositions();
        s_custom_footer_selected = -1;
        RebuildSettingsSheet();
        return;
    }
    if (layout == BookReaderPrefsFooterLayout()) {
        return;
    }
    const auto area = ReadContentArea();
    BookReaderPrefsSetFooterLayout(layout);
    ApplyInformationGeometry(area);
}

void OnSheetFooterBitToggle(lv_event_t* e) {
    lv_event_stop_bubbling(e);
    const int bit = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    const auto area = ReadContentArea();
    BookReaderPrefsToggleFooterBit(bit);
    ApplyInformationGeometry(area);
}

void OnSheetUnderlineMode(lv_event_t* e) {
    lv_event_stop_bubbling(e);
    const int mode = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if (mode < 0 || mode >= kBookReaderUnderlineModeCount) {
        return;
    }
    const int current = BookReaderPrefsUnderlineMode();
    const int next = mode;
    if (next == current) {
        return;
    }
    BookReaderPrefsSetUnderlineMode(next);
    RequestSettingsSheetPaint();
    if (DeferComicTextSetting()) {
        return;
    }
    CancelReaderPageWork();
    RequestRenderReaderPage();
}

void OnSheetOrientMode(lv_event_t* e) {
    lv_event_stop_bubbling(e);
    if (Book_State().reader.opening.load()) {
        return;
    }
    const int mode = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if (mode < kBookReaderOrientAuto || mode >= kBookReaderOrientCount) {
        return;
    }
    if (BookReaderPrefsOrient() == mode) {
        return;
    }
    BookReaderPrefsSetOrient(mode);
    SyncReaderAutoOrient();
    if (mode == kBookReaderOrientAuto || mode == DisplayUiGetOrient()) {
        RequestSettingsSheetPaint();
    } else {
        ApplyReaderOrient(mode);
    }
}

int ReadingSheetNavReserve() {
    return SheetNavHeight() + 4;
}

bool RefreshReadingSheetInPlace() {
    auto& st = Book_State();
    if (!s_live_body || s_live_body != st.settings.reader_sheet_body || !lv_obj_is_valid(s_live_body) ||
        s_live_tab != st.settings.reader_tab || s_live_width != LV_HOR_RES || s_live_height != LV_VER_RES) {
        return false;
    }
    if (s_live_tab == 3 && s_live_settings_page != st.settings.reader_settings_page) {
        return false;
    }
    if (s_live_tab == 3 && st.settings.reader_settings_page == kSettingsFooterCustom) {
        RefreshFooterCustom();
        return true;
    }
    if (NumericAdjustmentActive()) {
        s_numeric_refresh_pending = true;
        return true;
    }
    if (s_live_tab == 1) {
        return RefreshSheetFontControls();
    }
    if (s_live_tab != 0 && s_live_tab != 3 && s_live_tab != kDurationTab) {
        return false;
    }
    if (s_live_tab == 3 &&
        (st.settings.reader_settings_page == kSettingsWriting ||
         st.settings.reader_settings_page == kSettingsTapZones)) {
        return false;
    }
    if (s_live_tab == 0) {
        if (!st.reader.session || !s_toc_count || st.reader.session->TocCount() != s_toc_count ||
            st.reader.session->TocStartsAfterFirstPage() != s_toc_home) {
            return false;
        }
        s_toc_first = -1;
        BindTocRows();
        return true;
    }
    if (s_live_tab == 3 && st.settings.reader_settings_page == kSettingsHome) {
        for (const int option : {static_cast<int>(BookTextOption::LineGap), kAtelierMarginSlider}) {
            auto* row = AtelierLiveRow(option);
            if (row && !lv_slider_is_dragged(lv_obj_get_child(row, 2))) {
                AtelierSyncRow(row, option, AtelierValue(option));
            }
        }
    }
    RefreshSwitchRows();
    for (auto& row : s_numeric_rows) {
        if (row.option >= static_cast<int>(BookTextOption::MarginTop) &&
            row.option <= static_cast<int>(BookTextOption::MarginRight)) {
            row.option = static_cast<int>(s_margin_option);
        }
        if (row.option < static_cast<int>(BookTextOption::Count)) {
            row.value = TextValue(static_cast<BookTextOption>(row.option));
        }
        UpdateNumericValue(row);
        UpdateNumericBounds(row);
    }
    for (const auto& binding : s_sheet_bindings) {
        int selected = -1;
        if (binding.event == OnSheetOrientMode) {
            selected = BookReaderPrefsOrient();
        } else if (binding.event == SheetAutoTurnToggle) {
            selected = ReaderAutoTurnEnabled() ? 1 : 0;
        } else if (binding.event == SheetWritingMode) {
            selected = BookReaderPrefsWritingMode();
        } else if (binding.event == SheetTextDirection) {
            selected = BookReaderPrefsTextDirection();
        } else if (binding.event == SheetPageTurn) {
            selected = BookReaderPrefsPageTurn();
        } else if (binding.event == SheetBackground) {
            selected = BookReaderPrefsBackground();
        } else if (binding.event == SheetTextAlign) {
            selected = BookReaderPrefsTextAlign();
        } else if (binding.event == SheetHyphenationSwitch) {
            selected = BookReaderPrefsHyphenation() ? 1 : 0;
        } else if (binding.event == SheetHyphenation) {
            selected = HyphenationChoice();
        } else if (binding.event == OnSheetFooterBitToggle) {
            selected = BookReaderPrefsFooterMask();
        } else if (binding.event == OnReadingPreset) {
            selected=ReadingPreset();
        } else if (binding.event == SheetTextLook) {
            selected=TextLook();
        } else if (binding.event == OnSheetFooterLayout) {
            selected = BookReaderPrefsFooterLayout();
        } else if (binding.event == OnSheetUnderlineMode) {
            selected = BookReaderPrefsUnderlineMode();
        } else if (binding.event == OnMarginSide) {
            selected = static_cast<int>(s_margin_option);
        } else if (binding.event == TextChoice) {
            selected = TextValue(BookTextOption::Indent);
        } else if (binding.event == SheetHintAmount) {
            selected = TextValue(BookTextOption::Hints);
        } else if (binding.event == SheetHintLanguage) {
            selected = HintLanguage();
        } else {
            continue;
        }
        SetLiveSheetButton(binding.button, binding.mask ? (selected & binding.value) != 0 : selected == binding.value);
    }
    if (st.reader.session && s_bookmark_button) {
        const bool ready = SheetNavigationReady();
        const bool active = ready && st.reader.session->CurrentPageBookmarkId() != 0;
        SetLiveSheetButton(s_bookmark_button, active);
        lv_obj_set_style_image_recolor(s_bookmark_icon, active ? UiColorBackground() : UiColorForeground(), 0);
        SetSheetBtnEnabled(s_bookmark_button, ready && st.reader.session->BookmarkStore().Error().empty());
    }
    if (st.reader.session && s_duration_value) {
        auto& session = *st.reader.session;
        const uint32_t seconds = session.ReadingSeconds();
        char value[64];
        std::snprintf(value, sizeof(value), LangString_BOOK_DURATION_HM_FMT, seconds / 3600, seconds % 3600 / 60);
        lv_label_set_text(s_duration_value, value);
        std::snprintf(value, sizeof(value), "%.2f%%", session.ReadingProgressX10() / 10.0);
        lv_label_set_text(s_progress_value, value);
        if (s_progress_slider) {
            lv_slider_set_value(s_progress_slider, session.ReadingProgressX10(), LV_ANIM_OFF);
            const bool ready = SheetNavigationReady();
            SetSheetBtnEnabled(s_chapter_prev, ready && (session.IsPageImagesMode() ? session.HasPrevPage()
                                                                                    : session.CurrentTocIndex() > 0));
            SetSheetBtnEnabled(s_chapter_next, ready && (session.IsPageImagesMode()
                                                             ? session.HasNextPage()
                                                             : session.CurrentTocIndex() + 1 < session.TocCount()));
            if (ready) {
                lv_obj_remove_state(s_progress_slider, LV_STATE_DISABLED);
            } else {
                lv_obj_add_state(s_progress_slider, LV_STATE_DISABLED);
            }
        }
    }
    return true;
}

static bool ReadingSheetIsLive() {
    const auto& st = Book_State();
    return s_live_body && s_live_body == st.settings.reader_sheet_body && lv_obj_is_valid(s_live_body) &&
           s_live_tab == st.settings.reader_tab && s_live_width == LV_HOR_RES && s_live_height == LV_VER_RES;
}

bool ReadingSheetFontRowsShown() {
    return ReadingSheetIsLive() && s_live_tab == 1 &&
           s_live_font_revision == Book_State().settings.font_list_revision;
}

std::vector<std::string> ReadingSheetNextFonts() {
    std::vector<std::string> files;
#if METALIO_MINIMAL_UI
    const auto& cards = s_font_cards;
    const int count = static_cast<int>(cards.files.size());
    const int row = std::max<int>(0, Book_State().settings.reader_scroll[1]) / std::max(1, cards.pitch);
    const int first = std::min(count, row * cards.columns);
    files.assign(cards.files.begin() + first, cards.files.end());
    // Below the cards in view: the styles come before what has to be scrolled to.
    const int in_view = std::min<int>(files.size(), 3 * 2);
    // Fonts are mostly tried one after the other: the card after the one in use is the likeliest.
    const auto used = std::find(files.begin(), files.begin() + in_view, std::string(BookReaderPrefsFontFile()));
    if (used != files.begin() + in_view) {
        std::rotate(files.begin(), used + 1, files.begin() + in_view);
    }
    files.insert(files.begin() + in_view, cards.styles.begin(), cards.styles.end());
    files.insert(files.end(), cards.files.begin(), cards.files.begin() + first);
#endif
    return files;
}

bool ReadingSheetFontPagesShown() {
    return ReadingSheetIsLive() && s_live_tab == 1 && s_font_pages.pages == FontListPageCount();
}

bool ReadingSheetShowsLayout() {
    const auto& st = Book_State();
    if (!ReadingSheetIsLive() || s_numeric_refresh_pending) {
        return false;
    }
    if (s_live_tab == 3) {
        return s_live_settings_page == st.settings.reader_settings_page;
    }
    if (s_live_tab != 1 || st.ttf.ttf_mode != BookUiState::TtfMode::kNone || st.settings.font_multi ||
        s_live_font_file != BookReaderPrefsFontFile()) {
        return false;
    }
    auto* row = AtelierLiveRow(kAdjustFont);
    return row && (BookReaderPrefsFontSize() <= 0 ||
                   lv_slider_get_value(lv_obj_get_child(row, 2)) == BookReaderPrefsFontSize());
}

int ReadingSheetTextAbove() {
    const auto& st = Book_State();
    const auto* sheet = st.settings.settings_sheet;
    if (st.reader.read_chrome != BookUiState::ReadChrome::kSettings || st.settings.reader_tab != 1 ||
        st.settings.font_multi || st.ttf.ttf_multi || !sheet || !lv_obj_is_valid(sheet) ||
        lv_obj_has_flag(sheet, LV_OBJ_FLAG_HIDDEN)) {
        return 0;
    }
    const auto text = ReadContentArea();
    // The corners of the sheet are round: the text goes on for a little behind its upper edge.
    const int height = LV_VER_RES - lv_obj_get_style_height(sheet, LV_PART_MAIN) + UiSx(12) + 2 - text.y1;
    return height > 0 && height < lv_area_get_height(&text) ? height : 0;
}

void ResetReadingSheetLiveRefs() {
    s_numeric_refresh_pending = false;
    for (auto& row : s_numeric_rows) {
        CommitNumeric(row);
    }
    s_font_pages = {};
#if METALIO_MINIMAL_UI
    s_font_cards = {};
#endif
    s_toc_pages = {};
    s_numeric_rows.clear();
    s_switch_rows.clear();
    s_toc_list = nullptr;
    s_toc_previous = s_toc_next = s_toc_page_label = nullptr;
    s_toc_rows.clear();
    s_toc_count = 0;
    s_toc_items = 0;
    s_toc_home = false;
    s_toc_building = false;
    s_toc_first = -1;
    s_sheet_bindings.clear();
    s_live_header = s_live_body = nullptr;
    s_live_tab = -1;
    s_live_font_revision = 0;
    s_bookmark_button = s_bookmark_icon = s_duration_value = s_progress_value = s_progress_slider = s_chapter_prev =
        s_chapter_next = nullptr;
}

int ReadingSheetHeaderHeight() {
    return std::min<int>(std::max<int>(UiSy(56), Book_ItemFont()->line_height + UiSy(20)), LV_VER_RES / 8);
}

static lv_obj_t* CreateReadingResetButton(lv_obj_t* header, lv_event_cb_t event) {
    const int height = ReadingSheetHeaderHeight();
    lv_point_t text_size;
    lv_text_get_size(&text_size, LangString_BOOK_TAP_ZONES_RESET, Book_ItemFont(), 0, 0, LV_COORD_MAX,
                     LV_TEXT_FLAG_NONE);
    const int width = std::max<int>(UiSx(100), text_size.x + UiSx(24));
    auto* reset = SheetButton(header, LangString_BOOK_TAP_ZONES_RESET, width, height - UiSy(8), event);
    lv_obj_set_style_radius(reset, LV_RADIUS_CIRCLE, 0);
    ScreenFitLabel(lv_obj_get_child(reset, 0), width - UiSx(16), height - UiSy(14), Book_ItemFont());
    lv_obj_center(lv_obj_get_child(reset, 0));
    lv_obj_align(reset, LV_ALIGN_RIGHT_MID, -UiSx(12), 0);
    return reset;
}

void BuildReadingSheetHeader(lv_obj_t* header, const char* header_title, lv_event_cb_t back_event, bool back_arrow,
                             lv_event_cb_t reset_event) {
    const int header_h = ReadingSheetHeaderHeight();
    const int title_x = UiSx(56);
    auto* reset = reset_event ? CreateReadingResetButton(header, reset_event) : nullptr;
    lv_obj_update_layout(header);
    const int right_reserve = reset ? lv_obj_get_style_width(reset, LV_PART_MAIN) + UiSx(24) : UiSx(12);
    const int title_width = std::max<int>(1, lv_obj_get_content_width(header) - title_x - right_reserve - 1);
    const auto* title_font = UiFont(UiFontRole::TitleEmphasis);
    auto* title = SheetLabel(header, header_title, title_font);
    ScreenFitLabel(title, title_width, header_h, title_font);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, title_x, 0);
    auto* close = SheetButton(header, "", UiSx(44), header_h - 8, back_event);
    lv_obj_set_style_border_width(close, 0, 0);
    lv_obj_align(close, LV_ALIGN_LEFT_MID, UiSx(8), 0);
    // Draw a fixed-size chevron: its size does not depend on the default icon font.
    static const lv_point_precise_t down_points[] = {{0, 0}, {12, 10}, {24, 0}};
    auto* down = lv_line_create(close);
    static const lv_point_precise_t back_points[] = {{12, 0}, {0, 10}, {12, 20}};
    lv_line_set_points(down, back_arrow ? back_points : down_points, 3);
    lv_obj_set_style_line_width(down, 4, 0);
    lv_obj_set_style_line_color(down, UiColorForeground(), 0);
    lv_obj_set_style_line_rounded(down, true, 0);
    lv_obj_clear_flag(down, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(down);
}

// Monoleaf keeps the four-tab reader panel (no online audiobook tab), so the
// audiobook sub-pages declared by the stock header never open.
bool BookAudiobookVoicePickerOpen() {
    return false;
}

void BookAudiobookCloseVoicePicker() {}

bool BookAudiobookCustomTimerPickerOpen() {
    return false;
}

void BookAudiobookCloseCustomTimerPicker() {}
