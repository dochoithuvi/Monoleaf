#pragma once
/**
 * @file monoleaf_glyph_lookup.h
 * @brief Monoleaf: where the letters of the interface are in the font pack.
 *
 * The pack is in flash and has about twenty thousand entries, so finding one is a search of up to fifteen steps through
 * flash, far apart from each other. A page of the interface asks for the same few dozen letters thousands of times: each
 * label is measured when its text, its font and its size are set, again for the layout, and once more to be drawn. The
 * answers are kept here, also that a letter is missing. The pack does not change while the firmware runs.
 */
#include <atomic>
#include <cstddef>
#include <cstdint>

/** @brief For the time lines of the pages: letters asked for, and how many of them were looked for in flash. */
struct GlyphLookupCount {
    std::atomic<uint32_t> asked{0}, read{0};
};
inline GlyphLookupCount g_glyph_lookups;

enum class GlyphAnswer { Found, Missing, Failed };

template <typename Glyph, typename Lock>
class GlyphLookup {
public:
    struct Entry {
        uint64_t key;  // 0: empty
        Glyph glyph;
    };
    static constexpr size_t kSets = 256, kWays = 4, kEntries = kSets * kWays;
    static constexpr uint64_t kMissing = uint64_t{1} << 63;  // no letter needs this bit

    /** @brief `memory` has room for kEntries, all zero, and stays. Without it every letter is looked for. */
    void Start(Entry* memory) { entries_.store(memory, std::memory_order_release); }

    /** @brief The letter `key` is for. `read` looks for it; a failure is not kept. Any task. */
    template <typename Read>
    bool Get(uint64_t key, Glyph* out, const Read& read) {
        g_glyph_lookups.asked.fetch_add(1, std::memory_order_relaxed);
        auto* set = entries_.load(std::memory_order_acquire);
        if (set) {
            set += Set(key) * kWays;
            Lock lock;
            for (size_t i = 0; i < kWays; ++i) {
                if ((set[i].key & ~kMissing) == key) {
                    *out = set[i].glyph;
                    return !(set[i].key & kMissing);
                }
            }
        }
        g_glyph_lookups.read.fetch_add(1, std::memory_order_relaxed);
        Glyph glyph{};
        const auto answer = read(&glyph);
        *out = glyph;
        if (set && answer != GlyphAnswer::Failed) {
            Lock lock;
            // The oldest one of the set goes. Another task may have kept the same letter meanwhile: twice is no harm.
            for (size_t i = kWays - 1; i > 0; --i) {
                set[i] = set[i - 1];
            }
            set[0].glyph = glyph;
            set[0].key = answer == GlyphAnswer::Missing ? key | kMissing : key;
        }
        return answer == GlyphAnswer::Found;
    }

private:
    // Letters, sizes and the bold bit are small numbers next to each other: odd steps keep a text in different sets.
    static size_t Set(uint64_t key) {
        const uint32_t letter = static_cast<uint32_t>(key >> 32), size = static_cast<uint32_t>(key >> 16) & 0x7FFF,
                       bold = static_cast<uint32_t>(key >> 31) & 1, bpp = static_cast<uint32_t>(key) & 15;
        return (letter * 31 + size * 73 + bold * 211 + bpp * 17) % kSets;
    }
    std::atomic<Entry*> entries_{nullptr};
};
