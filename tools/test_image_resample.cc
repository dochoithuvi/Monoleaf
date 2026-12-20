// Host test for overlay/main/infra/image/image_resample.h (area-averaged image downscaling).
// Usage: test_image_resample
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

#include "infra/image/image_resample.h"

static int failures = 0;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                   \
        }                                                                 \
    } while (0)

// Exact area average in floating point: every source pixel weighted by its overlap with the destination pixel.
static std::vector<double> Reference(const std::vector<uint8_t>& src, int sw, int sh, int dw, int dh) {
    std::vector<double> out(static_cast<size_t>(dw) * dh, 0.0);
    for (int dy = 0; dy < dh; ++dy) {
        const double y0 = double(dy) * sh / dh, y1 = double(dy + 1) * sh / dh;
        for (int dx = 0; dx < dw; ++dx) {
            const double x0 = double(dx) * sw / dw, x1 = double(dx + 1) * sw / dw;
            double sum = 0;
            for (int sy = int(std::floor(y0)); sy < sh && sy < y1; ++sy) {
                const double wy = std::min<double>(sy + 1, y1) - std::max<double>(sy, y0);
                if (wy <= 0) {
                    continue;
                }
                for (int sx = int(std::floor(x0)); sx < sw && sx < x1; ++sx) {
                    const double wx = std::min<double>(sx + 1, x1) - std::max<double>(sx, x0);
                    if (wx > 0) {
                        sum += wx * wy * src[size_t(sy) * sw + sx];
                    }
                }
            }
            out[size_t(dy) * dw + dx] = sum / ((x1 - x0) * (y1 - y0));
        }
    }
    return out;
}

static void TestReciprocal() {
    // Every divisor the scaler can use (columns up to 65535, rows up to 65535 * 16), with numerators at the edges
    // of each quotient and at the top of the supported range.
    std::mt19937 rng(7);
    const uint32_t top = (1u << 29) - 1;
    for (uint32_t d = 1; d <= (1u << 20); d += (d < 70000 ? 1 : 97)) {
        const ImageReciprocal r = ImageReciprocal::For(d);
        const uint32_t probes[] = {0,     1,           d - 1,           d,                     d + 1,
                                   2 * d - 1, 2 * d,   top,             top / d * d,           top / d * d - 1,
                                   uint32_t(rng()) & top, uint32_t(rng()) & top};
        for (uint32_t n : probes) {
            if (n <= top && r.Divide(n) != n / d) {
                std::fprintf(stderr, "reciprocal: %u / %u\n", n, d);
                ++failures;
                return;
            }
        }
    }
    for (uint32_t d = 1; d <= 48; ++d) {  // exhaustive over a range of numerators for small divisors
        const ImageReciprocal r = ImageReciprocal::For(d);
        bool exact = true;
        for (uint32_t n = 0; n < (1u << 20); ++n) {
            exact = exact && r.Divide(n) == n / d;
        }
        CHECK(exact);
    }
}

static double TestPictures() {
    std::mt19937 rng(11);
    const int sizes[][4] = {{1, 1, 1, 1},           {7, 5, 7, 5},          {7, 5, 3, 2},       {100, 80, 33, 27},
                            {640, 480, 211, 158},   {1600, 1200, 684, 513}, {2048, 3072, 684, 1026},
                            {65535, 3, 17, 1},      {3, 65535, 1, 19},     {997, 991, 996, 990}, {1000, 1000, 1, 1},
                            {513, 700, 512, 1},     {300, 200, 300, 100},  {300, 200, 150, 200}};
    double worst = 0;
    for (const auto& s : sizes) {
        const int sw = s[0], sh = s[1], dw = s[2], dh = s[3];
        // A flat area keeps its exact grey: white margins stay white, solid black stays black.
        for (int grey = 0; grey < 256; grey += (sw * sh > 500000 ? 51 : 1)) {
            std::vector<uint8_t> src(size_t(sw) * sh, uint8_t(grey)), dst(size_t(dw) * dh, uint8_t(grey ^ 0x55));
            CHECK(ImageDownscaleAreaL8(src.data(), sw, sh, sw, dst.data(), dw, dh));
            CHECK(std::all_of(dst.begin(), dst.end(), [grey](uint8_t v) { return v == grey; }));
        }
        std::vector<uint8_t> src(size_t(sw) * sh), dst(size_t(dw) * dh);
        for (int pattern = 0; pattern < 3; ++pattern) {  // noise, one-pixel checkerboard, black-and-white noise
            for (size_t i = 0; i < src.size(); ++i) {
                const int x = int(i % sw), y = int(i / sw);
                src[i] = pattern == 0   ? uint8_t(rng())
                         : pattern == 1 ? uint8_t(((x ^ y) & 1) ? 255 : 0)
                                        : uint8_t((rng() & 1) ? 255 : 0);
            }
            CHECK(ImageDownscaleAreaL8(src.data(), sw, sh, sw, dst.data(), dw, dh));
            const auto ref = Reference(src, sw, sh, dw, dh);
            for (size_t i = 0; i < dst.size(); ++i) {
                worst = std::max(worst, std::fabs(ref[i] - dst[i]));
            }
            if (dw == sw && dh == sh) {
                CHECK(dst == src);  // same size: a plain copy
            }
        }
    }
    CHECK(worst < 0.6);  // rounding only: under one grey step from the exact average
    return worst;
}

