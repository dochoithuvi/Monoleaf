#pragma once

// Monoleaf: Liang (TeX) hyphenation for the reader.
//
// The patterns are the compact automata of Typst's hypher (MIT/Apache-2.0); see hyphenation/NOTICE in the
// Monoleaf repository for the licence of every language's patterns. The walk below reproduces hypher's
// hyphenate_bounded() byte for byte, with bounds checks so that a damaged trie loaded from the SD card can never
// read outside its buffer. Header-only and allocation-free: a word longer than kReaderHyphMaxWordBytes is simply
// not hyphenated.

#include <cstddef>
#include <cstdint>
#include <string_view>

static constexpr size_t kReaderHyphMaxWordBytes = 96;  // longer runs are left whole
static constexpr size_t kReaderHyphMaxPoints = 32;

struct ReaderHyphPatterns {
    const uint8_t* data = nullptr;
    size_t size = 0;
    uint8_t left_min = 2;   // letters that must stay before a hyphen
    uint8_t right_min = 2;  // letters that must move after it
    char code[4] = {0, 0, 0, 0};

    bool valid() const { return data != nullptr && size >= 5; }
};

/** @brief Hyphenation points of one word: byte offsets (ascending) where a display hyphen may be inserted. */
struct ReaderHyphPoints {
    uint16_t at[kReaderHyphMaxPoints] = {};
    uint8_t count = 0;

    bool Contains(size_t offset) const {
        for (uint8_t i = 0; i < count; ++i) {
            if (at[i] == offset) {
                return true;
            }
        }
        return false;
    }
};

/** @brief Same-length lowercase mapping for Latin, Greek and Cyrillic letters (what hypher's patterns expect). */
static inline uint32_t ReaderHyphLower(uint32_t cp) {
    if (cp < 0x80) {
        return cp >= 'A' && cp <= 'Z' ? cp + 0x20 : cp;
    }
    if (cp >= 0xC0 && cp <= 0xDE && cp != 0xD7) {
        return cp + 0x20;
    }
    if (cp >= 0x100 && cp <= 0x17F) {
        if ((cp >= 0x139 && cp <= 0x148) || (cp >= 0x179 && cp <= 0x17E)) {
            return (cp & 1u) ? cp + 1 : cp;
        }
        if (cp == 0x130 || cp == 0x131 || cp == 0x138 || cp == 0x149 || cp == 0x17F) {
            return cp;
        }
        if (cp == 0x178) {
            return 0xFF;
        }
        return (cp & 1u) ? cp : cp + 1;
    }
    if (cp >= 0x391 && cp <= 0x3AB && cp != 0x3A2) {
        return cp + 0x20;
    }
    if (cp >= 0x410 && cp <= 0x42F) {
        return cp + 0x20;
    }
    if (cp >= 0x400 && cp <= 0x40F) {
        return cp + 0x50;
    }
    if (cp >= 0x460 && cp <= 0x4FF && cp != 0x482 && !(cp >= 0x483 && cp <= 0x489)) {
        return (cp & 1u) ? cp : cp + 1;
    }
    if (cp >= 0x1E00 && cp <= 0x1EFF && !(cp >= 0x1E96 && cp <= 0x1E9F)) {
        return (cp & 1u) ? cp : cp + 1;
    }
    return cp;
}

/** @brief Letter that may take part in a hyphenated word (no digits, no apostrophes). */
static inline bool ReaderHyphLetter(uint32_t cp) {
    if (cp < 0x80) {
        return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z');
    }
    return (cp >= 0x00C0 && cp <= 0x024F && cp != 0x00D7 && cp != 0x00F7) || (cp >= 0x0300 && cp <= 0x036F) ||
           (cp >= 0x0370 && cp <= 0x03FF && cp != 0x037E && cp != 0x0387) || (cp >= 0x0400 && cp <= 0x052F) ||
           (cp >= 0x1E00 && cp <= 0x1EFF);
}

/** @brief Combining mark: never separated from the letter before it. */
static inline bool ReaderHyphCombining(uint32_t cp) {
    return (cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x0483 && cp <= 0x0489);
}

