#pragma once
/**
 * @file bengali_letters.h
 * @brief Monoleaf 1.9.3: a Bengali cluster is one letter for the reader.
 *
 * Bengali is written in clusters: a consonant or several that melt together, with the vowel signs around them. A cluster is
 * read, measured, drawn and broken off as a whole. So Next() takes a whole cluster from the text and names it with one
 * number from the last private-use plane; line breaking, justification and drawing go on treating it as one letter, and the
 * text itself stays as it is in the book. The font asks here which characters a number stands for (ttf_runtime.cc) and
 * puts them together by its own rules (monoleaf_shaper.h).
 *
 * The numbers are given out as clusters turn up and hold until the reader is switched off. They are never stored. The
 * clusters are those of the Indic script description of OpenType, as HarfBuzz cuts them.
 */
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <new>
#include <string>

namespace bengali {

inline constexpr uint32_t kFirst = 0x100000;  // private use, so that a number can also stand in UTF-8 text
inline constexpr size_t kMost = 6144;         // a novel has about two thousand
inline constexpr size_t kLongest = 15;        // characters of one cluster; a longer one is cut

/** @brief A character of the Bengali block. */
inline constexpr bool Is(uint32_t cp) {
    return cp >= 0x0980 && cp <= 0x09FF;
}

/** @brief A number Next() gave to a cluster. */
inline constexpr bool IsCluster(uint32_t cp) {
    return cp >= kFirst && cp < kFirst + kMost;
}

/** @brief A letter, sign or digit that stands inside a word; not the currency signs and marks of the block. */
inline constexpr bool InWord(uint32_t cp) {
    return IsCluster(cp) || (cp >= 0x0980 && cp <= 0x09F1) || cp == 0x09FC || cp == 0x09FE;
}

namespace detail {

enum Kind : uint8_t { kNone, kConsonant, kRa, kVowel, kNukta, kVirama, kMatra, kSign, kJoin, kNonJoin, kDigit, kSymbol };

inline Kind KindOf(uint32_t cp) {
    if (cp == 0x200D) return kJoin;
    if (cp == 0x200C) return kNonJoin;
    if (cp == 0x09B0 || cp == 0x09F0) return kRa;
    if ((cp >= 0x0995 && cp <= 0x09B9) || cp == 0x09CE || cp == 0x09DC || cp == 0x09DD || cp == 0x09DF || cp == 0x09F1) return kConsonant;
    if ((cp >= 0x0985 && cp <= 0x0994) || cp == 0x09E0 || cp == 0x09E1) return kVowel;
    if (cp == 0x09BC) return kNukta;
    if (cp == 0x09CD) return kVirama;
    if ((cp >= 0x09BE && cp <= 0x09CC) || cp == 0x09D7 || cp == 0x09E2 || cp == 0x09E3) return kMatra;
    if ((cp >= 0x0981 && cp <= 0x0983) || cp == 0x09FE) return kSign;
    if ((cp >= 0x09E6 && cp <= 0x09EF) || cp == 0x0980) return kDigit;
    if (cp == 0x09BD) return kSymbol;
    return kNone;
}

struct Cursor {
    const Kind* kinds;
    size_t count;
    size_t at = 0;

