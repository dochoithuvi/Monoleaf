/**
 * @file monoleaf_shaper.cc
 * @brief Monoleaf 1.9.3: Bengali clusters by the GSUB, GPOS and GDEF tables of the font (see monoleaf_shaper.h).
 */
#include "monoleaf_shaper.h"

#include <algorithm>
#include <climits>
#include <cstring>
#include <iterator>

namespace ml_shape {
namespace {

constexpr uint32_t Tag(char a, char b, char c, char d) {
    return static_cast<uint32_t>(a) << 24 | static_cast<uint32_t>(b) << 16 | static_cast<uint32_t>(c) << 8 |
           static_cast<uint32_t>(d);
}

// Numbers of a table; outside of it everything is 0, which is no coverage, no rule and no offset.
struct Reader {
    const uint8_t* data = nullptr;
    size_t size = 0;

    explicit Reader(const Table& table) : data(table.data), size(table.data ? table.size : 0) {}

    unsigned U16(size_t at) const { return at + 2 <= size && at < size ? data[at] << 8 | data[at + 1] : 0; }
    int S16(size_t at) const { return static_cast<int16_t>(U16(at)); }
    uint32_t U32(size_t at) const { return static_cast<uint32_t>(U16(at)) << 16 | U16(at + 2); }

    // The table an offset at `at` points to, from `base`; 0 when there is none.
    size_t At(size_t base, size_t at) const {
        const unsigned offset = U16(at);
        return offset ? base + offset : 0;
    }

    int Coverage(size_t table, unsigned glyph) const {
        if (table == 0) {
            return -1;
        }
        const unsigned format = U16(table), count = U16(table + 2);
        unsigned low = 0, high = count;
        if (format == 1) {
            while (low < high) {
                const unsigned mid = (low + high) / 2, value = U16(table + 4 + 2 * mid);
                if (value == glyph) {
                    return static_cast<int>(mid);
                }
                (value < glyph ? low : high) = value < glyph ? mid + 1 : mid;
            }
        } else if (format == 2) {
            while (low < high) {
                const unsigned mid = (low + high) / 2;
                const size_t range = table + 4 + 6 * mid;
                if (glyph < U16(range)) {
                    high = mid;
                } else if (glyph > U16(range + 2)) {
                    low = mid + 1;
                } else {
                    return static_cast<int>(U16(range + 4) + glyph - U16(range));
                }
            }
        }
        return -1;
    }

    unsigned Class(size_t table, unsigned glyph) const {
        if (table == 0) {
            return 0;
        }
        const unsigned format = U16(table);
        if (format == 1) {
            const unsigned first = U16(table + 2);
            return glyph >= first && glyph - first < U16(table + 4) ? U16(table + 6 + 2 * (glyph - first)) : 0;
        }
        if (format == 2) {
            unsigned low = 0, high = U16(table + 2);
            while (low < high) {
                const unsigned mid = (low + high) / 2;
                const size_t range = table + 4 + 6 * mid;
                if (glyph < U16(range)) {
                    high = mid;
                } else if (glyph > U16(range + 2)) {
                    low = mid + 1;
                } else {
                    return U16(range + 4);
                }
            }
        }
        return 0;
    }
};

enum Kind : uint8_t { kOther, kConsonant, kRa, kVowel, kNukta, kVirama, kMatra, kSign, kJoin, kNonJoin, kPlaceholder };

// The order of the parts of a cluster on the line, as in the OpenType description of the Indic scripts.
enum Place : uint8_t {
    kStart, kReph, kPreMatra, kPreBase, kBase, kAfterMain, kAbove, kBeforeSub, kBelow, kAfterSub, kBeforePost, kPost,
    kAfterPost, kSigns, kEnd
};

enum Mask : uint8_t { kAlways = 1, kMaskReph = 2, kMaskHalf = 4, kMaskBelow = 8, kMaskAbove = 16, kMaskPost = 32, kMaskInit = 64 };

enum Stage {
    kLocal, kNuktaStage, kAkhand, kRephStage, kRakar, kBelowStage, kAboveStage, kHalfStage, kPostStage, kVattu, kConjunct,
    kPresent, kUnused
};

Kind KindOf(uint32_t cp) {
    if (cp == 0x200D) return kJoin;
    if (cp == 0x200C) return kNonJoin;
    if (cp == 0x09B0 || cp == 0x09F0) return kRa;
    if ((cp >= 0x0995 && cp <= 0x09B9) || cp == 0x09CE || cp == 0x09DC || cp == 0x09DD || cp == 0x09DF || cp == 0x09F1) return kConsonant;
    if ((cp >= 0x0985 && cp <= 0x0994) || cp == 0x09E0 || cp == 0x09E1) return kVowel;
    if (cp == 0x09BC) return kNukta;
    if (cp == 0x09CD) return kVirama;
    if ((cp >= 0x09BE && cp <= 0x09CC) || cp == 0x09D7 || cp == 0x09E2 || cp == 0x09E3) return kMatra;
    if ((cp >= 0x0981 && cp <= 0x0983) || cp == 0x09FE) return kSign;
    if ((cp >= 0x09E6 && cp <= 0x09EF) || cp == 0x0980 || cp == 0x25CC || cp == 0xA0) return kPlaceholder;
    return kOther;
}

Place PlaceOf(uint32_t cp, Kind kind) {
    switch (kind) {
        case kConsonant: case kRa: case kVowel: case kPlaceholder: return kBase;
        case kMatra:
            if (cp == 0x09BF || cp == 0x09C7 || cp == 0x09C8) return kPreMatra;
            return (cp >= 0x09C1 && cp <= 0x09C4) || cp == 0x09E2 || cp == 0x09E3 ? kAfterSub : kAfterPost;
        case kSign: return kSigns;
        default: return kEnd;
    }
}

constexpr unsigned kPropBase = 2, kPropLigature = 4, kPropMark = 8, kPropIgnore = 14;
constexpr size_t kBuffer = 64;
constexpr unsigned kMaxContext = 24;
constexpr unsigned kMaxNesting = 6;
constexpr unsigned kBudget = 60000;  // looks at glyphs for one cluster

struct Glyph {
    uint16_t id = 0;
    uint16_t props = 0;  // class of the glyph, with the kind of mark in the high byte
    uint8_t mask = 0;
    Kind kind = kOther;
    Place place = kEnd;
    bool ligated = false, multiplied = false, replaced = false;
    uint8_t ligature = 0, component = 0, components = 1;  // which ligature a mark belongs to
    int x = 0, y = 0, advance = 0;
    int8_t attached = 0;  // to the glyph this many places before it
};

}  // namespace

class Work {
public:
    explicit Work(const Rules& rules)
        : rules_(rules), gsub_(rules.source_.gsub), gpos_(rules.source_.gpos), gdef_(rules.source_.gdef), table_(&gsub_) {
        classes_ = gdef_.At(0, 4);
        if (gdef_.U16(0) == 1) {
            attach_ = gdef_.At(0, 10);
            sets_ = gdef_.U16(2) >= 2 ? gdef_.At(0, 12) : 0;
        }
    }

