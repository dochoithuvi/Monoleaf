/**
 * @file page_text_raster.cc
 * @brief 阅读正文页预渲 L8，供单张 lv_image 走 PARTIAL 上屏（避免逐字 I1 blend）
 */
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include "page_text_raster.h"
#include "infra/diagnostics/firmware_memory.h"
#include "reader_page_render.h"
#include "text_encoding.h"
#include "vertical_text.h"
#include "infra/mono_ink.h"

static constexpr int kGlyphScratch = 96;

static bool RasterCancelled(const std::atomic<bool>* cancelled) {
    return cancelled && cancelled->load(std::memory_order_relaxed);
}

static uint8_t* GlyphScratch() {
    static uint8_t* s = nullptr;
    if (s == nullptr) {
        s = static_cast<uint8_t*>(
            heap_caps_malloc(static_cast<size_t>(kGlyphScratch) * kGlyphScratch, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (s == nullptr) {
            std::lock_guard<std::mutex> lock(firmware_internal_budget_mutex);
            if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) >=
                size_t(kGlyphScratch) * kGlyphScratch) {
                s = static_cast<uint8_t*>(
                    heap_caps_malloc(size_t(kGlyphScratch) * kGlyphScratch, MALLOC_CAP_8BIT));
            }
        }
    }
    return s;
}

static void PlotInk(RasterImage& img, int x, int y) {
    if (x < 0 || y < 0 || x >= static_cast<int>(img.width) || y >= static_cast<int>(img.height)) {
        return;
    }
    img.pixels[static_cast<size_t>(y) * img.width + static_cast<size_t>(x)] = 0x00;
}

static void BlitGlyphA8(RasterImage& img, int dst_x, int dst_y, const uint8_t* a8, uint16_t box_w, uint16_t box_h,
                        uint32_t stride, bool antialias, bool rotate = false, int rotated_height = 0) {
    // Most pages use horizontal text. Clip once per glyph instead of
    // checking both destination coordinates for every covered pixel.
    if (!rotate) {
        const int left=std::max(0,-dst_x), top=std::max(0,-dst_y);
        const int right=std::min<int>(box_w,static_cast<int>(img.width)-dst_x);
        const int bottom=std::min<int>(box_h,static_cast<int>(img.height)-dst_y);
        if(left>=right || top>=bottom)return;
        for(int gy=top;gy<bottom;++gy){
            const auto* src=a8+static_cast<size_t>(gy)*stride+left;
            auto* dst=img.pixels.data()+static_cast<size_t>(dst_y+gy)*img.width+static_cast<size_t>(dst_x+left);
            const int count=right-left;
            if(antialias){
                for(int i=0;i<count;++i){
                    const unsigned c=src[i];
                    if(c==255)dst[i]=0;
                    else if(c!=0 && dst[i]!=0){
                        // White background is the common case. Exactly equivalent to
                        // (255*(255-c)+127)/255 without multiplication or division.
                        dst[i]=dst[i]==255 ? 255-c : (unsigned(dst[i])*(255-c)+127)/255;
                    }
                }
            }else{
                for(int i=0;i<count;++i)if(MonoInk(src[i]))dst[i]=0;
            }
        }
        return;
    }
    const int output_w = rotated_height > 0 ? rotated_height : box_w;
    for (uint16_t gy = 0; gy < box_h; ++gy) {
        const uint8_t* row = a8 + static_cast<size_t>(gy) * stride;
        for (int gx = 0; gx < output_w; ++gx) {
            const uint8_t coverage = row[rotated_height > 0 ? gx * box_w / output_w : gx];
            // Preserve coverage in the actual pre-rasterized reading path.
            if (antialias ? coverage != 0 : MonoInk(coverage)) {
                const int x = dst_x + box_h - 1 - gy;
                const int y = dst_y + gx;
                if (x < 0 || y < 0 || x >= img.width || y >= img.height) {
                    continue;
                }
                auto& pixel = img.pixels[static_cast<size_t>(y) * img.width + x];
                pixel = antialias ? (unsigned(pixel) * (255 - coverage) + 127) / 255 : 0;
            }
        }
    }
}