    Kind Peek(size_t ahead = 0) const { return at + ahead < count ? kinds[at + ahead] : kNone; }
    bool Take(Kind kind) {
        if (Peek() != kind) return false;
        ++at;
        return true;
    }
    bool TakeJoiner() { return Take(kJoin) || Take(kNonJoin); }
    bool TakeConsonant() { return Take(kConsonant) || Take(kRa); }
    void TakeNukta() {
        if (Take(kNukta)) Take(kNukta);
    }
    bool TakeVirama() {
        const size_t from = at;
        TakeJoiner();
        if (Take(kVirama)) {
            if (Take(kJoin)) Take(kNukta);
            return true;
        }
        at = from;
        return false;
    }
};

// How many of the characters belong to the first cluster.
inline size_t ClusterOf(const Kind* kinds, size_t count) {
    Cursor c{kinds, count};
    bool signs_only = false;
    if (c.Peek() == kRa && c.Peek(1) == kVirama && c.Peek(2) == kVowel) {
        c.at = 3;  // a reph over a vowel
        c.TakeNukta();
    } else if (c.TakeConsonant()) {
        c.Take(kJoin);
        c.TakeNukta();
    } else if (c.Take(kVowel) || c.Take(kDigit)) {
        c.TakeNukta();
    } else if (c.Take(kSymbol)) {
        c.Take(kNukta);
        signs_only = true;
    } else if (c.Peek() == kNone) {
        return 1;
    } else {
        c.TakeNukta();  // signs without a letter to stand on
    }
    if (!signs_only) {
        for (;;) {  // more consonants, joined by a virama
            const size_t from = c.at;
            if (c.TakeVirama() && c.TakeConsonant()) {
                c.Take(kJoin);
                c.TakeNukta();
                continue;
            }
            c.at = from;
            break;
        }
        if (c.TakeVirama()) {
            c.Take(kNonJoin);
        } else {
            for (;;) {
                const size_t from = c.at;
                while (c.TakeJoiner()) {
                }
                if (!c.Take(kMatra)) {
                    c.at = from;
                    break;
                }
                c.Take(kNukta);
                c.Take(kVirama);
            }
        }
    }
    const size_t from = c.at;
    c.TakeJoiner();
    if (c.Take(kSign)) {
        c.Take(kSign);
    } else {
        c.at = from;
    }
    while (c.TakeJoiner()) {  // a joiner has no shape: it never is a letter of its own
    }
    return c.at ? c.at : 1;
}

using Name = std::array<uint8_t, 16>;  // the number of characters, with kWordStart; then each of them in one byte

inline constexpr uint8_t kWordStart = 0x80;

struct Names {
    static constexpr size_t kSlots = 16384;  // more than twice kMost
    Name names[kMost];
    std::atomic<uint16_t> slots[kSlots]{};  // number + 1; 0: free
    uint16_t used = 0;                      // under s_mutex
};

inline std::mutex s_mutex;
inline std::atomic<Names*> s_names{nullptr};

inline size_t SlotOf(const Name& name) {
    uint32_t hash = 2166136261u;
    for (const uint8_t byte : name) hash = (hash ^ byte) * 16777619u;
    return (hash ^ hash >> 15) % Names::kSlots;
}

// The number of a cluster, a new one when it was not met before; UINT32_MAX when there is no more room.
inline uint32_t NumberOf(const Name& name) {
    const auto look = [&](Names& names, size_t& slot) -> uint32_t {
        for (slot = SlotOf(name);; slot = (slot + 1) % Names::kSlots) {
            const uint16_t number = names.slots[slot].load(std::memory_order_acquire);
            if (number == 0) return UINT32_MAX;
            if (names.names[number - 1] == name) return number - 1u;
        }
    };
    size_t slot = 0;
    Names* names = s_names.load(std::memory_order_acquire);
    if (names) {
        const uint32_t known = look(*names, slot);
        if (known != UINT32_MAX) return known;
    }
    std::lock_guard<std::mutex> lock(s_mutex);
    names = s_names.load(std::memory_order_acquire);
    if (!names) {
        names = new (std::nothrow) Names;
        if (!names) return UINT32_MAX;
        s_names.store(names, std::memory_order_release);
    }
    const uint32_t known = look(*names, slot);
    if (known != UINT32_MAX || names->used >= kMost) return known;
    names->names[names->used] = name;
    names->slots[slot].store(static_cast<uint16_t>(names->used + 1), std::memory_order_release);
    return names->used++;
}

// One character at `at`: its bytes, or 0 at the end.
inline size_t Decode(const uint8_t* text, size_t size, size_t at, uint32_t* cp) {
    if (at >= size) return 0;
    const uint8_t b = text[at];
    if (b < 0x80) {
        *cp = b;
        return 1;
    }
    if ((b & 0xF0) == 0xE0 && at + 3 <= size && (text[at + 1] & 0xC0) == 0x80 && (text[at + 2] & 0xC0) == 0x80) {
        *cp = (b & 0x0Fu) << 12 | (text[at + 1] & 0x3Fu) << 6 | (text[at + 2] & 0x3Fu);
        return 3;
    }
    *cp = 0;
    return 1;
}

}  // namespace detail

/** @brief Characters of a cluster, collected one by one from a text that is read as a stream. */
class Collector {
public:
    bool Add(uint32_t cp) {
        const auto kind = Is(cp) || cp == 0x200C || cp == 0x200D ? detail::KindOf(cp) : detail::kNone;
        if (count_ == kLongest || kind == detail::kNone) return false;
        kinds_[count_] = kind;
        cps_[count_++] = cp;
        return true;
    }
    size_t Count() const { return count_; }

