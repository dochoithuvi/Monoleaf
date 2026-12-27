#pragma once
/**
 * @file monoleaf_page_pack.h
 * @brief Monoleaf: a page of text (8 bit grey, 255 paper, 0 ink) in a fraction of its bytes, exactly.
 *
 * Most of a page is paper, and much of the rest looks like the row above it. A page is a chain of runs: pixels as in the row
 * above, paper, ink, or pixels as they are. The first byte of a run has its kind in the upper two bits and its length in the
 * others: 1 to 48 directly, longer ones with a second byte, up to 4144. The row above the first one is paper.
 * Without dependencies, so that it is tested on a computer.
 */
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace page_pack {

enum Kind : unsigned { kAbove = 0, kPaper = 1, kInk = 2, kPixels = 3 };
inline constexpr size_t kShortRun = 48, kLongRun = kShortRun + 16 * 256;

inline void PutRun(std::vector<uint8_t>& out, Kind kind, size_t run) {
    if (run <= kShortRun) {
        out.push_back(static_cast<uint8_t>(kind << 6 | (run - 1)));
    } else {
        const size_t rest = run - kShortRun - 1;
        out.push_back(static_cast<uint8_t>(kind << 6 | (kShortRun + (rest >> 8))));
        out.push_back(static_cast<uint8_t>(rest & 255));
    }
}

/**
 * @brief Adds the packed pixels to `out`.
 * @return false when they would take more than `limit` bytes; `out` then has a part of them.
 */
inline bool Pack(const uint8_t* pixels, size_t size, size_t width, std::vector<uint8_t>& out, size_t limit) {
    if (pixels == nullptr || width == 0 || size % width != 0) {
        return false;
    }
    limit += out.size();
    size_t plain = 0;  // pixels from here to `at` have no run yet
    const auto put_plain = [&](size_t end) {
        while (plain < end) {
            const size_t run = std::min(end - plain, kLongRun);
            PutRun(out, kPixels, run);
            out.insert(out.end(), pixels + plain, pixels + plain + run);
            plain += run;
        }
    };
    for (size_t at = 0; at < size;) {
        const uint8_t value = pixels[at];
        const size_t most = std::min(size - at, kLongRun);
        size_t above = 0, same = 0;
        while (above < most && pixels[at + above] == (at + above < width ? 255 : pixels[at + above - width])) {
            ++above;
        }
        if (above < most && (value == 255 || value == 0)) {
            while (same < most && pixels[at + same] == value) {
                ++same;
            }
        }
        const size_t run = std::max(above, same);
        // Within single pixels a run of two saves nothing: it needs its own byte, and so do the pixels after it.
        if (run < 3 && (run == 0 || plain != at)) {
            ++at;
            continue;
        }
        put_plain(at);
        PutRun(out, above >= same ? kAbove : value == 255 ? kPaper : kInk, run);
        at += run;
        plain = at;
        if (out.size() > limit) {
            return false;
        }
    }
    put_plain(size);
    return out.size() <= limit;
}

/** @brief Fills `pixels`. @return false for data that does not give exactly `size` pixels. */
inline bool Unpack(const uint8_t* in, size_t bytes, size_t width, uint8_t* pixels, size_t size) {
    if (in == nullptr || pixels == nullptr || width == 0 || size % width != 0) {
        return false;
    }
    size_t at = 0;
    for (const uint8_t* const end = in + bytes; in < end;) {
        const unsigned first = *in++;
        size_t run = (first & 63) + 1;
        if (run > kShortRun) {
            if (in == end) {
                return false;
            }
            run = kShortRun + 1 + ((run - kShortRun - 1) << 8) + *in++;
        }
        if (run > size - at) {
            return false;
        }
        uint8_t* const to = pixels + at;
        switch (first >> 6) {
            case kAbove: {
                size_t done = at < width ? std::min(run, width - at) : 0;
                std::memset(to, 255, done);
                while (done < run) {  // a long run copies rows that it has just made
                    const size_t part = std::min(run - done, width);
                    std::memcpy(to + done, to + done - width, part);
                    done += part;
                }
                break;
            }
            case kPaper: std::memset(to, 255, run); break;
            case kInk: std::memset(to, 0, run); break;
            default:
                if (run > static_cast<size_t>(end - in)) {
                    return false;
                }
                std::memcpy(to, in, run);
                in += run;
        }
        at += run;
    }
    return at == size;
}

}  // namespace page_pack
