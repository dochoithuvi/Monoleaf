#include "quick_action_glyphs.h"
#include <cassert>
#include <cstdio>
#include <vector>
using namespace quick_action_glyphs;

int main() {
    for (int size : {18,24,30,34,42,48,56}) {
        for(int g=0;g<=static_cast<int>(Glyph::Moon);++g) {
            const int stride=(size+7)&~7;
            std::vector<uint8_t> data(stride*size+32,0xA5);
            uint8_t* pixels=data.data()+16;
            Rasterize(static_cast<Glyph>(g),size,stride,pixels);
            int black=0,solid=0,edges=0;
            for(int y=0;y<size;++y) {
                for(int x=0;x<size;++x) {
                    const auto a=pixels[y*stride+x];
                    black+=a>=128; solid+=a==255; edges+=a>0 && a<255;
                    if(x==0 || x==size-1 || y==0 || y==size-1) {
                        // Subpixel coverage may touch a border at the smallest
                        // size, but the glyph must not be clipped at DU threshold.
                        assert(a<128);
                    }
                }
                for(int x=size;x<stride;++x) assert(pixels[y*stride+x]==0);
            }
            assert(black>size*size/10 && black<size*size*3/4);
            assert(solid>size*size/30 && edges>size/2);
            for(int i=0;i<16;++i) assert(data[i]==0xA5 && data[16+stride*size+i]==0xA5);
        }
    }
    std::puts("PASS all 7 Quick Control icon paths at 7 physical sizes, AA and DU, buffer bounds");
}
