#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

// Monoleaf: word-aware layout for Latin-script text (English, Vietnamese, French, German...).
// A "word letter" is any letter or digit of a Latin, Greek or Cyrillic script, including Vietnamese letters with
// diacritics (U+1E00..U+1EFF) and combining marks. Lines never break inside a word; only a word longer than a whole
// line is split. CJK text keeps the original per-character breaking.
static inline bool ReaderEnglishLetter(uint32_t cp) {
    if (cp < 0x80) {
        return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || (cp >= '0' && cp <= '9');
    }
    return (cp >= 0x00C0 && cp <= 0x024F && cp != 0x00D7 && cp != 0x00F7) ||  // Latin-1 letters, Latin Extended
           (cp >= 0x0250 && cp <= 0x02AF) ||                                    // IPA
           (cp >= 0x0300 && cp <= 0x036F) ||                                    // combining diacritics
           (cp >= 0x0370 && cp <= 0x03FF && cp != 0x037E && cp != 0x0387) ||   // Greek
           (cp >= 0x0400 && cp <= 0x052F) ||                                    // Cyrillic
           (cp >= 0x1E00 && cp <= 0x1EFF) ||                                    // Latin Extended Additional
           (cp >= 0xFB00 && cp <= 0xFB06);                                      // Latin ligatures
}

/** @brief Apostrophe inside a word (don't, l'homme). */
static inline bool ReaderWordApostrophe(uint32_t cp) {
    return cp == '\'' || cp == 0x2019;
}

/** @brief CJK and other full-width scripts, laid out character by character. */
static inline bool ReaderWideGlyph(uint32_t cp) {
    return cp >= 0x2E80 && !(cp >= 0xFB00 && cp <= 0xFB4F);
}

/** @brief Decode one UTF-8 code point (no validation beyond length); returns its byte count, 0 at end. */
static inline size_t ReaderUtf8Decode(std::string_view text, size_t pos, uint32_t* cp) {
    if (pos >= text.size()) {
        return 0;
    }
    const auto b0 = static_cast<unsigned char>(text[pos]);
    size_t n = b0 < 0x80 ? 1 : (b0 >> 5) == 0x6 ? 2 : (b0 >> 4) == 0xE ? 3 : (b0 >> 3) == 0x1E ? 4 : 1;
    if (pos + n > text.size()) {
        n = 1;
    }
    uint32_t value = n == 1 ? b0 : n == 2 ? (b0 & 0x1Fu) : n == 3 ? (b0 & 0x0Fu) : (b0 & 0x07u);
    for (size_t k = 1; k < n; ++k) {
        value = (value << 6) | (static_cast<unsigned char>(text[pos + k]) & 0x3Fu);
    }
    *cp = n == 1 && b0 >= 0x80 ? 0xFFFD : value;
    return n;
}

/** @brief Number of code points in a UTF-8 string. */
static inline size_t ReaderUtf8Count(std::string_view text) {
    size_t count = 0;
    for (unsigned char c : text) {
        count += (c & 0xC0) != 0x80;
    }
    return count;
}

/** @brief End (byte offset) of the word that starts at begin: letters, plus apostrophes between letters. */
static inline size_t ReaderWordEnd(std::string_view text, size_t begin) {
    size_t pos = begin;
    uint32_t prev = 0;
    while (pos < text.size()) {
        uint32_t cp = 0;
        const size_t n = ReaderUtf8Decode(text, pos, &cp);
        if (n == 0) {
            break;
        }
        if (ReaderEnglishLetter(cp)) {
            pos += n;
            prev = cp;
            continue;
        }
        if (ReaderWordApostrophe(cp) && ReaderEnglishLetter(prev)) {
            uint32_t next = 0;
            if (ReaderUtf8Decode(text, pos + n, &next) && ReaderEnglishLetter(next)) {
                pos += n;
                prev = cp;
                continue;
            }
        }
        break;
    }
    return pos;
}

/** @brief Start (byte offset) of the word that ends at end, for splitting text without cutting a word. */
static inline size_t ReaderWordStart(std::string_view text, size_t end) {
    size_t pos = std::min(end, text.size());
    while (pos > 0) {
        size_t start = pos - 1;
        while (start > 0 && (static_cast<unsigned char>(text[start]) & 0xC0) == 0x80) {
            --start;
        }
        uint32_t cp = 0;
        ReaderUtf8Decode(text, start, &cp);
        if (!ReaderEnglishLetter(cp) && !ReaderWordApostrophe(cp)) {
            break;
        }
        pos = start;
    }
    return pos;
}

struct ReaderEnglishBreak {
    size_t prefix = 0; // 当前行保留的源字节数，不含显示用连字符
    bool move_word = false; // 整个单词移至下一行
    bool hyphen = false; // 分词处追加显示用连字符
};

static constexpr size_t kReaderEnglishSuffixLimit = 2; // kept for the TXT probe buffer size

