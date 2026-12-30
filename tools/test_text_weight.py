"""The Weight setting of the reading text, and the sliders it came with. Compiled and run on the host.

Every page and line stays where it is: only the letters get more ink. No claim about time or looks on the device.
"""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
main = root / "overlay/main"
reader = main / "business/reader"
scope = {"__file__": __file__}
exec((root / "tools/test_text_styles.py").read_text().split('program = r"""')[0], scope)
stubs = scope["stubs"]
stubs["esp_heap_caps.h"] = """#pragma once
#include <cstdlib>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_INTERNAL 4
inline size_t refuse=0,asked=0;
inline void* heap_caps_malloc(size_t n,int){asked+=n==12*1024;return n==refuse?nullptr:malloc(n);}inline void heap_caps_free(void* p){free(p);}
inline size_t heap_caps_get_free_size(int){return 1<<30;}
"""
program = r"""
#include "page_text_raster.h"
#include "esp_heap_caps.h"
#include <cassert>
#include <cstring>
#include <iostream>
static int scale=1;
// Letters of a stem and two bars with a grey edge: an E. The 'p' hangs below the line, the 'j' starts before its place.
static bool Glyph(const lv_font_t* f,lv_font_glyph_dsc_t* d,uint32_t c){
    const bool space=c==' ';
    *d={f,uint16_t((space?6:12)*scale),uint16_t(space?0:9*scale),uint16_t(space?0:16*scale),int16_t(c=='j'?-2*scale:scale),int16_t(c=='p'?-5*scale:0),c};return true;}
static const void* Bitmap(lv_font_glyph_dsc_t* d,lv_draw_buf_t* b){
    for(int y=0;y<d->box_h;++y)for(int x=0;x<d->box_w;++x){
        const int row=y/scale,col=x/scale;const bool ink=col<3||row<2||row>13;
        b->data[y*b->header.stride+x]=ink?(x==d->box_w-1||y==d->box_h-1?120:255):0;}
    return b;}
static RasterImage Draw(const std::string& text,int weight,bool aa,int width,std::vector<TextStyleRun> runs={},bool justify=true){
    static lv_font_t font;font={26*scale,6*scale,Glyph,Bitmap,nullptr};
    Page page;for(int i=0;i<2;++i){PageItem item;item.text=text;item.styles=runs;page.items.push_back(item);}
    RasterImage out;TextStyle style;style.justify=justify;style.weight=weight;
    assert(RasterPageTextToL8(page,&font,50,0,width,900,0,out,aa,nullptr,style));return out;}
static long Ink(const RasterImage& i){long n=0;for(auto p:i.pixels)n+=255-p;return n;}
static std::pair<int,int> Rows(const RasterImage& i){int a=-1,b=-1;for(int y=0;y<i.height;++y)for(int x=0;x<i.width;++x)if(i.pixels[y*i.width+x]<128){if(a<0)a=y;b=y;}return {a,b};}
int main(){
    const std::string words="HEp jam Ej pE Hp and the last p";
    for(scale=1;scale<=2;++scale)for(bool aa:{true,false}){
        const auto normal=Draw(words,0,aa,170*scale);
        // Without memory for it the letters are drawn as they are; at 0 none is asked for.
        if(scale==1&&aa){assert(asked==0);refuse=12*1024;assert(Draw(words,3,aa,170*scale).pixels==normal.pixels&&asked>0);refuse=0;}
        assert(Draw(words,-4,aa,170*scale).pixels==normal.pixels);
        long before=Ink(normal);
        for(int weight=1;weight<=kReaderWeightMax;++weight){
            const auto bold=Draw(words,weight,aa,170*scale);
            // The same page: size, and every line within a pixel or two of its place.
            assert(bold.width==normal.width&&bold.height==normal.height);
            const auto a=Rows(normal),b=Rows(bold);assert(std::abs(a.first-b.first)<=scale&&std::abs(a.second-b.second)<=2*scale);
            // Each step adds ink; black and white stays black and white.
            const long now=Ink(bold);assert(now>=before&&(!aa||now>before));before=now;
            if(!aa)for(auto p:bold.pixels)assert(p==0||p==255);
        }
        assert(before>Ink(normal)*11/10);
        assert(Draw(words,99,aa,170*scale).pixels==Draw(words,kReaderWeightMax,aa,170*scale).pixels);
        // The first and the last letter of a line stay whole on a page that ends where they do, also bold and leaning.
        for(int weight:{1,6})for(uint8_t s:{0,1,2,3}){
            const auto edge=Draw("EE",weight,aa,23*scale,{{0,s}},false);assert(edge.width==23*scale);
            const auto wide=Draw(" EE ",weight,aa,60*scale,{{0,s}},false);
            if(s==0)assert(Ink(edge)==Ink(wide));
            // A letter that starts left of its place is cut by the page as it was before, not more.
            assert(Ink(Draw("j",weight,aa,40*scale,{{0,s}},false))>=Ink(Draw("j",0,aa,40*scale,{{0,s}},false)));
        }
    }
    std::cout<<"PASS text weight: same page, more ink with every step, off is untouched, nothing leaves the page\n";
}
"""
with tempfile.TemporaryDirectory() as folder:
    folder = Path(folder)
    for name, text in stubs.items():
        (folder / name).parent.mkdir(parents=True, exist_ok=True)
        (folder / name).write_text(text)
    for name in ("reader_types.h", "monoleaf_word_hints.h", "monoleaf_text_styles.h", "vertical_text.h", "bengali_letters.h", "reader_letters.h", "text_spacing.h", "page_text_raster.cc"):
        shutil.copy(reader / name, folder / name)
    shutil.copy(main / "infra/mono_ink.h", folder / "infra/mono_ink.h")
    (folder / "test.cc").write_text(program)
    subprocess.run(["g++", "-std=c++17", "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-Wall",
                    "-Wextra", "-I", str(folder), str(folder / "test.cc"), str(folder / "page_text_raster.cc"),
                    "-o", str(folder / "test")], check=True)
    subprocess.run([str(folder / "test")], check=True)

