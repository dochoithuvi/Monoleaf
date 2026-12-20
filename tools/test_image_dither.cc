// Host test for overlay/main/ui/common/drawing/rendering/epd_dither.h and the panel conversion in epd_prepare.h.
// Built once per tone curve: the board's own gamma and a few others, with a generated config.h.
// Usage: test_image_dither
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "ui/common/drawing/rendering/epd_dither.h"

static int failures = 0;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                   \
        }                                                                 \
    } while (0)

static const int kTile = kEpdBlueNoiseSize;

// The conversion as upstream wrote it, before the lookup table was added.
static unsigned UpstreamL8Gray(uint8_t pixel, unsigned opacity = 255, unsigned background = 0) {
    unsigned value = kEpdOutputL8[pixel];
    if (opacity != 255) {
        value = (value * opacity + background * 17 * (255 - opacity) + 127) / 255;
    }
    return (value * 15 + 127) / 255;
}

static void TestPanelConversion() {
    for (unsigned pixel = 0; pixel < 256; ++pixel) {
        CHECK(EpdL8Gray(uint8_t(pixel)) == UpstreamL8Gray(uint8_t(pixel)));
        CHECK(kEpdL8Level[pixel] == UpstreamL8Gray(uint8_t(pixel)));
        for (unsigned opacity : {0u, 1u, 64u, 128u, 254u, 255u}) {
            for (unsigned background = 0; background < 16; ++background) {
                CHECK(EpdL8Gray(uint8_t(pixel), opacity, background) == UpstreamL8Gray(uint8_t(pixel), opacity, background));
            }
        }
    }
}

static void TestLevels() {
    CHECK(kEpdLevelL8[0] == 0 && kEpdLevelL8[15] == 255 && kEpdLevelL8[16] == 255);
    for (unsigned level = 0; level < 16; ++level) {
        CHECK(EpdL8Gray(kEpdLevelL8[level]) == level);  // the flush turns a dithered pixel into exactly its level
        if (level) {
            CHECK(kEpdLevelL8[level] > kEpdLevelL8[level - 1]);
        }
    }
    for (unsigned pixel = 0; pixel < 256; ++pixel) {
        const unsigned below = kEpdOutputL8[pixel] * 15u / 255u;
        unsigned previous = 0;
        long sum = 0;
        for (int y = 0; y < kTile; ++y) {
            for (int x = 0; x < kTile; ++x) {
                const unsigned level = EpdDitherLevel(uint8_t(pixel), unsigned(x), unsigned(y));
                // Only ever one of the two levels around the tone curve's value (or the level it sits on).
                CHECK(level <= 15 && (level == below || level == below + 1));
                if (pixel) {
                    previous = EpdDitherLevel(uint8_t(pixel - 1), unsigned(x), unsigned(y));
                    CHECK(level >= previous);  // a lighter pixel never comes out darker at the same place
                }
                sum += level;
            }
        }
        // Over one tile the average is the grey that was asked for: 17 * level is the 0..255 value of a level.
        const double mean = 17.0 * sum / (kTile * kTile);
        CHECK(std::fabs(mean - kEpdOutputL8[pixel]) < 1.01);
        if (pixel == 0) {
            CHECK(sum == 0);  // black stays black everywhere
        }
        if (pixel == 255) {
            CHECK(sum == 15L * kTile * kTile);  // white stays white everywhere
        }
    }
}

static void TestRows() {
    std::vector<uint8_t> ramp(700), once, twice, pieces;
    for (size_t i = 0; i < ramp.size(); ++i) {
        ramp[i] = uint8_t(i * 255 / (ramp.size() - 1));
    }
    for (int y : {0, 1, 63, 64, 500, 1215}) {
        for (int x : {0, 5, 63, 64, 683}) {
            once = ramp;
            EpdDitherL8Row(once.data(), int(once.size()), x, y);
            for (size_t i = 0; i < once.size(); ++i) {
                // Row function and single-pixel function agree; the result is the level's own L8 value.
                CHECK(once[i] == kEpdLevelL8[EpdDitherLevel(ramp[i], unsigned(x) + unsigned(i), unsigned(y))]);
            }
            // Dithering again, at the same or at another position, changes nothing.
            twice = once;
            EpdDitherL8Row(twice.data(), int(twice.size()), x, y);
            CHECK(twice == once);
            EpdDitherL8Row(twice.data(), int(twice.size()), x + 13, y + 29);
            CHECK(twice == once);
            // A row redrawn in pieces (partial invalidation, clipping) gets the same grain as in one go.
            pieces = ramp;
            EpdDitherL8Row(pieces.data(), 100, x, y);
            EpdDitherL8Row(pieces.data() + 100, 1, x + 100, y);
            EpdDitherL8Row(pieces.data() + 101, int(pieces.size()) - 101, x + 101, y);
            CHECK(pieces == once);
        }
    }
    uint8_t none = 77;
    EpdDitherL8Row(&none, 0, 3, 3);
    CHECK(none == 77);
}

