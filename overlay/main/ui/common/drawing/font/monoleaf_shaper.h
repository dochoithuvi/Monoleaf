#pragma once
/**
 * @file monoleaf_shaper.h
 * @brief Monoleaf 1.9.3: puts the letters of one Bengali cluster together by the rules in the font.
 *
 * In Bengali a vowel sign may stand before the consonant it is written after, and consonants without a vowel between them
 * melt into one shape. Which shapes, and where the signs sit, is kept in the GSUB, GPOS and GDEF tables of the font. This
 * reads those tables, for one cluster at a time (see business/reader/bengali_letters.h). It follows the OpenType
 * description of the Indic scripts; tools/test_bengali.py compares it with HarfBuzz on every cluster of a book.
 *
 * Tables come from a file on the card: every read is checked against the size of the table, and the work for one cluster is
 * bounded. No FreeType and no LVGL here, so that it can be tested on a computer.
 */
#include <cstddef>
#include <cstdint>

namespace ml_shape {

struct Table {
    const uint8_t* data = nullptr;
    size_t size = 0;
};

/** @brief What the shaper asks the font. Advances and positions are in font units. */
struct Source {
    void* context = nullptr;
    uint32_t (*glyph_of)(void* context, uint32_t codepoint) = nullptr;  // 0: the font does not have it
    int (*advance_of)(void* context, uint32_t glyph) = nullptr;
    Table gsub, gpos, gdef;
};

struct Placed {
    uint16_t glyph = 0;
    int16_t x = 0, y = 0;  // from the pen at the start of the cluster, upwards
};

static constexpr size_t kMaxGlyphs = 32;

struct Shaped {
    Placed glyphs[kMaxGlyphs];
    size_t count = 0;
    int advance = 0;
};

/** @brief The rules of one font, in the order they are applied. Made once per font: Prepare(), then Shape() for each cluster. */
class Rules {
public:
    /** @brief Looks up the Bengali rules. A font without any still gets its vowel signs in the right order. */
    void Prepare(const Source& source);

    /**
     * @brief Shapes one cluster.
     * @param word_start the cluster begins a word: some fonts have another shape of the vowel sign for it
     * @return false when the font has none of its letters; a single one that is missing is left out
     */
    bool Shape(const uint32_t* codepoints, size_t count, bool word_start, Shaped& out) const;

private:
    friend class Work;
    struct Step {
        uint16_t lookup = 0;
        uint8_t mask = 0;
        bool joiners = false;  // a joiner between two letters does not keep the rule from applying
    };
    static constexpr size_t kStages = 13;
    static constexpr size_t kMaxSteps = 400;

    Source source_;
    bool old_order_ = false;  // "beng" rules: the virama comes after the consonant below, not before it
    Step steps_[kMaxSteps];
    uint16_t stage_[kStages + 1] = {};     // steps of a GSUB stage
    uint16_t position_[2] = {};            // steps of GPOS
    uint16_t count_ = 0;
};

}  // namespace ml_shape
