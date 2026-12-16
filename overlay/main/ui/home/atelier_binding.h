#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>

// Shade the spine and page edges once on the private L8 display raster.
// The thumbnail cache and SD sidecar retain the untouched cover.
inline void AtelierBindCover(uint8_t* pixels, size_t bytes, int w, int h) {
    if (!pixels || w < 96 || h < 96 || w > 1024 || h > 1536 ||
        bytes != static_cast<size_t>(w) * h) return;
    const int spine = std::clamp(w / 18, 8, 24);
    // Signed contrast towards white or black. The double crease separates
    // the rounded spine from the front board on both dark and light artwork.
    constexpr int tones[] = {-116,-74,-29,18,49,66,51,31,12,-4,-18,-36,
                             -62,-91,-75,-40,20,51,34,17,8,3,0,0};
    auto shade = [](uint8_t& pixel, int tone) {
        const int target = tone > 0 ? 255 : 0;
        const int amount = tone > 0 ? tone : -tone;
        pixel = static_cast<uint8_t>((pixel*(256-amount)+target*amount+128)>>8);
    };
    int profile[24];
    for (int x=0; x<spine; ++x) profile[x]=tones[x*24/spine];
    for (int y=0; y<h; ++y) {
        auto* row=pixels+static_cast<size_t>(y)*w;
        for (int x=0; x<spine; ++x) shade(row[x],profile[x]);
        shade(row[w-3],44);
        shade(row[w-2],-47);
        shade(row[w-1],-105);
    }
    for (int x=0; x<w; ++x) {
        shade(pixels[x],-49);
        shade(pixels[w+x],42);
        shade(pixels[(h-3)*w+x],68);
        shade(pixels[(h-2)*w+x],-38);
        shade(pixels[(h-1)*w+x],-112);
    }
}