// Monoleaf: italic words lean about 12 degrees around the baseline, with the coverage split between two pixels so that
// stems stay smooth. `above` is the number of glyph rows over the baseline.
static constexpr int kItalicLean = 54;  // 256ths of a pixel for each row

static int ItalicShift(int above, int row) {
    return (2 * (above - row) - 1) * kItalicLean / 2;
}

static void BlitGlyphItalic(RasterImage& img, int dst_x, int dst_y, const uint8_t* a8, int box_w, int box_h,
                            uint32_t stride, bool antialias, int above) {
    const int bottom = std::min<int>(box_h, static_cast<int>(img.height) - dst_y);
    for (int gy = std::max(0, -dst_y); gy < bottom; ++gy) {
        const uint8_t* src = a8 + static_cast<size_t>(gy) * stride;
        const int shift = ItalicShift(above, gy);
        const int x0 = dst_x + (shift >> 8), part = shift & 255;
        auto* dst = img.pixels.data() + static_cast<size_t>(dst_y + gy) * img.width;
        const int right = std::min<int>(box_w + 1, static_cast<int>(img.width) - x0);
        for (int gx = std::max(0, -x0); gx < right; ++gx) {
            const unsigned c = ((gx < box_w ? src[gx] : 0) * (256 - part) + (gx > 0 ? src[gx - 1] : 0) * part + 128) >> 8;
            auto& pixel = dst[x0 + gx];
            if (antialias) {
                pixel = (unsigned(pixel) * (255 - c) + 127) / 255;
            } else if (MonoInk(c)) {
                pixel = 0;
            }
        }
    }
}

// Monoleaf 1.7.9: the Weight setting. Letters are made thicker where they are drawn; their advance, and with it every
// line and page of the book, stays the same. One step is about 1/130 of the line height, so that large and small text
// gain the same share of their stems, and horizontal strokes gain half of what stems gain.
static constexpr size_t kWeightScratch = 12 * 1024;

static int WeightInk(const lv_font_t* font, int weight) {  // 256ths of a pixel
    return std::clamp(weight, 0, kReaderWeightMax) * font->line_height * 2;
}

