#pragma once

#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include "bengali_letters.h"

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
           (cp >= 0xFB00 && cp <= 0xFB06) ||                                    // Latin ligatures
           bengali::InWord(cp);                                                 // 1.9.3: Bengali and its clusters
}

/** @brief Apostrophe inside a word (don't, l'homme). */
static inline bool ReaderWordApostrophe(uint32_t cp) {
    return cp == '\'' || cp == 0x2019;
}

/** @brief CJK and other full-width scripts, laid out character by character. */
static inline bool ReaderWideGlyph(uint32_t cp) {
    return cp >= 0x2E80 && !(cp >= 0xFB00 && cp <= 0xFB4F) && !bengali::IsCluster(cp);
}

/** @brief Thai script letters, vowels, marks and digits. */
static inline bool ReaderThaiChar(uint32_t cp) {
    return cp >= 0x0E01 && cp <= 0x0E5B;
}

/** @brief Thai vowel, tone mark or sign that belongs to the character before it (never starts a line). */
static inline bool ReaderThaiAttachesLeft(uint32_t cp) {
    return cp == 0x0E2F || (cp >= 0x0E30 && cp <= 0x0E3A) || cp == 0x0E45 || cp == 0x0E46 ||
           (cp >= 0x0E47 && cp <= 0x0E4E);
}

/** @brief Monoleaf: Thai mark drawn above its consonant (mai han-akat, upper vowels, mai taikhu, tone marks, signs). */
static inline bool ReaderThaiAboveMark(uint32_t cp) {
    return cp == 0x0E31 || (cp >= 0x0E34 && cp <= 0x0E37) || (cp >= 0x0E47 && cp <= 0x0E4E);
}

/** @brief Thai leading vowel (เ แ โ ใ ไ): written before its consonant, so it never ends a line. */
static inline bool ReaderThaiLeadingVowel(uint32_t cp) {
    return cp >= 0x0E40 && cp <= 0x0E44;
}

/**
 * @brief Monoleaf: Thai has no spaces between words. Without a dictionary, a line may break between character
 * clusters, never inside one: not before a vowel or tone mark, not after a leading vowel, and not after mai han-akat
 * or mai taikhu (the next consonant closes that syllable). A zero-width space in the book is always a break.
 */
static inline bool ReaderThaiCanBreak(uint32_t before, uint32_t after) {
    if (before == 0x200B || after == 0x200B) {
        return true;
    }
    if (ReaderThaiAttachesLeft(after) || ReaderThaiLeadingVowel(before) || before == 0x0E31 || before == 0x0E47) {
        return false;
    }
    return !(before >= 0x0E50 && before <= 0x0E59 && after >= 0x0E50 && after <= 0x0E59);  // Thai digits
}

/** @brief Combining mark drawn over or under the previous letter; it takes no width of its own. */
static inline bool ReaderZeroWidthMark(uint32_t cp) {
    return (cp >= 0x0300 && cp <= 0x036F) || cp == 0x0E31 || (cp >= 0x0E34 && cp <= 0x0E3A) ||
           (cp >= 0x0E47 && cp <= 0x0E4E) || (cp >= 0x1AB0 && cp <= 0x1AFF) || (cp >= 0x1DC0 && cp <= 0x1DFF) ||
           (cp >= 0x20D0 && cp <= 0x20FF) || cp == 0x200B || (cp >= 0x3099 && cp <= 0x309A);
}

/**
 * @brief Decode one letter: a UTF-8 code point (no validation beyond length), or a whole Bengali cluster, which gets a
 * number of its own (bengali_letters.h); returns its byte count, 0 at end.
 */
