#pragma once

/**
 * @file monoleaf_font_catalog.h
 * @brief The list of downloadable fonts (fonts/library/catalog.txt in the project's repository).
 *
 *   monoleaf-fonts 1
 *   family|<name>|<note>
 *   file|<file name>|<bytes>|<SHA-256, 64 lower-case hex digits>
 *
 * Lines with another first word are skipped, so that a later list can say more. Plain C++, tested on a host.
 */
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ml_fonts {

inline constexpr size_t kMaxFamilies = 60;
inline constexpr size_t kMaxFiles = 8;                    // per family
inline constexpr uint32_t kMaxFileBytes = 8 * 1024 * 1024;

struct File {
    std::string name;
    uint32_t size = 0;
    std::string sha256;
};

struct Family {
    std::string name;
    std::string note;
    std::vector<File> files;

    uint32_t Bytes() const {
        uint32_t total = 0;
        for (const auto& file : files) {
            total += file.size;
        }
        return total;
    }
};

/** @brief A plain font file name: no folder, no hidden file, nothing a FAT card refuses. */
inline bool SafeFileName(std::string_view name) {
    if (name.size() < 5 || name.size() > 64 || name.front() == '-') {
        return false;
    }
    const std::string_view extension = name.substr(name.size() - 4);
    if (extension != ".ttf" && extension != ".otf") {
        return false;
    }
    for (char c : name.substr(0, name.size() - 4)) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return false;
        }
    }
    return true;
}

/** @brief Read the list. A family with a line that is not understood is left out whole. False: not a font list. */
inline bool ParseCatalog(std::string_view text, std::vector<Family>& out) {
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
    if (line() != "monoleaf-fonts 1") {
        return false;
    }
    Family family;
    bool good = false;
    const auto finish = [&] {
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
                size = c >= '0' && c <= '9' && size <= kMaxFileBytes ? size * 10 + (c - '0') : uint64_t{kMaxFileBytes} + 1;
            }
            file.size = static_cast<uint32_t>(size);
            file.sha256 = next(rest, '|');
            good = SafeFileName(file.name) && size > 0 && size <= kMaxFileBytes && file.sha256.size() == 64 &&
                   file.sha256.find_first_not_of("0123456789abcdef") == std::string::npos &&
                   family.files.size() < kMaxFiles;
            family.files.push_back(std::move(file));
        }
    }
    finish();
    return true;
}

}  // namespace ml_fonts