static uint8_t* WeightScratch() {
    static uint8_t* s = nullptr;
    if (s == nullptr) {
        s = static_cast<uint8_t*>(heap_caps_malloc(kWeightScratch, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    }
    return s;
}

struct GlyphInk {
    const uint8_t* a8;
    int w, h;
    uint32_t stride;
};

// Each place takes the darkest of the last `ink` / 256 pixels to its left, then of the last `ink` / 512 above it; the
// part of a pixel counts in proportion. False when there is no memory for it: the letter is then drawn as it is.
static bool ThickenGlyph(GlyphInk& glyph, int ink) {
    const int across = ink >> 8, across_part = ink & 255, down = ink >> 9, down_part = (ink >> 1) & 255;
    const int w = glyph.w + across + 1, h = glyph.h + down + 1;
    uint8_t row[kGlyphScratch * 2] = {};
    const int lead = across + 1;  // blank pixels before and after the row, so that no place needs a check of its own
    uint8_t* out = WeightScratch();
    if (out == nullptr || static_cast<size_t>(w) * h > kWeightScratch ||
        static_cast<size_t>(w + lead) > sizeof(row)) {
        return false;
    }
    for (int y = 0; y < glyph.h; ++y) {
        std::memcpy(row + lead, glyph.a8 + static_cast<size_t>(y) * glyph.stride, glyph.w);
        uint8_t* to = out + static_cast<size_t>(y) * w;
        for (int x = 0; x < w; ++x) {
            const uint8_t* at = row + lead + x;
            int full = at[0];
            for (int back = 1; back <= across; ++back) {
                full = std::max<int>(full, at[-back]);
            }
            const int more = at[-lead] - full;
            to[x] = static_cast<uint8_t>(more > 0 ? full + ((more * across_part) >> 8) : full);
        }
    }
    std::memset(out + static_cast<size_t>(glyph.h) * w, 0, static_cast<size_t>(h - glyph.h) * w);
    for (int y = h - 1; y > 0; --y) {  // upwards: the rows above are still as they were
        uint8_t* to = out + static_cast<size_t>(y) * w;
        for (int back = 1; back <= std::min(down, y); ++back) {
            const uint8_t* above = to - static_cast<size_t>(back) * w;
            for (int x = 0; x < w; ++x) {
                to[x] = std::max(to[x], above[x]);
            }
        }
        if (y > down && down_part != 0) {
            const uint8_t* above = to - static_cast<size_t>(down + 1) * w;
            for (int x = 0; x < w; ++x) {
                const int more = above[x] - to[x];
                if (more > 0) {
                    to[x] = static_cast<uint8_t>(to[x] + ((more * down_part) >> 8));
                }
            }
        }
    }
    glyph = {out, w, h, static_cast<uint32_t>(w)};
    return true;
}

// 字形重叠合成后统一加深灰边；整块黑白像素无需重写。
static bool FinishTextRaster(RasterImage& image, bool antialias, int strength,
                             const std::atomic<bool>* cancelled) {
    const int darken = (2 - std::clamp(strength, 0, 2)) * 2;
    if (antialias && darken != 0) {
        for (int y = 0; y < image.height; ++y) {
            if (RasterCancelled(cancelled)) {
                image.Reset();
                return false;
            }
            size_t offset = static_cast<size_t>(y) * image.width;
            const size_t end = offset + image.width;
            for (; offset + sizeof(uint32_t) <= end; offset += sizeof(uint32_t)) {
                uint32_t pixels;
                std::memcpy(&pixels, image.pixels.data() + offset, sizeof(pixels));
                // 每字节内相邻位均相同，表示四个像素各自为纯黑或纯白。
                if (((pixels ^ (pixels >> 1)) & 0x7f7f7f7fu) == 0) {
                    continue;
                }
                for (unsigned byte = 0; byte < sizeof(pixels); ++byte) {
                    auto& pixel = image.pixels[offset + byte];
                    if (pixel != 0 && pixel != 255) {
                        pixel -= pixel * darken / 5;
                    }
                }
            }
            for (; offset < end; ++offset) {
                auto& pixel = image.pixels[offset];
                if (pixel != 0 && pixel != 255) {
                    pixel -= pixel * darken / 5;
                }
            }
        }
    }
    if (RasterCancelled(cancelled)) {
        image.Reset();
        return false;
    }
    image.BindDsc();
    return true;
}

static void DrawUnderline(RasterImage& img, int x0, int x1, int y, int mode) {
    if ((mode != 1 && mode != 2) || x1 < x0 || y < 0 ||
        y + kReaderUnderlineThickness > static_cast<int>(img.height)) return;
    const int left = std::max(0, x0);
    const int right = std::min(x1, static_cast<int>(img.width) - 1);
    if (right < left) return;
    // A rectangular 2-pixel stroke survives partial E-Ink refresh more cleanly
    // than the old alternating stippled pixels. Keep the dash phase at x0.
    for (int dy = 0; dy < kReaderUnderlineThickness; ++dy) {
        auto* row = img.pixels.data() + static_cast<size_t>(y + dy) * img.width;
        if (mode == 1) {
            std::fill(row + left, row + right + 1, uint8_t{0});
        } else {
            for (int x = left; x <= right; ++x) {
                if (ReaderDashedUnderlineInk(x - x0, dy)) row[x] = 0;
            }
        }
    }
}

static bool DrawUtf8Line(RasterImage& img, const lv_font_t* font, int x, int line_top, const char* utf8, bool faux_bold,
                         int* out_end_x, bool vertical, bool antialias, int* out_ink_bottom,
                         const TextLineSpacing& spacing, int letter_gap,
                         int weight, const std::atomic<bool>* cancelled,
                         const std::vector<TextStyleRun>* styles = nullptr) {
    if (font == nullptr || utf8 == nullptr) {
        return false;
    }
    uint8_t* scratch = GlyphScratch();
    if (scratch == nullptr) {
        return false;
    }
    lv_draw_buf_t draw_buf;
    lv_draw_buf_init(&draw_buf, kGlyphScratch, kGlyphScratch, LV_COLOR_FORMAT_A8, kGlyphScratch, scratch,
                     static_cast<size_t>(kGlyphScratch) * kGlyphScratch);

    const uint8_t* p = reinterpret_cast<const uint8_t*>(utf8);
    size_t left = std::strlen(utf8);
    int pen_x = x;
    int mark_x = x;  // Monoleaf: where the previous letter's advance ended (before letter spacing), for marks
    // Monoleaf 1.5.2: top of the Thai marks already above the current letter. Without OpenType shaping a tone mark
    // after an upper vowel (ที่ กี่ ดิ์) is drawn at the same height and disappears into it; stack it above instead.
    int above_top = INT32_MAX;
    const int above_gap = 1 + font->line_height / 32;
    const int weight_ink = WeightInk(font, weight);
    int ink_bottom = -1;

    size_t next_style = 0;  // Monoleaf: italic and bold words
    uint8_t text_style = 0;

    int glyph_index = 0;
    TextSpacingState spacing_state;
    // Unjustified lines without shrink do not need per-glyph spacing observations.
    const bool track_spacing = !vertical && (spacing.shrink != 0 || spacing.extra != 0);
    while (left > 0) {
        if (RasterCancelled(cancelled)) {
            return false;
        }
        uint32_t cp = 0;
        const size_t n = Utf8Next(p, left, &cp);
        if (n == 0) {
            break;
        }
        while (styles && next_style < styles->size() &&
               (*styles)[next_style].begin <= static_cast<size_t>(p - reinterpret_cast<const uint8_t*>(utf8))) {
            text_style = (*styles)[next_style++].style;
        }
        p += n;
        left -= n;
        if (cp == '\n' || cp == '\r') {
            if (vertical && cp == '\n') {
                pen_x += font->line_height;
            }
            continue;
        }

        const int vertical_slot = glyph_index++;
        const uint32_t glyph_cp = vertical ? VerticalGlyph(cp) : cp;
        lv_font_glyph_dsc_t gdsc{};
        if (!lv_font_get_glyph_dsc(font, &gdsc, glyph_cp, 0)) {
            if (!vertical && TextZeroAdvanceMark(cp, 0)) {
                continue;  // a missing mark adds no width (layout measured it as 0)
            }
            above_top = INT32_MAX;
            if (track_spacing) {
                ObserveTextGlyph(spacing_state, font, cp, gdsc, false, letter_gap);
            }
            pen_x += TextAdvanceWithGap(vertical ? VerticalAdvance(cp, font->line_height, 1)
                                                 : std::max(1, static_cast<int>(lv_font_get_glyph_width(font, cp, 0))),
                                        letter_gap);
            continue;
        }
        const bool mark = !vertical && TextZeroAdvanceMark(cp, gdsc.adv_w);
        if (track_spacing) {
            ObserveTextGlyph(spacing_state, font, cp, gdsc, true, letter_gap);
        }
        const int shift =
            vertical ? spacing.Offset(vertical_slot) : spacing.Offset(spacing_state.slots, spacing_state.capacity);
        if (gdsc.resolved_font == nullptr) {
            gdsc.resolved_font = font;
        }
        // Use glyph-sized geometry for both built-in and external font callbacks.
        const uint32_t glyph_stride = lv_draw_buf_width_to_stride(gdsc.box_w, LV_COLOR_FORMAT_A8);
        if (static_cast<size_t>(glyph_stride) * gdsc.box_h > draw_buf.data_size) {
            return false;
        }
        draw_buf.header.w = gdsc.box_w;
        draw_buf.header.h = gdsc.box_h;
        draw_buf.header.stride = glyph_stride;
        draw_buf.header.cf = LV_COLOR_FORMAT_A8;
        const void* bm = lv_font_get_glyph_bitmap(&gdsc, &draw_buf);
        if (bm != nullptr && gdsc.box_w > 0 && gdsc.box_h > 0) {
            if (!vertical && out_ink_bottom) {
                ink_bottom = std::max(ink_bottom, ReaderGlyphInkBottom(font, gdsc));
            }
            const auto* db = static_cast<const lv_draw_buf_t*>(bm);
            const uint8_t* a8 =
                (db != nullptr && db->data != nullptr) ? static_cast<const uint8_t*>(db->data) : scratch;
            // Font callbacks may reshape the output buffer (including built-in fonts).
            const uint32_t stride = db->header.stride;
            const bool rotate = vertical && VerticalRotate(glyph_cp);
            // 破折号沿列填满字格，保证相邻两段连接，复用原字形的线宽与覆盖度。
            const int rotated_height = vertical && cp == 0x2014 ? font->line_height : 0;
            const int box_w = rotate ? gdsc.box_h : gdsc.box_w;
            const int box_h = rotated_height > 0 ? rotated_height : rotate ? gdsc.box_w : gdsc.box_h;
            int gx = vertical ? x + (font->line_height - box_w) / 2
                              : (mark ? mark_x : pen_x) + shift + gdsc.ofs_x;
            // 与 lv_draw_label：y1 = line_top + (lh - base) - box_h - ofs_y
            int gy = vertical ? line_top + pen_x - x + shift + (font->line_height - box_h) / 2
                              : line_top + static_cast<int>(font->line_height - font->base_line) -
                                    static_cast<int>(gdsc.box_h) - gdsc.ofs_y;
            if (vertical) {
                const int cell = font->line_height;
                const int top = line_top + pen_x - x + shift;
                switch (cp) {
                    case ',':
                    case '.':
                    case 0xFF0C:
                    case 0x3001:
                    case 0x3002:
                        gx = x + cell - box_w;
                        gy = top;
                        break;
                    case ':':
                    case ';':
                    case '!':
                    case '?':
                    case 0xFF1A:
                    case 0xFF1B:
                    case 0xFF01:
                    case 0xFF1F:
                        gx = x + cell - box_w;
                        break;
                    default:
                        break;
                }
            }
            if (mark && ReaderThaiAboveMark(cp)) {
                if (above_top != INT32_MAX && gy + box_h > above_top - above_gap) {
                    gy = above_top - above_gap - box_h;
                }
                above_top = std::min(above_top, gy);
            }
            GlyphInk glyph{a8, gdsc.box_w, gdsc.box_h, stride};
            if (weight_ink > 0 && ThickenGlyph(glyph, weight_ink)) {
                // Half of the added ink goes to each side; the last letter of a full line stays on the page.
                const bool inside = gx + box_w <= img.width;
                gx = std::max(gx - (weight_ink >> 9), std::min(gx, 0));
                gy -= weight_ink >> 10;
                if (!vertical && inside) {
                    gx = std::min(gx, static_cast<int>(img.width) - glyph.w);
                }
            }
            const int thicker = (text_style & kTextBold) != 0 ? (font->line_height >= 44 ? 2 : 1) : faux_bold ? 1 : 0;
            if ((text_style & kTextItalic) != 0 && !vertical && !ReaderWideGlyph(cp)) {
                const int above = line_top + static_cast<int>(font->line_height - font->base_line) - gy;
                if (gx >= 0 && gx + glyph.w <= img.width) {
                    // The top of a letter at the end of a full line would lean out of the page.
                    gx = std::min(gx, static_cast<int>(img.width) - glyph.w - thicker - ((ItalicShift(above, 0) + 255) >> 8));
                    gx = std::max(gx, -(ItalicShift(above, glyph.h - 1) >> 8));
                }
                for (int dx = 0; dx <= thicker; ++dx) {
                    BlitGlyphItalic(img, gx + dx, gy, glyph.a8, glyph.w, glyph.h, glyph.stride, antialias, above);
                }
            } else {
                for (int dx = 0; dx <= thicker; ++dx) {
                    BlitGlyphA8(img, gx + dx, gy, glyph.a8, static_cast<uint16_t>(glyph.w), static_cast<uint16_t>(glyph.h),
                                glyph.stride, antialias, rotate, rotated_height);
                }
            }
            if (font->release_glyph != nullptr) {
                font->release_glyph(font, &gdsc);
            }
        }
        if (mark) {
            continue;  // stays on the letter before it
        }
        above_top = INT32_MAX;
        mark_x = pen_x + TextGlyphAdvance(gdsc);
        pen_x += TextAdvanceWithGap(
            vertical ? VerticalAdvance(cp, font->line_height, std::max(1, static_cast<int>(gdsc.adv_w)))
                     : TextGlyphAdvance(gdsc),
            letter_gap);
    }
    if (out_end_x != nullptr) {
        *out_end_x = pen_x + (vertical ? spacing.Offset(std::max(0, glyph_index - 1))
                                       : spacing.Offset(spacing_state.slots, spacing_state.capacity) - spacing.trim);
    }
    if (out_ink_bottom != nullptr) {
        *out_ink_bottom = ink_bottom;
    }
    return true;
}

uint8_t ReadingBackgroundPixel(int mode, int x, int y, int width, int height) {
    constexpr int kReadingGridPitch = 24;  // 方格目标间距，单位像素
    constexpr int kReadingDotPitch = 32;   // 点阵目标间距，单位像素
    if (x < 0 || x >= width || y < 0 || y >= height) {
        return 255;
    }
    if (mode != 1 && mode != 2) {
        return 255;
    }
    const bool dots = mode == 2;
    const int size = dots ? 4 : 1;
    const int pitch = dots ? kReadingDotPitch : kReadingGridPitch;
    const int bottom = std::max(0, height - 2);
    if (!dots && y > bottom) {
        return 255;
    }
    const int span_x = std::max(1, width - size);
    const int span_y = std::max(1, dots ? height - size : bottom);
    const int shorter = std::min(span_x, span_y);
    const int cells = std::max(1, (shorter + pitch / 2) / pitch);
    const int columns = span_x <= span_y ? cells : (span_x * cells + shorter / 2) / shorter;
    const int rows = span_y <= span_x ? cells : (span_y * cells + shorter / 2) / shorter;
    const bool vertical = x * columns % span_x < columns * size;
    const bool horizontal = y * rows % span_y < rows * size;
    if (dots) {
        // 完整点阵均分整页；4×4 棋盘保留半墨覆盖率，维持二值快速刷新。
        return vertical && horizontal && (x + y) % 2 == 0 ? 0 : 255;
    }
    const bool corner = (x == 0 || x == width - 1) && (y == 0 || y == bottom);
    return ((vertical && y % 3 == 0) || (horizontal && x % 3 == 0) || corner) ? 0 : 255;
}

bool RasterPageTextToL8(const Page& page, const lv_font_t* font, int spacing_percent, lv_coord_t para_gap, int page_w,
                        int page_h, int underline_mode, RasterImage& out, bool antialias, std::vector<int>* image_tops,
                        const TextStyle& style, const std::atomic<bool>* cancelled) {
    out.Reset();
    if (image_tops) {
        image_tops->clear();
    }
    if (font == nullptr || page_w <= 0 || page_h <= 0) {
        return false;
    }
    const auto layout = MakeTextLineLayout(font, page_h, spacing_percent, false, style.line_gap);
    const int image_h = EstimatePageTextHeight(page, font, spacing_percent, para_gap, page_h, style.line_gap);
    if (image_h <= 0) {
        return false;
    }
    const size_t n = static_cast<size_t>(page_w) * static_cast<size_t>(image_h);
    FirmwareMemoryDemand demand(n + size_t(kGlyphScratch) * kGlyphScratch);
    if (!FirmwarePsramCanAllocate(n)) {
        ESP_LOGW("TextRaster", "operation=raster result=memory_reserve");
        return false;
    }
    try {
        out.pixels.assign(n, 0xFF);
    } catch (...) {
        out.Reset();
        return false;
    }
    out.width = static_cast<uint16_t>(page_w);
    out.height = static_cast<uint16_t>(image_h);

    const lv_coord_t indent_px = ParaIndentPadPx(font, style.indent_chars);
    lv_coord_t y = 0;
    int row = 0;
    bool any = false, previous_title = false;

    for (const auto& item : page.items) {
        if (RasterCancelled(cancelled)) {
            out.Reset();
            return false;
        }
        if (item.kind != ContentKind::kText) {
            if (image_tops) {
                image_tops->push_back(y);
            }
            y += item.image_h;
            previous_title = false;
            any = true;
            continue;
        }
        if (item.text.empty()) {
            continue;
        }
        if (item.para_gap_before && any) {
            y = static_cast<lv_coord_t>(y + ReaderParagraphGap(para_gap, previous_title));
        }
        if (row >= layout.count || y + layout.CellHeight(row) > page_h) {
            return false;
        }

        lv_coord_t text_x = 0;
        const char* txt = item.text.c_str();
        // 章名可能含「第N章\\n章节名」：按行画并垂直推进
        if (item.chapter_title && std::strchr(txt, '\n') != nullptr) {
            const char* p = txt;
            while (p != nullptr && *p != '\0') {
                const char* nl = std::strchr(p, '\n');
                std::string line = nl ? std::string(p, static_cast<size_t>(nl - p)) : std::string(p);
                const auto spacing = MakeTextLineSpacing(font, line, page_w, false, false, style.letter_gap);
                const lv_coord_t tw = spacing.width;
                text_x = tw < page_w ? static_cast<lv_coord_t>((page_w - tw) / 2) : 0;
                if (row >= layout.count || y + layout.CellHeight(row) > page_h) {
                    return false;
                }
                const int line_y = y + layout.TextOffset(row);
                if (!DrawUtf8Line(out, font, text_x, line_y, line.c_str(), true, nullptr, false, antialias, nullptr,
                                  spacing, style.letter_gap, style.weight, cancelled)) {
                    out.Reset();
                    return false;
                }
                y += layout.CellHeight(row++);
                p = nl ? nl + 1 : nullptr;
            }
            any = true;
            previous_title = true;
            continue;
        }
        const int available = page_w - (item.para_indent && !item.chapter_title ? indent_px : 0);
        const auto spacing = MakeTextLineSpacing(font, item.text, available,
                                                 style.justify && item.justify && !item.chapter_title, false,
                                                 style.letter_gap);
        if (item.chapter_title || item.centered) {
            const lv_coord_t tw = spacing.width;
            text_x = tw < page_w ? static_cast<lv_coord_t>((page_w - tw) / 2) : 0;
        } else if (item.para_indent) {
            text_x = indent_px;
        }

        int end_x = text_x;
        int ink_bottom = -1;
        const bool underline = !item.chapter_title && (underline_mode == 1 || underline_mode == 2);
        const int line_y = y + layout.TextOffset(row);
        if (!DrawUtf8Line(out, font, text_x, line_y, txt, item.chapter_title, underline ? &end_x : nullptr,
                          false, antialias, underline ? &ink_bottom : nullptr, spacing, style.letter_gap, style.weight,
                          cancelled, &item.styles)) {
            out.Reset();
            return false;
        }
        if (underline) {
            const int row_remaining = y + layout.CellHeight(row) - line_y;
            const int ul_top = ReaderAlignedUnderlineTop(font->line_height, ink_bottom,
                                                        style.underline_offset, row_remaining);
            if (ul_top >= 0) {
                DrawUnderline(out, text_x, end_x - 1, line_y + ul_top, underline_mode);
            }
        }
        y += layout.CellHeight(row++);
        any = true;
        previous_title = item.chapter_title;
    }

    return FinishTextRaster(out, antialias, style.aa_strength, cancelled) && any;
}

bool RasterPageVerticalTextToL8(const Page& page, const lv_font_t* font, int spacing_percent, lv_coord_t para_gap,
                                int page_w, int page_h, int rule_mode, RasterImage& out, bool antialias,
                                bool right_to_left, const TextStyle& style, const std::atomic<bool>* cancelled) {
    out.Reset();
    if (!font || font->line_height == 0 || page_w <= 0 || page_h <= 0 || !PageIsTextOnly(page)) {
        return false;
    }
    FirmwareMemoryDemand demand(size_t(page_w) * page_h + size_t(kGlyphScratch) * kGlyphScratch);
    if (!FirmwarePsramCanAllocate(size_t(page_w) * page_h)) {
        ESP_LOGW("TextRaster", "operation=vertical_raster result=memory_reserve");
        return false;
    }
    try {
        out.pixels.assign(static_cast<size_t>(page_w) * page_h, 0xFF);
    } catch (...) {
        return false;
    }
    out.width = static_cast<uint16_t>(page_w);
    out.height = static_cast<uint16_t>(page_h);
    const int cell = font->line_height;
    const auto layout = MakeTextLineLayout(font, page_w, spacing_percent, true, style.line_gap);
    int x = 0, row = 0;
    bool any = false, previous_title = false;
    for (const auto& item : page.items) {
        if (RasterCancelled(cancelled)) {
            out.Reset();
            return false;
        }
        if (item.kind != ContentKind::kText || item.text.empty()) {
            continue;
        }
        if (any && item.para_gap_before) {
            x += ReaderParagraphGap(para_gap, previous_title);
        }
        if (row >= layout.count || x + layout.CellHeight(row) > page_w) {
            out.Reset();
            return false;
        }
        const int column_x = (right_to_left ? page_w - x - layout.CellHeight(row) : x) + layout.TextOffset(row);
        const int top = item.para_indent && !item.chapter_title
                            ? std::min(style.indent_chars * cell, std::max(0, page_h - cell))
                            : 0;
        const auto spacing = MakeTextLineSpacing(font, item.text, page_h - top,
                                                 style.justify && item.justify && !item.chapter_title,
                                                 true, style.letter_gap);
        if (!DrawUtf8Line(out, font, column_x, top, item.text.c_str(), item.chapter_title, nullptr, true, antialias,
                          nullptr, spacing, style.letter_gap, style.weight, cancelled,
                          &item.styles)) {
            out.Reset();
            return false;
        }
        if (!item.chapter_title && rule_mode > 0) {
            const int rule_x =
                column_x + cell + kReaderUnderlineGap + style.underline_offset;
            for (int y = 0; y < page_h; ++y) {
                if (rule_mode != 2 || ReaderDashedUnderlineInk(y, 0)) {
                    PlotInk(out, rule_x, y);
                }
            }
        }
        x += layout.CellHeight(row++);
        previous_title = item.chapter_title;
        any = true;
    }
    return FinishTextRaster(out, antialias, style.aa_strength, cancelled) && any;
}

int EstimatePageTextHeight(const Page& page, const lv_font_t* font, int spacing_percent, lv_coord_t para_gap, int max_h,
                           int line_gap) {
    if (!font || max_h <= 0) {
        return 0;
    }
    const auto layout = MakeTextLineLayout(font, max_h, spacing_percent, false, line_gap);
    if (layout.count <= 0) {
        return 0;
    }
    int row = 0, y = 0;
    bool any = false, previous_title = false;
    for (const auto& item : page.items) {
        if (item.kind != ContentKind::kText) {
            if (item.image_h <= 0 || item.image_h > max_h - y) {
                return 0;
            }
            y += item.image_h;
            previous_title = false;
            any = true;
            continue;
        }
        if (item.text.empty()) {
            continue;
        }
        if (item.para_gap_before && any) {
            y += ReaderParagraphGap(para_gap, previous_title);
        }
        int lines = 1;
        if (item.chapter_title) {
            for (size_t i = 0; i + 1 < item.text.size(); ++i) {
                if (item.text[i] == '\n') {
                    ++lines;
                }
            }
        }
        while (lines-- > 0) {
            if (row >= layout.count || y + layout.CellHeight(row) > max_h) {
                return 0;
            }
            y += layout.CellHeight(row++);
        }
        previous_title = item.chapter_title;
        any = true;
    }
    return any ? y : 0;
}

size_t PageItemsAbove(const Page& page, const lv_font_t* font, int spacing_percent, lv_coord_t para_gap, int page_h,
                      int visible_h, int line_gap) {
    if (!font || page_h <= 0 || visible_h <= 0 || visible_h >= page_h || !PageIsTextOnly(page)) {
        return page.items.size();
    }
    const auto layout = MakeTextLineLayout(font, page_h, spacing_percent, false, line_gap);
    const int reach = visible_h + font->line_height / 4;  // marks above a letter may stand out of their row
    int row = 0, y = 0;
    bool any = false, previous_title = false;
    for (size_t index = 0; index < page.items.size(); ++index) {
        const auto& item = page.items[index];
        if (item.text.empty()) {
            continue;
        }
        if (item.para_gap_before && any) {
            y += ReaderParagraphGap(para_gap, previous_title);
        }
        if (y >= reach || row >= layout.count) {
            return index;
        }
        int lines = 1;
        if (item.chapter_title) {
            lines += static_cast<int>(std::count(item.text.begin(), item.text.end(), '\n'));
        }
        while (lines-- > 0 && row < layout.count) {
            y += layout.CellHeight(row++);
        }
        previous_title = item.chapter_title;
        any = true;
    }
    return page.items.size();
}

bool PageIsTextOnly(const Page& page) {
    for (const auto& item : page.items) {
        if (item.kind == ContentKind::kImage) {
            return false;
        }
    }
    return true;
}
