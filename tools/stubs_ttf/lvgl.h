#pragma once
// Only what ttf_runtime.cc uses of LVGL, for the host test of the reading fonts (tools/test_font_pool.py).
#include <cstddef>
#include <cstdint>
#define LV_COLOR_FORMAT_A8 14
enum { LV_FONT_GLYPH_FORMAT_NONE = 0, LV_FONT_GLYPH_FORMAT_A8 = 8 };
using lv_coord_t = int32_t;
struct lv_font_t;
struct lv_draw_buf_t {
    struct { uint32_t cf, w, h, stride; } header;
    uint32_t data_size;
    uint8_t* data;
};
struct lv_font_glyph_dsc_t {
    const lv_font_t* resolved_font;
    uint16_t adv_w, box_w, box_h;
    int16_t ofs_x, ofs_y;
    uint8_t format, req_raw_bitmap;
    union { uint32_t index; } gid;
};
struct lv_font_t {
    bool (*get_glyph_dsc)(const lv_font_t*, lv_font_glyph_dsc_t*, uint32_t, uint32_t);
    const void* (*get_glyph_bitmap)(lv_font_glyph_dsc_t*, lv_draw_buf_t*);
    int32_t line_height, base_line;
    int8_t underline_position, underline_thickness;
    const void* dsc;
    void (*release_glyph)(const lv_font_t*, lv_font_glyph_dsc_t*);
};
inline uint32_t lv_draw_buf_width_to_stride(uint32_t width, int) { return width; }
inline void lv_draw_buf_flush_cache(lv_draw_buf_t*, const void*) {}