// Keep the previous fingerprint for enabled and vertical modes, and distinguish the
// horizontal disabled mode from the same legacy layout for every input fingerprint.
static inline uint32_t ReaderHyphenationFingerprint(uint32_t fingerprint, bool vertical, bool enabled) {
    return (!vertical && !enabled) ? fingerprint ^ 0x48595030u : fingerprint;
}

// Monoleaf: a word that fits stays on the line; otherwise it moves whole to the next line. Only a word wider than a
// whole line is split, optionally with a display-only hyphen. `word` is UTF-8; prefix is in bytes.
template <bool Hyphenation, typename GlyphWidth>
static ReaderEnglishBreak ReaderPlanEnglishBreakImpl(std::string_view word, int available,
                                                    size_t source_capacity, bool empty_line,
                                                    const GlyphWidth& glyph_width) {
    const int hyphen_width = Hyphenation ? glyph_width('-') : 0;
    size_t prefix = 0, plain_prefix = 0;
    int width = 0;
    bool fits = true;
    uint32_t prev = 0;
    for (size_t i = 0; i < word.size();) {
        uint32_t cp = 0;
        const size_t n = ReaderUtf8Decode(word, i, &cp);
        if (n == 0) {
            break;
        }
        width += glyph_width(cp);
        const size_t end = i + n;
        if (width > available || end > source_capacity) {
            fits = false;
            break;
        }
        plain_prefix = end;
        if constexpr (Hyphenation) {
            uint32_t next = 0;
            const bool more = ReaderUtf8Decode(word, end, &next) != 0;
            // Preserve the legacy split when enabled, without lookahead in the default mode.
            if (more && ReaderEnglishLetter(cp) && ReaderEnglishLetter(next) && prev != 0 &&
                width + hyphen_width <= available && end + 1 <= source_capacity) {
                prefix = end;
            }
            prev = cp;
        }
        i = end;
    }
    if (fits) {
        return {word.size(), false, false};
    }
    if (!empty_line) {
        return {0, true, false};
    }
    if (prefix != 0) {
        return {prefix, false, true};
    }
    if (plain_prefix == 0) {
        uint32_t cp = 0;
        plain_prefix = std::max<size_t>(1, ReaderUtf8Decode(word, 0, &cp));
    }
    return {plain_prefix, false, false};
}

template <typename GlyphWidth>
static ReaderEnglishBreak ReaderPlanEnglishBreak(std::string_view word, int available,
                                                size_t source_capacity, bool empty_line,
                                                const GlyphWidth& glyph_width, bool hyphenation = false) {
    // Select the mode once per word, avoiding an extra branch for every glyph.
    if (hyphenation) {
        return ReaderPlanEnglishBreakImpl<true>(word, available, source_capacity, empty_line, glyph_width);
    }
    return ReaderPlanEnglishBreakImpl<false>(word, available, source_capacity, empty_line, glyph_width);
}

/** @brief 计算竖排字符步进，小标点采用半格，空白优先使用实际字体步进 */
inline int VerticalAdvance(uint32_t cp, int cell, int glyph_advance = 0) {
    switch (cp) {
        case ',':
        case '.':
        case 0xFF0C:
        case 0x3001:
        case 0x3002:
            return (cell + 1) / 2;
        case ' ':
        case '\t':
        case 0xA0:
            return glyph_advance > 0 ? glyph_advance : (cell + 1) / 2;
        default:
            return cell;
    }
}

/** @brief 识别不宜位于行末或列末的开括号及前引号 */
inline bool VerticalOpening(uint32_t cp) {
    switch (cp) {
        case '(':
        case '[':
        case '{':
        case 0xFF08:
        case 0xFF3B:
        case 0xFF5B:
        case 0x2018:
        case 0x201C:
        case 0x3008:
        case 0x300A:
        case 0x300C:
        case 0x300E:
        case 0x3010:
        case 0x3014:
        case 0x3016:
        case 0x3018:
        case 0x301A:
        case 0xFE41:
        case 0xFE43:
            return true;
        default:
            return false;
    }
}

/** @brief 识别不宜位于行首或列首的闭括号、后引号及标点 */
inline bool VerticalClosing(uint32_t cp) {
    switch (cp) {
        case ',':
        case '.':
        case ':':
        case ';':
        case '!':
        case '?':
        case ')':
        case ']':
        case '}':
        case 0xFF09:
        case 0xFF3D:
        case 0xFF5D:
        case 0xFF0C:
        case 0x3001:
        case 0x3002:
        case 0xFF1A:
        case 0xFF1B:
        case 0xFF01:
        case 0xFF1F:
        case 0x2019:
        case 0x201D:
        case 0x3009:
        case 0x300B:
        case 0x300D:
        case 0x300F:
        case 0x3011:
        case 0x3015:
        case 0x3017:
        case 0x3019:
        case 0x301B:
        case 0xFE42:
        case 0xFE44:
            return true;
        default:
            return false;
    }
}

/** @brief 按标点首尾禁则判断相邻码点之间是否允许换行或换列 */
inline bool VerticalCanBreak(uint32_t before, uint32_t after) {
    return !VerticalOpening(before) && !VerticalClosing(after) &&
           !(before == after && (before == 0x2014 || before == 0x2026));
}

