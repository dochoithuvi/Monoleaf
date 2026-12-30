#pragma once

#include <algorithm>
#include <string>
#include "lvgl.h"
#include "reader_letters.h"
#include "vertical_text.h"

/** @brief 识别允许收回行尾空白的逗号、顿号和句号 */
inline bool CompactTextPunctuation(uint32_t cp) {
    return cp == ',' || cp == '.' || cp == 0xFF0C || cp == 0x3001 || cp == 0x3002;
}

/** @brief 在字形步进上加入额外字距，并保证至少前进一像素 */
inline int TextAdvanceWithGap(int advance, int letter_gap) {
    return std::max(1, advance + letter_gap);
}

/** @brief Monoleaf: the pixels the reader asked for after each letter, and on top of them for a space between two words. */
struct TextGaps {
    int letter = 0;
    int word = 0;
    constexpr TextGaps(int letter_gap = 0, int word_gap = 0) : letter(letter_gap), word(word_gap) {}
};

/**
 * @brief Monoleaf: the step of one glyph of a horizontal line. Layout, line measuring and drawing all take it from here,
 * so a page always holds the lines it was laid out with. Only the space and the no-break space take the word spacing;
 * the thin spaces before French punctuation do not. A space gives up at most a third of its width.
 */
inline int TextStep(int advance, uint32_t cp, const TextGaps& gaps) {
    const bool word = gaps.word != 0 && (cp == ' ' || cp == 0xA0);
    return TextAdvanceWithGap(advance, gaps.letter + (word ? std::max(gaps.word, -advance / 3) : 0));
}

/** @brief 取得至少一像素的字体声明步进，供分页和绘制共同使用 */
inline int TextGlyphAdvance(const lv_font_glyph_dsc_t& glyph) {
    return std::max(1, static_cast<int>(glyph.adv_w));
}

/**
 * @brief Monoleaf: a combining mark (Thai vowels and tone marks, Latin accents written as separate code points) that
 * the font draws over or under the previous letter. It takes no width and no letter gap, and is never a gap that
 * justification widens. The same test is used by layout, line measuring and drawing.
 */
inline bool TextZeroAdvanceMark(uint32_t cp, int adv_w) {
    return adv_w <= 0 && ReaderZeroWidthMark(cp);
}

/** @brief Monoleaf: a space between two words, of any width; the ideographic space is as wide as a letter and is not one. */
inline bool TextWordSpace(uint32_t cp) {
    return cp == ' ' || cp == 0xA0 || (cp >= 0x2000 && cp <= 0x200A) || cp == 0x202F || cp == 0x205F;
}

/** @brief 取得行尾小标点可让出的尾部空白，保留字形及 2px 右侧余量。 */
inline int TextTailBlank(uint32_t cp, const lv_font_glyph_dsc_t& glyph) {
    return CompactTextPunctuation(cp) && glyph.box_w > 0
               ? std::max(0, static_cast<int>(glyph.adv_w) - glyph.ofs_x - glyph.box_w - 2)
               : 0;
}

/** @brief 将已查询字形的实际边界、步进和尾部空白计入当前行字距状态 */
inline void ObserveTextGlyph(TextSpacingState& spacing, const lv_font_t* font, uint32_t cp,
                             const lv_font_glyph_dsc_t& glyph, bool known = true, const TextGaps& gaps = {}) {
    // Monoleaf: CJK text spreads justification over every gap; between two Latin-script characters the extra
    // space goes only to word spaces, so letters are never pulled apart.
    if (TextZeroAdvanceMark(cp, glyph.adv_w)) {
        return;  // drawn on the previous letter: no advance, no gap of its own
    }
    bool expand = !VerticalClosing(cp);
    const uint32_t prev = spacing.last_cp;
    if (expand && prev != 0 && !ReaderWideGlyph(prev) && !ReaderWideGlyph(cp)) {
        expand = cp == ' ' || cp == 0xA0 || cp == '\t';
    }
    spacing.last_cp = cp;
    const int advance = TextStep(TextGlyphAdvance(glyph), cp, gaps);
    spacing.Observe(advance, glyph.ofs_x, glyph.box_w, known,
                    std::max(1, static_cast<int>(font->line_height) / 12), expand,
                    known ? std::max(0, TextTailBlank(cp, glyph) + gaps.letter) : 0, TextWordSpace(cp) ? advance : 0);
}

