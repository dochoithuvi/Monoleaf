#pragma once
/**
 * @file monoleaf_glyph_memo.h
 * @brief Monoleaf: the width and shape of the letters of one chapter while it is laid out.
 *
 * Laying out a character asked the font up to four times for the same letter, each time under the lock of the font. A
 * chapter has a few hundred different letters at most, so the answers are kept here for the time of one layout. Only
 * answers the font really gave are kept: a letter that is missing, or could not be read, is asked for again as before.
 */
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include "text_spacing.h"

class GlyphMemo {
public:
    struct Entry {
        uint32_t cp = UINT32_MAX;
        lv_coord_t width = 0;  // step in the line, with the letter gap
        lv_font_glyph_dsc_t glyph{};
    };

    /** @brief The letter, asking `font` and `width_of` the first time; null when the font has no answer. */
    template <typename WidthOf>
    const Entry* Get(const lv_font_t* font, uint32_t cp, const WidthOf& width_of) {
        auto& entry = entries_[(cp ^ (cp >> 9)) % kEntries];
        if (entry.cp == cp) {
            return &entry;
        }
        lv_font_glyph_dsc_t glyph{};
        if (!font || !lv_font_get_glyph_dsc(font, &glyph, cp, 0)) {
            return nullptr;
        }
        entry.width = width_of(cp);
        entry.glyph = glyph;
        entry.cp = cp;
        return &entry;
    }

private:
    static constexpr size_t kEntries = 512;
    Entry entries_[kEntries];
};