static inline size_t ReaderUtf8Decode(std::string_view text, size_t pos, uint32_t* cp) {
    if (pos >= text.size()) {
        return 0;
    }
    const auto* bytes = reinterpret_cast<const uint8_t*>(text.data());
    if (bengali::At(bytes, text.size(), pos)) {
        return bengali::Next(bytes, text.size(), pos, cp);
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
    *cp = (n == 1 && b0 >= 0x80) || value >= bengali::kFirst ? 0xFFFD : value;
    return n;
}

/** @brief Number of letters in a UTF-8 string, as ReaderUtf8Decode counts them. */
static inline size_t ReaderUtf8Count(std::string_view text) {
    const auto* bytes = reinterpret_cast<const uint8_t*>(text.data());
    size_t count = 0;
    for (size_t i = 0; i < text.size();) {
        if (bengali::At(bytes, text.size(), i)) {
            uint32_t cp = 0;
            i += bengali::Next(bytes, text.size(), i, &cp);
            ++count;
        } else {
            count += (bytes[i++] & 0xC0) != 0x80;
        }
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
        const bool joiner = (cp == 0x200C || cp == 0x200D) && start >= 3 &&
                            bengali::At(reinterpret_cast<const uint8_t*>(text.data()), text.size(), start - 3);
        if (!ReaderEnglishLetter(cp) && !ReaderWordApostrophe(cp) && !joiner) {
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

// Where a page opened at a percentage starts, for a target `wanted` bytes into `text` (`before` = bytes of the
// paragraph in front of it). SIZE_MAX: at the start of the paragraph, which is near enough. Otherwise the next
// word, or a whole character in scripts without spaces; never inside a character or before a combining mark.
static inline size_t ReaderProgressOffset(std::string_view text, size_t wanted, size_t before) {
    constexpr size_t kNear = 400, kSearch = 160;
    if (text.empty() || before + wanted < kNear) {
        return SIZE_MAX;
    }
    wanted = wanted < text.size() ? wanted : text.size() - 1;
    for (size_t i = wanted; i + 1 < text.size() && i - wanted < kSearch; ++i) {
        if ((text[i] == ' ' || text[i] == '\n') && text[i + 1] != ' ' && text[i + 1] != '\n') {
            return i + 1;
        }
    }
    size_t at = wanted;
    for (;;) {
        while (at > 0 && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80) {
            --at;
        }
        uint32_t cp = 0;
        ReaderUtf8Decode(text, at, &cp);
        if (at == 0 || !(ReaderZeroWidthMark(cp) || ReaderThaiAttachesLeft(cp) || cp == 0x200C || cp == 0x200D)) {
            return bengali::InWord(cp) ? ReaderWordStart(text, at) : at;
        }
        --at;
    }
}

// Keep the previous fingerprint for enabled and vertical modes, and distinguish the
// horizontal disabled mode from the same legacy layout for every input fingerprint.
static inline uint32_t ReaderHyphenationFingerprint(uint32_t fingerprint, bool vertical, bool enabled) {
    return (!vertical && !enabled) ? fingerprint ^ 0x48595030u : fingerprint;
}

/**
 * @brief Allowed hyphenation points of the word being laid out (Liang patterns, see hyphenation.h).
 * `at` holds ascending byte offsets in the whole word; `base` is where the planned fragment starts in it, so a word
 * that was already split once keeps the break points of the complete word.
 */
struct ReaderBreakPoints {
    const uint16_t* at = nullptr;
    size_t count = 0;
    size_t base = 0;
};

// Monoleaf: a word that fits stays on the line. With hyphenation on and break points known, a word that does not fit
// is split at the last point whose prefix and hyphen still fit (on any line). Otherwise it moves whole to the next
// line, and only a word wider than a whole line is split, optionally with a display-only hyphen.
// `word` is UTF-8; prefix is in bytes.
template <bool Hyphenation, typename GlyphWidth>
static ReaderEnglishBreak ReaderPlanEnglishBreakImpl(std::string_view word, int available,
                                                    size_t source_capacity, bool empty_line,
                                                    const GlyphWidth& glyph_width,
                                                    const ReaderBreakPoints* points) {
    const int hyphen_width = Hyphenation ? glyph_width('-') : 0;
    size_t prefix = 0, plain_prefix = 0, pattern_prefix = 0, next_point = 0;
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
            if (points != nullptr && more) {
                const size_t at = points->base + end;
                while (next_point < points->count && points->at[next_point] < at) {
                    ++next_point;
                }
                if (next_point < points->count && points->at[next_point] == at &&
                    width + hyphen_width <= available && end + 1 <= source_capacity) {
                    pattern_prefix = end;
                }
            }
            prev = cp;
        }
        i = end;
    }
    if (fits) {
        return {word.size(), false, false};
    }
    if (pattern_prefix != 0) {
        return {pattern_prefix, false, true};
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
                                                const GlyphWidth& glyph_width, bool hyphenation = false,
                                                const ReaderBreakPoints* points = nullptr) {
    // Select the mode once per word, avoiding an extra branch for every glyph.
    if (hyphenation) {
        return ReaderPlanEnglishBreakImpl<true>(word, available, source_capacity, empty_line, glyph_width, points);
    }
    return ReaderPlanEnglishBreakImpl<false>(word, available, source_capacity, empty_line, glyph_width, nullptr);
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

/**
 * @brief Monoleaf: Japanese line-start rules (kinsoku) beyond closing punctuation: small kana, the prolonged sound
 * mark, iteration marks and the middle dot never start a line or column.
 */
inline bool ReaderNoLineStart(uint32_t cp) {
    switch (cp) {
        case 0x3041: case 0x3043: case 0x3045: case 0x3047: case 0x3049: case 0x3063: case 0x3083: case 0x3085:
        case 0x3087: case 0x308E: case 0x3095: case 0x3096:  // small hiragana
        case 0x30A1: case 0x30A3: case 0x30A5: case 0x30A7: case 0x30A9: case 0x30C3: case 0x30E3: case 0x30E5:
        case 0x30E7: case 0x30EE: case 0x30F5: case 0x30F6:  // small katakana
        case 0x30FC: case 0x30FB: case 0x3005: case 0x303B: case 0x309D: case 0x309E: case 0x30FD: case 0x30FE:
        case 0x3099: case 0x309A: case 0x309B: case 0x309C: case 0xFF0E: case 0xFF65: case 0xFF70: case 0xFF9E:
        case 0xFF9F: case 0x2019: case 0x201D: case 0x3019: case 0x301F: case 0xFF60:
            return true;
        default:
            return cp >= 0x31F0 && cp <= 0x31FF;  // small katakana for Ainu
    }
}

/** @brief 按标点首尾禁则判断相邻码点之间是否允许换行或换列 */
inline bool VerticalCanBreak(uint32_t before, uint32_t after) {
    return !VerticalOpening(before) && !VerticalClosing(after) && !ReaderNoLineStart(after) &&
           !(before == after && (before == 0x2014 || before == 0x2026));
}

// 按每处实际空白累计收紧容量，保留 1px 净空及标题加粗的 1px 余量。
struct TextSpacingState {
    int capacity = 0;    // 当前行可安全收紧的总像素数
    int tail_blank = 0;  // 末字符为小标点时可收回的尾部空白
    int advance = 0;     // 上一有墨迹字形至当前字符的累计步进
    int right = 0;       // 上一有墨迹字形的右边界，不含边界像素
    int gaps = 0;        // 上一有墨迹字形之后的间隔数
    int space = 0;       // Monoleaf: width of the word spaces since the last inked glyph
    int slots = 0;       // 可用于两端对齐的间隔数
    bool ink = false;    // 已遇到非空字形
    bool seen = false;   // 已遇到字符
    bool known = true;   // 当前行的字形边界均已知
    uint32_t last_cp = 0;  // Monoleaf: previous code point, to justify Latin text at spaces only

    /**
     * @brief 累计字形间可安全收紧的真实空白，未知边界时停止收紧并记录对齐间隔
     * @param word_space Monoleaf: the width of this glyph when it is a word space, otherwise 0. A gap with a word space
     * gives up at most a third of that space: `gap_limit` comes from the line height, which a tall font with a narrow
     * space (Literata) has more of than its whole space, so the words of a tightened line ran together.
     */
    void Observe(int glyph_advance, int offset, int box_width, bool glyph_known, int gap_limit, bool expand,
                 int trailing_blank = 0, int word_space = 0) {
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
                const int limit = space > 0 ? std::min(gap_limit * gaps, space / 3) : gap_limit * gaps;
                capacity += std::min(std::max(0, advance + offset - right - 2), limit);
            }
            ink = true;
            right = offset + box_width;
            advance = glyph_advance;
            gaps = 1;
            space = 0;
        } else if (ink) {
            advance += glyph_advance;
            space += word_space;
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
    // Monoleaf: the break before that one and the source offset of the last base character (not a vowel or tone
    // mark), so a Thai thanthakhat (U+0E4C, which silences the consonant before it, as in ศักดิ์ or จันทร์) can take
    // back a break placed just before that consonant.
    uint32_t prior_offset = 0;
    size_t prior_text_size = 0;
    bool prior_valid = false;
    uint32_t base_offset = UINT32_MAX;

    /** @brief 消费一个码点，保留最近合法断点的源偏移和输出文本字节数 */
    void Observe(uint32_t cp, uint32_t source_offset, size_t bytes, bool english_words = false) {
        if (cp == 0x0E4C && valid && offset == base_offset) {
            offset = prior_offset;
            text_size = prior_text_size;
            valid = prior_valid;
        }
        const bool thai = ReaderThaiChar(previous) || ReaderThaiChar(cp) || previous == 0x200B || cp == 0x200B;
        if (thai) {
            if (previous && cp != ' ' && cp != '\t' && VerticalCanBreak(previous, cp) &&
                ReaderThaiCanBreak(previous, cp) && !(ReaderEnglishLetter(previous) && ReaderEnglishLetter(cp))) {
                prior_offset = offset;
                prior_text_size = text_size;
                prior_valid = valid;
                offset = source_offset;
                text_size = bytes;
                valid = true;
            }
        } else if (previous && VerticalCanBreak(previous, cp) &&
            !(english_words &&
              ((ReaderEnglishLetter(previous) &&
                (ReaderEnglishLetter(cp) || ReaderWordApostrophe(cp) || cp == '-' || cp == 0x2011)) ||
               (ReaderWordApostrophe(previous) && ReaderEnglishLetter(cp)) ||
               // Latin text breaks only at spaces and after hyphens/dashes, not before punctuation or quotes.
               (!ReaderWideGlyph(previous) && !ReaderWideGlyph(cp) && previous != ' ' && previous != '-' &&
                previous != 0x2013 && previous != 0x2014 && previous != '/' && cp != ' ' && previous != 0x3000 &&
                !(previous == '\t'))))) {
            prior_offset = offset;
            prior_text_size = text_size;
            prior_valid = valid;
            offset = source_offset;
            text_size = bytes;
            valid = true;
        }
        previous = cp;
        if (!ReaderThaiAttachesLeft(cp)) {
            base_offset = source_offset;
        }
        ++glyphs;
    }
};

/**
 * @brief Monoleaf: whether a word that does not fit has to be split here instead of moving to the next line: the line is
 * empty, or holds only marks that belong to the word (an opening quote or bracket), which would be left alone.
 * @param at_word break state after the first letter of the word
 */
inline bool ReaderWordOpensLine(std::string_view line, const VerticalBreakState& at_word) {
    if (at_word.valid && !line.empty()) {
        return false;
    }
    for (size_t pos = 0; pos < line.size();) {
        uint32_t cp = 0;
        pos += ReaderUtf8Decode(line, pos, &cp);
        if (ReaderEnglishLetter(cp)) {
            return false;  // "example.com" wider than the line: still better cut before "com" than inside it
        }
    }
    return true;
}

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