/** @brief 按实际字形边界累计每处可收紧空白，闭合标点前不分配对齐空白。 */
inline void ObserveTextGlyph(TextSpacingState& spacing, const lv_font_t* font, uint32_t cp,
                             const TextGaps& gaps = {}) {
    if (!font) {
        spacing.capacity = 0;
        spacing.known = false;
        return;
    }
    lv_font_glyph_dsc_t glyph{};
    const bool known = lv_font_get_glyph_dsc(font, &glyph, cp, 0);
    ObserveTextGlyph(spacing, font, cp, glyph, known, gaps);
}

struct TextLineSpacing {
    int width = 0;     // 最终行宽，含压缩及两端对齐
    int trim = 0;      // 仅在溢出时收回行尾小标点的尾部空白
    int shrink = 0;    // 当前行需要收紧的像素总数
    int capacity = 0;  // 可安全收紧的像素总数
    int extra = 0;     // 两端对齐需要分配的额外像素总数
    int gaps = 0;      // 可分配对齐空白的间隔数

    /** @brief 按已经过的间隔及收紧容量分配累计位移，保持像素取整结果一致 */
    int Offset(int slot, int used_capacity = 0) const {
        return (shrink != 0 && capacity > 0 ? -static_cast<int>(static_cast<int64_t>(shrink) * used_capacity / capacity) : 0) +
               (extra != 0 && gaps > 0 ? static_cast<int>(static_cast<int64_t>(extra) * slot / gaps) : 0);
    }
};

/** @brief 生成分页、位图及标签共用的字距；仅收紧真实空白，不缩放字形。 */
inline TextLineSpacing MakeTextLineSpacing(const lv_font_t* font, const std::string& text, int available, bool justify,
                                           bool vertical = false, const TextGaps& gaps = {}) {
    TextLineSpacing spacing;
    if (!font) {
        return spacing;
    }
    TextSpacingState state;
    int glyphs = 0;
    uint32_t last_cp = 0;
    for (size_t i = 0; i < text.size();) {
        uint32_t cp = 0;
        const size_t n = ReaderNextLetter(reinterpret_cast<const uint8_t*>(text.data()), text.size(), i, &cp);
        if (!n || cp == '\n' || cp == '\r') {
            return spacing;
        }
        if (vertical) {
            spacing.width +=
                TextAdvanceWithGap(VerticalAdvance(cp, font->line_height,
                                                   std::max(1, static_cast<int>(lv_font_get_glyph_width(font, cp, 0)))),
                                   gaps.letter);
        } else {
            lv_font_glyph_dsc_t glyph{};
            const bool known = lv_font_get_glyph_dsc(font, &glyph, cp, 0);
            ObserveTextGlyph(state, font, cp, glyph, known, gaps);
            if (!TextZeroAdvanceMark(cp, glyph.adv_w)) {
                spacing.width += TextStep(TextGlyphAdvance(glyph), cp, gaps);
            }
        }
        ++glyphs;
        last_cp = cp;
        i += n;
    }
    spacing.gaps = vertical ? std::max(0, glyphs - 1) : state.slots;
    spacing.capacity = vertical ? 0 : state.capacity;
    const int need = std::max(0, spacing.width - available);
    if (!vertical && CanFitTrailingPunctuation(last_cp, spacing.width, available, state)) {
        spacing.trim = std::min(need, state.tail_blank);
        spacing.shrink = need - spacing.trim;
    }
    spacing.width -= spacing.trim + spacing.shrink;
    if (justify && spacing.gaps > 0) {
        spacing.extra = std::max(0, available - spacing.width);
    }
    spacing.width += spacing.extra;
    return spacing;
}