    bool Shape(const uint32_t* text, size_t count, bool word_start, Shaped& out);

private:
    struct Context {
        unsigned flag = 0;
        size_t set = 0;     // marks of the filtering set
        uint8_t mask = 0;
        bool joiners = false;
    };

    bool Add(uint32_t cp);
    void Substitute(int stage);
    void Position();
    void Order();
    void Reorder(bool word_start);
    void OrderAgain(bool word_start);

    unsigned Props(unsigned glyph, bool mark) const {
        if (classes_ == 0) {
            return mark ? kPropMark : kPropBase;
        }
        switch (gdef_.Class(classes_, glyph)) {
            case 1: return kPropBase;
            case 2: return kPropLigature;
            case 3: return kPropMark | gdef_.Class(attach_, glyph) << 8;
            default: return 0;
        }
    }

    bool Wanted(const Glyph& glyph, const Context& at) const {
        if (glyph.props & at.flag & kPropIgnore) {
            return false;
        }
        if (glyph.props & kPropMark) {
            if (at.flag & 0x10) {
                return gdef_.Coverage(at.set, glyph.id) >= 0;
            }
            if (at.flag & 0xFF00) {
                return (at.flag & 0xFF00) == (glyph.props & 0xFF00u);
            }
        }
        return true;
    }

    // The next (or previous) glyph a rule looks at, from `from`; false when it is another one than `fits` takes.
    template <class Fits>
    bool Step(int& from, int direction, const Context& at, bool context, const Fits& fits, bool any = false) {
        const bool pass_nonjoin = position_ || (context && at.joiners), pass_join = position_ || context || at.joiners;
        for (int i = from + direction; i >= 0 && i < static_cast<int>(size_); i += direction) {
            if (budget_ == 0) {
                return false;
            }
            --budget_;
            const auto& glyph = glyphs_[i];
            if (!Wanted(glyph, at)) {
                continue;
            }
            const bool joiner = !glyph.replaced && ((glyph.kind == kJoin && pass_join) || (glyph.kind == kNonJoin && pass_nonjoin));
            if (!(any && joiner) && (context || (glyph.mask & at.mask)) && fits(glyph.id)) {
                from = i;
                return true;
            }
            if (!joiner) {
                return false;
            }
        }
        return false;
    }

    // The glyph before or after, whatever it is, but not a joiner.
    bool Neighbour(int& from, int direction, const Context& at) {
        return Step(from, direction, at, false, [](unsigned) { return true; }, true);
    }

    size_t Lookup(unsigned index) const {
        const size_t list = table_->At(0, 8);
        return list && index < table_->U16(list) ? table_->At(list, list + 2 + 2 * index) : 0;
    }

    bool Apply(unsigned lookup, uint8_t mask, bool joiners, int at, int& next, unsigned depth);
    bool ApplyTable(unsigned type, size_t table, const Context& how, int at, int& next, unsigned depth);
    bool ApplyContext(unsigned type, size_t table, const Context& how, int at, int& next, unsigned depth);
    template <class Fits, class Before, class After>
    bool ApplyRule(size_t input, unsigned count, unsigned before, unsigned after, size_t records, unsigned record_count,
                   const Context& how, int at, int& next, unsigned depth, const Fits& fits, const Before& fits_before,
                   const After& fits_after);
    bool Ligate(size_t table, const Context& how, int at, int& next);
    bool ApplyPosition(unsigned type, size_t table, const Context& how, int at, int& next);
    void Value(size_t at, unsigned format, Glyph& glyph) const;
    void Replace(Glyph& glyph, unsigned id) const {
        glyph.id = static_cast<uint16_t>(id);
        glyph.props = Props(id, (glyph.props & kPropMark) != 0);
        glyph.replaced = true;
    }

    bool Would(int stage, const uint16_t* ids, unsigned count) const;
    bool WouldApply(size_t lookup, const uint16_t* ids, unsigned count) const;
    Place ConsonantPlace(unsigned virama, unsigned consonant) const;

    static bool Consonant(const Glyph& g) {
        return !g.ligated && (g.kind == kConsonant || g.kind == kRa || g.kind == kVowel || g.kind == kPlaceholder);
    }
    static bool Virama(const Glyph& g) { return !g.ligated && g.kind == kVirama; }
    static bool Joiner(const Glyph& g) { return !g.ligated && (g.kind == kJoin || g.kind == kNonJoin); }

    void Move(int from, int to) {
        if (from < to) {
            std::rotate(glyphs_ + from, glyphs_ + from + 1, glyphs_ + to + 1);
        } else {
            std::rotate(glyphs_ + to, glyphs_ + from, glyphs_ + from + 1);
        }
    }

