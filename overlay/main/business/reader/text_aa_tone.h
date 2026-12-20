#pragma once
#include <algorithm>
#include <cstdint>

// Monoleaf: tone of anti-aliased reading text after glyphs are composited.
// Pixels are L8, 0 = black ink, 255 = paper. Pure black and white are never changed.
//
// Strength 0..2 keeps the earlier behaviour: Low and Medium darken grey edges,
// High keeps the full coverage ramp.
// Strength 3 (Sharp) keeps only a narrow grey ramp at the edge of each stroke:
// faint coverage becomes paper, near-full coverage becomes ink. Stems look
// crisper and the faint halo that the 8-grey Balanced waveform renders as
// uneven speckle disappears, while curves keep one or two grey steps.
namespace text_aa_tone {

constexpr int kStrengthLow = 0;
constexpr int kStrengthHigh = 2;
constexpr int kStrengthSharp = 3;
constexpr int kStrengthMax = kStrengthSharp;

// Sharp: L8 at or above kSharpPaper (< ~31 % coverage) -> paper,
// at or below kSharpInk (> ~69 % coverage) -> ink, linear in between.
constexpr int kSharpInk = 80;
constexpr int kSharpPaper = 176;

constexpr int ClampStrength(int strength) { return std::clamp(strength, kStrengthLow, kStrengthMax); }

// True when the strength changes any grey pixel (High is the identity).
constexpr bool Changes(int strength) { return ClampStrength(strength) != kStrengthHigh; }

constexpr uint8_t Map(uint8_t pixel, int strength) {
    if (pixel == 0 || pixel == 255) {
        return pixel;
    }
    const int s = ClampStrength(strength);
    if (s == kStrengthSharp) {
        if (pixel <= kSharpInk) return 0;
        if (pixel >= kSharpPaper) return 255;
        return static_cast<uint8_t>(((pixel - kSharpInk) * 255 + (kSharpPaper - kSharpInk) / 2) /
                                    (kSharpPaper - kSharpInk));
    }
    const int darken = (kStrengthHigh - s) * 2;
    return static_cast<uint8_t>(pixel - pixel * darken / 5);
}

}  // namespace text_aa_tone
