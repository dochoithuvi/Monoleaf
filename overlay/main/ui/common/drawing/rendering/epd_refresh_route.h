#pragma once
#include <cstddef>
#include <cstdint>

// Pixel routing is deliberately independent of UI anti-alias and display profile.
// Even in Clear, unchanged grey pixels do not require a grey waveform. Only a
// write to an intermediate grey needs GL; a physical reset requires GC.
namespace epd_refresh_route {
// The worker only needs a change flag. A changed grey destination proves
// all three flags, so a text turn need not scan the rest of both framebuffers.
struct FrameFlags { bool changed, binary, writes_gray; };
template<class Analyzer>
inline FrameFlags Classify(const uint8_t* before, const uint8_t* after, std::size_t bytes, Analyzer analyze) {
    FrameFlags flags{false, true, false};
    constexpr std::size_t block = 4096;
    while (bytes) {
        const auto n = bytes < block ? bytes : block;
        const auto part = analyze(before, after, n);
        if (part.writes_gray) return {true, false, true};
        flags.changed |= part.changed != 0;
        flags.binary &= part.binary;
        before += n;
        after += n;
        bytes -= n;
    }
    return flags;
}
enum class Drive { Du, Gl, Gc };
constexpr Drive Select(bool clean, bool writes_gray, bool quality_effect = false) {
    return clean ? Drive::Gc : (writes_gray || quality_effect) ? Drive::Gl : Drive::Du;
}
}  // namespace epd_refresh_route
