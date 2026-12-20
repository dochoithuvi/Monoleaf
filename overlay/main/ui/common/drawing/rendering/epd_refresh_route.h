#pragma once

// Pixel routing is deliberately independent of UI anti-alias and display profile.
// Even in Clear, unchanged grey pixels do not require a grey waveform. Only a
// write to an intermediate grey needs GL; a physical reset requires GC.
namespace epd_refresh_route {
enum class Drive { Du, Gl, Gc };
constexpr Drive Select(bool clean, bool writes_gray, bool quality_effect = false) {
    return clean ? Drive::Gc : (writes_gray || quality_effect) ? Drive::Gl : Drive::Du;
}
}  // namespace epd_refresh_route