// What it is for: a smooth gradient and a dark picture, as the reader's eye averages them over a small area.
static void TestPictures(double& plain_band, double& dither_band, int& plain_shadow_levels, int& dither_shadow_levels) {
    const int w = 684, h = 128, block = 8;
    std::vector<uint8_t> picture(size_t(w) * h), dithered;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            picture[size_t(y) * w + x] = uint8_t(x * 255 / (w - 1));
        }
    }
    dithered = picture;
    for (int y = 0; y < h; ++y) {
        EpdDitherL8Row(dithered.data() + size_t(y) * w, w, 0, y);
    }
    plain_band = dither_band = 0;
    for (int by = 0; by + block <= h; by += block) {
        for (int bx = 0; bx + block <= w; bx += block) {
            double wanted = 0, plain = 0, dither = 0;
            for (int y = by; y < by + block; ++y) {
                for (int x = bx; x < bx + block; ++x) {
                    wanted += kEpdOutputL8[picture[size_t(y) * w + x]];
                    plain += 17.0 * EpdL8Gray(picture[size_t(y) * w + x]);
                    dither += 17.0 * EpdL8Gray(dithered[size_t(y) * w + x]);
                }
            }
            plain_band = std::max(plain_band, std::fabs(plain - wanted) / (block * block));
            dither_band = std::max(dither_band, std::fabs(dither - wanted) / (block * block));
        }
    }
    CHECK(dither_band < plain_band / 2);

    // Dark tones: eight greys in the darkest sixth of the range, each a 64 x 64 patch.
    bool plain_seen[16] = {}, increasing = true;
    double previous = -1;
    plain_shadow_levels = dither_shadow_levels = 0;
    for (int step = 0; step < 8; ++step) {
        const uint8_t grey = uint8_t(4 + step * 6);
        std::vector<uint8_t> patch(size_t(kTile) * kTile, grey);
        long sum = 0;
        for (int y = 0; y < kTile; ++y) {
            EpdDitherL8Row(patch.data() + size_t(y) * kTile, kTile, 100, 200 + y);
            for (int x = 0; x < kTile; ++x) {
                sum += EpdL8Gray(patch[size_t(y) * kTile + x]);
            }
        }
        const double mean = double(sum) / (kTile * kTile);
        if (!plain_seen[EpdL8Gray(grey)]) {
            plain_seen[EpdL8Gray(grey)] = true;
            ++plain_shadow_levels;
        }
        if (mean > previous + 1e-9) {
            ++dither_shadow_levels;
        }
        increasing = increasing && mean >= previous;
        previous = mean;
    }
    CHECK(increasing && dither_shadow_levels >= plain_shadow_levels);
}

int main() {
    TestPanelConversion();
    TestLevels();
    TestRows();
    double plain_band = 0, dither_band = 0;
    int plain_shadow = 0, dither_shadow = 0;
    TestPictures(plain_band, dither_band, plain_shadow, dither_shadow);
    if (failures) {
        std::fprintf(stderr, "%d failure(s), gamma %.2f\n", failures, double(BOARD_DISPLAY_GRAY_GAMMA));
        return 1;
    }
    std::printf("gamma %.2f: gradient, worst 8x8 area off its grey by %.2f of 255 (rounding: %.2f); "
                "eight dark greys shown as %d distinct tones (rounding: %d)\n",
                double(BOARD_DISPLAY_GRAY_GAMMA), dither_band, plain_band, dither_shadow, plain_shadow);
    return 0;
}
