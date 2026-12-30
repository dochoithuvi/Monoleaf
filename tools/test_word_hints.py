"""Word hints: the list in its file, the words that get one, and where they are drawn. Compiled and run on the host.

Off, a page must be what it was: the same lines, the same pixels. No claim about time or looks on the device.
"""
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / "tools"))
from build_word_hints import pack, unpack  # noqa: E402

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
inline void* heap_caps_malloc(size_t n,int){return malloc(n);}inline void heap_caps_free(void* p){free(p);}
inline size_t heap_caps_get_free_size(int){return 1<<30;}
"""

# The little MessagePack reader of the builder.
assert unpack(bytes([0x93, 0x81, 0xA1, 0x61, 0x05, 0x90, 0x92, 0xD9, 0x03]) + b"the" + b"\xa2of") == [{"a": 5}, [], ["the", "of"]]

words = {"gaunt": ("thin", 2), "bleak": ("gloomy, bare", 3), "gnarled": ("twisted", 1), "grace": ("elegance", 3 | 0x80),
         "scowl": ("frown", 2), "dire": ("dreadful, bad", 3), "scowling": ("frown", 2), "ling": ("a fish", 1), "o'er": ("over", 1), "well-worn": ("old", 2), "steady": ("firm", 4)}
many = {f"w{a}{b}{c}": (f"text {a}{b}", 1 + len(a) % 3) for a in ("a", "bb", "ccc", "q") for b in "abcdefgh" for c in ("", "ed", "ing", "s")}
listed = pack({**words, **many}, "About this list")

program = r"""
#include "page_text_raster.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <map>
using namespace ml_hints;
static std::vector<uint8_t> Load(const char* path){
    std::vector<uint8_t> d;FILE* f=fopen(path,"rb");assert(f);uint8_t b[4096];size_t n;while((n=fread(b,1,sizeof b,f))>0)d.insert(d.end(),b,b+n);fclose(f);return d;}
// The letters of the book are blocks of 12 pixels, those of a hint of 6. `hinted`: the letters of hints, without spaces.
static int letters_asked=0;  // of the font of the hints
static bool Glyph(const lv_font_t* f,lv_font_glyph_dsc_t* d,uint32_t c){
    letters_asked+=f->line_height!=40;
    const int k=f->line_height>30?2:1;const bool space=c==' ';
    *d={f,uint16_t(6*k),uint16_t(space?0:5*k),uint16_t(space?0:8*k),0,0,c};return true;}
static std::string hinted;
static bool High(const lv_font_t* f,lv_font_glyph_dsc_t* d,uint32_t c){Glyph(f,d,c);if(d->box_h)d->box_h=32;return true;}
static const void* Bitmap(lv_font_glyph_dsc_t* d,lv_draw_buf_t* b){
    if(d->box_w==5)hinted+=char(d->cp);
    for(int y=0;y<d->box_h;++y)std::memset(b->data+y*b->header.stride,d->box_w==5?200:255,d->box_w);
    return b;}
static const lv_font_t book{40,8,Glyph,Bitmap,nullptr},small{16,3,Glyph,Bitmap,nullptr};
static PageItem Line(const std::string& text,bool para=false){
    PageItem i;i.text=text;i.para_indent=para;return i;}
static List list;
static RasterImage Draw(const Page& page,int amount,int width=600,int room=20,bool with=true,TextStyle style={}){
    style.justify=false;style.indent_chars=0;style.hints=amount;style.hint_room=room;hinted.clear();letters_asked=0;RasterImage out;
    assert(RasterPageTextToL8(page,&book,10,0,width,900,0,out,true,nullptr,style,nullptr,PageHints{with?&list:nullptr,&small}));return out;}
static std::string Hints(std::vector<PageItem> items,int amount=3,int width=600){
    Page p;p.items=std::move(items);Draw(p,amount,width);return hinted;}
