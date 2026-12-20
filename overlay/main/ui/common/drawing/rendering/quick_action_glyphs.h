#pragma once

#include <algorithm>
#include <cstdint>

// Paths are defined in a 32-unit square and rasterized directly at native
// display size. Bold, round strokes remain legible even in monochrome DU.
namespace quick_action_glyphs {
enum class Glyph { Wifi, Signal, Bluetooth, Sun, Refresh, Lock, Moon };
struct Point { float x, y; };
inline bool Disk(Point p, Point c, float r) {
    const float x=p.x-c.x, y=p.y-c.y;
    return x*x+y*y<=r*r;
}
inline bool Stroke(Point p, Point a, Point b, float width) {
    const float x=b.x-a.x, y=b.y-a.y;
    const float t=std::clamp(((p.x-a.x)*x+(p.y-a.y)*y)/(x*x+y*y),0.0f,1.0f);
    return Disk(p,{a.x+t*x,a.y+t*y},width/2);
}
inline bool Ring(Point p, Point c, float r, float width) {
    return Disk(p,c,r+width/2) && !Disk(p,c,r-width/2);
}
inline bool Ink(Glyph glyph, Point p) {
    switch(glyph) {
        case Glyph::Wifi: {
            const float x=p.x-16, y=29-p.y;
            const bool wedge=y>0 && x*x<=y*y*0.4225f;
            return Disk(p,{16,27},2.7f) ||
                   (wedge && (Ring(p,{16,29},25,3.5f) ||
                              Ring(p,{16,29},17,3.5f) ||
                              Ring(p,{16,29},9,3.5f)));
        }
        case Glyph::Signal:
            for (int i=0;i<4;++i) {
                const float x=4.8f+7.3f*i;
                if(Stroke(p,{x,27},{x,22.5f-6*i},5.0f)) return true;
            }
            return false;
        case Glyph::Bluetooth:
            return Stroke(p,{15.5f,3.5f},{15.5f,28.5f},3.6f) ||
                   Stroke(p,{15.5f,3.5f},{24,10.5f},3.6f) ||
                   Stroke(p,{24,10.5f},{7.5f,24.5f},3.6f) ||
                   Stroke(p,{7.5f,7.5f},{24,21.5f},3.6f) ||
                   Stroke(p,{24,21.5f},{15.5f,28.5f},3.6f);
        case Glyph::Sun: {
            if(Ring(p,{16,16},7.2f,3.4f)) return true;
            constexpr float dx[]={1,.7071f,0,-.7071f,-1,-.7071f,0,.7071f};
            constexpr float dy[]={0,.7071f,1,.7071f,0,-.7071f,-1,-.7071f};
            for(int i=0;i<8;++i)
                if(Stroke(p,{16+11.5f*dx[i],16+11.5f*dy[i]},
                            {16+13.9f*dx[i],16+13.9f*dy[i]},3.0f)) return true;
            return false;
        }
        case Glyph::Refresh:
            // Opposed arcs with large, rounded arrowheads.
            return (Ring(p,{16,16},11.6f,3.5f) &&
                    (p.y<12.5f || p.y>19.5f)) ||
                   Stroke(p,{27,11},{27,4.5f},3.4f) ||
                   Stroke(p,{27,11},{20,11},3.4f) ||
                   Stroke(p,{5,21},{5,27.5f},3.4f) ||
                   Stroke(p,{5,21},{12,21},3.4f);
        case Glyph::Lock: {
            const bool shackle=(p.y<=12 && Ring(p,{16,12},7.5f,3.5f)) ||
                Stroke(p,{8.5f,12},{8.5f,15},3.5f) ||
                Stroke(p,{23.5f,12},{23.5f,15},3.5f);
            const bool body=p.x>=4.5f && p.x<=27.5f && p.y>=13.5f && p.y<=29;
            const bool key=Disk(p,{16,20.5f},2.1f) || Stroke(p,{16,21.5f},{16,24},2.6f);
            return shackle || (body && !key);
        }
        case Glyph::Moon:
            return Disk(p,{15,16},13) && !Disk(p,{22,10},10.7f);
    }
    return false;
}
inline void Rasterize(Glyph glyph, int size, int stride, uint8_t* pixels) {
    if(!pixels || size<=0 || stride<size) return;
    constexpr int kSamples=4;
    const float step=32.0f/(size*kSamples);
    for(int y=0;y<size;++y) {
        for(int x=0;x<size;++x) {
            unsigned coverage=0;
            for(int sy=0;sy<kSamples;++sy)
                for(int sx=0;sx<kSamples;++sx)
                    coverage+=Ink(glyph,{(x*kSamples+sx+.5f)*step,(y*kSamples+sy+.5f)*step});
            pixels[y*stride+x]=static_cast<uint8_t>((coverage*255+8)/16);
        }
        for(int x=size;x<stride;++x) pixels[y*stride+x]=0;
    }
}
}  // namespace quick_action_glyphs
