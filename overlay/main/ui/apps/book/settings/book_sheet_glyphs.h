#pragma once
#include <algorithm>
#include <cstdint>
#include <initializer_list>

// Resolution-independent paths sampled at the final display size.
namespace book_sheet_glyphs {
enum class SheetGlyph { Contents, Fonts, Bookmark, Settings };
struct Point { float x, y; };
inline bool Disk(Point p, Point c, float r) {
    const float dx=p.x-c.x, dy=p.y-c.y;
    return dx*dx+dy*dy<=r*r;
}
inline bool Stroke(Point p, Point a, Point b, float width) {
    const float dx=b.x-a.x, dy=b.y-a.y;
    const float length=dx*dx+dy*dy;
    const float t=length>0 ? std::clamp(((p.x-a.x)*dx+(p.y-a.y)*dy)/length,0.0f,1.0f) : 0.0f;
    return Disk(p,{a.x+t*dx,a.y+t*dy},width*0.5f);
}
inline bool Ellipse(Point p, Point c, float rx, float ry) {
    const float x=(p.x-c.x)/rx, y=(p.y-c.y)/ry;
    return x*x+y*y<=1.0f;
}
inline bool Ink(SheetGlyph glyph, Point p) {
    switch (glyph) {
        case SheetGlyph::Contents:
            for (float y : {6.0f,16.0f,26.0f}) {
                if (Disk(p,{4.0f,y},2.2f) || Stroke(p,{10.5f,y},{29.0f,y},3.0f)) return true;
            }
            return false;
        case SheetGlyph::Fonts:
            // A and a share a baseline; a uses a clean single-storey outline.
            return Stroke(p,{2.8f,26.4f},{8.9f,5.6f},3.0f) ||
                   Stroke(p,{8.9f,5.6f},{15.0f,26.4f},3.0f) ||
                   Stroke(p,{5.0f,19.0f},{12.8f,19.0f},2.8f) ||
                   (Ellipse(p,{23.0f,20.3f},5.7f,7.6f) &&
                    !Ellipse(p,{23.0f,20.3f},2.8f,4.7f)) ||
                   Stroke(p,{27.5f,14.2f},{27.5f,26.4f},2.9f);
        case SheetGlyph::Bookmark:
            return Stroke(p,{5.5f,3.5f},{26.5f,3.5f},3.0f) ||
                   Stroke(p,{26.5f,3.5f},{26.5f,28.5f},3.0f) ||
                   Stroke(p,{26.5f,28.5f},{16.0f,21.5f},3.0f) ||
                   Stroke(p,{16.0f,21.5f},{5.5f,28.5f},3.0f) ||
                   Stroke(p,{5.5f,28.5f},{5.5f,3.5f},3.0f);
        case SheetGlyph::Settings: {
            const float knobs[]={9.0f,23.0f,14.0f};
            for (int i=0;i<3;++i) {
                const float y=6.0f+10.0f*i;
                if (Stroke(p,{3.0f,y},{29.0f,y},2.8f) || Disk(p,{knobs[i],y},4.0f)) return true;
            }
            return false;
        }
    }
    return false;
}
// 4x4 coverage samples yield 17 alpha levels. Only called on cache misses.
inline void Rasterize(SheetGlyph glyph, int size, int stride, uint8_t* pixels) {
    if (!pixels || size<=0 || stride<size) return;
    constexpr int kSamples=4;
    const float step=32.0f/(size*kSamples);
    for (int y=0;y<size;++y) {
        for (int x=0;x<size;++x) {
            unsigned coverage=0;
            for (int sy=0;sy<kSamples;++sy)
                for (int sx=0;sx<kSamples;++sx)
                    coverage+=Ink(glyph,{(x*kSamples+sx+0.5f)*step,(y*kSamples+sy+0.5f)*step});
            pixels[y*stride+x]=static_cast<uint8_t>((coverage*255+8)/16);
        }
        for (int x=size;x<stride;++x) pixels[y*stride+x]=0;
    }
}

struct ToolbarGeometry {
    int cell;
    int chip_width;
    int edge;
};

// All sizes are physical pixels. Fit inside the actual button, including
// the vertical border inset, rather than subtracting oversized fixed gaps.
inline ToolbarGeometry FitToolbar(int tab_width, int nav_height,
                                  int desired_cell, int desired_edge,
                                  int extra_width, int outer_gap, int inner_gap) {
    const int button_height = std::max(1, nav_height - 4);
    const int cell = std::max(1, std::min({desired_cell, button_height - outer_gap, tab_width}));
    const int chip_width = std::min(tab_width, cell + extra_width);
    const int edge = std::max(1, std::min({desired_edge, cell - inner_gap, chip_width - inner_gap}));
    return {cell, chip_width, edge};
}

}  // namespace book_sheet_glyphs
