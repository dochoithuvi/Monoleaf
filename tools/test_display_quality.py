"""Host regression for AA migration, native icon coverage and pixel-driven waveform routing.

With --upstream, also execute the pinned firmware's real L8 blitter and change
analyzer (no device or physical panel involved).
"""
from pathlib import Path
import argparse
import re
import subprocess
import tempfile

repo=Path(__file__).resolve().parents[1]
root=repo/"overlay/main"
render=root/"ui/common/drawing/rendering"
args=argparse.ArgumentParser()
args.add_argument("--upstream",type=Path)
upstream=args.parse_args().upstream

pref=(root/"infra/monoleaf_status_prefs.h").read_text()
policy=(render/"epd_content_policy.cc").read_text()
worker=(root/"ui/common/drawing/adapter/epdiy/epd_refresh.cc").read_text()
reader=(root/"business/reader/book_reader_prefs.cc").read_text()
config=(root/"sysmgmt/storage/user_config.cc").read_text()
board=(root/"boards/metalio-e-ink4-plus/config.h").read_text()
assert 'settings.GetInt(kUiAntialiasKey, 1)' in pref
assert 'MonoleafUiAntialias() ? EpdContentRole::ApplicationImage : EpdContentRole::Monochrome' in policy
assert 'const bool preserve = binary || argb || task->type == LV_DRAW_TASK_TYPE_LAYER || GrayRole(role);' in policy
assert "if (MonoleafUiAntialias())" in policy
assert all(x in reader for x in ('d153q_rnvs','s_aa = BOARD_READER_AA_DEFAULT;', 'writer.SetInt("aa_strength", BOARD_READER_AA_STRENGTH_DEFAULT)'))
assert all(x in config for x in ('d153q_read','d153q_screen','HasKey(field, "aa_strength")'))
assert not re.search(r'MonoleafSetUiAntialias\(false\)|s_aa = 0;', config)
assert 'saved = static_cast<int>(EpdRefreshProfile::Clear);' in worker
assert 'const bool complete_waveform = full || state_unknown || (clean && mode == MODE_GC16);' in worker
assert 'epd_refresh_route::Select(promote || reset_gray, analysis.writes_gray,' in worker
assert 'changed || promote || reset_gray || screen_change || turn ||\n                                                     equalize_black' in worker
assert config.index("if (write && !WriteJson") < config.index("MonoleafMarkDefaultsApplied(MonoleafDisplayDefaultsKey(reading))")
assert 'EpdAnalyzeChanges(hl->back_fb, hl->front_fb, fb_bytes).writes_gray' in worker
assert 'epd_hl_update_screen_from_white(hl, MODE_GC16, 25)' in worker
assert 'MODE_EQUALIZE_BLACK' in worker