namespace reader_hyph_detail {

static inline size_t Decode(std::string_view s, size_t pos, uint32_t* cp) {
    if (pos >= s.size()) {
        return 0;
    }
    const auto b0 = static_cast<unsigned char>(s[pos]);
    size_t n = b0 < 0x80 ? 1 : (b0 >> 5) == 0x6 ? 2 : (b0 >> 4) == 0xE ? 3 : (b0 >> 3) == 0x1E ? 4 : 1;
    if (pos + n > s.size()) {
        n = 1;
    }
    uint32_t v = n == 1 ? b0 : n == 2 ? (b0 & 0x1Fu) : n == 3 ? (b0 & 0x0Fu) : (b0 & 0x07u);
    for (size_t k = 1; k < n; ++k) {
        v = (v << 6) | (static_cast<unsigned char>(s[pos + k]) & 0x3Fu);
    }
    *cp = (n == 1 && b0 >= 0x80) ? 0xFFFD : v;
    return n;
}

static inline size_t Encode(uint32_t cp, uint8_t* out) {
    if (cp < 0x80) {
        out[0] = static_cast<uint8_t>(cp);
        return 1;
    }
    if (cp < 0x800) {
        out[0] = static_cast<uint8_t>(0xC0 | (cp >> 6));
        out[1] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = static_cast<uint8_t>(0xE0 | (cp >> 12));
        out[1] = static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F));
        out[2] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = static_cast<uint8_t>(0xF0 | (cp >> 18));
    out[1] = static_cast<uint8_t>(0x80 | ((cp >> 12) & 0x3F));
    out[2] = static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F));
    out[3] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
    return 4;
}

struct State {
    size_t addr = 0;
    size_t stride = 1;
    size_t count = 0;
    size_t trans = 0;    // offset of the transition labels
    size_t targets = 0;  // offset of the target deltas
    size_t levels = 0;   // offset of the levels in the shared tape
    size_t levels_len = 0;
};

// Decode the node at addr; false if the node would read outside the trie.
static inline bool At(const ReaderHyphPatterns& p, size_t addr, State* s) {
    const uint8_t* d = p.data;
    if (addr >= p.size) {
        return false;
    }
    size_t pos = addr;
    const uint8_t head = d[pos++];
    s->addr = addr;
    s->stride = (head >> 5) & 3u;
    s->count = head & 31u;
    if (s->count == 31) {
        if (pos >= p.size) {
            return false;
        }
        s->count = d[pos++];
    }
    s->levels_len = 0;
    if (head >> 7) {
        if (pos + 2 > p.size) {
            return false;
        }
        s->levels = (static_cast<size_t>(d[pos]) << 4) | (d[pos + 1] >> 4);
        s->levels_len = d[pos + 1] & 15u;
        pos += 2;
        if (s->levels + s->levels_len > p.size) {
            return false;
        }
    }
    s->trans = pos;
    pos += s->count;
    s->targets = pos;
    if (s->count != 0 && (s->stride == 0 || s->stride > 3)) {
        return false;
    }
    return pos + s->stride * s->count <= p.size;
}

static inline bool Next(const ReaderHyphPatterns& p, const State& s, uint8_t b, State* out) {
    const uint8_t* d = p.data;
    for (size_t i = 0; i < s.count; ++i) {
        if (d[s.trans + i] != b) {
            continue;
        }
        const uint8_t* t = d + s.targets + s.stride * i;
        long delta = 0;
        if (s.stride == 1) {
            delta = static_cast<int8_t>(t[0]);
        } else if (s.stride == 2) {
            delta = static_cast<int16_t>(static_cast<uint16_t>((t[0] << 8) | t[1]));
        } else {
            delta = static_cast<long>((static_cast<uint32_t>(t[0]) << 16) | (static_cast<uint32_t>(t[1]) << 8) |
                                      t[2]) -
                    (1L << 23);
        }
        const long next = static_cast<long>(s.addr) + delta;
        return next >= 0 && At(p, static_cast<size_t>(next), out);
    }
    return false;
}

}  // namespace reader_hyph_detail

/**
 * @brief Liang hyphenation of one run of letters, exactly like hypher::hyphenate(): appends byte offsets
 * (relative to run, shifted by base) of allowed breaks to points. Runs with non-letters are ignored.
 */
