#pragma once

#include <algorithm>
#include <lvgl.h>
#include <optional>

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

    /** @brief The same for an `object` that has moved over what is behind it: where it was is drawn again too. */
    void Changed(lv_obj_t* object, const lv_area_t& before) {
        Changed(object);
        lv_obj_invalidate_area(lv_obj_get_screen(object), &before);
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

/**
 * @brief Monoleaf: a page changes behind a sheet that covers a part of it.
 *
 * LVGL draws all that lies in an area that changed, the sheet too, although nothing on it is new. So while this object lives
 * nothing is worked out, and at the end only what can be seen of the page is drawn again: above the sheet, with the rows of
 * its round corners, and beside it. When the sheet has moved or was opened or closed meanwhile, the whole screen is. Changes
 * to anything but the page belong after End() or into Openly(). UI task only.
 */
class QuietBehind {
public:
    /** @param sheet Opaque, on `screen`. nullptr: nothing is covered, everything is as without this object. */
    QuietBehind(lv_obj_t* screen, lv_obj_t* sheet) : screen_(screen), sheet_(sheet) {
        if (!sheet_) {
            return;
        }
        lv_obj_update_layout(screen_);  // what is new on the sheet itself takes its place, and is drawn as usual
        covered_ = Place(before_);
        if (covered_) {
            quiet_.emplace(screen_);
        }
    }
    ~QuietBehind() { End(); }
    QuietBehind(const QuietBehind&) = delete;
    QuietBehind& operator=(const QuietBehind&) = delete;

    /** @brief Runs something that may change more than the page. */
    template <class Work>
    void Openly(Work work) {
        auto* display = lv_obj_get_display(screen_);
        if (quiet_) {
            lv_display_enable_invalidation(display, true);
        }
        work();
        if (quiet_) {
            lv_display_enable_invalidation(display, false);
        }
    }

    void End() {
        if (!quiet_) {
            return;
        }
        lv_obj_update_layout(screen_);
        lv_area_t after{};
        const bool same = Place(after) && after.x1 == before_.x1 && after.y1 == before_.y1 && after.x2 == before_.x2 &&
                          after.y2 == before_.y2;
        if (!same) {
            quiet_->Changed(screen_);
            quiet_.reset();
            return;
        }
        quiet_.reset();
        lv_area_t all{};
        lv_obj_get_coords(screen_, &all);
        const int round = std::max<int>(0, lv_obj_get_style_radius(sheet_, LV_PART_MAIN));
        const int top = after.y1 + round, bottom = after.y2 - round;
        Draw(all.x1, all.y1, all.x2, top - 1);
        Draw(all.x1, std::max(top, bottom + 1), all.x2, all.y2);
        Draw(all.x1, top, after.x1 - 1, bottom);
        Draw(after.x2 + 1, top, all.x2, bottom);
    }

private:
    bool Place(lv_area_t& area) const {
        if (!lv_obj_is_valid(sheet_) || !lv_obj_is_visible(sheet_)) {
            return false;
        }
        lv_obj_get_coords(sheet_, &area);
        return true;
    }
    void Draw(int x1, int y1, int x2, int y2) {
        if (x1 <= x2 && y1 <= y2) {
            const lv_area_t area{x1, y1, x2, y2};
            lv_obj_invalidate_area(screen_, &area);
        }
    }

    lv_obj_t* screen_;
    lv_obj_t* sheet_;
    lv_area_t before_{};
    bool covered_ = false;
    std::optional<QuietBuild> quiet_;
};
