#pragma once

/**
 * @file monoleaf_stardict.h
 * @brief Monoleaf: looks up one English word in a StarDict dictionary on the card (.ifo, .idx and .dict, not compressed).
 *
 * The index is searched on the card with a few reads of 4 KB; it is never loaded. Blocking: call it from a worker.
 */
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

struct StarDictFiles {
    std::string base;         // path without the extension; empty when there is no dictionary
    std::string name;         // from the .ifo file
    std::string types;        // sametypesequence; empty when every field names its own type
    uint32_t index_size = 0;  // of the .idx file
    uint32_t text_size = 0;   // of the .dict file
};

struct DictionaryEntry {
    std::string word;  // as the dictionary writes it
    std::string text;  // plain text, at most StarDict::kMaxTextBytes
};

enum class DictionaryResult : uint8_t { kFound, kNoEntry, kUnreadable };

class StarDict {
public:
    static constexpr size_t kMaxTextBytes = 8 * 1024;

    /**
     * @brief The usable dictionaries by file name, in the folder and then in the folders right below it.
     * @param refused counts dictionaries that are there but compressed, incomplete or damaged; may be null
     * @param most stop at this many
     */
    static std::vector<StarDictFiles> List(const std::string& folder, int* refused, size_t most);

    /** @brief The chosen one (its path below the folder, without the extension) if it is there, else the first of List. */
    static StarDictFiles Find(const std::string& folder, int* refused = nullptr, const std::string& chosen = "");

    /** @brief A new choice of files; forgets what was remembered of the index before. */
    void Use(StarDictFiles files);
    const StarDictFiles& Files() const { return files_; }

    /** @brief The word as it is written, in lower case, then without the endings of English. */
    DictionaryResult Lookup(const std::string& word, DictionaryEntry& out);

    /** @brief Blocks read from the index by the last Lookup, for the log and the tests. */
    int IndexReads() const { return index_reads_; }

private:
    struct Entry {
        std::string word;
        uint32_t offset = 0, size = 0;
    };
    struct Probe {
        uint32_t asked = 0, begin = 0;  // where the search looked, and the entry it found there
        std::string word;
    };

    size_t Block(FILE* index, uint32_t offset);
    int Parse(size_t at, size_t size, Entry& entry) const;
    bool EntryNear(FILE* index, uint32_t offset, Probe& out);
    bool FindWord(FILE* index, const std::string& word, std::vector<Entry>& out);
    bool ReadText(const std::vector<Entry>& entries, std::string& out) const;

    StarDictFiles files_;
    std::vector<uint8_t> block_;
    uint32_t block_begin_ = UINT32_MAX;
    std::vector<Probe> probes_;  // the first steps of every search are the same
    int index_reads_ = 0;
};

namespace stardict {

/** The order of a StarDict index without the case of ASCII letters: below 0, 0 or above 0. */
int Compare(const std::string& a, const std::string& b);

/** A word from a book in the letters of a dictionary: plain apostrophe and hyphen, no ligatures. */
std::string Plain(const std::string& word);

/** What to look for when the word itself has no entry, the likeliest first; all in lower case. */
std::vector<std::string> BaseForms(const std::string& word);

/** The fields of one entry as plain text. */
std::string Text(const std::string& types, const std::string& data);

/**
 * Text that a font can show: a pronunciation in /…/ or […] with a letter it lacks goes as a whole, any other such
 * letter alone.
 */
std::string Shown(const std::string& text, const std::function<bool(uint32_t)>& has_letter);

}  // namespace stardict
