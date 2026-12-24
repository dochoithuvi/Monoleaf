"""Italic and bold words of an EPUB: tags, CSS, the page file and the drawing, compiled and run on the host.

The text itself, and with it every page and saved position, must be the same with and without styles.
"""
from pathlib import Path
import shutil
import subprocess
import tempfile

main = Path(__file__).resolve().parents[1] / "overlay/main"
reader = main / "business/reader"
stubs = {
    "config.h": "#define BOARD_READER_AA_STRENGTH_DEFAULT 2\n#define BOARD_READER_LINE_SPACING_PERCENT 50\n#define BOARD_READER_PARA_GAP_DEFAULT 0\n",
    "book_read_error.h": "#pragma once\nenum class BookReadError{kNone,kInvalidData,kFileIo,kNoMemory,kCancelled};\n",
    "lvgl.h": r"""#pragma once
#include <cstdint>
#include <cstddef>
using lv_coord_t=int32_t;
struct lv_font_t;
struct lv_font_glyph_dsc_t{const lv_font_t* resolved_font=nullptr;uint16_t adv_w=0,box_w=0,box_h=0;int16_t ofs_x=0,ofs_y=0;uint32_t cp=0;};
struct lv_draw_buf_t{struct{uint32_t w,h,stride;int cf;}header;uint32_t data_size;uint8_t* data;};
struct lv_font_t{int line_height,base_line;bool(*dsc)(const lv_font_t*,lv_font_glyph_dsc_t*,uint32_t);const void*(*bitmap)(lv_font_glyph_dsc_t*,lv_draw_buf_t*);void(*release_glyph)(const lv_font_t*,lv_font_glyph_dsc_t*);};
constexpr int LV_COLOR_FORMAT_A8=1;
inline void lv_draw_buf_init(lv_draw_buf_t* b,uint32_t w,uint32_t h,int cf,uint32_t s,void* d,uint32_t n){*b={{w,h,s,cf},n,static_cast<uint8_t*>(d)};}
inline uint32_t lv_draw_buf_width_to_stride(uint32_t w,int){return (w+3)&~3u;}
inline bool lv_font_get_glyph_dsc(const lv_font_t* f,lv_font_glyph_dsc_t* d,uint32_t c,uint32_t){return f->dsc(f,d,c);}
inline uint16_t lv_font_get_glyph_width(const lv_font_t* f,uint32_t c,uint32_t){lv_font_glyph_dsc_t d;return f->dsc(f,&d,c)?d.adv_w:0;}
inline const void* lv_font_get_glyph_bitmap(lv_font_glyph_dsc_t* d,lv_draw_buf_t* b){return d->resolved_font->bitmap(d,b);}
""",
    "infra/image/image_decode.h": "#pragma once\n#include <vector>\n#include <cstdint>\nstruct RasterImage{std::vector<uint8_t> pixels;uint16_t width=0,height=0;void Reset(){pixels.clear();width=height=0;}void BindDsc(){}};\n",
    "infra/diagnostics/firmware_memory.h": "#pragma once\n#include <mutex>\ninline std::mutex firmware_internal_budget_mutex;struct FirmwareMemoryDemand{explicit FirmwareMemoryDemand(size_t){}~FirmwareMemoryDemand(){}};inline bool FirmwarePsramCanAllocate(size_t){return true;}\n",
    "esp_heap_caps.h": "#pragma once\n#include <cstdlib>\n#define MALLOC_CAP_SPIRAM 1\n#define MALLOC_CAP_8BIT 2\n#define MALLOC_CAP_INTERNAL 4\ninline void* heap_caps_malloc(size_t n,int){return malloc(n);}inline size_t heap_caps_get_free_size(int){return 1<<20;}\n",
    "esp_log.h": "#pragma once\n#define ESP_LOGW(...) ((void)0)\n",
    "text_encoding.h": r"""#pragma once
#include <cstddef>
#include <cstdint>
inline size_t Utf8Next(const uint8_t* p,size_t n,uint32_t* cp){if(!n)return 0;size_t k=*p<0x80?1:*p<0xE0?2:*p<0xF0?3:4;if(k>n)return 0;uint32_t c=k==1?*p:*p&(0x7F>>k);for(size_t i=1;i<k;++i)c=c<<6|(p[i]&63);*cp=c;return k;}
""",
    "reader_page_render.h": "#pragma once\n#include \"lvgl.h\"\n#include \"reader_types.h\"\n#include \"text_spacing.h\"\ninline int ParaIndentPadPx(const lv_font_t*,int){return 0;}\n",
    "page_text_raster.h": r"""#pragma once
#include <atomic>
#include "lvgl.h"
#include "reader_types.h"
uint8_t ReadingBackgroundPixel(int,int,int,int,int);
bool RasterPageTextToL8(const Page&,const lv_font_t*,int,lv_coord_t,int,int,int,RasterImage&,bool=false,std::vector<int>* =nullptr,const TextStyle& ={},const std::atomic<bool>* =nullptr);
bool RasterPageVerticalTextToL8(const Page&,const lv_font_t*,int,lv_coord_t,int,int,int,RasterImage&,bool=false,bool=false,const TextStyle& ={},const std::atomic<bool>* =nullptr);
int EstimatePageTextHeight(const Page&,const lv_font_t*,int,lv_coord_t,int,int=-1);
bool PageIsTextOnly(const Page&);
""",
}
program = r"""
#include "html_content.h"
#include "page_text_raster.h"
#include <cassert>
#include <cstring>
#include <iostream>
#include <map>
using text_styles::Sheets;
struct Book{std::string text;std::vector<uint8_t> style;std::vector<ContentBlock> blocks;};
// `feed` is the size of the parts the chapter arrives in.
static Book Read(const std::string& html,const Sheets* sheets,size_t feed=2048){
    Book b;HtmlBlockParser p("OPS/text",[&](ContentBlock&& c){
        std::vector<uint8_t> s(c.text.size(),0);uint32_t last=0;
        for(size_t i=0;i<c.styles.size();++i){assert(i==0||c.styles[i].begin>=last);last=c.styles[i].begin;for(size_t k=last;k<s.size();++k)s[k]=c.styles[i].style;}
        b.text+=c.text;b.style.insert(b.style.end(),s.begin(),s.end());if(!c.continues){b.text+='|';b.style.push_back(0);}b.blocks.push_back(std::move(c));return true;},{},sheets);
    for(size_t i=0;i<html.size();i+=feed)assert(p.Feed(reinterpret_cast<const uint8_t*>(html.data())+i,std::min(feed,html.size()-i)));
    assert(p.Finish());return b;}
// The words of one style, each closed by a dot.
static std::string Words(const std::string& body,const Sheets& sheets,uint8_t style,const std::string& head=""){
    const std::string html="<html><head><title>x</title>"+head+"</head><body>"+body+"</body></html>";
    const Book b=Read(html,&sheets),plain=Read(html,nullptr),slow=Read(html,&sheets,1);
    assert(b.text==plain.text&&b.text==slow.text&&b.style==slow.style);
    for(auto& c:plain.blocks)assert(c.styles.empty());
    std::string out;for(size_t i=0;i<b.text.size();++i){if(b.style[i]==style)out+=b.text[i];else if(!out.empty()&&out.back()!='.')out+='.';}return out;}
static lv_font_t Font(){return {24,6,[](const lv_font_t* f,lv_font_glyph_dsc_t* d,uint32_t c){*d={f,12,uint16_t(c==' '?0:8),uint16_t(c==' '?0:16),2,int16_t(c=='p'?-4:0),c};return true;},
    [](lv_font_glyph_dsc_t* d,lv_draw_buf_t* b)->const void*{for(int y=0;y<d->box_h;++y)std::memset(b->data+y*b->header.stride,255,d->box_w);return b;},nullptr};}
static RasterImage Draw(const std::string& text,std::vector<TextStyleRun> runs,bool aa,int width){
    static const lv_font_t font=Font();Page page;PageItem item;item.text=text;item.styles=std::move(runs);page.items.push_back(item);
    RasterImage out;TextStyle style;style.justify=false;assert(RasterPageTextToL8(page,&font,50,0,width,200,0,out,aa,nullptr,style));return out;}
static std::pair<int,int> Ink(const RasterImage& i,int y){int a=-1,b=-1;for(int x=0;x<i.width;++x)if(i.pixels[y*i.width+x]<128){if(a<0)a=x;b=x;}return {a,b};}
int main(){
    const Sheets none;
    assert(Words("<p>He <i>said</i> it <em>is</em> <b>so</b>.</p>",none,kTextItalic)=="said.is.");
    assert(Words("<p>He <i>said</i> it <strong>is</strong> <b>so</b>.</p>",none,kTextBold)=="is.so.");
    assert(Words("<p><b>a <i>bc</i> d</b></p>",none,kTextItalic|kTextBold)=="bc.");
    // Entities, letters of several bytes, a tag inside a word, and an italic paragraph that goes on.
    assert(Words("<p><i>&ldquo;Đi&#8221;</i> th<em>ô</em>i</p><p>x</p>",none,kTextItalic)=="&ldquo;Đi\u201d.ô.");
    assert(Words("<p><i>one<br/>two</i> three</p>",none,kTextItalic)=="one\ntwo.");
    // An end tag that is missing or does not belong anywhere changes nothing after the paragraph.
    assert(Words("<p>a <i>b<p>c</i> d</p>",none,kTextItalic).find('d')==std::string::npos);
    assert(Words("<p>a</i></b> <i>b</i> c</p><p>d</p>",none,kTextItalic)=="b.");
    assert(Words("<p><i>a <img src=\"q.png\"/> b</i> c</p>",none,kTextItalic)=="a.b.");
    // CSS, as Calibre and the publishers write it.
    Sheets css;css["OPS/styles/book.css"].Parse(R"(@charset "utf-8"; @import url(x.css);
        @font-face { font-family: "X"; font-style: italic; font-weight: bold }
        /* .plain { font-style: italic } */ @media print { .plain { font-style: italic } }
        .italic, span.oblique { FONT-STYLE: Italic !important; color: red } .w7{font-weight:700} .w4{font-weight:400}
        i.normal { font-style: normal } .Case{font-style:italic} p.letter{font-style:italic;font-weight:bold}
        div .deep { font-style: italic } h1 > .deep { font-style: italic } .broken { font-style: italic)");
    const std::string link="<link rel=\"stylesheet\" type=\"text/css\" href=\"../styles/book.css\"/>";
    assert(Words("<p>a <span class=\"calibre1 italic\">b</span> <span class=\"oblique\">c</span> <span class=\"plain deep\">d</span></p>",css,kTextItalic,link)=="b.c.");
    assert(Words("<p>a <span class=\"italic\">b</span></p>",css,kTextItalic)=="");  // the sheet is not linked here
    assert(Words("<p>a <i class=\"normal\">b</i> <span class=\"case\">c</span> <span class=\"Case\">d</span></p>",css,kTextItalic,link)=="d.");
    assert(Words("<p><span class=\"w7\">a <span class=\"w4\">b</span> c</span></p>",css,kTextBold,link)=="a . c.");
    assert(Words("<p class=\"letter\">a <span>b</span></p><p>c</p>",css,kTextBold|kTextItalic,link)=="a b.");
    assert(Words("<p>a <span style=\"color:red; font-style : italic\">b</span> <q class=\"own\">c</q></p>",none,kTextItalic,"<style type=\"text/css\">.own{font-style:italic}</style>")=="b.c.");
    // A paragraph longer than one block: no style is lost where it is cut.
    std::string body="<p>start <i>";for(int i=0;i<4000;++i)body+="word"+std::to_string(i)+" ";body+="</i>end</p>";
    const Book longer=Read(body,&none);assert(longer.blocks.size()>2);
    const size_t from=longer.text.find("word0"),to=longer.text.find("end|");
    for(size_t i=0;i<longer.text.size();++i)assert((longer.style[i]==kTextItalic)==(i>=from&&i<to));
    // A line of a page takes its part of the block.
    const std::vector<TextStyleRun> runs={{5,1},{9,0},{20,2}};
    const auto cut=[&](uint32_t a,uint32_t n){std::string s;for(auto& r:text_styles::Cut(runs,a,n))s+=std::to_string(r.begin)+":"+std::to_string(r.style)+" ";return s;};
    assert(cut(0,5)==""&&cut(0,6)=="5:1 "&&cut(6,2)=="0:1 "&&cut(6,10)=="0:1 3:0 "&&cut(9,11)==""&&cut(5,30)=="0:1 4:0 15:2 "&&cut(40,3)=="0:2 ");
    // Drawing. Without styles nothing changes; an italic letter leans, a bold one is wider; the next letter stays.
    for(bool aa:{false,true}){
        const auto plain=Draw("HHH",{},aa,60),italic=Draw("HHH",{{1,1},{2,0}},aa,60),bold=Draw("HHH",{{1,2},{2,0}},aa,60);
        int base=0;for(int y=0;y<plain.height;++y)if(Ink(plain,y).first>=0)base=y;
        const auto one=Draw(" H ",{},aa,60),lean=Draw(" H ",{{0,1}},aa,60),fat=Draw(" H ",{{0,2}},aa,60);
        assert(Ink(one,base)==Ink(lean,base));
        const auto top=Ink(one,base-15),leaned=Ink(lean,base-15);
        assert(leaned.first-top.first>=2&&leaned.first-top.first<=4&&leaned.second-top.second==leaned.first-top.first);
        assert(Ink(fat,base).first==Ink(one,base).first&&Ink(fat,base).second==Ink(one,base).second+1);
        for(int y=0;y<plain.height;++y)for(int x=0;x<13;++x)assert(plain.pixels[y*60+x]==italic.pixels[y*60+x]&&plain.pixels[y*60+x]==bold.pixels[y*60+x]);
        for(int y=0;y<plain.height;++y)for(int x=32;x<60;++x)assert(plain.pixels[y*60+x]==italic.pixels[y*60+x]&&plain.pixels[y*60+x]==bold.pixels[y*60+x]);
        // At the end of a full line the letter stays inside the page, whole; a tail at the start of a line too.
        const auto edge=Draw("HH",{{0,1}},aa,22);assert(edge.width==22);
        const auto tip=Ink(edge,base-15);assert(tip.second<=21&&tip.second-Ink(lean,base-15).second+Ink(lean,base-15).first>=0);
        Draw("p",{{0,3}},aa,10);
    }
    std::cout<<"PASS italic and bold: tags, CSS, long paragraphs, lines, and drawing at the same advance\n";
}
"""
with tempfile.TemporaryDirectory() as folder:
    folder = Path(folder)
    for name, text in stubs.items():
        (folder / name).parent.mkdir(parents=True, exist_ok=True)
        (folder / name).write_text(text)
    for name in ("html_content.h", "html_content.cc", "reader_types.h", "monoleaf_text_styles.h", "vertical_text.h",
                 "text_spacing.h", "page_text_raster.cc"):
        shutil.copy(reader / name, folder / name)
    shutil.copy(main / "infra/mono_ink.h", folder / "infra/mono_ink.h")
    (folder / "test.cc").write_text(program)
    subprocess.run(["g++", "-std=c++17", "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-Wall",
                    "-Wextra", "-I", str(folder), *(str(folder / n) for n in ("test.cc", "html_content.cc", "page_text_raster.cc")),
                    "-o", str(folder / "test")], check=True)
    subprocess.run([str(folder / "test")], check=True)

# The page file keeps the runs, and only the pages of a book ask for them.
store = (reader / "book_disk_cache.cc").read_text()
assert store.count("sizeof(TextStyleRun), rec.styles, fp_) != rec.styles") == 2
session = (reader / "book_session.cc").read_text()
assert session.count("anchors, cancelled, true)") == 1 and "text_styles::Cut(*styles, source_begin, line.size())" in session
