/**
 * @file page_text_raster.cc
 * @brief 阅读正文页预渲 L8，供单张 lv_image 走 PARTIAL 上屏（避免逐字 I1 blend）
 */
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include "page_text_raster.h"
#include "infra/diagnostics/firmware_memory.h"
#include "reader_page_render.h"
#include "text_encoding.h"
#include "vertical_text.h"
#include "infra/mono_ink.h"

static constexpr int kGlyphScratch = 96;
// Monoleaf 1.9.3: a Bengali cluster can be wider than a letter. The buffers for one glyph grow when one asks for more.
static constexpr size_t kGlyphScratchMost = 64 * 1024;

static bool RasterCancelled(const std::atomic<bool>* cancelled) {
    return cancelled && cancelled->load(std::memory_order_relaxed);
}

static uint8_t* GlyphScratch(size_t& bytes) {
    static uint8_t* s = nullptr;
    static size_t size = 0;
    if (s != nullptr && bytes > size && bytes <= kGlyphScratchMost) {
        auto* more = static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (more != nullptr) {
            heap_caps_free(s);
            s = more;
            size = bytes;
        }
    }
    if (s == nullptr) {
        size = size_t(kGlyphScratch) * kGlyphScratch;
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
    bytes = size;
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

static uint8_t* WeightScratch(size_t bytes) {
    static uint8_t* s = nullptr;
    static size_t size = 0;
    if (bytes > kGlyphScratchMost) {
        return nullptr;
    }
    if (s == nullptr || bytes > size) {
        const size_t wanted = std::max(bytes, kWeightScratch);
        auto* more = static_cast<uint8_t*>(heap_caps_malloc(wanted, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (more == nullptr) {
            return nullptr;
        }
        heap_caps_free(s);
        s = more;
        size = wanted;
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
    uint8_t row[320] = {};
    const int lead = across + 1;  // blank pixels before and after the row, so that no place needs a check of its own
    uint8_t* out = static_cast<size_t>(w + lead) > sizeof(row) ? nullptr : WeightScratch(static_cast<size_t>(w) * h);
    if (out == nullptr) {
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

// Monoleaf: where one letter of a line stands: [x0, x1) is the step it takes, with its share of the spacing.
struct LetterSpot {
    size_t begin = 0, end = 0;  // bytes in the text of the line
    uint32_t cp = 0;
    int x0 = 0, x1 = 0;  // the same for a mark, which stands on the letter before it
};

// With `spots` nothing is drawn: the letters are only measured, by the very steps that place them on the page. With `drawn`
// they are drawn, and their places are kept as well.
static bool DrawUtf8Line(RasterImage& img, const lv_font_t* font, int x, int line_top, const char* utf8, bool faux_bold,
                         int* out_end_x, bool vertical, bool antialias, int* out_ink_bottom,
                         const TextLineSpacing& spacing, const TextGaps& gaps,
                         int weight, const std::atomic<bool>* cancelled,
                         const std::vector<TextStyleRun>* styles = nullptr,
                         std::vector<LetterSpot>* spots = nullptr, std::vector<LetterSpot>* drawn = nullptr) {
    auto* const places = spots ? spots : drawn;
    if (font == nullptr || utf8 == nullptr) {
        return false;
    }
    // The buffer belongs to the task that draws; measuring runs next to it and must not touch it.
    size_t scratch_bytes = 0;
    uint8_t* scratch = spots ? nullptr : GlyphScratch(scratch_bytes);
    if (scratch == nullptr && !spots) {
        return false;
    }
    lv_draw_buf_t draw_buf{};
    if (!spots) {
        lv_draw_buf_init(&draw_buf, kGlyphScratch, kGlyphScratch, LV_COLOR_FORMAT_A8, kGlyphScratch, scratch,
                         static_cast<size_t>(kGlyphScratch) * kGlyphScratch);
    }

    const uint8_t* const text = reinterpret_cast<const uint8_t*>(utf8);
    const size_t text_size = std::strlen(utf8);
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
    for (size_t at = 0, end = 0; at < text_size; at = end) {
        if (RasterCancelled(cancelled)) {
            return false;
        }
        uint32_t cp = 0;
        const size_t n = ReaderNextLetter(text, text_size, at, &cp);
        if (n == 0) {
            break;
        }
        end = at + n;
        while (styles && next_style < styles->size() && (*styles)[next_style].begin <= at) {
            text_style = (*styles)[next_style++].style;
        }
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
                ObserveTextGlyph(spacing_state, font, cp, gdsc, false, gaps);
            }
            const int step =
                vertical ? TextAdvanceWithGap(VerticalAdvance(cp, font->line_height, 1), gaps.letter)
                         : TextStep(std::max(1, static_cast<int>(lv_font_get_glyph_width(font, cp, 0))), cp, gaps);
            if (places) {
                const int left_x = pen_x + spacing.Offset(spacing_state.slots, spacing_state.capacity);
                places->push_back({at, at + n, cp, left_x, left_x + step});
            }
            pen_x += step;
            continue;
        }
        const bool mark = !vertical && TextZeroAdvanceMark(cp, gdsc.adv_w);
        if (track_spacing) {
            ObserveTextGlyph(spacing_state, font, cp, gdsc, true, gaps);
        }
        const int shift =
            vertical ? spacing.Offset(vertical_slot) : spacing.Offset(spacing_state.slots, spacing_state.capacity);
        if (gdsc.resolved_font == nullptr) {
            gdsc.resolved_font = font;
        }
        // Use glyph-sized geometry for both built-in and external font callbacks.
        const uint32_t glyph_stride = lv_draw_buf_width_to_stride(gdsc.box_w, LV_COLOR_FORMAT_A8);
        if (const size_t bytes = static_cast<size_t>(glyph_stride) * gdsc.box_h; !spots && bytes > draw_buf.data_size) {
            size_t more = bytes;
            scratch = GlyphScratch(more);
            if (more < bytes) {
                return false;
            }
            lv_draw_buf_init(&draw_buf, gdsc.box_w, gdsc.box_h, LV_COLOR_FORMAT_A8, glyph_stride, scratch, more);
        }
        draw_buf.header.w = gdsc.box_w;
        draw_buf.header.h = gdsc.box_h;
        draw_buf.header.stride = glyph_stride;
        draw_buf.header.cf = LV_COLOR_FORMAT_A8;
        const void* bm = spots ? nullptr : lv_font_get_glyph_bitmap(&gdsc, &draw_buf);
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
            if (places) {
                places->push_back({at, at + n, cp, mark_x + shift, mark_x + shift});
            }
            continue;  // stays on the letter before it
        }
        above_top = INT32_MAX;
        mark_x = pen_x + TextGlyphAdvance(gdsc);
        const int step =
            vertical ? TextAdvanceWithGap(
                           VerticalAdvance(cp, font->line_height, std::max(1, static_cast<int>(gdsc.adv_w))), gaps.letter)
                     : TextStep(TextGlyphAdvance(gdsc), cp, gaps);
        if (places) {
            places->push_back({at, at + n, cp, pen_x + shift, pen_x + shift + step});
        }
        pen_x += step;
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

// Monoleaf: one row of a page of horizontal text. Drawing the page and finding a word under a finger both walk the
// page with WalkTextRows and place the text with PlaceTextRow, so a word is found where it was drawn.
struct TextRow {
    const PageItem* item = nullptr;
    size_t index = 0;            // of the item on the page
    size_t begin = 0, end = 0;   // bytes of item->text; a chapter title of several lines has a row for each
    int top = 0, height = 0;     // the cell of the row
    int line_y = 0;              // top of the letters' line in it
    bool part = false;           // a line of such a chapter title
};

struct TextRowPlace {
    int x = 0;
    TextLineSpacing spacing;
};

enum class RowWalk { kDone, kStopped, kNoRoom };

template <class Row, class Picture>
static RowWalk WalkTextRows(const Page& page, const lv_font_t* font, int spacing_percent, lv_coord_t para_gap, int page_h,
                            const TextStyle& style, bool& any, Row&& on_row, Picture&& on_picture) {
    const auto layout = MakeTextLineLayout(font, page_h, spacing_percent, false, style.line_gap, style.hint_room);
    lv_coord_t y = 0;
    int row = 0;
    bool previous_title = false;
    any = false;
    for (size_t index = 0; index < page.items.size(); ++index) {
        const auto& item = page.items[index];
        if (item.kind != ContentKind::kText) {
            on_picture(y);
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
        // 章名可能含「第N章\\n章节名」：按行画并垂直推进
        const bool part = item.chapter_title && item.text.find('\n') != std::string::npos;
        for (size_t begin = 0; begin < item.text.size();) {
            const size_t newline = part ? item.text.find('\n', begin) : std::string::npos;
            const size_t end = newline == std::string::npos ? item.text.size() : newline;
            if (row >= layout.count || y + layout.CellHeight(row) > page_h) {
                return RowWalk::kNoRoom;
            }
            const int height = layout.CellHeight(row);
            if (!on_row(TextRow{&item, index, begin, end, y, height, y + layout.TextOffset(row), part})) {
                return RowWalk::kStopped;
            }
            y += height;
            ++row;
            begin = newline == std::string::npos ? item.text.size() : newline + 1;
        }
        any = true;
        previous_title = item.chapter_title;
    }
    return RowWalk::kDone;
}

static TextRowPlace PlaceTextRow(const TextRow& row, const std::string& text, const lv_font_t* font, int page_w,
                                 lv_coord_t indent_px, const TextStyle& style) {
    const auto& item = *row.item;
    const bool indent = item.para_indent && !item.chapter_title;
    TextRowPlace place;
    place.spacing = MakeTextLineSpacing(font, text, page_w - (indent ? indent_px : 0),
                                        style.justify && item.justify && !item.chapter_title, false,
                                        TextGaps(style.letter_gap, style.word_gap));
    if (item.chapter_title || item.centered) {
        place.x = place.spacing.width < page_w ? (page_w - place.spacing.width) / 2 : 0;
    } else if (indent) {
        place.x = indent_px;
    }
    return place;
}

// A letter or digit of a word that a dictionary could have; the soft hyphen of an e-book is part of its word.
static bool HitWordLetter(uint32_t cp) {
    return ReaderEnglishLetter(cp) || cp == 0xAD;
}

static bool HitWordHyphen(uint32_t cp) {
    return cp == '-' || cp == 0x2010 || cp == 0x2011;
}

// Is letter `i` of a line part of a word? An apostrophe or a hyphen is, between two letters.
static bool HitWordPart(const std::vector<LetterSpot>& spots, size_t i) {
    if (HitWordLetter(spots[i].cp)) {
        return true;
    }
    return (ReaderWordApostrophe(spots[i].cp) || HitWordHyphen(spots[i].cp)) && i > 0 && i + 1 < spots.size() &&
           HitWordLetter(spots[i - 1].cp) && HitWordLetter(spots[i + 1].cp);
}

// How wide a hint is in the font of the hints. A word that comes up again keeps its hint, and a page is drawn again for
// each change of its text, so the widths of the last hints are kept. Only one page is prepared at a time; the lock is for
// whoever else may ask.
class HintWidths {
public:
    template <class Measure>
    int Of(const lv_font_t* font, const char* text, Measure measure) {
        uint64_t key = 0xCBF29CE484222325u;
        const auto mix = [&key](uint32_t byte) { key = (key ^ byte) * 0x100000001B3u; };
        for (const char* at = text; *at; ++at) {
            mix(static_cast<uint8_t>(*at));
        }
        for (auto part : {static_cast<uint32_t>(reinterpret_cast<uintptr_t>(font)), static_cast<uint32_t>(font->line_height)}) {
            for (int i = 0; i < 4; ++i, part >>= 8) {
                mix(part & 0xFF);
            }
        }
        const size_t slot = (key >> 32) % kept_.size();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (kept_[slot].width > 0 && kept_[slot].key == key) {
                return kept_[slot].width;
            }
        }
        const int width = measure();
        if (width > 0) {  // 0: it could not be measured now
            std::lock_guard<std::mutex> lock(mutex_);
            kept_[slot] = {key, width};
        }
        return width;
    }

private:
    struct Kept {
        uint64_t key = 0;
        int width = 0;
    };
    std::mutex mutex_;
    std::array<Kept, 128> kept_;
};

static HintWidths s_hint_widths;

// Word hints of one page. Each row looks at the rows before it only, so the first rows of a page are drawn the same
// alone as with the rest of it.
class HintWriter {
public:
    HintWriter(const PageHints& hints, const TextStyle& style)
        : hints_(hints), most_(ml_hints::LeastRare(style.hints)), hyphenation_(style.hyphenation) {}

    // `spots`: the letters of the row, where they were drawn.
    bool Row(RasterImage& img, const TextRow& row, const std::string& text, const std::vector<LetterSpot>& spots,
             const lv_font_t* font, bool antialias, const std::atomic<bool>* cancelled) {
        const auto& item = *row.item;
        const bool paragraph = item.para_indent || item.para_gap_before;
        const bool cut_before = cut_ || (first_ && !paragraph && hyphenation_);
        if (paragraph || item.chapter_title) {
            sentence_ = true;
        }
        first_ = false;
        cut_ = item.hyphenated;
        if (item.chapter_title || item.centered || ml_hints::HasForeignLetter(text)) {
            sentence_ = item.chapter_title;
            return true;
        }
        // From the letters upwards: a gap, the line over the word, the hint. In a font whose letters fill the row the hint
        // moves down on them rather than up into the row before.
        const int letters_top = row.line_y + InkTop(font, 'd');
        const int mark = letters_top - 3;
        const int hint_height = hints_.font->line_height;
        const int top = std::max(mark - kPeak - 1 - Baseline(hints_.font) - hint_height / 16,
                                 row.top - InkTop(hints_.font, 0x1EA4));
        int free_x = INT32_MIN / 2;  // where the next hint of this row may begin
        for (size_t i = 0; i < spots.size();) {
            if (!HitWordPart(spots, i)) {
                const uint32_t cp = spots[i++].cp;
                sentence_ = (cp == '.' && !title_) || cp == '!' || cp == '?' || cp == 0x2026 || sentence_;
                title_ = false;
                continue;
            }
            size_t end = i + 1;
            while (end < spots.size() && HitWordPart(spots, end)) {
                ++end;
            }
            const bool starts = std::exchange(sentence_, false);
            title_ = end - i <= 3 && spots[i].cp >= 'A' && spots[i].cp <= 'Z' && end < spots.size();  // Mr. Mrs. Dr. J.
            const bool part = (i == 0 && cut_before) || (item.hyphenated && end + 1 >= spots.size());
            ml_hints::Hint hint;
            if (!part && Known(text, spots, i, end, starts, hint) &&
                std::find(seen_.begin(), seen_.end(), hint.id) == seen_.end()) {
                bool stopped = false;
                if (Write(img, hint.text, spots[i].x0, spots[end - 1].x1, top, free_x, antialias, cancelled, stopped)) {
                    seen_.push_back(hint.id);
                    Mark(img, spots[i].x0, spots[end - 1].x1, std::max(mark, top + Baseline(hints_.font) + kPeak + 1),
                         letters_top, antialias);
                }
                if (stopped) {
                    return false;
                }
            }
            i = end;
        }
        return true;
    }

private:
    bool Known(const std::string& text, const std::vector<LetterSpot>& spots, size_t first, size_t end, bool starts,
               ml_hints::Hint& hint) const {
        if (end - first < 3 || end - first > 40) {
            return false;
        }
        std::string word;
        bool capital = false;
        for (size_t i = first; i < end; ++i) {
            const uint32_t cp = spots[i].cp;
            if (cp >= 'A' && cp <= 'Z') {
                if (i != first) {
                    return false;  // an abbreviation, or shouted
                }
                capital = true;
                word += static_cast<char>(cp + 32);
            } else if (ReaderWordApostrophe(cp)) {
                word += '\'';
            } else if (HitWordHyphen(cp)) {
                word += '-';
            } else if (cp >= '0' && cp <= '9') {
                return false;
            } else if (cp != 0xAD) {
                word.append(text, spots[i].begin, spots[i].end - spots[i].begin);
            }
        }
        if (capital && !starts) {
            return false;  // a name
        }
        if (word.size() > 2 && word.compare(word.size() - 2, 2, "'s") == 0) {
            word.resize(word.size() - 2);
        }
        return hints_.list->Find(word, hint) && hint.rare <= most_ && !(capital && hint.name) && hint.text[0] != 0;
    }

    static int Baseline(const lv_font_t* font) { return font->line_height - font->base_line; }

    // Where the ink of a letter begins below the top of its line.
    static int InkTop(const lv_font_t* font, uint32_t letter) {
        lv_font_glyph_dsc_t glyph{};
        return lv_font_get_glyph_dsc(font, &glyph, letter, 0) && glyph.box_h > 0 ? Baseline(font) - glyph.box_h - glyph.ofs_y : 0;
    }

    // A thin line over the whole word with a peak in the middle: this hint belongs to this word.
    static void Mark(RasterImage& img, int x0, int x1, int y, int below, bool antialias) {
        if (y >= below || y >= img.height || x1 - x0 < 4 * kPeak) {
            return;
        }
        const uint8_t ink = antialias ? 0x50 : 0;
        const int middle = (x0 + x1) / 2;
        for (int x = std::max(x0, 0); x < std::min(x1, static_cast<int>(img.width)); ++x) {
            const int up = std::max(0, kPeak - std::abs(x - middle));
            if (y - up >= 0) {
                uint8_t& pixel = img.pixels[static_cast<size_t>(y - up) * img.width + x];
                pixel = std::min(pixel, ink);
            }
        }
    }

    int Width(const char* text) const {
        return s_hint_widths.Of(hints_.font, text, [&] {
            int end = 0;
            std::vector<LetterSpot> none;
            RasterImage empty;
            return DrawUtf8Line(empty, hints_.font, 0, 0, text, false, &end, false, false, nullptr, TextLineSpacing{}, 0, 0,
                                nullptr, nullptr, &none) ? end : 0;
        });
    }

    // Over the middle of the word; to the right of the hint before it; or its first part alone; or not at all.
    bool Write(RasterImage& img, const char* text, int x0, int x1, int top, int& free_x, bool antialias,
               const std::atomic<bool>* cancelled, bool& stopped) const {
        std::string shown = text;
        for (;;) {
            const int width = Width(shown.c_str());
            const int page = img.width;
            const int x = std::max(std::clamp((x0 + x1 - width) / 2, 0, std::max(0, page - width)), free_x);
            const int over = std::min(x + width, x1) - std::max(x, x0);
            if (width > 0 && x + width <= page && over * 2 >= std::min(width, x1 - x0)) {
                stopped = !DrawUtf8Line(img, hints_.font, x, top, shown.c_str(), false, nullptr, false, antialias, nullptr,
                                        TextLineSpacing{}, 0, kHintWeight * (hints_.font->line_height < 32), cancelled);
                free_x = x + width + hints_.font->line_height / 2;
                return !stopped;
            }
            const size_t comma = shown.find(',');
            if (comma == std::string::npos) {
                return false;
            }
            shown.resize(comma);
        }
    }

    static constexpr int kPeak = 4;
    static constexpr int kHintWeight = 3;  // the smallest size is in the firmware in one weight only: made bolder here

    const PageHints& hints_;
    const int most_;
    const bool hyphenation_;
    std::vector<uint32_t> seen_;  // each word once on a page
    bool sentence_ = false;       // the next word starts a sentence; not known at the top of a page
    bool title_ = false;          // a name comes after the point that follows
    bool cut_ = false;            // the row before ended inside a word
    bool first_ = true;
};

bool RasterPageTextToL8(const Page& page, const lv_font_t* font, int spacing_percent, lv_coord_t para_gap, int page_w,
                        int page_h, int underline_mode, RasterImage& out, bool antialias, std::vector<int>* image_tops,
                        const TextStyle& style, const std::atomic<bool>* cancelled, const PageHints& hints) {
    out.Reset();
    if (image_tops) {
        image_tops->clear();
    }
    if (font == nullptr || page_w <= 0 || page_h <= 0) {
        return false;
    }
    const int image_h = EstimatePageTextHeight(page, font, spacing_percent, para_gap, page_h, style.line_gap,
                                              style.hint_room);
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
    bool any = false;
    const bool with_hints = style.hint_room > 0 && style.hints > 0 && hints.list && hints.font;
    HintWriter writer(hints, style);
    std::vector<LetterSpot> letters;
    const auto draw_row = [&](const TextRow& row) {
        letters.clear();
        if (RasterCancelled(cancelled)) {
            return false;
        }
        const auto& item = *row.item;
        const std::string line = row.part ? item.text.substr(row.begin, row.end - row.begin) : std::string();
        const std::string& text = row.part ? line : item.text;
        const auto place = PlaceTextRow(row, text, font, page_w, indent_px, style);
        int end_x = place.x;
        int ink_bottom = -1;
        const bool underline = !item.chapter_title && (underline_mode == 1 || underline_mode == 2);
        if (!DrawUtf8Line(out, font, place.x, row.line_y, text.c_str(), item.chapter_title, underline ? &end_x : nullptr,
                          false, antialias, underline ? &ink_bottom : nullptr, place.spacing,
                          TextGaps(style.letter_gap, style.word_gap),
                          style.weight, cancelled, row.part ? nullptr : &item.styles, nullptr,
                          with_hints ? &letters : nullptr)) {
            return false;
        }
        if (with_hints && !writer.Row(out, row, text, letters, font, antialias, cancelled)) {
            return false;
        }
        if (underline) {
            const int row_remaining = row.top + row.height - row.line_y;
            const int ul_top = ReaderAlignedUnderlineTop(font->line_height, ink_bottom,
                                                        style.underline_offset, row_remaining);
            if (ul_top >= 0) {
                DrawUnderline(out, place.x, end_x - 1, row.line_y + ul_top, underline_mode);
            }
        }
        return true;
    };
    const auto keep_top = [&](int top) {
        if (image_tops) {
            image_tops->push_back(top);
        }
    };
    if (WalkTextRows(page, font, spacing_percent, para_gap, page_h, style, any, draw_row, keep_top) !=
        RowWalk::kDone) {
        out.Reset();
        return false;
    }
    return FinishTextRaster(out, antialias, style.aa_strength, cancelled) && any;
}

enum class LineJoin { kNone, kSame, kDropHyphen };

// Does the word at the end of `first` go on at the start of `second`, the next line of the text?
static LineJoin JoinedLines(const PageItem& first, const PageItem& second) {
    if (first.kind != ContentKind::kText || second.kind != ContentKind::kText || second.para_gap_before ||
        second.para_indent || first.chapter_title != second.chapter_title || first.text.empty() || second.text.empty() ||
        first.text.find('\n') != std::string::npos || second.text.find('\n') != std::string::npos) {
        return LineJoin::kNone;
    }
    uint32_t cp = 0, before = 0, last = 0, next = 0;
    for (size_t i = 0; i < first.text.size();) {
        i += std::max<size_t>(1, ReaderUtf8Decode(first.text, i, &cp));
        before = last;
        last = cp;
    }
    ReaderUtf8Decode(second.text, 0, &next);
    if (!HitWordLetter(next)) {
        return LineJoin::kNone;
    }
    if (first.hyphenated) {
        return last == '-' && HitWordLetter(before) ? LineJoin::kDropHyphen : LineJoin::kNone;
    }
    // Spaces at the end of a line are not kept, so only the places in the book tell whether there was one.
    const bool known = first.source_block != UINT32_MAX && second.source_block != UINT32_MAX;
    if (known && (first.source_chapter != second.source_chapter || first.source_block != second.source_block ||
                  first.source_begin + first.text.size() != second.source_begin)) {
        return LineJoin::kNone;
    }
    if (HitWordHyphen(last)) {
        return HitWordLetter(before) ? LineJoin::kSame : LineJoin::kNone;
    }
    return known && HitWordLetter(last) ? LineJoin::kSame : LineJoin::kNone;
}

// The part of a word that a line starts or ends with, without its place.
static std::string WordAtEdge(const std::string& text, bool at_end, bool drop_hyphen) {
    std::vector<LetterSpot> spots;
    const size_t size = text.size() - (drop_hyphen ? 1 : 0);
    for (size_t i = 0; i < size;) {
        uint32_t cp = 0;
        const size_t n = std::max<size_t>(1, ReaderUtf8Decode(text, i, &cp));
        spots.push_back({i, i + n, cp, 0, 0});
        i += n;
    }
    if (spots.empty()) {
        return {};
    }
    if (!at_end) {
        size_t i = 0;
        while (i < spots.size() && HitWordPart(spots, i)) {
            ++i;
        }
        return text.substr(0, i ? spots[i - 1].end : 0);
    }
    size_t i = spots.size();
    // A hyphen of the word itself may be the last sign of its line.
    if (HitWordHyphen(spots[i - 1].cp) && i > 1) {
        --i;
    }
    while (i > 0 && HitWordPart(spots, i - 1)) {
        --i;
    }
    return text.substr(i < spots.size() ? spots[i].begin : size, i < spots.size() ? size - spots[i].begin : 0);
}

bool TextWordAt(const Page& page, const lv_font_t* font, int spacing_percent, lv_coord_t para_gap, int page_w, int page_h,
                int x, int y, TextWordHit& out, const TextStyle& style,
                const std::function<bool(int, Page&)>& neighbour) {
    out = {};
    if (font == nullptr || page_w <= 0 || page_h <= 0 || x < 0 || x >= page_w || y < 0) {
        return false;
    }
    std::vector<TextRow> rows;
    bool any = false;
    if (WalkTextRows(page, font, spacing_percent, para_gap, page_h, style, any,
                     [&](const TextRow& row) { rows.push_back(row); return true; }, [](int) {}) != RowWalk::kDone) {
        return false;
    }
    const lv_coord_t indent_px = ParaIndentPadPx(font, style.indent_chars);
    const auto letters = [&](const TextRow& row, std::vector<LetterSpot>& spots) {
        const std::string text = row.item->text.substr(row.begin, row.end - row.begin);
        const auto place = PlaceTextRow(row, text, font, page_w, indent_px, style);
        RasterImage none;
        return DrawUtf8Line(none, font, place.x, row.line_y, text.c_str(), false, nullptr, false, false, nullptr,
                            place.spacing, TextGaps(style.letter_gap, style.word_gap), 0, nullptr, nullptr, &spots) && !spots.empty();
    };
    const auto mark = [&](const TextRow& row, const std::vector<LetterSpot>& spots, size_t first, size_t last) {
        out.lines.push_back({std::max(0, spots[first].x0), std::min(page_w, spots[last].x1),
                             static_cast<int>(row.line_y + font->line_height), row.top + row.height});
    };

    size_t at = 0;
    while (at < rows.size() && !(y >= rows[at].top && y < rows[at].top + rows[at].height)) {
        ++at;
    }
    std::vector<LetterSpot> spots;
    if (at == rows.size() || !letters(rows[at], spots)) {
        return false;
    }
    size_t touched = 0;
    while (touched < spots.size() && !(x >= spots[touched].x0 && x < spots[touched].x1)) {
        ++touched;
    }
    if (touched == spots.size() || TextWordSpace(spots[touched].cp)) {
        return false;
    }
    const auto& item = *rows[at].item;
    const bool added_hyphen = item.hyphenated && rows[at].end == item.text.size() && spots.back().cp == '-';
    if (!HitWordPart(spots, touched)) {
        // On a comma or a quote: the word it stands at.
        size_t left = touched, right = touched;
        while (left > 0 && !HitWordPart(spots, left) && !TextWordSpace(spots[left].cp)) {
            --left;
        }
        while (right + 1 < spots.size() && !HitWordPart(spots, right) && !TextWordSpace(spots[right].cp)) {
            ++right;
        }
        touched = HitWordPart(spots, left) ? left : right;
        if (!HitWordPart(spots, touched)) {
            return false;
        }
    }
    size_t first = touched, last = touched;
    while (first > 0 && HitWordPart(spots, first - 1)) {
        --first;
    }
    while (last + 1 < spots.size() && HitWordPart(spots, last + 1)) {
        ++last;
    }
    const std::string line = item.text.substr(rows[at].begin, rows[at].end - rows[at].begin);
    out.word = line.substr(spots[first].begin, spots[last].end - spots[first].begin);
    out.source_chapter = item.source_chapter;
    out.source_block = item.source_block;
    const bool placed = item.source_block != UINT32_MAX && !item.chapter_title;
    out.source_begin = item.source_begin + (placed ? static_cast<uint32_t>(spots[first].begin) : 0);
    out.source_end = placed ? item.source_begin + static_cast<uint32_t>(spots[last].end) : item.source_end;

    // The word goes on in the next line, or came from the one before it: also across the edge of the page.
    struct Place {
        const Page* page;
        size_t index;
        const PageItem& Item() const { return page->items[index]; }
    };
    const auto next_to = [&](Place place, int step, Page& other) {
        for (;;) {
            for (size_t i = place.index + static_cast<size_t>(step); i < place.page->items.size(); i += static_cast<size_t>(step)) {
                if (place.page->items[i].kind != ContentKind::kText || !place.page->items[i].text.empty()) {
                    return Place{place.page, i};
                }
            }
            if (place.page != &page || !neighbour || !neighbour(step, other)) {
                return Place{nullptr, 0};
            }
            place = {&other, step > 0 ? SIZE_MAX : other.items.size()};
        }
    };
    // Marks bytes [begin, end) of a line that is on this page.
    const auto mark_part = [&](Place place, size_t begin, size_t end, bool before) {
        const auto row = std::find_if(rows.begin(), rows.end(), [&](const TextRow& r) { return r.index == place.index; });
        std::vector<LetterSpot> part;
        if (place.page != &page || row == rows.end() || !letters(*row, part)) {
            return;
        }
        size_t from = 0, to = part.size() - 1;
        while (from < to && part[from].begin < begin) {
            ++from;
        }
        while (to > from && part[to].end > end) {
            --to;
        }
        mark(*row, part, from, to);
        if (before) {
            std::rotate(out.lines.begin(), out.lines.end() - 1, out.lines.end());
        }
    };
    constexpr int kMaxLines = 8;  // of one word
    // The hyphen that was added at the end of the line belongs to the picture of the word, not to the word.
    const bool hyphen_after = last + 2 == spots.size() && HitWordHyphen(spots.back().cp);
    mark(rows[at], spots, first, hyphen_after && added_hyphen ? spots.size() - 1 : last);

    Page other;
    Place place{&page, rows[at].index};
    for (int n = 0; n < kMaxLines && first == 0 && rows[at].begin == 0 && !place.Item().para_gap_before &&
                    !place.Item().para_indent; ++n) {
        const auto before = next_to(place, -1, other);
        const auto join = before.page ? JoinedLines(before.Item(), place.Item()) : LineJoin::kNone;
        if (join == LineJoin::kNone) {
            break;
        }
        const auto& text = before.Item().text;
        const size_t shown = text.size() - (join == LineJoin::kDropHyphen ? 1 : 0);
        const std::string part = WordAtEdge(text, true, join == LineJoin::kDropHyphen);
        out.word.insert(0, part);
        if (placed) {
            out.source_begin = before.Item().source_begin + static_cast<uint32_t>(shown - part.size());
        }
        mark_part(before, shown - part.size(), text.size(), true);
        if (part.size() != shown) {
            break;
        }
        place = before;
    }
    place = {&page, rows[at].index};
    bool to_end = rows[at].end == item.text.size() && (last + 1 == spots.size() || hyphen_after);
    bool hyphen = hyphen_after;
    for (int n = 0; n < kMaxLines && to_end; ++n) {
        const auto after = next_to(place, 1, other);
        const auto join = after.page ? JoinedLines(place.Item(), after.Item()) : LineJoin::kNone;
        if (join == LineJoin::kNone) {
            break;
        }
        if (join == LineJoin::kSame && hyphen) {
            // The hyphen of the word itself, the last sign of its line.
            const auto& text = place.Item().text;
            size_t from = text.size() - 1;
            while (from > 0 && (static_cast<uint8_t>(text[from]) & 0xC0) == 0x80) {
                --from;
            }
            out.word += text.substr(from);
            if (n == 0) {
                out.lines.back().x1 = std::min(page_w, spots.back().x1);
            }
        }
        const auto& text = after.Item().text;
        const std::string part = WordAtEdge(text, false, false);
        out.word += part;
        if (placed) {
            out.source_end = after.Item().source_begin + static_cast<uint32_t>(part.size());
        }
        uint32_t rest = 0;
        const size_t rest_bytes = ReaderUtf8Decode(text, part.size(), &rest);
        hyphen = rest_bytes > 0 && HitWordHyphen(rest) && part.size() + rest_bytes == text.size();
        to_end = part.size() == text.size() || hyphen;
        mark_part(after, 0, part.size() + (hyphen ? rest_bytes : 0), false);
        place = after;
    }
    for (size_t i; (i = out.word.find("\xC2\xAD")) != std::string::npos;) {
        out.word.erase(i, 2);
    }
    constexpr size_t kMaxWordBytes = 96;
    return !out.word.empty() && out.word.size() <= kMaxWordBytes;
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
                           int line_gap, int above) {
    if (!font || max_h <= 0) {
        return 0;
    }
    const auto layout = MakeTextLineLayout(font, max_h, spacing_percent, false, line_gap, above);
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
                      int visible_h, int line_gap, int above) {
    if (!font || page_h <= 0 || visible_h <= 0 || visible_h >= page_h || !PageIsTextOnly(page)) {
        return page.items.size();
    }
    const auto layout = MakeTextLineLayout(font, page_h, spacing_percent, false, line_gap, above);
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
