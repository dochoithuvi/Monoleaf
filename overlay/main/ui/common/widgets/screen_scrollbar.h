#pragma once

#include <cstdint>
#include <lvgl.h>

struct ScreenScrollbarRangeStyle {
    int width; // 指示条宽度，单位像素
    int right_inset; // 右侧内缩，单位像素
    int minimum_length; // 最短指示条长度，单位像素
};

/**
 * @brief Draws the bar of a page that is scrolled or paged by its own code, at the right edge of the event's object.
 * @param position 当前偏移，单位与 maximum、visible_extent 一致
 * @param maximum 最大偏移；离散分页传总页数减一
 * @param visible_extent 可视范围；离散分页传 1，连续滚动传视口高度
 */
void ScreenScrollbarDrawRange(lv_event_t* event, int64_t position, int64_t maximum, int visible_extent,
                              const ScreenScrollbarRangeStyle& style);

/** For a viewport that draws its own bar: the bar is drawn again when the rows or the scroll position change. */
void ScreenScrollbarAttach(lv_obj_t* viewport);

/** Draws the bar again after a page or a position changed: the strip at the right edge, not the whole viewport. */
void ScreenScrollbarShow(lv_obj_t* viewport);

/** UI task: LVGL's own bars on the open screen stay on while there is something to scroll. */
void ScreenScrollbarPoll();