# Off by default, stored like the other text settings, and part of every page that is drawn.
config = (main / "sysmgmt/storage/user_config.cc").read_text()
prefs = (reader / "book_reader_prefs.cc").read_text()
assert 'CFG_INT("reader", "text_weight", 0, 0, kReaderWeightMax)' in config
assert '"text_weight"' in prefs and "style.weight" in prefs
assert "work->style.weight = BookReaderPrefsTextValue(BookTextOption::Weight);" in (
    main / "ui/apps/book/reader/book_page_work.cc").read_text()

# The sliders: - and + are drawn at both ends of the range, and the knob keeps its distance from them.
sheet = (main / "ui/apps/book/settings/book_settings_sheet.cc").read_text()
quick = (main / "ui/common/widgets/screen_frontlight.cc").read_text()
light = (main / "ui/apps/settings/settings_frontlight_tab.cc").read_text()
enable = sheet.split("static void StepButtonEnable(", 1)[1].split("\n}\n", 1)[0]
bounds = sheet.split("static void UpdateNumericBounds(", 1)[1].split("\n}\n", 1)[0]
for part in (enable, bounds):
    assert "StepGlyphColor(button" in part and "UiColorForeground());" in part.split("StepGlyphColor(", 1)[1]
    assert "enabled ? 2 : 1" in part or "enabled?2:1" in part
row = sheet.split("static void AtelierSlider(lv_obj_t* body", 1)[1].split("\n}\n", 1)[0]
assert "const int inset=button_w+gap+track_h/2+knob_pad;" in row and "width-left-2*inset" in row
assert re.search(r"left=stacked\?0:caption_w\+value_w\+gap;", row), "the buttons are one on each side of the track"
assert "step_x+step_w+gap+track_h/2+KnobPad(track_h)" in quick and "plus_x-slider_x-gap-track_h/2-KnobPad(track_h)" in quick
assert "kSettingsBrightnessSliderGap + kScreenProgressKnobSize / 2" in light
for name in ("OnProfileClicked", "OnFullRefreshCountClicked", "EpdSetRefreshProfile", "EpdSetFullRefreshCount"):
    assert name not in light, "Refresh is on the Display page only"
print("PASS sliders: the minus sign stays, and the knob does not touch the buttons")
