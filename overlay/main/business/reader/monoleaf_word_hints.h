#pragma once

/**
 * @file monoleaf_word_hints.h
 * @brief Short meanings above the rare words of an English book ("Word hints").
 *
 * A list is one file of the folder of the dictionaries, made by tools/build_word_hints.py, which describes the format. It
 * is kept in memory whole: a page asks for each of its words, and the card stands still while the panel is drawing.
 * This part is plain C++ and tested on a host; monoleaf_word_hints.cc reads the card.
 */
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>

namespace ml_hints {

inline constexpr int kMostHints = 3;  // of the setting: 0 off, 1 few, 2 medium, 3 most
inline constexpr int kRareLevels = 4;  // of the words in a list

/** @brief The least rare words that get a hint with this setting. Most takes all; the third level alone is no setting. */
constexpr int LeastRare(int amount) {
    return amount >= kMostHints ? kRareLevels : amount > 0 ? amount : 0;
}

inline constexpr size_t kHeaderBytes = 28, kBlockWords = 16;
inline constexpr size_t kMaxFileBytes = 4 * 1024 * 1024;

struct Hint {
    const char* text = nullptr;  // inside the list, ends with a zero byte
    uint32_t id = 0;             // the same for words with the same text
    uint8_t rare = 0;            // 1 the rarest ... 4
    bool name = false;           // also a name, as "grace"
};

/** @brief A list in memory. It looks at bytes of a file: nothing is read outside of them, whatever they are. */
class List {
public:
    /** @brief Take the bytes of a file, which stay where they are. False: not a whole list. */
    bool Open(const uint8_t* data, size_t size) {
        words_ = 0;
        if (data == nullptr || size < kHeaderBytes || size > kMaxFileBytes || std::memcmp(data, "MLHINTS1", 8) != 0) {
            return false;
        }
        const size_t words = U32(data + 8), blocks = U32(data + 12), word_bytes = U32(data + 16), text_bytes = U32(data + 20);
        const size_t room = size - kHeaderBytes;
        if (words == 0 || words > room / 6 || blocks != (words + kBlockWords - 1) / kBlockWords || blocks > room / 4 ||
            word_bytes > room - blocks * 4 || text_bytes != room - blocks * 4 - word_bytes || text_bytes == 0 ||
            data[size - 1] != 0) {
            return false;
        }
        if (Sum(data, size) != U32(data + 24)) {
            return false;
        }
        index_ = data + kHeaderBytes;
        block_count_ = blocks;
        word_data_ = index_ + blocks * 4;
        word_bytes_ = word_bytes;
        texts_ = word_data_ + word_bytes;
        text_bytes_ = text_bytes;
        words_ = words;
        return true;
    }

    /** @brief FNV-1a of the numbers in the header and of all that follows it. */
    static uint32_t Sum(const uint8_t* data, size_t size) {
        uint32_t sum = 2166136261u;
        for (size_t i = 8; i < size; ++i) {
            sum = i >= 24 && i < kHeaderBytes ? sum : (sum ^ data[i]) * 16777619u;
        }
        return sum;
    }

    size_t Words() const { return words_; }

    /** @brief Look for a word in small letters. */
    bool Find(std::string_view word, Hint& out) const {
        if (words_ == 0 || word.empty() || word.size() > kMaxWord) {
            return false;
        }
        size_t low = 0, high = block_count_;  // the last block whose first word is not after the word
        while (low < high) {
            const size_t middle = (low + high) / 2;
            size_t at = U32(index_ + middle * 4), size = 0;
            const uint8_t* first = Entry(at, 0, size);
            if (first == nullptr) {
                return false;
            }
            if (Compare(first, size, word) <= 0) {
                low = middle + 1;
            } else {
                high = middle;
            }
        }
        if (low == 0) {
            return false;
        }
        uint8_t current[kMaxWord];
        size_t length = 0, at = U32(index_ + (low - 1) * 4);
        for (size_t i = 0; i < kBlockWords && at < word_bytes_; ++i) {
            size_t size = 0;
            const size_t shared = word_data_[at];
            const uint8_t* rest = Entry(at, length, size);
            if (rest == nullptr) {
                return false;
            }
            std::memcpy(current + shared, rest, size);
            length = shared + size;
            const int order = Compare(current, length, word);
            if (order == 0) {
                const uint8_t* value = rest + size;
                const size_t text = value[1] | value[2] << 8 | static_cast<size_t>(value[3]) << 16;
                if (text >= text_bytes_) {
                    return false;
                }
                out = {reinterpret_cast<const char*>(texts_ + text), static_cast<uint32_t>(text),
                       static_cast<uint8_t>(value[0] & 0x7F), (value[0] & 0x80) != 0};
                return true;
            }
            if (order > 0) {
                return false;
            }
        }
        return false;
    }

private:
    static constexpr size_t kMaxWord = 48;

