#pragma once

/**
 * @file sfnt_coverage.h
 * @brief Monoleaf: tell which characters a TrueType/OpenType font file has, by reading only its table directory
 *        and its Unicode cmap (a few small reads, also for a 20 MB CJK font). Header-only and host-testable.
 */
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace sfnt {

/** @brief Reads `size` bytes at `offset`; returns false on a short read. */
using ReadAt = bool (*)(void* context, uint32_t offset, uint8_t* out, uint32_t size);

inline uint16_t Be16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] << 8 | p[1]);
}

inline uint32_t Be32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 |
           static_cast<uint32_t>(p[2]) << 8 | p[3];
}

class Cmap {
public:
    /** @brief Locate the best Unicode cmap subtable (format 12 preferred, else format 4). */
    bool Open(ReadAt read, void* context, uint32_t file_size) {
        read_ = read;
        context_ = context;
        size_ = file_size;
        format_ = 0;
        uint8_t head[12];
        if (!Read(0, head, sizeof(head))) {
            return false;
        }
        uint32_t directory = 0;
        const uint32_t tag = Be32(head);
        if (tag == 0x74746366u) {  // 'ttcf': use the first font of a collection
            uint8_t first[4];
            if (Be32(head + 8) == 0 || !Read(12, first, 4)) {
                return false;
            }
            directory = Be32(first);
            if (!Read(directory, head, sizeof(head))) {
                return false;
            }
        } else if (tag != 0x00010000u && tag != 0x4F54544Fu /* OTTO */ && tag != 0x74727565u /* true */) {
            return false;
        }
        const uint16_t tables = Be16(head + 4);
        uint32_t cmap = 0, cmap_length = 0;
        for (uint16_t i = 0; i < tables && i < 512; ++i) {
            uint8_t record[16];
            if (!Read(directory + 12 + 16u * i, record, sizeof(record))) {
                return false;
            }
            if (Be32(record) == 0x636D6170u) {  // 'cmap'
                cmap = Be32(record + 8);
                cmap_length = Be32(record + 12);
                break;
            }
        }
        uint8_t header[4];
        if (cmap == 0 || cmap_length < 4 || !Read(cmap, header, sizeof(header))) {
            return false;
        }
        uint32_t best12 = 0, best4 = 0;
        int rank12 = 0, rank4 = 0;
        const uint16_t subtables = Be16(header + 2);
        for (uint16_t i = 0; i < subtables && i < 64; ++i) {
            uint8_t record[8];
            uint8_t format[2];
            if (!Read(cmap + 4 + 8u * i, record, sizeof(record))) {
                return false;
            }
            const uint16_t platform = Be16(record), encoding = Be16(record + 2);
            const uint32_t offset = cmap + Be32(record + 4);
            // Unicode platform, or Windows Unicode BMP (1) / full repertoire (10).
            const int rank = platform == 3 && encoding == 10 ? 3 : platform == 0 ? 2 : platform == 3 && encoding == 1 ? 1 : 0;
            if (rank == 0 || offset < cmap || !Read(offset, format, sizeof(format))) {
                continue;
            }
            const uint16_t kind = Be16(format);
            if (kind == 12 && rank > rank12) {
                best12 = offset;
                rank12 = rank;
            } else if (kind == 4 && rank > rank4) {
                best4 = offset;
                rank4 = rank;
            }
        }
        if (best12 != 0) {
            uint8_t sub[16];
            if (Read(best12, sub, sizeof(sub))) {
                table_ = best12;
                groups_ = Be32(sub + 12);
                format_ = groups_ <= (size_ - table_ - 16) / 12 ? 12 : 0;
            }
        }
        if (format_ == 0 && best4 != 0) {
            uint8_t sub[14];
            if (Read(best4, sub, sizeof(sub))) {
                table_ = best4;
                segments_ = Be16(sub + 6) / 2;
                format_ = segments_ > 0 ? 4 : 0;
            }
        }
        return format_ != 0;
    }

