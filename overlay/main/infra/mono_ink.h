#pragma once
#include <cstdint>

// Monoleaf: black/white text. A pixel gets ink when the glyph covers at least this much of it (0-255).
// Slightly under one half: a plain 50% cut drops the partly covered edge of thin stems and makes the page look
// lighter than the anti-aliased one. 105 keeps the ink weight closest to smooth text at the reading sizes.
inline constexpr uint8_t kMonoInkCoverage = 105;
constexpr bool MonoInk(uint8_t coverage) { return coverage >= kMonoInkCoverage; }