int main(int argc,char** argv){
    assert(argc==3);const auto data=Load(argv[1]);assert(list.Open(data.data(),data.size()));
    // Every word is found with its own text, and nothing else is.
    FILE* f=fopen(argv[2],"r");char word[64],text[64];int rare,n=0;
    while(fscanf(f,"%63[^|]|%d|%63[^\n]\n",word,&rare,text)==3){Hint h;assert(list.Find(word,h)&&!strcmp(h.text,text)&&h.rare==(rare&127)&&h.name==(rare>127));++n;}
    fclose(f);assert(n==(int)list.Words()&&n>100);
    Hint h;for(const char* no:{"","a","wa","waa_","waaedx","zzz","gaun","gaunts","0","About this list"})assert(!list.Find(no,h));
    assert(!list.Find(std::string(300,'w'),h));
    Hint a,b;assert(list.Find("scowl",a)&&list.Find("scowling",b)&&a.id==b.id);
    // Cut or changed files are refused; without the sum at the end nothing is read outside of the bytes.
    for(size_t size=0;size<data.size();size+=size<64?1:97){std::vector<uint8_t> cut(data.begin(),data.begin()+size);List l;assert(!l.Open(cut.data(),cut.size()));}
    unsigned seed=7;
    for(int round=0;round<4000;++round){
        auto bad=data;for(int i=0;i<1+round%5;++i){seed=seed*1103515245+12345;bad[8+(seed>>8)%(round%2?60:bad.size()-8)]=uint8_t(seed>>20);}
        List l;assert(!l.Open(bad.data(),bad.size())||bad==data);
        const uint32_t sum=List::Sum(bad.data(),bad.size());
        for(int i=0;i<4;++i)bad[24+i]=uint8_t(sum>>(8*i));
        if(l.Open(bad.data(),bad.size()))for(const char* w:{"gaunt","waa","wqhing","zzz","bleak"}){Hint x;if(l.Find(w,x))assert(strlen(x.text)<bad.size());}
    }
    // Which books.
    assert(EnglishBook("en","Emma")&&EnglishBook("en-GB","Emma")&&EnglishBook("EN_us","Caf\u00e9")&&EnglishBook("eng","x")&&EnglishBook("","Emma")&&EnglishBook("und","\u201cEmma\u201d"));
    assert(!EnglishBook("vi","Emma")&&!EnglishBook("fr","Emma")&&!EnglishBook("enm","x")&&!EnglishBook("en","\u0110\u1ea5t r\u1eebng")&&!EnglishBook("","\u4e09\u4f53"));
    assert(EnglishText("It was the best of times, it was the worst of times, it was the age of wisdom"));
    assert(!EnglishText("Hom nay troi dep qua, chung ta di choi nhe cac ban than men")&&!EnglishText("H\u00f4m nay tr\u1eddi \u0111\u1eb9p the of and to")&&!EnglishText(""));
    // The room of the hints: nothing changes without them; with them there are fewer lines, and each has its room.
    for(int spacing:{0,10,60})for(int gap:{-1,0,7,48})for(int extent:{30,44,50,300,1100}){
        const auto old=MakeTextLineLayout(&book,extent,spacing,false,gap),off=MakeTextLineLayout(&book,extent,spacing,false,gap,0);
        const auto on=MakeTextLineLayout(&book,extent,spacing,false,gap,20);
        assert(old.count==off.count&&off.above==0&&on.count<=off.count);
        for(int row=0;row<on.count;++row){assert(on.TextOffset(row)>=20&&on.TextOffset(row)+on.line_height<=on.CellHeight(row));}
        for(int row=0;row<old.count;++row)assert(old.TextOffset(row)==std::max(0,(old.CellHeight(row)-old.line_height)/2));
    }
    {   // A wide gap between the lines has the room already.
        assert(MakeTextLineLayout(&book,1100,0,false,48,20).count==MakeTextLineLayout(&book,1100,0,false,48).count);
        int before=99;for(int gap=0;gap<=48;++gap){const int c=MakeTextLineLayout(&book,1100,0,false,gap,20).count;assert(c<=before);before=c;}
    }
    for(int height=21;height<100;++height)assert(HintRoom(height)<height&&HintSize(height)<height&&(HintFont(height)&0x7fff)==HintSize(height));

    // Which words. Rare enough, once on a page, not in names, titles, pieces of words or another language.
    assert(Hints({Line("the gaunt man",true)})=="thin");
    assert(Hints({Line("a gnarled gaunt bleak tree",true)},1)=="twisted"&&Hints({Line("a gnarled gaunt bleak tree",true)},2)=="twistedthin");
    // Most has the least rare words as well, and a setting of a build with one amount more is no less.
    assert(Hints({Line("a steady gaunt bleak tree",true)},2)=="thin"&&Hints({Line("a steady gaunt tree",true)},3)=="firmthin"&&Hints({Line("a steady gaunt tree",true)},4)=="firmthin"&&Hints({Line("a gaunt tree",true)},0)=="");
    assert(Hints({Line("a gaunt man, gaunt",true),Line("and gaunt")})=="thin");
    assert(Hints({Line("scowl and scowling",true)})=="frown");
    assert(Hints({Line("Gaunt men. Bleak trees",true)})=="thingloomy,bare"&&Hints({Line("the Gaunt men of GNARLED",true)})=="");
    assert(Hints({Line("to Mr. Gaunt and J. Bleak",true)})==""&&Hints({Line("a man. Gaunt",true)})=="thin");
    assert(Hints({Line("Grace fell",true)})==""&&Hints({Line("the grace",true)})=="elegance");
    assert(Hints({Line("Gaunt men")})=="");  // at the top of a page nobody knows what was before
    assert(Hints({Line("he left.",true),Line("Gaunt men")})=="thin"&&Hints({Line("he left",true),Line("Gaunt men")})=="");
    assert(Hints({Line("the scowl\u2019s well-worn o\u2019er gau\u00adnt",true)})=="frownoldoverthin");
    assert(Hints({Line("m\u1ed9t gaunt",true)})==""&&Hints({Line("caf\u00e9 gaunt",true)})=="thin");
    {auto cut=Line("the under-",true);cut.hyphenated=true;assert(Hints({cut,Line("ling sat")})=="");
     auto end=Line("a gaunt-",true);end.hyphenated=true;assert(Hints({end,Line("let bleak")})=="gloomy,bare");
     auto title=Line("The gaunt",true);title.chapter_title=true;assert(Hints({title})=="");}
    {Page p;p.items={Line("ling sat")};TextStyle s;s.hyphenation=true;Draw(p,3,600,20,true,s);assert(hinted=="");
     s.hyphenation=false;Draw(p,3,600,20,true,s);assert(hinted=="afish");}
    // Without room, level or list the page is what it was.
    Page page;page.items={Line("a gaunt man and a gnarled",true),Line("tree in the bleak wood"),Line("scowl gaunt bleak")};
    {const auto plain=Draw(page,0,600,0,false);assert(Draw(page,3,600,0).pixels==plain.pixels&&hinted.empty()&&plain.height<Draw(page,0).height);
     assert(Draw(page,0).pixels==Draw(page,3,600,20,false).pixels&&hinted.empty());}
    // Drawn above its word, in the room of its line: the letters of the book stay as they are.
    const auto none=Draw(page,0),with=Draw(page,3);assert(hinted=="thintwistedgloomy,barefrown"&&none.height==with.height);
    const auto layout=MakeTextLineLayout(&book,900,10,false,-1,20);
    int top=0;
    for(int row=0;row<3;++row){
        const int line=top+layout.TextOffset(row);
        for(int y=top;y<top+layout.CellHeight(row);++y)for(int x=0;x<600;++x){
            const size_t i=y*600+x;if(none.pixels[i]!=with.pixels[i])assert(y>=line-20&&y<line+16&&none.pixels[i]==255);}
        top+=layout.CellHeight(row);}
    // The middle of "thin" (4 letters of 6) is the middle of "gaunt" (letters 2-6 of 12).
    {int x0=999,x1=-1;for(int y=0;y<layout.TextOffset(0)+7;++y)for(int x=0;x<140;++x)if(with.pixels[y*600+x]!=none.pixels[y*600+x]){x0=std::min(x0,x);x1=std::max(x1,x);}
     assert(x0>=24&&x1<84&&std::abs((x0+x1)/2-54)<=2);}
    // Over the whole word, right above its letters (which begin 16 below the top of their line), a line with a peak; over no other word.
    {const int y=layout.TextOffset(0)+13;for(int x=0;x<600;++x){const bool over=x>=24&&x<84&&std::abs(x-54)>3;
        if(x<150&&std::abs(x-54)>3)assert((with.pixels[y*600+x]==0x50)==over);}
     assert(with.pixels[(y-4)*600+54]<=0x50&&with.pixels[y*600+54]==255);}
    {RasterImage black;TextStyle s;s.justify=false;s.indent_chars=0;s.hints=3;s.hint_room=20;hinted.clear();
     assert(RasterPageTextToL8(page,&book,10,0,600,900,0,black,false,nullptr,s,nullptr,PageHints{&list,&small}));
     assert(std::all_of(black.pixels.begin(),black.pixels.end(),[](uint8_t p){return p==0||p==255;})&&black.pixels[(layout.TextOffset(0)+13)*600+30]==0);}
    // Letters as high as their line: the hint stays below the row before, and the line over the word goes before it covers a letter.
    {TextStyle s;s.justify=false;s.indent_chars=0;s.hint_room=20;RasterImage a,b;s.hints=0;const lv_font_t high{40,8,High,Bitmap,nullptr};
     Page p;p.items={Line("xxxx",true),Line("a gaunt man")};p.items[0].text="he sat by.";p.items[1].para_indent=true;
     assert(RasterPageTextToL8(p,&high,0,0,600,900,0,a,true,nullptr,s,nullptr,PageHints{&list,&small}));s.hints=3;
     assert(RasterPageTextToL8(p,&high,0,0,600,900,0,b,true,nullptr,s,nullptr,PageHints{&list,&small}));
     const auto rows=MakeTextLineLayout(&high,900,0,false,-1,20);bool any=false;
     for(size_t i=0;i<a.pixels.size();++i)if(a.pixels[i]!=b.pixels[i]){any=true;const int y=int(i/600)-rows.CellHeight(0);assert(y>=0&&y<=rows.TextOffset(1)&&a.pixels[i]==255);}
     assert(any);}
    // At the edges of the page a hint stays on it; one without room is left out or shown without its second part.
    assert(Hints({Line("bleak",true)},3,72)=="gloomy,bare"&&Hints({Line("bleak",true)},3,60)=="gloomy"&&Hints({Line("bleak",true)},3,30)=="");
    assert(Hints({Line("bleak dire",true)})=="gloomy,baredreadful,bad"&&Hints({Line("bleak dire",true)},3,130)=="gloomy,baredreadful"&&
           Hints({Line("bleak dire",true)},3,120)=="gloomy,bare");
    // The width of a hint is looked at once: a page drawn again asks for the letters of a hint only to draw them.
    {Page p;p.items={Line("a waa wood",true)};Draw(p,3);const int first=letters_asked;Draw(p,3);const auto a=letters_asked;const auto again=Draw(p,3);
     assert(a<first&&letters_asked==a&&hinted=="textaa"&&again.pixels==Draw(p,3).pixels);
     // Another font of the hints has widths of its own.
     static const lv_font_t wide{32,3,Glyph,Bitmap,nullptr};TextStyle s;s.justify=false;s.indent_chars=0;s.hints=3;s.hint_room=20;RasterImage out;letters_asked=0;
     assert(RasterPageTextToL8(p,&book,10,0,600,900,0,out,true,nullptr,s,nullptr,PageHints{&list,&wide})&&letters_asked>a);}
    // The first rows alone, as above an open sheet, are the first rows of the whole page.
    for(size_t count=1;count<3;++count){Page part;part.items.assign(page.items.begin(),page.items.begin()+count);const auto p=Draw(part,3);
        assert(std::equal(p.pixels.begin(),p.pixels.end(),with.pixels.begin()));}
    {TextStyle s;const int all=PageItemsAbove(page,&book,10,0,900,50,-1,20),tight=PageItemsAbove(page,&book,10,0,900,50);assert(all==1&&tight==2);}
    // A finger finds the word under its hint.
    {TextStyle s;s.justify=false;s.indent_chars=0;s.hint_room=20;s.hints=3;TextWordHit hit;
     assert(TextWordAt(page,&book,10,0,600,900,50,5,hit,s)&&hit.word=="gaunt");
     assert(TextWordAt(page,&book,10,0,600,900,50,layout.TextOffset(0)+20,hit,s)&&hit.word=="gaunt");}
    std::cout<<"PASS word hints: list, words, places; off is untouched\n";
}
"""
card = r"""
#include "monoleaf_word_hints.h"
#include "monoleaf_font_store.h"
#include <esp_heap_caps.h>
#include <cassert>
#include <filesystem>
#include <iostream>
#include <thread>
#include <vector>
namespace fs=std::filesystem;using namespace ml_hints;
bool mounted=true,memory=true;std::string folder;
const char* DictionaryFolder(){return folder.c_str();}
static bool Has(int language,const char* word){Hint h;const auto list=UseList(language);return list&&list->Find(word,h);}
int main(int,char** argv){
    folder=argv[1];const std::string en=folder+"/"+kListFiles[0],vi=folder+"/"+kListFiles[1],good=argv[2],other=argv[3];
    // Nothing on the card: asked for once, until somebody looks again.
    LookForLists();assert(ListsOnCard()==0&&!UseList(0)&&!UseList(1));
    fs::copy_file(good,en);assert(!UseList(0)&&ListsOnCard()==0);LookForLists();assert(ListsOnCard()==1);
    // The one that is there stands in for the other. It is read once.
    allocations=0;assert(Has(0,"gaunt")&&Has(1,"gaunt")&&Has(0,"bleak")&&allocations==1);
    fs::copy_file(other,vi);LookForLists();assert(ListsOnCard()==3);
    assert(Has(1,"only")&&!Has(1,"gaunt")&&allocations==2&&Has(0,"gaunt")&&allocations==3);
    {   // A page that is being drawn keeps its list, whatever is chosen meanwhile.
        const auto list=UseList(0);assert(Has(1,"only"));DropList();Hint h;assert(list->Find("gaunt",h)&&std::string(h.text)=="thin");}
    // No card for a moment, no memory, a damaged or a cut file: no hints, and no crash.
    DropList();mounted=false;assert(!UseList(0));mounted=true;assert(Has(0,"gaunt"));
    DropList();memory=false;assert(!UseList(0)&&!UseList(1));memory=true;assert(!UseList(0));LookForLists();assert(Has(0,"gaunt"));
    DropList();fs::resize_file(en,fs::file_size(en)-1);LookForLists();assert(Has(0,"only")&&!Has(0,"gaunt"));
    DropList();fs::resize_file(en,10);fs::resize_file(vi,kMaxFileBytes+1);LookForLists();assert(!UseList(0));
    // Three languages: without the chosen one the first of the others, the same that the settings show as chosen.
    for(int chosen=0;chosen<kLists;++chosen)for(unsigned there=0;there<1u<<kLists;++there){
        for(int i=0;i<kLists;++i){fs::remove(folder+"/"+kListFiles[i]);if(there>>i&1)fs::copy_file(i==chosen?good:other,folder+"/"+kListFiles[i]);}
        DropList();LookForLists();assert(ListsOnCard()==there);const int shown=Shown(chosen,there);
        assert((shown==chosen)==(there==0||(there>>chosen&1)!=0)&&shown>=0&&shown<kLists&&(there==0||(there>>shown&1)!=0));
        assert(Has(chosen,"gaunt")==(shown==chosen&&there!=0)&&Has(chosen,"only")==(shown!=chosen));
        allocations=0;UseList(chosen);assert(allocations==0);}
    for(int i=0;i<kLists;++i)fs::remove(folder+"/"+kListFiles[i]);
    // Several tasks at once.
    fs::copy_file(good,en);fs::copy_file(other,vi);DropList();LookForLists();
    std::vector<std::thread> tasks;for(int i=0;i<4;++i)tasks.emplace_back([i]{for(int k=0;k<40;++k){const int l=(i+k)%2;assert(Has(l,l?"only":"gaunt"));if(k%7==0)LookForLists();if(k%11==0)DropList();}});
    for(auto& t:tasks)t.join();
    std::cout<<"PASS word hints: the lists on the card\n";
}
"""
card_stubs = {
    "esp_heap_caps.h": "#pragma once\n#include <atomic>\n#include <cstdlib>\n#define MALLOC_CAP_SPIRAM 1\n#define MALLOC_CAP_8BIT 2\n"
                       "inline std::atomic<int> allocations{0};\ninline void* heap_caps_malloc(size_t n,int){++allocations;return malloc(n);}\n"
                       "inline void heap_caps_free(void* p){free(p);}\n",
    "esp_log.h": "#pragma once\ntemplate<class... T> void Log(T...){}\n#define ESP_LOGI(tag,...) Log(tag,__VA_ARGS__)\n",
    "esp_timer.h": "#pragma once\n#include <cstdint>\ninline int64_t esp_timer_get_time(){return 0;}\n",
    "boards/common/storage/sd_access.h": "#pragma once\n#include <mutex>\nextern bool mounted;inline std::recursive_mutex sd;\n"
                                         "struct SdAccessTransaction{SdAccessTransaction(){sd.lock();}~SdAccessTransaction(){sd.unlock();}explicit operator bool()const{return mounted;}};\n",
    "business/reader/monoleaf_font_store.h": "#pragma once\nconst char* DictionaryFolder();\n",
    "monoleaf_font_store.h": "#pragma once\nconst char* DictionaryFolder();\n",
    "infra/diagnostics/firmware_memory.h": "#pragma once\n#include <mutex>\nextern bool memory;inline std::mutex firmware_psram_budget_mutex;\n"
                                           "inline bool FirmwarePsramCanAllocate(size_t){return memory;}\n",
}
with tempfile.TemporaryDirectory() as folder:
    folder = Path(folder)
    for name, text in card_stubs.items():
        (folder / name).parent.mkdir(parents=True, exist_ok=True)
        (folder / name).write_text(text)
    for name in ("monoleaf_word_hints.h", "monoleaf_word_hints.cc"):
        shutil.copy(reader / name, folder / name)
    (folder / "card").mkdir()
    (folder / "good").write_bytes(listed)
    (folder / "other").write_bytes(pack({"only": ("here", 1)}, "Another list"))
    (folder / "test.cc").write_text(card)
    subprocess.run(["g++", "-std=c++20", "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-Wall",
                    "-Wextra", "-Wno-ignored-attributes", "-pthread", "-I", str(folder), str(folder / "test.cc"),
                    str(folder / "monoleaf_word_hints.cc"), "-o", str(folder / "test")], check=True)
    subprocess.run([str(folder / "test"), str(folder / "card"), str(folder / "good"), str(folder / "other")], check=True)

# The settings: both are kept with the book settings, off at first, and in their range.
config = (main / "sysmgmt/storage/user_config.cc").read_text()
prefs = (reader / "book_reader_prefs.cc").read_text()
for key in ("word_hints", "hint_language"):
    assert config.count(f'"{key}"') == 1 and prefs.count(f'"{key}"') == 1, key
hints_h = (reader / "monoleaf_word_hints.h").read_text()
most = int(re.search(r"kMostHints = (\d+);", hints_h)[1])
from build_word_hints import RARE  # noqa: E402
levels = int(re.search(r"kRareLevels = (\d+);", hints_h)[1])
assert len(RARE) == levels, "a level of the lists is never shown"
# The trial builds had one setting more. Its value is still read from the card, and becomes the highest of today.
assert f'"word_hints", 0, 0, {most + 1})' in config, "the highest amount of hints is not kept"
assert "std::clamp(value, kTextMin[i], kTextMax[i])" in (reader / "book_reader_prefs.cc").read_text()
sheet = (main / "ui/apps/book/settings/book_settings_sheet.cc").read_text()
turn = sheet[sheet.index("static void SheetHintAmount("):sheet.index("static int AtelierValue(")]
assert turn.index("ListsOnCard()==0") < turn.index("BookReaderPrefsSetTextValue(BookTextOption::Hints,amount)")
# Only on or off gives the lines another height and the book other pages.
assert "if((amount==0)==(before==0)){" in turn and turn.count("ScheduleLayoutApply(") == 1
session = (reader / "book_session.cc").read_text()
assert re.search(r"if \(const int room = HintRoom\(\)\) \{\s*h = h \* 131u \+ 0x484E5431u;", session), "the kept pages of a book do not know about the hints"
# The names of the lists are the same for the builder, the reader and the download page.
builder = (root / "tools/build_word_hints.py").read_text()
names = ("Word-Hints-English", "Word-Hints-Vietnamese", "Word-Hints-Spanish")
assert f'"hint_language", 0, 0, {len(names) - 1})' in config, "the last language of hints is not kept"
for name in names:
    assert f'"{name}.hints"' in hints_h and f'"{name}"' in builder, name

# The builder. English: what was written for a word comes first, in the form of the word.
from collections import defaultdict  # noqa: E402

import english_hint_forms as forms  # noqa: E402
from build_word_hints import MOST_LETTERS, RUDE, VAGUE, WRITTEN, English, Spanish, Written  # noqa: E402

assert English.definition("having no hair; bare") == "having no hair" and English.definition("a young cow") == "young cow"
for gloss in ("a small shallow dish for holding a cup at the table", "(usually followed by `of') a very large quantity of", "hairless"):
    assert English.definition(gloss) is None, gloss  # a part of a definition says something else

EMPTY = set("alter remove travel transfer change move act make be have get do give go use put take thing person perform become touch "
            "connect separate turn affect work process".split())  # one of these alone says nothing
assert EMPTY <= VAGUE, EMPTY - VAGUE
written = Written(WRITTEN)  # refuses a line that is not well formed, a word that is there twice, and a long meaning
assert sum(text != "-" for kinds in written.words.values() for text in kinds.values()) >= 1500
for word, kinds in written.words.items():
    assert re.fullmatch(r"[a-z]{3,}", word), word
    for kind, text in kinds.items():
        assert text == "-" or re.fullmatch(r"[A-Za-z]+([ '-][A-Za-z]+|' [a-z]+)*", text), (word, text)
        assert kind != "*" or text == "-", (word, "one word for senses that are far apart")
        assert text not in EMPTY and text != word and not RUDE & set(text.split()), (word, text)

often = defaultdict(lambda: 1000, {"sadnesses": 0, "plenties": 0})
for form, base, kind, irregular, text in (
        ("drifted", "drift", "v", False, "moved apart"), ("absorbing", "absorb", "v", False, "engrossing"), ("loathed", "loathe", "v", False, "hated"),
        ("loathes", "loathe", "v", False, "hates"), ("wept", "weep", "v", True, "cried"), ("forsaken", "forsake", "v", True, "abandoned"),
        ("flung", "fling", "v", True, "threw"), ("cottages", "cottage", "n", False, "small houses"), ("beggars", "beggar", "n", False, "people who beg"),
        ("nephews", "nephew", "n", False, "sibling's sons"), ("sorrows", "sorrow", "n", False, "sadness"),
        ("gloomier", "gloomy", "a", False, "darker"), ("weariest", "weary", "a", False, "most tired"), ("uglier", "ugly", "a", False, "less pretty")):
    assert forms.fit(written.words[base][kind], form, base, kind, irregular, often) == text, \
        (form, forms.fit(written.words[base][kind], form, base, kind, irregular, often))
for verb, form, right in (("stop", "ing", "stopping"), ("open", "past", "opened"), ("admit", "past", "admitted"), ("lie", "ing", "lying"), ("carry", "s", "carries"),
                          ("quit", "ing", "quitting"), ("wait", "past", "waited"), ("see", "ing", "seeing"), ("go", "s", "goes"), ("make", "ing", "making"),
                          ("break", "participle", "broken"), ("rebuild", "past", "rebuilt"), ("agree", "past", "agreed"), ("play", "past", "played"),
                          ("visit", "ing", "visiting"), ("dye", "ing", "dyeing"), ("fix", "past", "fixed"), ("chew", "ing", "chewing")):
    assert forms.verb(verb, form) == right, (verb, form, forms.verb(verb, form))
for noun, right in (("woman", "women"), ("story", "stories"), ("wish", "wishes"), ("knife", "knives"), ("day", "days"), ("housewife", "housewives")):
    assert forms.plural(noun) == right, (noun, forms.plural(noun))

# Vietnamese. "Xem deliberate" stood over "deliberately" up to 1.9.0: the meaning is with the word that is named.
from build_word_hints import WRITTEN_VI, Vietnamese, written_vietnamese  # noqa: E402

class Net:
    uses, field = {"organiser": {"n": [1]}, "solvent": {"n": [2]}, "splendor": {"n": [3]}, "splendour": {"n": [3]}, "bank": {}}, {1: "18", 2: "27"}
    synsets = {1: (["organiser"], [], ""), 2: (["solvent"], [], ""), 3: (["splendor", "splendour"], [], "")}

viet = {"stupid": [("a", "Ngu dại.")], "stupidly": [("r", "Xem stupid")], "stupidness": [("n", "Xem stupid")], "splendour": [("n", "Sự rực rỡ.")],
        "splendor": [("n", "Như splendour.")], "expand": [("v", "Nở ra.")], "expandable": [("a", "Xem expand")], "leather": [("n", "Da.")],
        "leathery": [("a", "Như da.")], "inspect": [("v", "Xem xét.")], "round": [("a", "Xem round")], "one": [("n", "Xem two")], "two": [("n", "Xem one")],
        "conner": [("n", "Người lừa gạt.")], "lapp": [("n", "Xem Lap")], "lap": [("n", "Vạt áo.")], "nothing": [("r", "Xem nowhere")]}
found = Vietnamese(viet, Net, {"conner": "-", "lap": "lòng"})
for word, kind, text in (("stupidly", "r", "ngu dại"), ("stupidness", "n", "sự ngu dại"), ("splendor", "n", "sự rực rỡ"), ("expandable", "a", "có thể nở ra"),
                         ("leathery", "a", "như da"), ("inspect", "v", "xem xét"), ("round", "a", None), ("one", "n", None), ("conner", "n", None),
                         ("lapp", "n", None), ("lap", "n", "lòng"), ("nothing", "r", None)):
    assert found.hint(word, kind) == text, (word, found.hint(word, kind))
own = written_vietnamese(WRITTEN_VI)  # refuses a line that is not well formed, a word that is there twice, and a long meaning
assert len(own) >= 500 and all(re.fullmatch(r"[a-z']{3,}", word) and "=" not in text and text != word for word, text in own.items())

# The list itself, as it is downloaded. "drifted" and the others were wrong, or not in their form, in 1.8.6.
def listed_words(raw: bytes) -> dict:
    count, blocks, size, _ = struct.unpack_from("<4I", raw, 8)
    at, texts, before, out = 28 + 4 * blocks, 28 + 4 * blocks + size, b"", {}
    for _ in range(count):
        word = before[:raw[at]] + raw[at + 2:at + 2 + raw[at + 1]]
        at += 2 + raw[at + 1]
        text = texts + int.from_bytes(raw[at + 1:at + 4], "little")
        out[word.decode()] = raw[text:raw.index(b"\0", text)].decode(), raw[at]
        at, before = at + 4, word
    return out


english = listed_words((root / "dictionaries/library/Word-Hints-English.hints").read_bytes())
for word, text in {"lately": "recently", "drifted": "moved apart", "absorb": "engross", "absorbed": "engrossed", "loathed": "hated", "loathing": "hatred",
                   "aghast": "horrified", "thieves": "robbers", "glanced": "looked quickly", "wretchedly": "miserably", "wearier": "more tired",
                   "rifled": "searched and robbed", "beholden": "owing thanks"}.items():
    assert english[word][0] == text, (word, english[word])
for word in "bark barks sole soles pines bolts temple want removed altered fork baggage".split():
    assert word not in english, (word, english[word])
for word, (text, _) in english.items():
    assert re.fullmatch(r"[A-Za-z]{2}.*", text), (word, text)  # "-" stands for none
    assert text not in EMPTY and not RUDE & set(text.split()) and len(text) <= MOST_LETTERS["en"], (word, text)
    assert text.split()[0] not in ("alter", "alters", "altered", "travel", "travels", "traveled", "remove", "removes", "removed"), (word, text)
# The list is of today's words: whoever changes those builds the list again.
others = []
for word, kinds in written.words.items():
    if word in english and "*" not in kinds and len(kinds) == 1 and not word.endswith(("s", "ed", "ing")):
        others.append(word) if english[word][0] not in kinds.values() else None
assert len(others) < 20, others  # nouns that are nearly always verbs, and the other way round

vietnamese = listed_words((root / "dictionaries/library/Word-Hints-Vietnamese.hints").read_bytes())
assert len(vietnamese) > 60000 and not set(vietnamese) & {word for word, text in own.items() if text == "-"}
for word, text in {"deliberately": "cố ý, chủ tâm", "maneuvers": "thao tác khéo léo", "stupidly": "ngu dại", "optimized": "tối ưu hoá", "turtles": "con rùa",
                   "involuntarily": "không cố ý", "coffin": "quan tài", "pondered": "suy ngẫm, cân nhắc", "splendor": "sự rực rỡ"}.items():
    assert vietnamese[word][0] == text, (word, vietnamese[word])
for word, (text, _) in vietnamese.items():
    leads = re.fullmatch(r"(?:xem|xem thêm|như|cũng|cũng như|giống|cách viết khác)(?: ([A-Za-z' +-]+))?", text)
    assert not leads or leads[1] in ("sau", "da", "gai", "sao", "cao su", "opan", "polip", "thanh") or word in ("vide", "alike", "simulant", "withal"), (word, text)
    assert not re.match(r"[^\w]|(danh từ|từ cảm thán)$", text), (word, text)


class Pairs:  # words with one sense, senses that belong together, and senses that are far apart
    uses = {"ember": {"n": ["e"]}, "bank": {"n": ["b1", "b2"]}, "leap": {"v": ["l1", "l2"]}, "hare": {"n": ["h"]}, "blow": {"v": ["w"]}, "spend": {"v": ["w"]},
            "coal": {"n": ["e"]}, "jump": {"v": ["l1"]}, "shore": {"n": ["b1"]}, "animal": {"n": ["x"]}, "young": {"a": ["y"]}, "alter": {"v": ["w"]}}
    synsets = {"e": (["ember", "coal"], [], "a hot piece"), "b1": (["bank", "shore"], [], "sloping land"), "b2": (["bank"], [], "a money house"),
               "l1": (["leap", "jump"], [], "spring from the ground"), "l2": (["leap", "jump"], [], "pass abruptly"), "h": (["hare"], [("@", "x", "n")], "swift long-eared mammal"),
               ("n", "x"): (["animal"], [], ""), "w": (["alter", "blow"], [], "change")}
    mostly = {"coal": {"e"}, "shore": {"b1"}, "jump": {"l1"}, "animal": {("n", "x")}, "alter": {"w"}}
    sense_counts, counts, things, exceptions = {("bank", "n"): {1: 10, 2: 9}}, defaultdict(int), {"h"}, {}
    kinds = staticmethod(lambda word: list(Pairs.uses.get(word, {})))


common = {"ember": 2, "bank": 3, "leap": 3, "hare": 2, "blow": 3}
builder_of = English(Pairs(), lambda w: common.get(w, 5), Written.__new__(Written), often)
builder_of.written.words = {"loathe": {"v": "hate"}, "bark": {"*": "-", "v": "make a dog sound"}, "gloomy": {"a": "dark"}, "weary": {"a": "tired"}}
assert [builder_of.found(w, k) for w, k in (("ember", "n"), ("bank", "n"), ("leap", "v"), ("hare", "n"), ("blow", "v"))] == ["coal", None, "jump", "kind of animal", None]
assert builder_of.form("loathed", {"v": "loathe"}) == "hated" and builder_of.form("barked", {"v": "bark"}) == "made a dog sound"
assert builder_of.form("barks", {"n": "bark", "v": "bark"}) is None and builder_of.alone("bark") is None


class Net:  # one adjective, one meaning
    uses = {"bleak": {"a": ["s"]}, "puma": {"n": ["p"]}, "rude": {"a": ["r"]}}
    synsets = {"s": (["bleak"], [], "offering little or no hope"), "p": (["puma"], [], "large American feline"),
               "r": (["rude"], [], "an obscene word")}


spanish = Spanish.__new__(Spanish)
spanish.net, spanish.often = Net(), {"desolado": 1000, "sombrío": 2000, "alegría": 90000, "puma": 500, "león": 9000}
spanish.synsets, spanish.used_as = {"s": ["sombrío"]}, {"alegría": {"n"}, "sombrío": {"a"}}
spanish.words = {"bleak": {"a": [(["alegría"], ["cheerless"]), (["desolado", "de", "sombrío"], ["without hope", "bare"])]},
                 "puma": {"n": [(["puma"], ["large feline"])]}, "rude": {"a": [(["grosero"], ["bad"])]}}
assert spanish.hint("bleak", "a") == "sombrío, desolado"
assert spanish.hint("puma", "n") is None and spanish.hint("rude", "a") is None and spanish.hint("nothing", "n") is None

with tempfile.TemporaryDirectory() as folder:
    folder = Path(folder)
    for name, text in stubs.items():
        (folder / name).parent.mkdir(parents=True, exist_ok=True)
        (folder / name).write_text(text)
    for name in ("reader_types.h", "monoleaf_text_styles.h", "vertical_text.h", "bengali_letters.h", "reader_letters.h", "text_spacing.h", "page_text_raster.cc",
                 "monoleaf_word_hints.h", "page_text_raster.h"):
        shutil.copy(reader / name, folder / name)
    (folder / "infra").mkdir(exist_ok=True)
    shutil.copy(main / "infra/mono_ink.h", folder / "infra/mono_ink.h")
    (folder / "list").write_bytes(listed)
    (folder / "words").write_text("".join(f"{w}|{r}|{t}\n" for w, (t, r) in {**words, **many}.items()))
    (folder / "test.cc").write_text(program)
    subprocess.run(["g++", "-std=c++17", "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-Wall",
                    "-Wextra", "-I", str(folder), str(folder / "test.cc"), str(folder / "page_text_raster.cc"),
                    "-o", str(folder / "test")], check=True)
    subprocess.run([str(folder / "test"), str(folder / "list"), str(folder / "words")], check=True)