static void TestLimitsAndStreaming() {
    // Not a downscale, or out of range: refused and the destination is left alone (the caller keeps its own path).
    uint8_t a[4] = {1, 2, 3, 4}, b[9] = {9, 9, 9, 9, 9, 9, 9, 9, 9};
    CHECK(!ImageDownscaleAreaL8(a, 2, 2, 2, b, 3, 3) && b[0] == 9);
    CHECK(!ImageDownscaleAreaL8(a, 2, 2, 2, b, 3, 1));
    CHECK(!ImageDownscaleAreaL8(a, 2, 2, 2, b, 0, 1));
    CHECK(!ImageDownscaleAreaL8(a, 2, 2, 2, nullptr, 1, 1));
    ImageAreaScaler big;
    CHECK(!big.Begin(65536, 10, 10, 10) && !big.Begin(10, 65536, 10, 10) && !big.Begin(0, 10, 1, 1));
    uint8_t one = 0;
    CHECK(!big.Push(a, &one));  // never started

    // Rows arrive one at a time; exactly dst_h rows come out, at most one per source row, none after the end.
    ImageAreaScaler scaler;
    CHECK(scaler.Begin(10, 9, 4, 4));
    std::vector<uint8_t> row(10, 200), out(4);
    int produced = 0;
    for (int y = 0; y < 9; ++y) {
        produced += scaler.Push(row.data(), out.data()) ? 1 : 0;
    }
    CHECK(produced == 4 && scaler.rows_out() == 4 && scaler.rows_in() == 9);
    CHECK(out[0] == 200 && out[3] == 200);
    CHECK(!scaler.Push(row.data(), out.data()));
    // Begin again reuses the object for another picture (a decoder that restarts from the top).
    CHECK(scaler.Begin(4, 2, 2, 1) && scaler.rows_in() == 0 && scaler.rows_out() == 0);
    const uint8_t first[4] = {0, 100, 200, 40}, second[4] = {100, 200, 40, 20};
    CHECK(!scaler.Push(first, out.data()) && scaler.Push(second, out.data()));
    CHECK(out[0] == 100 && out[1] == 75);

    // Source rows wider than the picture (stride), destination tightly packed.
    std::vector<uint8_t> padded(12 * 4, 77), tight(3 * 2);
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 6; ++x) {
            padded[y * 12 + x] = uint8_t(40 * x);
        }
    }
    CHECK(ImageDownscaleAreaL8(padded.data(), 6, 4, 12, tight.data(), 3, 2));
    CHECK(tight[0] == 20 && tight[1] == 100 && tight[2] == 180 && tight[3] == 20);

    // Rows produced on demand (RGB565 conversion, unpacked bits). A source that stops early reports failure.
    std::vector<uint8_t> line(8), small(4 * 3);
    int asked = 0;
    CHECK(ImageDownscaleAreaRows(8, 6, small.data(), 4, 3, [&](int y) {
        ++asked;
        std::fill(line.begin(), line.end(), uint8_t(y * 40));
        return static_cast<const uint8_t*>(line.data());
    }));
    CHECK(asked == 6 && small[0] == 20 && small[4] == 100 && small[11] == 180);
    CHECK(!ImageDownscaleAreaRows(8, 6, small.data(), 4, 3, [&](int y) {
        return y < 3 ? static_cast<const uint8_t*>(line.data()) : nullptr;
    }));
}

// What the change is for: a cover with thin strokes and a fine halftone, reduced to the width of the screen.
static void TestAliasing(double& nearest_error, double& area_error) {
    const int sw = 1600, sh = 240, dw = 684, dh = 103;
    std::vector<uint8_t> src(size_t(sw) * sh);
    for (int y = 0; y < sh; ++y) {
        for (int x = 0; x < sw; ++x) {
            src[size_t(y) * sw + x] = x < sw / 2 ? uint8_t(x % 3 == 0 ? 0 : 255)             // hatching, 1 px in 3
                                                 : uint8_t(((x / 2) ^ (y / 2)) & 1 ? 255 : 0);  // 2 px checkerboard
        }
    }
    std::vector<uint8_t> area(size_t(dw) * dh), nearest(size_t(dw) * dh);
    CHECK(ImageDownscaleAreaL8(src.data(), sw, sh, sw, area.data(), dw, dh));
    for (int y = 0; y < dh; ++y) {
        for (int x = 0; x < dw; ++x) {  // the sampling the decoders used before
            nearest[size_t(y) * dw + x] = src[size_t(y * sh / dh) * sw + x * sw / dw];
        }
    }
    const auto ref = Reference(src, sw, sh, dw, dh);
    nearest_error = area_error = 0;
    for (size_t i = 0; i < ref.size(); ++i) {
        nearest_error += std::fabs(ref[i] - nearest[i]) / ref.size();
        area_error += std::fabs(ref[i] - area[i]) / ref.size();
    }
    CHECK(area_error < 0.5 && nearest_error > 50);
}

int main() {
    TestReciprocal();
    const double worst = TestPictures();
    TestLimitsAndStreaming();
    double nearest_error = 0, area_error = 0;
    TestAliasing(nearest_error, area_error);
    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::printf("worst difference from the exact area average: %.2f grey steps; fine hatching and halftone at "
                "1600 -> 684 px: mean error %.2f (picking one pixel: %.1f)\n",
                worst, area_error, nearest_error);
    return 0;
}
