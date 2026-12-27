#pragma once

/**
 * @file monoleaf_font_catalog.h
 * @brief The lists of what can be downloaded: fonts/library/catalog.txt and dictionaries/library/catalog.txt in the
 * project's repository.
 *
 *   monoleaf-fonts 1                 (or: monoleaf-dictionaries 1)
 *   family|<name>|<note>
 *   file|<file name>|<bytes>|<SHA-256, 64 lower-case hex digits>
 *
 * A dictionary is one StarDict set: its .dict, .idx and .ifo, in this order. The .ifo comes last because a set without
 * it is not looked at, so half a download is never used. A family of one .hints file is a list of word hints.
 * Lines with another first word are skipped, so that a later list can say more. Plain C++, tested on a host.
 */
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ml_fonts {

inline constexpr size_t kMaxFamilies = 60;
inline constexpr size_t kMaxFiles = 8;                    // per family

enum class Shelf : uint8_t { kFonts, kDictionaries };

constexpr uint32_t MaxFileBytes(Shelf shelf) {
    return (shelf == Shelf::kFonts ? 8 : 64) * 1024 * 1024;
}

struct File {
    std::string name;
    uint32_t size = 0;
    std::string sha256;
};

struct Family {
    std::string name;
    std::string note;
    std::vector<File> files;
    std::string set;  // dictionaries: where the set is on the card, below its folder and without the extension
    bool hints = false;  // no dictionary but a list of word hints, without a set

    uint32_t Bytes() const {
        uint32_t total = 0;
        for (const auto& file : files) {
            total += file.size;
        }
        return total;
    }
};

/** @brief A plain file name of the shelf: no folder, no hidden file, nothing a FAT card refuses. */
inline bool SafeFileName(std::string_view name, Shelf shelf = Shelf::kFonts) {
    const size_t dot = name.find('.');
    if (dot == 0 || dot == std::string_view::npos || name.size() > 64 || name.front() == '-') {
        return false;
    }
    const std::string_view extension = name.substr(dot);
    if (shelf == Shelf::kFonts ? extension != ".ttf" && extension != ".otf"
                               : extension != ".dict" && extension != ".idx" && extension != ".ifo" &&
                                     extension != ".hints") {
        return false;
    }
    for (char c : name.substr(0, dot)) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return false;
        }
    }
    return true;
}

/** @brief Whether these are the three files of one StarDict set, the .ifo last. */
inline bool IsWholeSet(const std::vector<File>& files) {
    if (files.size() != 3) {
        return false;
    }
    const std::string stem = files[0].name.substr(0, files[0].name.find('.'));
    return files[0].name == stem + ".dict" && files[1].name == stem + ".idx" && files[2].name == stem + ".ifo";
}

/** @brief Whether this is a list of word hints. */
inline bool IsHints(const std::vector<File>& files) {
    constexpr std::string_view kEnd = ".hints";
    return files.size() == 1 && files[0].name.size() > kEnd.size() &&
           files[0].name.compare(files[0].name.size() - kEnd.size(), kEnd.size(), kEnd) == 0;
}

/** @brief Read a list. A family with a line that is not understood is left out whole. False: not a list of this shelf. */
inline bool ParseCatalog(std::string_view text, std::vector<Family>& out, Shelf shelf = Shelf::kFonts) {
    out.clear();
    const auto next = [](std::string_view& from, char separator) {
        const size_t at = from.find(separator);
        std::string_view part = from.substr(0, at);
        from = at == std::string_view::npos ? std::string_view{} : from.substr(at + 1);
        return part;
    };
    const auto line = [&] {
        std::string_view one = next(text, '\n');
        if (!one.empty() && one.back() == '\r') {
            one.remove_suffix(1);
        }
        return one;
    };
    const uint32_t most = MaxFileBytes(shelf);
    if (line() != (shelf == Shelf::kFonts ? "monoleaf-fonts 1" : "monoleaf-dictionaries 1")) {
        return false;
    }
    Family family;
    bool good = false;
    const auto finish = [&] {
        if (shelf == Shelf::kDictionaries && good) {
            family.hints = IsHints(family.files);
            good = family.hints || IsWholeSet(family.files);
            family.set = good && !family.hints ? family.files[0].name.substr(0, family.files[0].name.find('.')) : std::string();
        }
        if (good && !family.files.empty() && out.size() < kMaxFamilies) {
            out.push_back(std::move(family));
        }
        family = {};
        good = false;
    };
    while (!text.empty()) {
        std::string_view rest = line();
        const std::string_view kind = next(rest, '|');
        if (kind == "family") {
            finish();
            family.name = next(rest, '|');
            family.note = next(rest, '|');
            good = !family.name.empty() && family.name.size() <= 48 && family.note.size() <= 80;
        } else if (kind == "file" && good) {
            File file;
            file.name = next(rest, '|');
            uint64_t size = 0;
            const std::string_view digits = next(rest, '|');
            for (char c : digits) {
                size = c >= '0' && c <= '9' && size <= most ? size * 10 + (c - '0') : uint64_t{most} + 1;
            }
            file.size = static_cast<uint32_t>(size);
            file.sha256 = next(rest, '|');
            good = SafeFileName(file.name, shelf) && size > 0 && size <= most && file.sha256.size() == 64 &&
                   file.sha256.find_first_not_of("0123456789abcdef") == std::string::npos &&
                   family.files.size() < kMaxFiles;
            family.files.push_back(std::move(file));
        }
    }
    finish();
    return true;
}

}  // namespace ml_fonts
