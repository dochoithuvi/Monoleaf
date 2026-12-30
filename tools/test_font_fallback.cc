// Host test for overlay/main/business/reader/sfnt_coverage.h (Monoleaf 1.5.2 fallback fonts).
// Usage: test_font_fallback <repository root>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "business/reader/sfnt_coverage.h"

static int failures = 0;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                   \
        }                                                                 \
    } while (0)

static void Put16(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>(value >> 8));
    out.push_back(static_cast<uint8_t>(value));
}

static void Put32(std::vector<uint8_t>& out, uint32_t value) {
    Put16(out, value >> 16);
    Put16(out, value & 0xFFFF);
}

// Minimal font: one 'cmap' table with a (3,10) format 12 subtable.
static std::vector<uint8_t> Format12Font(const std::vector<std::vector<uint32_t>>& groups) {
    std::vector<uint8_t> font;
    Put32(font, 0x00010000);  // sfnt version
    Put16(font, 1);           // numTables
    Put16(font, 16); Put16(font, 0); Put16(font, 0);
    Put32(font, 0x636D6170);  // 'cmap'
    Put32(font, 0);           // checksum (unused)
    Put32(font, 28);          // offset
    const uint32_t length = 4 + 8 + 16 + 12 * static_cast<uint32_t>(groups.size());
    Put32(font, length);
    Put16(font, 0); Put16(font, 1);              // cmap version, one subtable
    Put16(font, 3); Put16(font, 10); Put32(font, 12);
    Put16(font, 12); Put16(font, 0);              // format 12
    Put32(font, 16 + 12 * static_cast<uint32_t>(groups.size()));
    Put32(font, 0);
    Put32(font, static_cast<uint32_t>(groups.size()));
    for (const auto& g : groups) {
        Put32(font, g[0]); Put32(font, g[1]); Put32(font, g[2]);
    }
    return font;
}

static std::vector<uint8_t> Collection(const std::vector<uint8_t>& font) {
    std::vector<uint8_t> ttc;
    Put32(ttc, 0x74746366);  // 'ttcf'
    Put32(ttc, 0x00010000);
    Put32(ttc, 1);
    Put32(ttc, 16);
    // Table offsets inside a collection are from the start of the file: shift the cmap offset by 16.
    std::vector<uint8_t> shifted = font;
    const uint32_t offset = 28 + 16;
    shifted[20] = offset >> 24; shifted[21] = offset >> 16; shifted[22] = offset >> 8; shifted[23] = offset;
    ttc.insert(ttc.end(), shifted.begin(), shifted.end());
    return ttc;
}

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s <repository root>\n", argv[0]);
        return 2;
    }
    const std::string root = argv[1];

    // Real fonts, format 4 cmaps.
    const unsigned readerly = sfnt::FileCoverage((root + "/fonts/atelier/Readerly_R-Regular.ttf").c_str());
    CHECK(readerly == sfnt::kLatin);
    const unsigned thai = sfnt::FileCoverage((root + "/fonts/fallback/NotoSerifThai-Thai-Regular.ttf").c_str());
    CHECK(thai == sfnt::kThai);
    CHECK((sfnt::FileCoverage((root + "/tools/testdata/bengali/NotoSansBengali-Regular.ttf").c_str()) & ~sfnt::kLatin) == sfnt::kBengali);
    const unsigned manrope = sfnt::FileCoverage((root + "/fonts/atelier/Manrope-variable.ttf").c_str());
    CHECK((manrope & sfnt::kThai) == 0 && (manrope & sfnt::kJapanese) == 0);
    CHECK(sfnt::FileCoverage((root + "/fonts/atelier/Readerly-OFL.txt").c_str()) == 0);  // not a font
    CHECK(sfnt::FileCoverage((root + "/does-not-exist.ttf").c_str()) == 0);

    // Format 12 with every Japanese probe, a missing glyph (maps to 0) and a collection header.
    const std::vector<std::vector<uint32_t>> japanese = {
        {'a', 'z', 10}, {0x01B0, 0x01B0, 40}, {0x1EC7, 0x1EC7, 41}, {0x3002, 0x3002, 50},
        {0x3042, 0x3042, 51}, {0x30A2, 0x30A2, 52}, {0x65E5, 0x65E5, 53}, {0x672C, 0x672C, 54},
    };
    auto font = Format12Font(japanese);
    CHECK(sfnt::MemoryCoverage(font.data(), font.size()) == (sfnt::kLatin | sfnt::kJapanese));
    auto ttc = Collection(font);
    CHECK(sfnt::MemoryCoverage(ttc.data(), ttc.size()) == (sfnt::kLatin | sfnt::kJapanese));
    auto notdef = japanese;
    notdef[5] = {0x30A2, 0x30A2, 0};  // ア present in the cmap but mapped to .notdef
    font = Format12Font(notdef);
    CHECK(sfnt::MemoryCoverage(font.data(), font.size()) == sfnt::kLatin);

    // Truncated or corrupt data never reads out of bounds (run under AddressSanitizer).
    font = Format12Font(japanese);
    for (size_t cut = 0; cut < font.size(); ++cut) {
        CHECK(sfnt::MemoryCoverage(font.data(), cut) == 0 || cut >= font.size() - 12);
    }
    auto huge = Format12Font(japanese);
    huge[28 + 12 + 12] = 0x7F;  // absurd group count
    CHECK(sfnt::MemoryCoverage(huge.data(), huge.size()) == 0);

    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::puts("PASS sfnt coverage (format 4, format 12, collections, bounds)");
    return 0;
}