    static uint32_t U32(const uint8_t* at) {
        return at[0] | at[1] << 8 | at[2] << 16 | static_cast<uint32_t>(at[3]) << 24;
    }
    static int Compare(const uint8_t* a, size_t size, std::string_view b) {
        const int order = std::memcmp(a, b.data(), std::min(size, b.size()));
        return order != 0 ? order : size == b.size() ? 0 : size < b.size() ? -1 : 1;
    }
    // The letters of the word at `at` that are not those of the word before it, of `before` letters. Goes to the next word.
    const uint8_t* Entry(size_t& at, size_t before, size_t& size) const {
        if (at >= word_bytes_ || word_bytes_ - at < 2) {
            return nullptr;
        }
        const size_t shared = word_data_[at];
        size = word_data_[at + 1];
        if (shared > before || shared + size > kMaxWord || word_bytes_ - at - 2 < size + 4) {
            return nullptr;
        }
        const uint8_t* letters = word_data_ + at + 2;
        at += 2 + size + 4;
        return letters;
    }

    const uint8_t *index_ = nullptr, *word_data_ = nullptr, *texts_ = nullptr;
    size_t words_ = 0, block_count_ = 0, word_bytes_ = 0, text_bytes_ = 0;
};

/** @brief A letter that English is not written with: of Vietnamese, Polish, Greek, Russian, Chinese ... */
constexpr bool ForeignLetter(uint32_t cp) {
    return (cp >= 0x100 && cp < 0x2000 && !(cp >= 0x2B0 && cp < 0x370)) || (cp >= 0x2E80 && cp < 0xE000) ||
           (cp >= 0xF900 && cp < 0xFB00) || cp >= 0x1F000;
}

inline bool HasForeignLetter(std::string_view text) {
    for (size_t i = 0; i < text.size(); ++i) {
        const uint8_t c = static_cast<uint8_t>(text[i]);
        const auto next = [&](size_t n) { return i + n < text.size() ? static_cast<uint8_t>(text[i + n]) & 0x3Fu : 0u; };
        if ((c >= 0xC4 && c < 0xE0 && ForeignLetter((c & 0x1Fu) << 6 | next(1))) ||
            (c >= 0xE0 && c < 0xF0 && ForeignLetter((c & 0x0Fu) << 12 | next(1) << 6 | next(2))) || c >= 0xF0) {
            return true;
        }
    }
    return false;
}

/** @brief Is this an English book, by what it says about itself? Without a language its title decides. */
inline bool EnglishBook(std::string_view language, std::string_view title) {
    std::string code;
    for (const char c : language.substr(0, 4)) {
        if (c == '-' || c == '_') {
            break;
        }
        code += static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
    }
    return (code.empty() || code == "en" || code == "eng" || code == "und") && !HasForeignLetter(title);
}

/** @brief Is the start of a text file English? Every eighth word of English is one of a handful. */
inline bool EnglishText(std::string_view text) {
    if (HasForeignLetter(text)) {
        return false;
    }
    size_t words = 0, common = 0;
    for (size_t i = 0; i < text.size();) {
        size_t end = i;
        while (end < text.size() && ((text[end] | 32) >= 'a' && (text[end] | 32) <= 'z')) {
            ++end;
        }
        if (end > i) {
            std::string word(text.substr(i, std::min<size_t>(end - i, 6)));
            for (char& c : word) {
                c = static_cast<char>(c | 32);
            }
            ++words;
            for (const char* known : {"the", "and", "of", "to", "in", "was", "that", "is", "with", "for"}) {
                common += word == known;
            }
        }
        i = end + 1;
    }
    return words >= 4 && common * 8 >= words;
}

/** @brief The size of the letters of a hint over text of this line height: about half, of the sizes in the firmware. */
constexpr int HintSize(int line_height) {
    return line_height < 54 ? 18 : line_height < 72 ? 23 : 30;
}

/** @brief The bold letters of that size, by the name the font has in the firmware. 18 is there in one weight only. */
constexpr int HintFont(int line_height) {
    const int size = HintSize(line_height);
    return size == 18 ? size : size | 0x8000;
}

/** @brief What the line of a hint needs above the letters of the text, whose accents it may use a part of. */
constexpr int HintRoom(int line_height) {
    return HintSize(line_height) + 2;
}

/** @brief File names of the lists by language (0 English, 1 Vietnamese, 2 Spanish), in the folder of the dictionaries. */
inline constexpr const char* kListFiles[] = {"Word-Hints-English.hints", "Word-Hints-Vietnamese.hints", "Word-Hints-Spanish.hints"};
inline constexpr int kLists = sizeof(kListFiles) / sizeof(kListFiles[0]);

/** @brief The languages in the order they are tried in: the chosen one, then the others. */
constexpr int InTurn(int chosen, int turn) {
    return turn == 0 ? chosen : turn <= chosen ? turn - 1 : turn;
}

/** @brief The language the hints are in, with one bit for each list on the card. */
constexpr int Shown(int chosen, unsigned on_card) {
    for (int turn = 0; turn < kLists; ++turn) {
        if ((on_card >> InTurn(chosen, turn) & 1u) != 0) {
            return InTurn(chosen, turn);
        }
    }
    return chosen;
}

/** @brief The list for hints in this language, read from the card when it is not in memory.
 *  When it is not on the card, the first of the others. Null: none. For a task that may read the card. */
std::shared_ptr<const List> UseList(int language);

/** @brief Give the memory back. */
void DropList();

/** @brief Look which lists are on the card. For a task that may read the card. */
void LookForLists();

/** @brief One bit for each language with a list, as LookForLists found them. */
unsigned ListsOnCard();

}  // namespace ml_hints