    /**
     * @brief The first cluster among the characters.
     * @param after_letter a letter stands right before it
     * @param cp the number of the cluster, or the character itself when it is alone
     * @return how many characters it has; 0 when there are none
     */
    size_t First(bool after_letter, uint32_t* cp) const {
        if (count_ == 0) return 0;
        const size_t count = detail::ClusterOf(kinds_.data(), count_);
        *cp = cps_[0];
        if (count < 2) return 1;
        detail::Name name{};
        name[0] = static_cast<uint8_t>(count);
        for (size_t i = 0; i < count; ++i) {
            name[i + 1] = static_cast<uint8_t>(cps_[i] == 0x200C ? 0x80 : cps_[i] == 0x200D ? 0x81 : cps_[i] - 0x0980);
            const bool before = cps_[i] == 0x09BF || cps_[i] == 0x09C7 || cps_[i] == 0x09C8 || cps_[i] == 0x09CB || cps_[i] == 0x09CC;
            if (before && !after_letter) name[0] |= detail::kWordStart;  // some fonts draw the sign in another way there
        }
        const uint32_t number = detail::NumberOf(name);
        if (number == UINT32_MAX) return 1;
        *cp = kFirst + number;
        return count;
    }

private:
    std::array<detail::Kind, kLongest> kinds_{};
    std::array<uint32_t, kLongest> cps_{};
    size_t count_ = 0;
};

/** @brief Does the UTF-8 text at `at` begin with a character of the block? Quick, for every letter of a book. */
inline bool At(const uint8_t* text, size_t size, size_t at) {
    return at + 3 <= size && text[at] == 0xE0 && (text[at + 1] == 0xA6 || text[at + 1] == 0xA7);
}

/** @brief Does a vowel sign after this character stand inside a word? Takes characters and numbers of clusters. */
inline constexpr bool LetterBefore(uint32_t cp) {
    return (InWord(cp) && !(cp >= 0x09E6 && cp <= 0x09EF)) || cp == 0x200C || cp == 0x200D;
}

/**
 * @brief The cluster at `at` of a UTF-8 text, where At() is true.
 * @return its bytes; `cp` gets its number, or the character itself when it stands alone
 */
inline size_t Next(const uint8_t* text, size_t size, size_t at, uint32_t* cp) {
    Collector letters;
    std::array<uint8_t, kLongest> ends{};
    size_t end = at;
    uint32_t next = 0;
    for (size_t n; (n = detail::Decode(text, size, end, &next)) == 3 && letters.Add(next);) {
        end += n;
        ends[letters.Count() - 1] = static_cast<uint8_t>(end - at);
    }
    bool after_letter = false;
    if (at >= 3) {
        uint32_t before = 0;
        after_letter = detail::Decode(text, size, at - 3, &before) == 3 && LetterBefore(before);
    }
    const size_t count = letters.First(after_letter, cp);
    if (count == 0) {  // a sign of the block that is not part of a word
        detail::Decode(text, size, at, cp);
        return 3;
    }
    return ends[count - 1];
}

/**
 * @brief The characters a number stands for.
 * @param word_start the cluster begins a word
 * @return how many; 0 when `cp` is no such number
 */
inline size_t Characters(uint32_t cp, std::array<uint32_t, kLongest>& out, bool* word_start = nullptr) {
    const auto* names = detail::s_names.load(std::memory_order_acquire);
    if (!names || !IsCluster(cp)) return 0;
    const auto& name = names->names[cp - kFirst];
    const size_t count = name[0] & 0x0F;
    for (size_t i = 0; i < count; ++i) {
        out[i] = name[i + 1] == 0x80 ? 0x200C : name[i + 1] == 0x81 ? 0x200D : 0x0980u + name[i + 1];
    }
    if (word_start) *word_start = (name[0] & detail::kWordStart) != 0;
    return count;
}

/** @brief Appends the text a number stands for. False when `cp` is not a cluster. */
inline bool Append(std::string& text, uint32_t cp) {
    std::array<uint32_t, kLongest> letters;
    const size_t count = Characters(cp, letters);
    for (size_t i = 0; i < count; ++i) {
        text.push_back(static_cast<char>(0xE0 | letters[i] >> 12));
        text.push_back(static_cast<char>(0x80 | (letters[i] >> 6 & 0x3F)));
        text.push_back(static_cast<char>(0x80 | (letters[i] & 0x3F)));
    }
    return count != 0;
}

}  // namespace bengali
