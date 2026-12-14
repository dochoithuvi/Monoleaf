"""Compile the actual reader helpers on a host; no device timing claim."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
nav = (root / "overlay/main/ui/apps/book/book_nav.cc").read_text()
raster = (root / "overlay/main/business/reader/page_text_raster.cc").read_text()
mask = nav[nav.index("static uint8_t prefetch_failed_mask"):nav.index("static int prefetch_direction")]
blit = raster[raster.index("static void BlitGlyphA8("):raster.index("// 字形重叠合成")]
source = r'''
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <random>
#include <vector>
#include <iostream>
struct RasterImage { int width, height; std::vector<uint8_t> pixels; };
''' + mask + blit + r'''
int main() {
    for (int subset=0; subset<64; ++subset) {
        prefetch_failed_mask=0;
        for(int d=-3;d<=3;++d) if(d && (subset & (1 << (d<0?d+3:d+2)))) MarkPrefetchFailed(d);
        for(int d=-3;d<=3;++d) assert(PrefetchFailed(d)==(d!=0 && (subset & (1 << (d<0?d+3:d+2)))));
        assert(!PrefetchFailed(-4) && !PrefetchFailed(4));
    }
    std::mt19937 rng(20261214);
    for(int n=0;n<10000;++n){
        int w=1+rng()%80,h=1+rng()%80,bw=1+rng()%60,bh=1+rng()%60;
        int x=int(rng()%140)-70,y=int(rng()%140)-70,stride=bw+rng()%8;
        bool aa=n%2;
        std::vector<uint8_t> glyph(stride*bh);
        for(auto& v:glyph)v=rng()%256;
        RasterImage actual{w,h,std::vector<uint8_t>(w*h)};
        for(auto& v:actual.pixels)v=rng()%256;
        auto expected=actual;
        for(int gy=0;gy<bh;++gy)for(int gx=0;gx<bw;++gx){
            const int xx=x+gx,yy=y+gy; const unsigned c=glyph[gy*stride+gx];
            if(xx<0||xx>=w||yy<0||yy>=h)continue;
            auto& dst=expected.pixels[yy*w+xx];
            if(aa?c!=0:c>=128)dst=aa?(unsigned(dst)*(255-c)+127)/255:0;
        }
        BlitGlyphA8(actual,x,y,glyph.data(),bw,bh,stride,aa,false,0);
        assert(actual.pixels==expected.pixels);
    }
    std::cout<<"PASS: 64 prefetch masks; 10000 horizontal glyph clipping cases\n";
}
'''
with tempfile.TemporaryDirectory() as temp:
    cpp = Path(temp) / "test.cc"
    exe = Path(temp) / "test"
    cpp.write_text(source)
    subprocess.run(["g++", "-std=c++17", "-O2", str(cpp), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