// 按每处实际空白累计收紧容量，保留 1px 净空及标题加粗的 1px 余量。
struct TextSpacingState {
    int capacity = 0;    // 当前行可安全收紧的总像素数
    int tail_blank = 0;  // 末字符为小标点时可收回的尾部空白
    int advance = 0;     // 上一有墨迹字形至当前字符的累计步进
    int right = 0;       // 上一有墨迹字形的右边界，不含边界像素
    int gaps = 0;        // 上一有墨迹字形之后的间隔数
    int slots = 0;       // 可用于两端对齐的间隔数
    bool ink = false;    // 已遇到非空字形
    bool seen = false;   // 已遇到字符
    bool known = true;   // 当前行的字形边界均已知
    uint32_t last_cp = 0;  // Monoleaf: previous code point, to justify Latin text at spaces only

    /** @brief 累计字形间可安全收紧的真实空白，未知边界时停止收紧并记录对齐间隔 */
    void Observe(int glyph_advance, int offset, int box_width, bool glyph_known, int gap_limit, bool expand,
                 int trailing_blank = 0) {
        tail_blank = glyph_known ? trailing_blank : 0;
        if (seen && expand) {
            ++slots;
        }
        seen = true;
        known = known && glyph_known;
        if (!known) {
            capacity = 0;
        }
        if (box_width > 0) {
            if (ink && known) {
                capacity += std::min(std::max(0, advance + offset - right - 2), gap_limit * gaps);
            }
            ink = true;
            right = offset + box_width;
            advance = glyph_advance;
            gaps = 1;
        } else if (ink) {
            advance += glyph_advance;
            ++gaps;
        }
    }
};

/** @brief 判断超宽行能否通过安全收紧和收回尾部空白容纳末尾标点 */
inline bool CanFitTrailingPunctuation(uint32_t cp, int width, int available, const TextSpacingState& spacing) {
    return (VerticalClosing(cp) || cp == 0x2014 || cp == 0x2026) && width > available &&
           width - available <= spacing.capacity + spacing.tail_blank;
}

// 仅记录最后一个合法断点；源偏移与 UTF-8 长度分开保存，兼容 GBK TXT。
// ponytail: 不可分字符超过整行或整列容量时按容量换行或换列，避免越界或无限回退。
struct VerticalBreakState {
    size_t glyphs = 0;      // 当前行或列的码点数，不含段首缩进
    uint32_t previous = 0;  // 前一码点，零表示行首或列首
    uint32_t offset = 0;    // 合法断点的源偏移
    size_t text_size = 0;   // 合法断点前的 UTF-8 字节数
    bool valid = false;     // 当前行或列存在合法断点

    /** @brief 消费一个码点，保留最近合法断点的源偏移和输出文本字节数 */
    void Observe(uint32_t cp, uint32_t source_offset, size_t bytes, bool english_words = false) {
        if (previous && VerticalCanBreak(previous, cp) &&
            !(english_words &&
              ((ReaderEnglishLetter(previous) &&
                (ReaderEnglishLetter(cp) || ReaderWordApostrophe(cp) || cp == '-' || cp == 0x2011)) ||
               (ReaderWordApostrophe(previous) && ReaderEnglishLetter(cp)) ||
               // Latin text breaks only at spaces and after hyphens/dashes, not before punctuation or quotes.
               (!ReaderWideGlyph(previous) && !ReaderWideGlyph(cp) && previous != ' ' && previous != '-' &&
                previous != 0x2013 && previous != 0x2014 && previous != '/' && cp != ' ' && previous != 0x3000 &&
                !(previous == '\t'))))) {
            offset = source_offset;
            text_size = bytes;
            valid = true;
        }
        previous = cp;
        ++glyphs;
    }
};

/** @brief 将横排单双引号映射为竖排使用的直角引号，其他码点保持原值 */
inline uint32_t VerticalGlyph(uint32_t cp) {
    switch (cp) {
        case 0x201C:
            return 0x300E;
        case 0x201D:
            return 0x300F;
        case 0x2018:
            return 0x300C;
        case 0x2019:
            return 0x300D;
        default:
            return cp;
    }
}

/** @brief 查询竖排绘制时是否需要旋转括号、引号、破折号或省略号 */
inline bool VerticalRotate(uint32_t cp) {
    switch (cp) {
        case '(':
        case ')':
        case '[':
        case ']':
        case '{':
        case '}':
        case 0xFF08:
        case 0xFF09:
        case 0xFF3B:
        case 0xFF3D:
        case 0xFF5B:
        case 0xFF5D:
        case 0x3008:
        case 0x3009:
        case 0x300A:
        case 0x300B:
        case 0x300C:
        case 0x300D:
        case 0x300E:
        case 0x300F:
        case 0x3010:
        case 0x3011:
        case 0x3014:
        case 0x3015:
        case 0x3016:
        case 0x3017:
        case 0x3018:
        case 0x3019:
        case 0x301A:
        case 0x301B:
        case 0x2014:
        case 0x2026:
            return true;
        default:
            return false;
    }
}
