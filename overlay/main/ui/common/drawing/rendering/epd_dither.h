#pragma once

/**
 * @file epd_dither.h
 * @brief Monoleaf: dithering of photographic content to the panel's 16 grey levels.
 *
 * The panel conversion (EpdL8Gray in epd_prepare.h) applies the board's tone curve and then rounds to the nearest
 * of 16 levels. For text that is right. For photographs it turns smooth gradients into visible bands, and with the
 * 2.0 curve every pixel darker than about 18% (L8 below 47) becomes pure black, so shadow detail is lost.
 *
 * Here the same tone curve is kept, but instead of rounding, a pixel that falls between two levels takes the
 * upper one at a share of positions equal to how far it is towards that level. The positions come from a
 * blue-noise matrix anchored to the screen, so
 *   - the average grey of any area is the grey that was asked for (no bands, shadows keep their detail);
 *   - the grain has no visible pattern and never shifts between redraws of the same picture;
 *   - a pixel already exactly on a level, including pure black and pure white, is left alone, so dithering twice
 *     changes nothing.
 *
 * Header-only and free of firmware dependencies other than the board's gamma, so the host tests compile it as is.
 */

#include <array>
#include <cstdint>
#include "epd_blue_noise.h"
#include "epd_prepare.h"

/** L8 value that EpdL8Gray maps exactly onto panel level k (index 16 repeats white for the rounding-up lookup). */
inline MONOLEAF_EPD_TABLE_QUALIFIER auto kEpdLevelL8 = [] {
    std::array<uint8_t, 17> table{};
    for (unsigned level = 0; level < 16; ++level) {
        int best = -1;
        unsigned best_distance = 0;
        for (unsigned pixel = 0; pixel < 256; ++pixel) {
            const unsigned curve = kEpdOutputL8[pixel];
            if (kEpdL8Level[pixel] != level) {
                continue;
            }
            const unsigned distance = curve > level * 17 ? curve - level * 17 : level * 17 - curve;
            if (best < 0 || distance < best_distance) {
                best = static_cast<int>(pixel);
                best_distance = distance;
            }
        }
        if (best < 0) {
            throw "the tone curve skips a panel level";  // fails the build: constant evaluation cannot throw
        }
        table[level] = static_cast<uint8_t>(best);
    }
    table[16] = table[15];
    return table;
}();

/**
 * For every L8 value: the panel level below it (high byte) and how far it is towards the next level, in 255ths
 * (low byte, 0..254). The representative L8 value of each level, and any value the tone curve maps to the same
 * output, counts as exactly on that level.
 */
inline MONOLEAF_EPD_TABLE_QUALIFIER auto kEpdDitherSplit = [] {
    std::array<uint16_t, 256> table{};
    for (unsigned pixel = 0; pixel < 256; ++pixel) {
        const unsigned scaled = kEpdOutputL8[pixel] * 15u;
        table[pixel] = static_cast<uint16_t>(((scaled / 255) << 8) | (scaled % 255));
        for (unsigned level = 0; level < 16; ++level) {
            if (kEpdOutputL8[pixel] == kEpdOutputL8[kEpdLevelL8[level]]) {
                table[pixel] = static_cast<uint16_t>(level << 8);
            }
        }
    }
    return table;
}();

/** Panel grey level (0..15) for an L8 pixel at screen position (x, y). */
static inline __attribute__((always_inline)) unsigned EpdDitherLevel(uint8_t pixel, unsigned x, unsigned y) {
    const unsigned split = kEpdDitherSplit[pixel];
    const unsigned threshold = kEpdBlueNoise[((y % kEpdBlueNoiseSize) * kEpdBlueNoiseSize) + x % kEpdBlueNoiseSize];
    return (split >> 8) + ((split & 255u) > threshold ? 1u : 0u);
}

/**
 * Dither one row of an L8 buffer in place: each pixel becomes the L8 value of the level chosen for it, so the later
 * panel conversion produces exactly that level. (x, y) is the screen position of row[0].
 */
[[maybe_unused]] static MONOLEAF_EPD_NOINLINE_O3 void EpdDitherL8Row(uint8_t* row, int width, int x,
                                                                                      int y) {
    const uint8_t* noise = kEpdBlueNoise + (static_cast<unsigned>(y) % kEpdBlueNoiseSize) * kEpdBlueNoiseSize;
    unsigned column = static_cast<unsigned>(x) % kEpdBlueNoiseSize;
    for (int i = 0; i < width; ++i) {
        const unsigned split = kEpdDitherSplit[row[i]];
        row[i] = kEpdLevelL8[(split >> 8) + ((split & 255u) > noise[column] ? 1u : 0u)];
        column = (column + 1) % kEpdBlueNoiseSize;
    }
}