with tempfile.TemporaryDirectory() as temp:
    temp=Path(temp)
    f=temp/"infra/storage/settings.h"
    f.parent.mkdir(parents=True)
    f.write_text(r'''
#pragma once
#include <map>
#include <string>
class Settings {
    std::string ns_;
public:
    inline static std::map<std::string,int> data;
    inline static bool fail_ui_write=false;
    Settings(const char* ns, bool=false):ns_(ns){}
    std::string GetString(const char*) {return {};}
    void SetString(const char*,const std::string&) {}
    int GetInt(const char* key,int fallback=0) {
        auto it=data.find(ns_+"/"+key);
        return it==data.end()?fallback:it->second;
    }
    bool SetInt(const char* key,int value) {
        if (fail_ui_write && std::string(key)=="ui_aa") return false;
        data[ns_+"/"+key]=value;return true;
    }
    bool Commit() {return true;}
};
''')
    test=temp/"quality.cc"
    test.write_text(r'''
#include "infra/monoleaf_status_prefs.h"
#include "epd_refresh_route.h"
#include "quick_action_glyphs.h"
#include <cassert>
#include <cstdio>
#include <vector>
using namespace epd_refresh_route;
int main() {
    assert(MonoleafUiAntialias()); // fresh device
    MonoleafSetUiAntialias(false); // simulate previous binary test build
    monoleaf_status_detail::ui_antialias.store(-1);
    assert(!MonoleafUiAntialias());
    Settings::fail_ui_write=true;
    MonoleafRestoreUiQuality();
    assert(MonoleafUiAntialias() && MonoleafDefaultsPending("d153q_uiaa"));
    Settings::fail_ui_write=false;
    MonoleafRestoreUiQuality();
    assert(MonoleafUiAntialias() && Settings::data.at("monoleaf/ui_aa")==1);
    assert(!MonoleafDefaultsPending("d153q_uiaa"));
    MonoleafSetUiAntialias(false); // deliberate opt-out after migration
    monoleaf_status_detail::ui_antialias.store(-1);
    MonoleafRestoreUiQuality();
    assert(!MonoleafUiAntialias());
    for (bool reset:{false,true}) for (bool grey:{false,true}) for(bool effect:{false,true}) {
        assert(Select(reset,grey,effect)==(reset?Drive::Gc:(grey||effect?Drive::Gl:Drive::Du)));
    }
    // Real native icon masks: both polarities must retain opaque strokes and
    // antialiased edge coverage; no scaling or 1-bit threshold is required.
    for(int size:{24,30,42,56}) for(int g=0;g<7;++g) {
        std::vector<uint8_t> mask(size*size);
        quick_action_glyphs::Rasterize(static_cast<quick_action_glyphs::Glyph>(g),size,size,mask.data());
        int ink=0,paper=0,edge=0;
        for(auto a:mask) {ink+=a==255;paper+=a==0;edge+=a>0&&a<255;}
        assert(ink>size*size/30 && paper>size*size/5 && edge>size/2);
    }
    puts("PASS restored AA once, respects user's later choice; exhaustive route flags and native icon coverage");
}
''')
    exe=temp/"quality"
    flags=["g++","-std=c++17","-O2","-Wall","-Wextra","-Werror","-I",str(temp),"-I",str(root),"-I",str(render)]
    subprocess.run(flags+[str(test),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)

    if upstream:
        upstream=upstream.resolve()
        h=upstream/"main/ui/common/drawing/rendering/epd_prepare.h"
        gamma=re.search(r"BOARD_DISPLAY_GRAY_GAMMA\s+(\S+)",board).group(1)
        (temp/"config.h").write_text("#pragma once\n#define BOARD_DISPLAY_GRAY_GAMMA "+gamma+"\n")
        t=temp/"pixels.cc"
        t.write_text('#include "'+str(h)+'"\n'+r'''
#include "epd_refresh_route.h"
#include "quick_action_glyphs.h"
#include <cassert>
#include <cstdio>
#include <vector>
using namespace epd_refresh_route;
int main(){
    // All old/new nibble transitions, aligned and unaligned frame buffers.
    for(unsigned a=0;a<16;++a) for(unsigned b=0;b<16;++b) for(unsigned offset:{0u,1u}){
        alignas(4) uint8_t old[9]={},now[9]={};
        for(unsigned i=offset;i<offset+8;++i){old[i]=a|(a<<4);now[i]=b|(b<<4);}
        auto d=EpdAnalyzeChanges(old+offset,now+offset,8);
        auto route=Classify(old+offset,now+offset,8,EpdAnalyzeChanges);
        assert(route.changed==(d.changed!=0) && route.binary==d.binary && route.writes_gray==d.writes_gray);
        assert(d.changed==(a==b?0:16));
        assert(d.writes_gray==(a!=b&&b!=0&&b!=15));
        assert(Select(false,d.writes_gray)==(d.writes_gray?Drive::Gl:Drive::Du));
    }
    alignas(4) uint8_t old[]={0x38,0x9a,0x0f,0xf0},now[]={0x38,0x9a,0xf0,0x0f};
    auto d=EpdAnalyzeChanges(old,now,4);
    assert(!d.binary && !d.writes_gray && d.changed==4);
    assert(Select(false,d.writes_gray)==Drive::Du); // unchanged grey art/text
    now[3]=0x07;
    assert(Select(false,EpdAnalyzeChanges(old,now,4).writes_gray)==Drive::Gl);
    assert(Select(true,false)==Drive::Gc); // clear even without grey delta
    // Changes before, on and after block boundaries, including an odd final byte.
    std::vector<uint8_t> a(412080,255),b=a;
    for(size_t n:{0u,1u,4095u,4096u,4097u,8193u,412080u}){
        for(size_t i:{0u,4095u,4096u,8192u,412079u}){
            for(unsigned v:{0xff,0xf0,0x34}){
                b[i]=v;
                auto ref=EpdAnalyzeChanges(a.data(),b.data(),n);
                size_t scanned=0;
                auto flags=Classify(a.data(),b.data(),n,[&](auto x,auto y,size_t count){
                    scanned+=count;
                    return EpdAnalyzeChanges(x,y,count);
                });
                assert(flags.changed==(ref.changed!=0) && flags.binary==ref.binary && flags.writes_gray==ref.writes_gray);
                assert(scanned==(ref.writes_gray?std::min(n,(i/4096+1)*4096):n));
                b[i]=255;
            }
        }
    }
    a[0]=b[0]=0x73; b[4096]=0; b.back()=0x60;
    assert(Classify(a.data(),b.data(),a.size(),EpdAnalyzeChanges).writes_gray);
    b.back()=255;
    auto mixed=Classify(a.data(),b.data(),a.size(),EpdAnalyzeChanges);
    assert(!mixed.binary && mixed.changed && !mixed.writes_gray);
    // Render real native A8 paths through the production L8->4bpp blitter.
    // Verify light/dark UI contrast, the intermediate grey levels, and guard bytes.
    constexpr int w=42,hgt=42;
    for(int g=0;g<7;++g) for(bool dark:{false,true}) {
        std::vector<uint8_t> mask(w*hgt), l8(w*hgt), frame(w*hgt/2+16,0xa5);
        quick_action_glyphs::Rasterize(static_cast<quick_action_glyphs::Glyph>(g),w,w,mask.data());
        for(int i=0;i<w*hgt;++i)l8[i]=dark?mask[i]:255-mask[i];
        EpdBlitL8(frame.data()+8,l8.data(),w,0,0,0,0,w-1,hgt-1,w,hgt,0,0,1,0,0,1);
        int edge=0,fg=0,bg=0;
        for(int i=0;i<w*hgt;++i){
            unsigned v=(frame[8+i/2]>>(4*(i&1)))&15;
            assert(v==EpdL8Gray(l8[i]));
            edge+=v>0&&v<15;fg+=v==(dark?15:0);bg+=v==(dark?0:15);
        }
        assert(edge>w/2 && fg>w*hgt/30 && bg>w*hgt/5);
        for(int i=0;i<8;++i)assert(frame[i]==0xa5&&frame[8+w*hgt/2+i]==0xa5);
        std::vector<uint8_t> background(w*hgt/2,dark?0:255);
        auto pixels=EpdAnalyzeChanges(background.data(),frame.data()+8,background.size());
        assert(pixels.writes_gray && Select(false,pixels.writes_gray)==Drive::Gl);
    }
    puts("PASS real upstream change analyzer (512 transitions) and native L8 blit: grey edges retained in both themes");
}
''')
        exe=temp/"pixels"
        subprocess.run(flags+[str(t),"-o",str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
