"""Compile the actual reader helpers on a host; no device timing claim."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
nav = (root / "overlay/main/ui/apps/book/book_nav.cc").read_text()
raster = (root / "overlay/main/business/reader/page_text_raster.cc").read_text()
mask = nav[nav.index("static uint8_t prefetch_failed_mask"):nav.index("static int prefetch_direction")]
blit = raster[raster.index("static void BlitGlyphA8("):raster.index("// 字形重叠合成")]
snapshot = (root / "overlay/main/business/reader/book_home_snapshot.cc").read_text()
streak = snapshot[snapshot.index("static bool IsReadingDate"):snapshot.index("static void AddDayLocked")]
source = r'''
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <random>
#include <vector>
#include <iostream>
struct RasterImage { int width, height; std::vector<uint8_t> pixels; };
constexpr size_t kBookHomeSnapshotDayCount=32;
struct BookHomeSnapshotDayRecord { uint32_t date=0, seconds=0; };
''' + mask + blit + streak + r'''
int main() {
    std::array<BookHomeSnapshotDayRecord,32> days{};
    assert(CountReadingStreak(days,20261215)==0);
    days[0]={20261214,300};days[1]={20261213,600};days[2]={20261215,299};
    assert(CountReadingStreak(days,20261215)==2);
    days[2].seconds=300;
    assert(CountReadingStreak(days,20261215)==3);
    assert(CountReadingStreak(days,20261217)==0);
    assert(PreviousReadingDate(20280301)==20280229);
    assert(PreviousReadingDate(20270301)==20270228);
    assert(PreviousReadingDate(20270101)==20261231);
    days={};uint32_t day=20270115;
    for(auto& d:days){d={day,300};day=PreviousReadingDate(day);}
    assert(CountReadingStreak(days,20270115)==32);
    // Verify the fast white-pixel path for every possible coverage.
    for(unsigned c=0;c<256;++c){
        RasterImage white{1,1,{255}};uint8_t glyph=static_cast<uint8_t>(c);
        BlitGlyphA8(white,0,0,&glyph,1,1,1,true);
        assert(white.pixels[0]==(255u*(255-c)+127)/255);
    }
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
    // Vertical rotation and stretched dash geometry must also remain identical.
    for(int n=0;n<2000;++n){
        int w=1+rng()%40,h=1+rng()%40,bw=1+rng()%32,bh=1+rng()%32;
        int x=int(rng()%70)-35,y=int(rng()%70)-35,stride=bw+rng()%4;
        int stretched=n%3?0:1+rng()%40, output_w=stretched?stretched:bw;
        bool aa=n%2;
        std::vector<uint8_t> glyph(stride*bh);
        for(auto& v:glyph)v=rng()%256;
        RasterImage actual{w,h,std::vector<uint8_t>(w*h)};
        for(auto& v:actual.pixels)v=rng()%256;
        auto expected=actual;
        for(int gy=0;gy<bh;++gy)for(int gx=0;gx<output_w;++gx){
            const int xx=x+bh-1-gy,yy=y+gx;
            const unsigned c=glyph[gy*stride+(stretched?gx*bw/output_w:gx)];
            if(xx<0||xx>=w||yy<0||yy>=h)continue;
            auto& dst=expected.pixels[yy*w+xx];
            if(aa?c!=0:c>=128)dst=aa?(unsigned(dst)*(255-c)+127)/255:0;
        }
        BlitGlyphA8(actual,x,y,glyph.data(),bw,bh,stride,aa,true,stretched);
        assert(actual.pixels==expected.pixels);
    }
    std::cout<<"PASS: streak calendar, 256 white blends, 64 masks, 12000 glyph clipping cases\n";
}
'''
with tempfile.TemporaryDirectory() as temp:
    cpp = Path(temp) / "test.cc"
    exe = Path(temp) / "test"
    cpp.write_text(source)
    subprocess.run(["g++", "-std=c++17", "-O2", str(cpp), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
