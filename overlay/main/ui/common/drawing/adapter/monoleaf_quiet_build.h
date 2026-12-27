#pragma once

#include <lvgl.h>

/**
 * @file monoleaf_quiet_build.h
 * @brief Monoleaf: a page that is made anew inside a screen that is already shown.
 *
 * Every style and every size that is set on something visible has LVGL work out twice which part of the screen to draw again,
 * through all its parents. For a page of a hundred objects that is thousands of times, and in the end all of it is drawn. So
 * nothing is worked out while this object lives, and Changed() says what to draw. UI task only; may be nested.
 */
class QuietBuild {
public:
    explicit QuietBuild(lv_obj_t* inside) : display_(lv_obj_get_display(inside)) {
        lv_display_enable_invalidation(display_, false);
    }
    ~QuietBuild() { End(); }
    QuietBuild(const QuietBuild&) = delete;
    QuietBuild& operator=(const QuietBuild&) = delete;

    /** @brief The page is complete: from here on changes are drawn again as usual, and `object` as a whole. */
    void Changed(lv_obj_t* object) {
        End();
        lv_obj_invalidate(object);
    }

private:
    void End() {
        if (display_) {
            lv_display_enable_invalidation(display_, true);
            display_ = nullptr;
        }
    }

    lv_display_t* display_;
};