static inline void ReaderHyphenateRun(const ReaderHyphPatterns& p, std::string_view run, size_t base,
                                      ReaderHyphPoints* points) {
    using namespace reader_hyph_detail;
    const size_t n = run.size();
    if (!p.valid() || n < 2 || n > kReaderHyphMaxWordBytes) {
        return;
    }
    uint8_t dotted[kReaderHyphMaxWordBytes + 2];
    uint8_t levels[kReaderHyphMaxWordBytes] = {};
    size_t len = 0, chars = 0;
    dotted[len++] = '.';
    for (size_t i = 0; i < n;) {
        uint32_t cp = 0;
        const size_t k = Decode(run, i, &cp);
        if (k == 0 || !ReaderHyphLetter(cp)) {
            return;
        }
        uint8_t enc[4];
        const uint32_t lower = ReaderHyphLower(cp);
        size_t e = Encode(lower, enc);
        if (e != k) {  // hypher keeps the original when the lowercase form has another length
            e = Encode(cp, enc);
        }
        for (size_t j = 0; j < e; ++j) {
            dotted[len++] = enc[j];
        }
        i += k;
        ++chars;
    }
    dotted[len++] = '.';
    const size_t left = p.left_min < 1 ? 1 : p.left_min;
    const size_t right = p.right_min < 1 ? 1 : p.right_min;
    if (chars < left + right) {
        return;
    }
    // Byte bounds in the dotted word, as char_to_byte_bounds() in hypher.
    size_t min_idx = 1, max_idx = 1 + n;
    {
        size_t pos = 0, c = 0;
        uint32_t cp = 0;
        while (c < left && pos < n) {
            pos += Decode(run, pos, &cp);
            ++c;
        }
        min_idx = 1 + pos;
        size_t tail = n, r = 0;
        while (r < right && tail > 0) {
            --tail;
            while (tail > 0 && (static_cast<unsigned char>(run[tail]) & 0xC0) == 0x80) {
                --tail;
            }
            ++r;
        }
        max_idx = 1 + tail;
    }
    State root;
    if (!At(p, (static_cast<size_t>(p.data[0]) << 24) | (static_cast<size_t>(p.data[1]) << 16) |
                   (static_cast<size_t>(p.data[2]) << 8) | p.data[3],
            &root)) {
        return;
    }
    for (size_t start = 0; start < len; ++start) {
        if (static_cast<int8_t>(dotted[start]) < -0x40) {
            continue;  // not a character boundary
        }
        State state = root;
        for (size_t b = start; b < len; ++b) {
            State next;
            if (!Next(p, state, dotted[b], &next)) {
                break;
            }
            state = next;
            size_t offset = 0;
            for (size_t l = 0; l < state.levels_len; ++l) {
                const uint8_t packed = p.data[state.levels + l];
                offset += packed / 10;
                const size_t split = start + offset;
                if (split >= min_idx && split <= max_idx && split >= 2 && split - 2 < n - 1) {
                    const uint8_t level = packed % 10;
                    if (levels[split - 2] < level) {
                        levels[split - 2] = level;
                    }
                }
            }
        }
    }
    for (size_t at = 1; at < n && points->count < kReaderHyphMaxPoints; ++at) {
        if ((levels[at - 1] & 1u) == 0 || (static_cast<unsigned char>(run[at]) & 0xC0) == 0x80) {
            continue;
        }
        uint32_t after = 0;
        Decode(run, at, &after);
        if (ReaderHyphCombining(after)) {
            continue;
        }
        points->at[points->count++] = static_cast<uint16_t>(base + at);
    }
}

/**
 * @brief Hyphenation points of a reader word (letters, digits, inner apostrophes). Each run of letters between
 * apostrophes is hyphenated on its own; a run containing digits is left whole, as are breaks next to apostrophes.
 */
static inline ReaderHyphPoints ReaderHyphenateWord(const ReaderHyphPatterns& p, std::string_view word) {
    ReaderHyphPoints points;
    if (!p.valid() || word.size() > 0xFFFF) {
        return points;
    }
    size_t run_start = 0;
    bool run_ok = true;
    for (size_t i = 0; i <= word.size();) {
        uint32_t cp = 0;
        const size_t k = i < word.size() ? reader_hyph_detail::Decode(word, i, &cp) : 0;
        const bool split = k == 0 || cp == '\'' || cp == 0x2019;
        if (split) {
            if (run_ok && i > run_start) {
                ReaderHyphenateRun(p, word.substr(run_start, i - run_start), run_start, &points);
            }
            if (k == 0) {
                break;
            }
            i += k;
            run_start = i;
            run_ok = true;
            continue;
        }
        if (!ReaderHyphLetter(cp)) {
            run_ok = false;
        }
        i += k;
    }
    return points;
}