    const Rules& rules_;
    const Reader gsub_, gpos_, gdef_;
    const Reader* table_;
    size_t classes_ = 0, attach_ = 0, sets_ = 0;
    bool position_ = false;
    Glyph glyphs_[kBuffer];
    size_t size_ = 0;
    unsigned budget_ = kBudget;
    uint8_t last_ligature_ = 0;
    uint16_t virama_ = 0;
};

bool Work::Add(uint32_t cp) {
    if (size_ >= kMaxGlyphs - 8) {
        return false;
    }
    const auto& source = rules_.source_;
    Glyph glyph;
    glyph.kind = KindOf(cp);
    glyph.place = PlaceOf(cp, glyph.kind);
    glyph.mask = kAlways;
    const uint32_t id = source.glyph_of(source.context, cp);
    if ((id == 0 || id > 0xFFFF) && glyph.kind != kJoin && glyph.kind != kNonJoin) {
        return true;  // left out: the rest of the cluster can still be read
    }
    glyph.id = static_cast<uint16_t>(id);
    const bool mark = glyph.kind == kNukta || glyph.kind == kVirama || cp == 0x0981 || cp == 0x09FE ||
                      (cp >= 0x09C1 && cp <= 0x09C4) || cp == 0x09E2 || cp == 0x09E3;
    glyph.props = Props(id, mark);
    glyphs_[size_++] = glyph;
    return true;
}

bool Work::Shape(const uint32_t* text, size_t count, bool word_start, Shaped& out) {
    out = {};
    for (size_t i = 0; i < count; ++i) {
        const uint32_t cp = text[i], after = i + 1 < count ? text[i + 1] : 0;
        const auto& source = rules_.source_;
        if (cp == 0x09CB || cp == 0x09CC) {  // o and au stand on both sides of their consonant
            const uint32_t second = cp == 0x09CB ? 0x09BE : 0x09D7;
            if (source.glyph_of(source.context, 0x09C7) && source.glyph_of(source.context, second)) {
                if (!Add(0x09C7) || !Add(second)) {
                    return false;
                }
                continue;
            }
        }
        if (cp == 0x09AF && after == 0x09BC && source.glyph_of(source.context, 0x09DF)) {
            if (!Add(0x09DF)) {
                return false;
            }
            ++i;
            continue;
        }
        if (cp == 0x09DF && !source.glyph_of(source.context, cp)) {
            if (!Add(0x09AF) || !Add(0x09BC)) {
                return false;
            }
            continue;
        }
        if (!Add(cp)) {
            return false;
        }
    }
    if (size_ == 0) {
        return false;
    }
    virama_ = static_cast<uint16_t>(rules_.source_.glyph_of(rules_.source_.context, 0x09CD));
    Substitute(kLocal);
    Reorder(word_start);
    for (int stage = kNuktaStage; stage < kPresent; ++stage) {
        Substitute(stage);
    }
    OrderAgain(word_start);
    Substitute(kPresent);
    Position();
    int pen = 0;
    for (size_t i = 0; i < size_; ++i) {
        const auto& glyph = glyphs_[i];
        if ((glyph.kind == kJoin || glyph.kind == kNonJoin) && !glyph.replaced) {
            continue;  // a joiner has no shape
        }
        if (out.count == kMaxGlyphs) {
            return false;
        }
        const auto clamp = [](int value) { return static_cast<int16_t>(std::clamp(value, INT16_MIN, INT16_MAX)); };
        out.glyphs[out.count++] = {glyph.id, clamp(pen + glyph.x), clamp(glyph.y)};
        pen += glyph.advance;
    }
    out.advance = std::max(0, pen);
    return true;
}

Place Work::ConsonantPlace(unsigned virama, unsigned consonant) const {
    const uint16_t ids[3] = {static_cast<uint16_t>(virama), static_cast<uint16_t>(consonant), static_cast<uint16_t>(virama)};
    if (Would(kBelowStage, ids, 2) || Would(kBelowStage, ids + 1, 2) || Would(kVattu, ids, 2) || Would(kVattu, ids + 1, 2)) {
        return kBelow;
    }
    return Would(kPostStage, ids, 2) || Would(kPostStage, ids + 1, 2) ? kPost : kBase;
}

// First pass: finds the consonant everything else is placed around, and brings the parts into their order.
void Work::Reorder(bool) {
    const int end = static_cast<int>(size_);
    if (virama_) {
        for (int i = 0; i < end; ++i) {
            if (glyphs_[i].place == kBase) {
                glyphs_[i].place = ConsonantPlace(virama_, glyphs_[i].id);
            }
        }
    }
    int base = end, limit = 0;
    bool reph = false;
    if (end >= 3 && glyphs_[0].kind == kRa && glyphs_[1].kind == kVirama && !Joiner(glyphs_[2])) {
        const uint16_t ids[2] = {glyphs_[0].id, glyphs_[1].id};
        if (Would(kRephStage, ids, 2)) {
            limit = 2;
            base = 0;
            reph = true;
        }
    }
    bool below = false;
    for (int i = end - 1; i >= limit; --i) {
        const auto& glyph = glyphs_[i];
        if (Consonant(glyph)) {
            base = i;
            if (glyph.place != kBelow && (glyph.place != kPost || below)) {
                break;
            }
            below = below || glyph.place == kBelow;
        } else if (i > 0 && glyph.kind == kJoin && glyphs_[i - 1].kind == kVirama) {
            break;  // the letter was asked to stay in its half form
        }
    }
    if (reph && base == 0) {
        reph = false;  // nothing for it to stand on
    }
    for (int i = 0; i < base; ++i) {
        glyphs_[i].place = std::min(kPreBase, glyphs_[i].place);
    }
    if (base < end) {
        glyphs_[base].place = kBase;
    }
    if (reph) {
        glyphs_[0].place = kReph;
    }
    if (rules_.old_order_) {
        for (int i = base + 1; i < end; ++i) {
            if (glyphs_[i].kind == kVirama) {
                int j = end - 1;
                while (j > i && !Consonant(glyphs_[j])) {
                    --j;
                }
                if (j > i) {
                    Move(i, j);
                }
                break;
            }
        }
    }
    Place last = kStart;
    for (int i = 0; i < end; ++i) {
        auto& glyph = glyphs_[i];
        if (glyph.kind == kJoin || glyph.kind == kNonJoin || glyph.kind == kNukta || glyph.kind == kVirama) {
            glyph.place = last;
            if (glyph.kind == kVirama && last == kPreMatra) {
                for (int j = i; j > 0; --j) {  // a virama never moves with a vowel sign to the front
                    if (glyphs_[j - 1].place != kPreMatra) {
                        glyph.place = glyphs_[j - 1].place;
                        break;
                    }
                }
            }
        } else if (glyph.place != kSigns) {
            last = glyph.place;
        }
    }
    int owner = base;
    for (int i = base + 1; i < end; ++i) {
        if (Consonant(glyphs_[i])) {
            for (int j = owner + 1; j < i; ++j) {
                if (glyphs_[j].place < kSigns) {
                    glyphs_[j].place = glyphs_[i].place;
                }
            }
            owner = i;
        } else if (glyphs_[i].kind == kMatra) {
            owner = i;
        }
    }
    for (int i = 1; i < end; ++i) {  // stable
        int to = i;
        while (to > 0 && glyphs_[to - 1].place > glyphs_[i].place) {
            --to;
        }
        if (to != i) {
            Move(i, to);
        }
    }
    base = 0;
    while (base < end && glyphs_[base].place != kBase) {
        ++base;
    }
    for (int i = 0; i < end && glyphs_[i].place == kReph; ++i) {
        glyphs_[i].mask |= kMaskReph;
    }
    for (int i = 0; i < base; ++i) {
        glyphs_[i].mask |= kMaskHalf | (rules_.old_order_ ? 0 : kMaskBelow);
    }
    for (int i = base + 1; i < end; ++i) {
        glyphs_[i].mask |= kMaskBelow | kMaskAbove | kMaskPost;
    }
    for (int i = 1; i < end; ++i) {
        if (glyphs_[i].kind == kNonJoin) {  // no half form before it
            int j = i;
            do {
                glyphs_[--j].mask &= static_cast<uint8_t>(~kMaskHalf);
            } while (j > 0 && !Consonant(glyphs_[j]));
        }
    }
}

// Second pass, when consonants have melted together: the vowel sign goes before what is left of them, the reph after.
void Work::OrderAgain(bool word_start) {
    const int end = static_cast<int>(size_);
    if (virama_) {
        for (int i = 0; i < end; ++i) {
            if (glyphs_[i].id == virama_ && glyphs_[i].ligated && glyphs_[i].multiplied) {
                glyphs_[i].kind = kVirama;  // melted and taken apart again
                glyphs_[i].ligated = glyphs_[i].multiplied = false;
            }
        }
    }
    int base = 0;
    while (base < end && glyphs_[base].place < kBase) {
        ++base;
    }
    if (base < end && base > 0 && glyphs_[base].place > kBase) {
        --base;
    }
    if (base == end && base > 0 && glyphs_[base - 1].kind == kJoin && !glyphs_[base - 1].ligated) {
        --base;
    }
    if (base < end) {
        while (base > 0 && !glyphs_[base].ligated && (glyphs_[base].kind == kNukta || glyphs_[base].kind == kVirama)) {
            --base;
        }
    }
    if (end > 1 && base > 0) {
        int to = base == end ? base - 2 : base - 1;
        for (;;) {
            while (to > 0 && (glyphs_[to].ligated || (glyphs_[to].kind != kMatra && glyphs_[to].kind != kVirama))) {
                --to;
            }
            if (to >= 0 && Virama(glyphs_[to]) && glyphs_[to].place != kPreMatra) {
                if (to + 1 < end && glyphs_[to + 1].kind == kJoin && !glyphs_[to + 1].ligated && to > 0) {
                    --to;
                    continue;
                }
            } else {
                to = 0;
            }
            break;
        }
        if (to > 0 && glyphs_[to].place != kPreMatra) {
            for (int i = to; i > 0; --i) {
                if (glyphs_[i - 1].place == kPreMatra) {
                    if (i - 1 < base && base <= to) {
                        --base;
                    }
                    Move(i - 1, to);
                    --to;
                }
            }
        }
    }
    if (end > 1 && glyphs_[0].place == kReph && glyphs_[0].ligated && !glyphs_[0].multiplied) {
        int to = 1;
        while (to < base && !Virama(glyphs_[to])) {
            ++to;
        }
        if (to < base) {
            if (to + 1 < base && Joiner(glyphs_[to + 1])) {
                ++to;
            }
        } else {
            to = base;
            while (to + 1 < end && glyphs_[to + 1].place != kPost && glyphs_[to + 1].place != kAfterPost &&
                   glyphs_[to + 1].place != kSigns) {
                ++to;
            }
        }
        if (to >= end) {  // nothing is left of the base: to the end of the cluster, before the signs
            to = end - 1;
            while (to > 0 && glyphs_[to].place == kSigns) {
                --to;
            }
            if (Virama(glyphs_[to])) {
                for (int i = base + 1; i < to; ++i) {
                    if (!glyphs_[i].ligated && glyphs_[i].kind == kMatra) {
                        --to;
                    }
                }
            }
        }
        Move(0, to);
    }
    if (word_start && glyphs_[0].place == kPreMatra) {
        glyphs_[0].mask |= kMaskInit;
    }
}

void Work::Substitute(int stage) {
    for (unsigned s = rules_.stage_[stage]; s < rules_.stage_[stage + 1]; ++s) {
        const auto& step = rules_.steps_[s];
        for (int i = 0; i < static_cast<int>(size_);) {
            int next = i + 1;
            i = (glyphs_[i].mask & step.mask) && Apply(step.lookup, step.mask, step.joiners, i, next, 0) ? next : i + 1;
        }
    }
}

bool Work::Apply(unsigned index, uint8_t mask, bool joiners, int at, int& next, unsigned depth) {
    const size_t lookup = Lookup(index);
    if (lookup == 0 || depth > kMaxNesting || at < 0 || at >= static_cast<int>(size_) || budget_ == 0) {
        return false;
    }
    Context how;
    how.flag = table_->U16(lookup + 2);
    how.mask = mask;
    how.joiners = joiners;
    const unsigned count = table_->U16(lookup + 4);
    if (how.flag & 0x10) {
        const unsigned set = table_->U16(lookup + 6 + 2 * count);
        const size_t list = sets_ && set < gdef_.U16(sets_ + 2) ? gdef_.U32(sets_ + 4 + 4 * set) : 0;
        how.set = list ? sets_ + list : 0;
    }
    if (!Wanted(glyphs_[at], how)) {
        return false;
    }
    const unsigned kind = table_->U16(lookup), extension = position_ ? 9 : 7;
    for (unsigned i = 0; i < count && budget_ > 0; ++i) {
        --budget_;
        size_t table = table_->At(lookup, lookup + 6 + 2 * i);
        unsigned type = kind;
        if (table != 0 && kind == extension) {
            type = table_->U16(table + 2);
            table += table_->U32(table + 4);
        }
        if (table == 0 || type == extension || table >= table_->size) {
            continue;
        }
        if (ApplyTable(type, table, how, at, next, depth)) {
            return true;
        }
    }
    return false;
}

bool Work::ApplyTable(unsigned type, size_t table, const Context& how, int at, int& next, unsigned depth) {
    if (position_) {
        return type == 7 || type == 8 ? ApplyContext(type - 2, table, how, at, next, depth)
                                      : ApplyPosition(type, table, how, at, next);
    }
    if (type == 5 || type == 6) {
        return ApplyContext(type, table, how, at, next, depth);
    }
    const auto& t = *table_;
    auto& glyph = glyphs_[at];
    const unsigned format = t.U16(table);
    const int covered = t.Coverage(t.At(table, table + 2), glyph.id);
    if (covered < 0) {
        return false;
    }
    if (type == 1) {
        if (format == 1) {
            Replace(glyph, (glyph.id + t.U16(table + 4)) & 0xFFFF);
        } else if (format == 2 && covered < static_cast<int>(t.U16(table + 4))) {
            Replace(glyph, t.U16(table + 6 + 2 * covered));
        } else {
            return false;
        }
        next = at + 1;
        return true;
    }
    if (type == 2 && format == 1 && covered < static_cast<int>(t.U16(table + 4))) {
        const size_t sequence = t.At(table, table + 6 + 2 * covered);
        const unsigned count = sequence ? t.U16(sequence) : 0;
        if (sequence == 0 || (count > 1 && size_ + count - 1 > kBuffer)) {
            return false;
        }
        if (count == 0) {
            std::copy(glyphs_ + at + 1, glyphs_ + size_, glyphs_ + at);
            --size_;
            next = at;
            return true;
        }
        const Glyph from = glyph;
        std::copy_backward(glyphs_ + at + 1, glyphs_ + size_, glyphs_ + size_ + count - 1);
        size_ += count - 1;
        for (unsigned i = 0; i < count; ++i) {
            glyphs_[at + i] = from;
            Replace(glyphs_[at + i], t.U16(sequence + 2 + 2 * i));
            if (count > 1) {
                glyphs_[at + i].multiplied = true;
                if (from.ligature == 0 || from.components == 1) {
                    glyphs_[at + i].component = static_cast<uint8_t>(i);
                }
            }
        }
        next = at + static_cast<int>(count);
        return true;
    }
    return type == 4 && format == 1 && covered < static_cast<int>(t.U16(table + 4)) &&
           Ligate(t.At(table, table + 6 + 2 * covered), how, at, next);
}

bool Work::Ligate(size_t set, const Context& how, int at, int& next) {
    const auto& t = *table_;
    const unsigned choices = set ? t.U16(set) : 0;
    for (unsigned c = 0; c < choices && budget_ > 0; ++c) {
        const size_t ligature = t.At(set, set + 2 + 2 * c);
        const unsigned count = t.U16(ligature + 2);
        if (ligature == 0 || count == 0 || count > kMaxContext) {
            continue;
        }
        int places[kMaxContext];
        places[0] = at;
        int from = at;
        bool fits = true;
        for (unsigned i = 1; i < count && fits; ++i) {
            const unsigned wanted = t.U16(ligature + 2 + 2 * i);
            fits = Step(from, 1, how, false, [&](unsigned id) { return id == wanted; });
            places[i] = from;
        }
        if (!fits) {
            continue;
        }
        bool marks = true;
        for (unsigned i = 1; i < count; ++i) {
            marks = marks && (glyphs_[places[i]].props & kPropMark);
        }
        const bool whole = !(marks && (glyphs_[at].props & (kPropBase | kPropMark)));
        const uint8_t id = whole ? ++last_ligature_ : 0;
        unsigned total = 0;
        for (unsigned i = 0; i < count; ++i) {
            total += glyphs_[places[i]].components;
        }
        unsigned previous = glyphs_[at].components, so_far = previous;
        for (unsigned i = 1; i < count; ++i) {
            for (int j = places[i - 1] + 1; whole && j < places[i]; ++j) {
                const unsigned own = glyphs_[j].component ? glyphs_[j].component : previous;
                glyphs_[j].ligature = id;
                glyphs_[j].component = static_cast<uint8_t>(so_far - previous + std::min(own, previous));
                glyphs_[j].components = 1;
            }
            previous = glyphs_[places[i]].components;
            so_far += previous;
        }
        auto& glyph = glyphs_[at];
        Replace(glyph, t.U16(ligature));
        glyph.ligated = true;
        glyph.multiplied = false;
        if (whole) {
            glyph.ligature = id;
            glyph.component = 0;
            glyph.components = static_cast<uint8_t>(total);
        }
        int to = at + 1;
        unsigned part = 1;
        for (int j = at + 1; j < static_cast<int>(size_); ++j) {
            if (part < count && j == places[part]) {
                ++part;
                continue;
            }
            glyphs_[to++] = glyphs_[j];
        }
        next = places[count - 1] + 2 - static_cast<int>(count);
        size_ = static_cast<size_t>(to);
        return true;
    }
    return false;
}

template <class Fits, class Before, class After>
bool Work::ApplyRule(size_t, unsigned count, unsigned before, unsigned after, size_t records, unsigned record_count,
                     const Context& how, int at, int& next, unsigned depth, const Fits& fits, const Before& fits_before,
                     const After& fits_after) {
    if (count == 0 || count > kMaxContext) {
        return false;
    }
    int places[kMaxContext * 2];
    places[0] = at;
    int from = at;
    for (unsigned i = 1; i < count; ++i) {
        if (!Step(from, 1, how, false, [&](unsigned id) { return fits(i, id); })) {
            return false;
        }
        places[i] = from;
    }
    int end = from + 1;
    for (unsigned i = 0; i < after; ++i) {
        if (!Step(from, 1, how, true, [&](unsigned id) { return fits_after(i, id); })) {
            return false;
        }
    }
    from = at;
    for (unsigned i = 0; i < before; ++i) {
        if (!Step(from, -1, how, true, [&](unsigned id) { return fits_before(i, id); })) {
            return false;
        }
    }
    int matched = static_cast<int>(count);
    for (unsigned r = 0; r < record_count; ++r) {
        const int index = static_cast<int>(table_->U16(records + 4 * r));
        if (index >= matched || places[index] >= static_cast<int>(size_)) {
            continue;
        }
        const int length = static_cast<int>(size_);
        int ignored = 0;
        if (!Apply(table_->U16(records + 4 * r + 2), how.mask, how.joiners, places[index], ignored, depth + 1)) {
            continue;
        }
        int delta = static_cast<int>(size_) - length;
        if (delta == 0) {
            continue;
        }
        end += delta;
        if (end < places[index]) {
            delta += places[index] - end;
            end = places[index];
        }
        int follow = index + 1;
        if (delta > 0) {
            if (matched + delta > static_cast<int>(kMaxContext * 2)) {
                break;
            }
        } else {
            delta = std::max(delta, follow - matched);
            follow -= delta;
        }
        std::memmove(places + follow + delta, places + follow, static_cast<size_t>(matched - follow) * sizeof(places[0]));
        follow += delta;
        matched += delta;
        for (int j = index + 1; j < follow; ++j) {
            places[j] = places[j - 1] + 1;
        }
        for (; follow < matched; ++follow) {
            places[follow] += delta;
        }
    }
    next = std::max(end, at);
    return true;
}

bool Work::ApplyContext(unsigned type, size_t table, const Context& how, int at, int& next, unsigned depth) {
    const auto& t = *table_;
    const bool chain = type == 6;
    const unsigned format = t.U16(table), glyph = glyphs_[at].id;
    if (format == 3) {
        // Coverage tables for each place: before (backwards), input, after.
        size_t p = table + 2;
        const unsigned before = chain ? t.U16(p) : 0;
        const size_t before_at = p + 2;
        if (chain) {
            p = before_at + 2 * before;
        }
        const unsigned count = t.U16(p);
        unsigned records = 0;
        if (!chain) {
            records = t.U16(p + 2);
        }
        const size_t input_at = chain ? p + 2 : p + 4;
        p = input_at + 2 * count;
        const unsigned after = chain ? t.U16(p) : 0;
        const size_t after_at = p + 2;
        if (chain) {
            p = after_at + 2 * after;
            records = t.U16(p);
            p += 2;
        }
        if (count == 0 || t.Coverage(t.At(table, input_at), glyph) < 0) {
            return false;
        }
        const auto covers = [&](size_t list) {
            return [&t, table, list](unsigned i, unsigned id) { return t.Coverage(t.At(table, list + 2 * i), id) >= 0; };
        };
        return ApplyRule(0, count, before, after, p, records, how, at, next, depth, covers(input_at), covers(before_at),
                         covers(after_at));
    }
    if ((format != 1 && format != 2) || t.Coverage(t.At(table, table + 2), glyph) < 0) {
        return false;
    }
    size_t before_classes = 0, classes = 0, after_classes = 0;
    size_t sets = table + 4;
    unsigned index = 0;
    if (format == 1) {
        index = static_cast<unsigned>(t.Coverage(t.At(table, table + 2), glyph));
    } else {
        before_classes = chain ? t.At(table, table + 4) : 0;
        classes = t.At(table, table + (chain ? 6 : 4));
        after_classes = chain ? t.At(table, table + 8) : 0;
        sets = table + (chain ? 10 : 6);
        index = t.Class(classes, glyph);
    }
    if (index >= t.U16(sets)) {
        return false;
    }
    const size_t set = t.At(table, sets + 2 + 2 * index);
    const unsigned rules = set ? t.U16(set) : 0;
    for (unsigned r = 0; r < rules && budget_ > 0; ++r) {
        --budget_;
        size_t p = t.At(set, set + 2 + 2 * r);
        if (p == 0) {
            continue;
        }
        const unsigned before = chain ? t.U16(p) : 0;
        const size_t before_at = p + 2;
        if (chain) {
            p = before_at + 2 * before;
        }
        const unsigned count = t.U16(p);
        if (count == 0) {
            continue;
        }
        unsigned records = chain ? 0 : t.U16(p + 2);
        const size_t input_at = chain ? p + 2 : p + 4;
        p = input_at + 2 * (count - 1);
        const unsigned after = chain ? t.U16(p) : 0;
        const size_t after_at = p + 2;
        if (chain) {
            p = after_at + 2 * after;
            records = t.U16(p);
            p += 2;
        }
        const auto equal = [&](size_t list, size_t class_table, unsigned skip) {
            return [&t, list, class_table, skip, format](unsigned i, unsigned id) {
                return (format == 1 ? id : t.Class(class_table, id)) == t.U16(list + 2 * (i - skip));
            };
        };
        if (ApplyRule(0, count, before, after, p, records, how, at, next, depth, equal(input_at, classes, 1),
                      equal(before_at, before_classes, 0), equal(after_at, after_classes, 0))) {
            return true;
        }
    }
    return false;
}

void Work::Value(size_t at, unsigned format, Glyph& glyph) const {
    if (format & 1) { glyph.x += table_->S16(at); at += 2; }
    if (format & 2) { glyph.y += table_->S16(at); at += 2; }
    if (format & 4) { glyph.advance += table_->S16(at); }
}

bool Work::ApplyPosition(unsigned type, size_t table, const Context& how, int at, int& next) {
    const auto& t = *table_;
    auto& glyph = glyphs_[at];
    const unsigned format = t.U16(table);
    const auto bytes = [](unsigned value) { return 2u * static_cast<unsigned>(__builtin_popcount(value & 0xFF)); };
    const int covered = t.Coverage(t.At(table, table + 2), glyph.id);
    if (covered < 0) {
        return false;
    }
    if (type == 1) {
        const unsigned value = t.U16(table + 4);
        if (format == 1) {
            Value(table + 6, value, glyph);
        } else if (format == 2 && covered < static_cast<int>(t.U16(table + 6))) {
            Value(table + 8 + static_cast<size_t>(covered) * bytes(value), value, glyph);
        } else {
            return false;
        }
        next = at + 1;
        return true;
    }
    if (type == 2) {
        int second = at;
        if (!Neighbour(second, 1, how)) {
            return false;
        }
        const unsigned first_value = t.U16(table + 4), second_value = t.U16(table + 6);
        size_t record = 0;
        if (format == 1) {
            if (covered >= static_cast<int>(t.U16(table + 8))) {
                return false;
            }
            const size_t set = t.At(table, table + 10 + 2 * covered);
            const unsigned size = 2 + bytes(first_value) + bytes(second_value);
            unsigned low = 0, high = set ? t.U16(set) : 0;
            while (low < high && record == 0) {
                const unsigned mid = (low + high) / 2, id = t.U16(set + 2 + static_cast<size_t>(mid) * size);
                if (id == glyphs_[second].id) {
                    record = set + 2 + static_cast<size_t>(mid) * size + 2;
                }
                (id < glyphs_[second].id ? low : high) = id < glyphs_[second].id ? mid + 1 : mid;
            }
        } else if (format == 2) {
            const unsigned a = t.Class(t.At(table, table + 8), glyph.id);
            const unsigned b = t.Class(t.At(table, table + 10), glyphs_[second].id);
            if (a < t.U16(table + 12) && b < t.U16(table + 14)) {
                record = table + 16 + (static_cast<size_t>(a) * t.U16(table + 14) + b) * (bytes(first_value) + bytes(second_value));
            }
        }
        if (record == 0) {
            return false;
        }
        Value(record, first_value, glyph);
        Value(record + bytes(first_value), second_value, glyphs_[second]);
        next = second_value ? second + 1 : second;
        return true;
    }
    if ((type != 4 && type != 5 && type != 6) || format != 1) {
        return false;
    }
    // A mark goes to an anchor of the letter, of a part of a ligature, or of the mark before it.
    Context search = how;
    search.flag = type == 6 ? how.flag & ~kPropIgnore : kPropMark;
    int target = at;
    for (;;) {
        if (!Neighbour(target, -1, search)) {
            return false;
        }
        if (type != 4) {
            break;
        }
        // Of a letter that was taken apart, the first part carries the mark, unless the font says otherwise.
        const auto& candidate = glyphs_[target];
        const bool later = candidate.multiplied && candidate.component != 0 && target > 0 &&
                           !(glyphs_[target - 1].props & kPropMark) && glyphs_[target - 1].ligature == candidate.ligature &&
                           candidate.component == glyphs_[target - 1].component + 1;
        if (!later || t.Coverage(t.At(table, table + 4), candidate.id) >= 0) {
            break;
        }
    }
    const auto& on = glyphs_[target];
    if (type == 6) {
        const bool same = glyph.ligature == on.ligature
                              ? glyph.ligature == 0 || glyph.component == on.component
                              : (glyph.ligature > 0 && glyph.component == 0) || (on.ligature > 0 && on.component == 0);
        if (!(on.props & kPropMark) || !same) {
            return false;
        }
    }
    const int row = t.Coverage(t.At(table, table + 4), on.id);
    const unsigned classes = t.U16(table + 6);
    const size_t marks = t.At(table, table + 8);
    size_t targets = t.At(table, table + 10);
    if (row < 0 || !marks || !targets || covered >= static_cast<int>(t.U16(marks)) || row >= static_cast<int>(t.U16(targets))) {
        return false;
    }
    const unsigned mark_class = t.U16(marks + 2 + 4 * covered);
    const size_t mark_anchor = t.At(marks, marks + 4 + 4 * covered);
    size_t line = static_cast<size_t>(row);
    if (type == 5) {
        targets = t.At(targets, targets + 2 + 2 * line);
        const unsigned parts = targets ? t.U16(targets) : 0;
        if (parts == 0) {
            return false;
        }
        line = (glyph.ligature && glyph.ligature == on.ligature && glyph.component ? std::min<unsigned>(parts, glyph.component) : parts) - 1;
    }
    const size_t anchor = mark_class < classes ? t.At(targets, targets + 2 + 2 * (line * classes + mark_class)) : 0;
    if (!anchor || !mark_anchor) {
        return false;
    }
    glyph.x = t.S16(anchor + 2) - t.S16(mark_anchor + 2);
    glyph.y = t.S16(anchor + 4) - t.S16(mark_anchor + 4);
    glyph.attached = static_cast<int8_t>(at - target);
    next = at + 1;
    return true;
}

void Work::Position() {
    const auto& source = rules_.source_;
    for (size_t i = 0; i < size_; ++i) {
        const auto& glyph = glyphs_[i];
        const bool joiner = (glyph.kind == kJoin || glyph.kind == kNonJoin) && !glyph.replaced;
        glyphs_[i].advance = joiner ? 0 : source.advance_of(source.context, glyph.id);
    }
    position_ = true;
    table_ = &gpos_;
    for (unsigned s = rules_.position_[0]; s < rules_.position_[1]; ++s) {
        for (int i = 0; i < static_cast<int>(size_);) {
            int next = i + 1;
            i = Apply(rules_.steps_[s].lookup, kAlways, true, i, next, 0) ? std::max(next, i + 1) : i + 1;
        }
    }
    for (int i = 0; i < static_cast<int>(size_); ++i) {
        auto& glyph = glyphs_[i];
        if (glyph.attached <= 0 || glyph.attached > i) {
            continue;
        }
        const int target = i - glyph.attached;
        glyph.x += glyphs_[target].x;
        glyph.y += glyphs_[target].y;
        for (int j = target; j < i; ++j) {
            glyph.x -= glyphs_[j].advance;
        }
    }
}

bool Work::Would(int stage, const uint16_t* ids, unsigned count) const {
    for (unsigned s = rules_.stage_[stage]; s < rules_.stage_[stage + 1]; ++s) {
        if (WouldApply(Lookup(rules_.steps_[s].lookup), ids, count)) {
            return true;
        }
    }
    return false;
}

// Would a lookup take exactly these glyphs, with nothing asked of the glyphs around them (in the older rules: whatever is
// asked of them)? This is how a font says that a consonant stands below or after the one before it.
bool Work::WouldApply(size_t lookup, const uint16_t* ids, unsigned count) const {
    const auto& t = gsub_;
    if (lookup == 0) {
        return false;
    }
    const unsigned kind = t.U16(lookup), tables = t.U16(lookup + 4);
    for (unsigned s = 0; s < tables; ++s) {
        size_t table = t.At(lookup, lookup + 6 + 2 * s);
        unsigned type = kind;
        if (table != 0 && kind == 7) {
            type = t.U16(table + 2);
            table += t.U32(table + 4);
        }
        if (table == 0) {
            continue;
        }
        const unsigned format = t.U16(table);
        if (type == 5 || type == 6) {
            const bool chain = type == 6;
            const auto parts = [&](size_t p, unsigned given, const auto& fits) {
                const unsigned before = chain ? t.U16(p) : 0;
                if (chain) {
                    p += 2 + 2 * before;
                }
                const unsigned length = t.U16(p);
                const size_t input = p + (chain ? 2 : 4);
                const unsigned after = chain ? t.U16(input + 2 * (length - given)) : 0;
                if (length != count || (!rules_.old_order_ && (before || after))) {
                    return false;
                }
                for (unsigned i = given; i < count; ++i) {
                    if (!fits(t.U16(input + 2 * (i - given)), ids[i])) {
                        return false;
                    }
                }
                return true;
            };
            if (format == 3) {
                if (parts(table + 2, 0, [&](unsigned offset, unsigned id) { return offset && t.Coverage(table + offset, id) >= 0; })) {
                    return true;
                }
                continue;
            }
            const int covered = t.Coverage(t.At(table, table + 2), ids[0]);
            if (covered < 0 || (format != 1 && format != 2)) {
                continue;
            }
            const size_t classes = format == 2 ? t.At(table, table + (chain ? 6 : 4)) : 0;
            const size_t sets = table + (format == 1 ? 4 : chain ? 10 : 6);
            const unsigned index = format == 1 ? static_cast<unsigned>(covered) : t.Class(classes, ids[0]);
            const size_t set = index < t.U16(sets) ? t.At(table, sets + 2 + 2 * index) : 0;
            for (unsigned r = 0; set && r < t.U16(set); ++r) {
                const size_t rule = t.At(set, set + 2 + 2 * r);
                if (rule && parts(rule, 1, [&](unsigned value, unsigned id) {
                        return value == (format == 1 ? id : t.Class(classes, id));
                    })) {
                    return true;
                }
            }
            continue;
        }
        const int covered = t.Coverage(t.At(table, table + 2), ids[0]);
        if (covered < 0) {
            continue;
        }
        if (type != 4) {
            if (count == 1) {
                return true;
            }
            continue;
        }
        const size_t set = covered < static_cast<int>(t.U16(table + 4)) ? t.At(table, table + 6 + 2 * covered) : 0;
        for (unsigned l = 0; set && l < t.U16(set); ++l) {
            const size_t ligature = t.At(set, set + 2 + 2 * l);
            if (!ligature || t.U16(ligature + 2) != count) {
                continue;
            }
            unsigned i = 1;
            while (i < count && t.U16(ligature + 2 + 2 * i) == ids[i]) {
                ++i;
            }
            if (i == count) {
                return true;
            }
        }
    }
    return false;
}

void Rules::Prepare(const Source& source) {
    source_ = source;
    count_ = 0;
    old_order_ = false;
    struct Feature {
        uint32_t tag;
        uint8_t mask;
        bool joiners;
    };
    const auto script_of = [](const Reader& t, uint32_t& found) -> size_t {
        const size_t list = t.At(0, 4);
        const unsigned count = list ? t.U16(list) : 0;
        for (const uint32_t wanted : {Tag('b', 'n', 'g', '2'), Tag('b', 'e', 'n', 'g'), Tag('D', 'F', 'L', 'T')}) {
            for (unsigned i = 0; i < count; ++i) {
                if (t.U32(list + 2 + 6 * i) == wanted) {
                    found = wanted;
                    return t.At(list, list + 6 + 6 * i);
                }
            }
        }
        return 0;
    };
    // Adds the lookups of these features in the order of the lookups; one that two features name is applied once.
    const auto add = [this](const Reader& t, size_t script, const Feature* features, size_t feature_count) {
        const size_t language = script ? t.At(script, script) : 0, list = t.At(0, 6);
        const unsigned first = count_, entries = language ? t.U16(language + 4) : 0;
        for (unsigned e = 0; list && e < entries; ++e) {
            const unsigned index = t.U16(language + 6 + 2 * e);
            if (index >= t.U16(list)) {
                continue;
            }
            const uint32_t tag = t.U32(list + 2 + 6 * index);
            const auto* feature = std::find_if(features, features + feature_count, [&](const Feature& f) { return f.tag == tag; });
            const size_t table = t.At(list, list + 6 + 6 * index);
            if (feature == features + feature_count || !table) {
                continue;
            }
            for (unsigned l = 0; l < t.U16(table + 2); ++l) {
                const auto lookup = static_cast<uint16_t>(t.U16(table + 4 + 2 * l));
                unsigned at = first;
                while (at < count_ && steps_[at].lookup < lookup) {
                    ++at;
                }
                if (at < count_ && steps_[at].lookup == lookup) {
                    steps_[at].mask |= feature->mask;
                    steps_[at].joiners = steps_[at].joiners && feature->joiners;
                    continue;
                }
                if (count_ == kMaxSteps) {
                    return;
                }
                std::copy_backward(steps_ + at, steps_ + count_, steps_ + count_ + 1);
                steps_[at] = {lookup, feature->mask, feature->joiners};
                ++count_;
            }
        }
    };
    uint32_t script = 0;
    const Reader gsub(source.gsub);
    const size_t rules = script_of(gsub, script);
    old_order_ = script == Tag('b', 'e', 'n', 'g');
    static constexpr Feature kLocalForms[] = {{Tag('l', 'o', 'c', 'l'), kAlways, true}, {Tag('c', 'c', 'm', 'p'), kAlways, true}};
    static constexpr Feature kInOrder[] = {
        {Tag('n', 'u', 'k', 't'), kAlways, false}, {Tag('a', 'k', 'h', 'n'), kAlways, false},
        {Tag('r', 'p', 'h', 'f'), kMaskReph, false}, {Tag('r', 'k', 'r', 'f'), kAlways, false},
        {Tag('b', 'l', 'w', 'f'), kMaskBelow, false}, {Tag('a', 'b', 'v', 'f'), kMaskAbove, false},
        {Tag('h', 'a', 'l', 'f'), kMaskHalf, false}, {Tag('p', 's', 't', 'f'), kMaskPost, false},
        {Tag('v', 'a', 't', 'u'), kAlways, false}, {Tag('c', 'j', 'c', 't'), kAlways, false}};
    static constexpr Feature kAfterwards[] = {
        {Tag('i', 'n', 'i', 't'), kMaskInit, false}, {Tag('p', 'r', 'e', 's'), kAlways, false},
        {Tag('a', 'b', 'v', 's'), kAlways, false}, {Tag('b', 'l', 'w', 's'), kAlways, false},
        {Tag('p', 's', 't', 's'), kAlways, false}, {Tag('h', 'a', 'l', 'n'), kAlways, false},
        {Tag('r', 'l', 'i', 'g'), kAlways, true}, {Tag('c', 'a', 'l', 't'), kAlways, true},
        {Tag('c', 'l', 'i', 'g'), kAlways, true}, {Tag('r', 'c', 'l', 't'), kAlways, true}};
    static constexpr Feature kPositions[] = {
        {Tag('a', 'b', 'v', 'm'), kAlways, true}, {Tag('b', 'l', 'w', 'm'), kAlways, true},
        {Tag('m', 'a', 'r', 'k'), kAlways, true}, {Tag('m', 'k', 'm', 'k'), kAlways, true},
        {Tag('d', 'i', 's', 't'), kAlways, true}, {Tag('k', 'e', 'r', 'n'), kAlways, true}};
    int stage = kLocal;
    stage_[stage++] = 0;
    add(gsub, rules, kLocalForms, std::size(kLocalForms));
    for (const auto& feature : kInOrder) {
        stage_[stage++] = count_;
        add(gsub, rules, &feature, 1);
    }
    stage_[stage++] = count_;
    add(gsub, rules, kAfterwards, std::size(kAfterwards));
    while (stage <= static_cast<int>(kStages)) {
        stage_[stage++] = count_;
    }
    position_[0] = count_;
    const Reader gpos(source.gpos);
    add(gpos, script_of(gpos, script), kPositions, std::size(kPositions));
    position_[1] = count_;
}

bool Rules::Shape(const uint32_t* codepoints, size_t count, bool word_start, Shaped& out) const {
    if (!source_.glyph_of || !source_.advance_of || !codepoints || count == 0) {
        return false;
    }
    return Work(*this).Shape(codepoints, count, word_start, out);
}

}  // namespace ml_shape
