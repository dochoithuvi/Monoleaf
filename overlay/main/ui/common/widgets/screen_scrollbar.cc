#include <algorithm>
#include "ui/common/widgets/screen_scrollbar.h"
#include "ui/common/drawing/ui_scale.h"
#include "ui/common/drawing/ui_theme.h"

// Monoleaf 1.9.0: a scroll bar stays for as long as its page is open. It used to be taken away three seconds after the
// page appeared, by drawing the whole page once more: the panel was then busy for about 0.7 s just when the next tap
// came, and that tap had to wait. Showing a bar now draws the strip at the right edge only.
static constexpr uint32_t kScrollbarPollMs = 200;
static uint32_t s_last_poll = 0;

static int ScrollbarStripWidth() {
    return UiSx(5) + UiSx(2) + 4;  // the widest bar and the widest inset in use; ScreenScrollbarDrawRange keeps to it
}

static void ScrollbarEvent(lv_event_t* event) {
    auto* viewport = lv_event_get_current_target_obj(event);
    if (lv_event_get_target_obj(event) == viewport) {
        ScreenScrollbarShow(viewport);
    }
}

static void DiscoverScrollbars(lv_obj_t* object) {
    if (!object || !lv_obj_is_visible(object)) {
        return;
    }
    // LVGL's own bars: on while there is something to scroll, not only while a finger moves.
    if (lv_obj_has_flag(object, LV_OBJ_FLAG_SCROLLABLE) &&
        lv_obj_get_scrollbar_mode(object) == LV_SCROLLBAR_MODE_ACTIVE &&
        (lv_obj_get_scroll_top(object) + lv_obj_get_scroll_bottom(object) > 0 ||
         lv_obj_get_scroll_left(object) + lv_obj_get_scroll_right(object) > 0)) {
        lv_obj_set_scrollbar_mode(object, LV_SCROLLBAR_MODE_AUTO);
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(object); ++i) {
        DiscoverScrollbars(lv_obj_get_child(object, i));
    }
}

void ScreenScrollbarDrawRange(lv_event_t* event, int64_t position, int64_t maximum, int visible_extent,
                              const ScreenScrollbarRangeStyle& style) {
    auto* viewport = lv_event_get_current_target_obj(event);
    if (maximum <= 0 || visible_extent <= 0) {
        return;
    }
    lv_area_t area;
    lv_obj_get_coords(viewport, &area);
    const int inset = UiSy(4);
    const int track = lv_area_get_height(&area) - 2 * inset;
    if (track <= 0) {
        return;
    }
    const int length = std::min(track, std::max<int>(style.minimum_length,
                                                    int64_t(track) * visible_extent / (maximum + visible_extent)));
    area.y1 += inset + (track - length) * std::clamp<int64_t>(position, 0, maximum) / maximum;
    area.y2 = area.y1 + length - 1;
    const int strip = area.x2 - ScrollbarStripWidth() + 1;
    area.x2 -= style.right_inset;
    area.x1 = std::max<int>(strip, area.x2 - style.width + 1);
    lv_draw_rect_dsc_t draw;
    lv_draw_rect_dsc_init(&draw);
    draw.bg_color = UiColorForeground();
    draw.bg_opa = LV_OPA_COVER;
    draw.radius = LV_RADIUS_CIRCLE;
    lv_draw_rect(lv_event_get_layer(event), &draw, &area);
}

void ScreenScrollbarAttach(lv_obj_t* viewport) {
    if (viewport) {
        lv_obj_remove_event_cb(viewport, ScrollbarEvent);
        // The rows of a page are often added after this, and the length of the bar follows them.
        lv_obj_add_event_cb(viewport, ScrollbarEvent, LV_EVENT_SCROLL, nullptr);
        lv_obj_add_event_cb(viewport, ScrollbarEvent, LV_EVENT_CHILD_CHANGED, nullptr);
        ScreenScrollbarShow(viewport);
    }
}

void ScreenScrollbarShow(lv_obj_t* viewport) {
    if (!viewport) {
        return;
    }
    lv_area_t strip;
    lv_obj_get_coords(viewport, &strip);
    strip.x1 = std::max<int>(strip.x1, strip.x2 - ScrollbarStripWidth() + 1);
    lv_obj_invalidate_area(viewport, &strip);
}

void ScreenScrollbarPoll() {
    const uint32_t now = lv_tick_get();
    if (now - s_last_poll < kScrollbarPollMs) {
        return;
    }
    s_last_poll = now;
    DiscoverScrollbars(lv_screen_active());
    DiscoverScrollbars(lv_layer_top());
    DiscoverScrollbars(lv_layer_sys());
}