    /** @brief true when the font maps the character to a real glyph. */
    bool Has(uint32_t cp) {
        if (format_ == 12) {
            uint32_t low = 0, high = groups_;
            while (low < high) {
                const uint32_t mid = low + (high - low) / 2;
                uint8_t group[12];
                if (!Read(table_ + 16 + 12 * mid, group, sizeof(group))) {
                    return false;
                }
                if (cp < Be32(group)) {
                    high = mid;
                } else if (cp > Be32(group + 4)) {
                    low = mid + 1;
                } else {
                    return Be32(group + 8) + (cp - Be32(group)) != 0;
                }
            }
            return false;
        }
        if (format_ != 4 || cp > 0xFFFF) {
            return false;
        }
        // endCode[] at 14, then reservedPad, startCode[], idDelta[], idRangeOffset[] (segments_ entries each).
        const uint32_t ends = table_ + 14, starts = ends + 2u * segments_ + 2;
        const uint32_t deltas = starts + 2u * segments_, ranges = deltas + 2u * segments_;
        uint32_t low = 0, high = segments_;
        while (low < high) {
            const uint32_t mid = low + (high - low) / 2;
            uint8_t value[2];
            if (!Read(ends + 2 * mid, value, 2)) {
                return false;
            }
            if (Be16(value) < cp) {
                low = mid + 1;
            } else {
                high = mid;
            }
        }
        if (low >= segments_) {
            return false;
        }
        uint8_t start[2], delta[2], range[2];
        if (!Read(starts + 2 * low, start, 2) || cp < Be16(start) || !Read(deltas + 2 * low, delta, 2) ||
            !Read(ranges + 2 * low, range, 2)) {
            return false;
        }
        if (Be16(range) == 0) {
            return static_cast<uint16_t>(cp + Be16(delta)) != 0;
        }
        uint8_t glyph[2];
        const uint32_t at = ranges + 2 * low + Be16(range) + 2 * (cp - Be16(start));
        return Read(at, glyph, 2) && Be16(glyph) != 0 && static_cast<uint16_t>(Be16(glyph) + Be16(delta)) != 0;
    }

private:
    bool Read(uint32_t offset, uint8_t* out, uint32_t size) {
        return offset <= size_ && size <= size_ - offset && read_(context_, offset, out, size);
    }

    ReadAt read_ = nullptr;
    void* context_ = nullptr;
    uint32_t size_ = 0;
    uint32_t table_ = 0, groups_ = 0, segments_ = 0;
    int format_ = 0;
};

/** @brief ReadAt over a stdio file. */
inline bool ReadFile(void* context, uint32_t offset, uint8_t* out, uint32_t size) {
    auto* file = static_cast<FILE*>(context);
    return std::fseek(file, static_cast<long>(offset), SEEK_SET) == 0 && std::fread(out, 1, size, file) == size;
}

/** @brief ReadAt over bytes in memory; context is the address of a `const uint8_t*` (bounds checked by Cmap). */
inline bool ReadMemory(void* context, uint32_t offset, uint8_t* out, uint32_t size) {
    const auto* data = *static_cast<const uint8_t* const*>(context);
    for (uint32_t i = 0; i < size; ++i) {
        out[i] = data[offset + i];
    }
    return true;
}

/**
 * @brief Character groups the reader looks for. A group counts when the font has every probe of it.
 */
enum Coverage : unsigned {
    kLatin = 1u << 0,     // a z and Vietnamese ệ ư (the built-in UI and reading languages)
    kThai = 1u << 1,      // ก า ่ ั
    kJapanese = 1u << 2,  // あ ア 日 本 。
    kBengali = 1u << 3,   // ক র া ্
};

inline unsigned CoverageOf(Cmap& cmap) {
    static constexpr uint32_t kLatinProbe[] = {'a', 'z', 0x1EC7, 0x01B0};
    static constexpr uint32_t kThaiProbe[] = {0x0E01, 0x0E32, 0x0E48, 0x0E31};
    static constexpr uint32_t kJapaneseProbe[] = {0x3042, 0x30A2, 0x65E5, 0x672C, 0x3002};
    static constexpr uint32_t kBengaliProbe[] = {0x0995, 0x09B0, 0x09BE, 0x09CD};
    const auto all = [&](const uint32_t* cps, size_t count) {
        for (size_t i = 0; i < count; ++i) {
            if (!cmap.Has(cps[i])) {
                return false;
            }
        }
        return true;
    };
    unsigned result = 0;
    if (all(kLatinProbe, sizeof(kLatinProbe) / sizeof(kLatinProbe[0]))) result |= kLatin;
    if (all(kThaiProbe, sizeof(kThaiProbe) / sizeof(kThaiProbe[0]))) result |= kThai;
    if (all(kJapaneseProbe, sizeof(kJapaneseProbe) / sizeof(kJapaneseProbe[0]))) result |= kJapanese;
    if (all(kBengaliProbe, sizeof(kBengaliProbe) / sizeof(kBengaliProbe[0]))) result |= kBengali;
    return result;
}

/** @brief Coverage of a font file on disk; 0 when it cannot be read or is not a TrueType/OpenType font. */
inline unsigned FileCoverage(const char* path) {
    FILE* file = std::fopen(path, "rb");
    if (!file) {
        return 0;
    }
    unsigned result = 0;
    if (std::fseek(file, 0, SEEK_END) == 0) {
        const long end = std::ftell(file);
        Cmap cmap;
        if (end > 0 && end <= 0x7FFFFFFF && cmap.Open(ReadFile, file, static_cast<uint32_t>(end))) {
            result = CoverageOf(cmap);
        }
    }
    std::fclose(file);
    return result;
}

/** @brief Coverage of a font held in memory. */
inline unsigned MemoryCoverage(const uint8_t* data, size_t size) {
    if (!data || size == 0 || size > 0x7FFFFFFF) {
        return 0;
    }
    Cmap cmap;
    return cmap.Open(ReadMemory, &data, static_cast<uint32_t>(size)) ? CoverageOf(cmap) : 0;
}

}  // namespace sfnt