/** @brief Hypher's (left, right) minimums for an ISO 639-1 code; (2, 2) for every other language. */
static inline void ReaderHyphBounds(const char* code, uint8_t* left, uint8_t* right) {
    struct Bound {
        char code[3];
        uint8_t left, right;
    };
    static const Bound kBounds[] = {{"af", 1, 2}, {"en", 2, 3}, {"et", 2, 3}, {"ka", 1, 2},
                                    {"el", 1, 1}, {"pt", 2, 3}, {"sk", 2, 3}};
    *left = 2;
    *right = 2;
    for (const auto& b : kBounds) {
        if (code[0] == b.code[0] && code[1] == b.code[1]) {
            *left = b.left;
            *right = b.right;
        }
    }
}

/**
 * @brief Two-letter hypher code for a book language tag such as "it", "it-IT", "pt_BR", "ita" or "fre";
 * writes "" when the language has no Latin, Greek or Cyrillic hyphenation patterns.
 */
static inline void ReaderHyphLanguageCode(std::string_view tag, char out[3]) {
    out[0] = out[1] = out[2] = 0;
    char t[4] = {0, 0, 0, 0};
    size_t n = 0;
    while (n < tag.size() && n < 4) {
        char c = tag[n];
        if (c == '-' || c == '_' || c == ' ') {
            break;
        }
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c + 0x20);
        }
        if (c < 'a' || c > 'z') {
            return;
        }
        t[n++] = c;
    }
    if (n == 4 || n < 2) {
        return;
    }
    static const char* const kTwo[] = {"af", "sq", "be", "bg", "ca", "hr", "cs", "da", "nl", "en", "et", "fi",
                                       "fr", "gl", "de", "el", "hu", "is", "it", "ku", "la", "lt", "mn", "no",
                                       "pl", "pt", "ru", "sr", "sk", "sl", "es", "sv", "tr", "tk", "uk"};
    // ISO 639-2/B and /T codes, and aliases, mapped to the two-letter file names above.
    static const char* const kThree[][2] = {
        {"afr", "af"}, {"sqi", "sq"}, {"alb", "sq"}, {"bel", "be"}, {"bul", "bg"}, {"cat", "ca"}, {"hrv", "hr"},
        {"ces", "cs"}, {"cze", "cs"}, {"dan", "da"}, {"nld", "nl"}, {"dut", "nl"}, {"eng", "en"}, {"est", "et"},
        {"fin", "fi"}, {"fra", "fr"}, {"fre", "fr"}, {"glg", "gl"}, {"deu", "de"}, {"ger", "de"}, {"ell", "el"},
        {"gre", "el"}, {"hun", "hu"}, {"isl", "is"}, {"ice", "is"}, {"ita", "it"}, {"kur", "ku"}, {"kmr", "ku"},
        {"lat", "la"}, {"lit", "lt"}, {"mon", "mn"}, {"nor", "no"}, {"nob", "no"}, {"nno", "no"}, {"pol", "pl"},
        {"por", "pt"}, {"rus", "ru"}, {"srp", "sr"}, {"slk", "sk"}, {"slo", "sk"}, {"slv", "sl"}, {"spa", "es"},
        {"swe", "sv"}, {"tur", "tr"}, {"tuk", "tk"}, {"ukr", "uk"}};
    const char* found = nullptr;
    if (n == 2) {
        for (const char* c : kTwo) {
            if (c[0] == t[0] && c[1] == t[1]) {
                found = c;
            }
        }
        if (!found && t[0] == 'n' && (t[1] == 'b' || t[1] == 'n')) {  // Bokmål, Nynorsk
            found = "no";
        }
    } else {
        for (const auto& c : kThree) {
            if (c[0][0] == t[0] && c[0][1] == t[1] && c[0][2] == t[2]) {
                found = c[1];
            }
        }
    }
    if (found) {
        out[0] = found[0];
        out[1] = found[1];
    }
}

/** @brief Patterns compiled into the firmware (hyphenation_tries.cc); nullptr data when code is not built in. */
ReaderHyphPatterns ReaderBuiltinHyphPatterns(const char* code);

/**
 * @brief Patterns for a book (hyphenation_store.cc): the two-letter override when set, else the book's language
 * tag. Built-in languages come from flash; others from SD metalio/e-ink/hyphenation/<code>.bin. Invalid when none.
 */
ReaderHyphPatterns ReaderHyphPatternsFor(const char* override_code, std::string_view book_language);
