"""Host pixel checks and isolated timing for the display-only cover treatment."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
home = root / "overlay/main/ui/home"
ui = (home / "home_minimal.cc").read_text()
assert ui.count("AtelierBindCover(") == 1
assert ui.index("CacheListThumbnail(") < ui.index("AtelierBindCover(") < ui.index("ScreenLvAsync(ApplyCover")
with tempfile.TemporaryDirectory() as tmp:
    cpp = Path(tmp) / "test.cc"
    exe = Path(tmp) / "test"
    cpp.write_text(r'''
#include "atelier_binding.h"
#include <cassert>
#include <chrono>
#include <iostream>
#include <vector>
int main() {
    for(int w : {1,95,96,144,416,1024,1025}) for(int h : {1,95,96,592,1536}) {
        const size_t n=size_t(w)*h;
        std::vector<uint8_t> data(n+2,128);
        auto before=data;
        auto* p=data.data()+1;
        AtelierBindCover(p,n-1,w,h);
        assert(before==data);
        AtelierBindCover(p,n,w,h);
        assert(data.front()==128 && data.back()==128);
        if (w<96 || h<96 || w>1024) {assert(before==data);continue;}
        assert(p[w*(h/2)]<100 && p[w*(h/2)+w-1]<100);
        for(int y=2;y<h-3;++y)for(int x=24;x<w-3;++x)assert(p[w*y+x]==128);
    }
    std::vector<uint8_t> img(416*592,128);
    std::vector<double> times;
    for(int r=0;r<9;++r){
        const auto begin=std::chrono::steady_clock::now();
        for(int k=0;k<100;++k)AtelierBindCover(img.data(),img.size(),416,592);
        times.push_back(std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count()/100);
    }
    std::sort(times.begin(),times.end());
    std::cout<<"PASS cover bounds and untouched central art. Host edge shading 416x592 median "
             <<times[4]<<" us/cover, check "<<int(img[416*30])<<"\n";
}
''')
    subprocess.run(["g++","-std=c++17","-O2","-Wall","-Werror","-I",str(home),str(cpp),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
