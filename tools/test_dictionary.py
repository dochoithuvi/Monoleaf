"""The dictionary: which word is under a finger, and what a StarDict set on the card says about it. Compiled and run on
the host; the look of the card and the time a word takes are for the device.
"""
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
main = root / "overlay/main"
reader = main / "business/reader"
scope = {"__file__": __file__}
exec((root / "tools/test_text_styles.py").read_text().split('program = r"""')[0], scope)
stubs = scope["stubs"]
stubs["page_text_raster.h"] = (reader / "page_text_raster.h").read_text()
stubs["reader_page_render.h"] = stubs["reader_page_render.h"].replace(
    "ParaIndentPadPx(const lv_font_t*,int){return 0;}", "ParaIndentPadPx(const lv_font_t*,int chars){return 10*chars;}")
assert "10*chars" in stubs["reader_page_render.h"]

words = r"""
#include "page_text_raster.h"
#include <cassert>
#include <cstring>
#include <iostream>
#include <map>
static std::string inked;  // only these letters have ink; empty: all
static int bitmaps=0;
static int Width(uint32_t c){return c==' '?6:c=='i'||c=='l'||c=='.'||c==','||c=='-'||c=='\''||c==0x2019?5:c=='m'||c=='w'?16:11;}
static bool Glyph(const lv_font_t* f,lv_font_glyph_dsc_t* d,uint32_t c){
    if(c==0x301){*d={f,0,4,3,-6,17,c};return true;}
    const bool space=c==' ';const int w=Width(c);*d={f,uint16_t(w),uint16_t(space?0:w-2),uint16_t(space?0:16),1,0,c};return true;}
static const void* Bitmap(lv_font_glyph_dsc_t* d,lv_draw_buf_t* b){++bitmaps;
    const bool ink=inked.empty()||(d->cp<128&&inked.find(char(d->cp))!=std::string::npos);
    for(int y=0;y<d->box_h;++y)std::memset(b->data+y*b->header.stride,ink?255:0,d->box_w);
    return b;}
static const lv_font_t font{24,6,Glyph,Bitmap,nullptr};
constexpr int kW=200,kH=400,kSpacing=50,kGap=9;
static PageItem Line(const std::string& text,uint32_t begin=0,uint32_t block=1){
    PageItem i;i.text=text;i.source_chapter=2;i.source_block=block;i.source_begin=begin;i.source_end=begin+text.size();return i;}
struct Box{int x0=9999,x1=-1,y0=9999,y1=-1;};
// Where the letters of a word are on the picture of the page, one box for each line of the page.
static std::vector<Box> Drawn(const Page& page,const TextStyle& style,const std::string& letters){
    inked=letters;RasterImage out;assert(RasterPageTextToL8(page,&font,kSpacing,kGap,kW,kH,0,out,false,nullptr,style));inked.clear();
    std::vector<Box> all;int last=-9;
    for(int y=0;y<out.height;++y)for(int x=0;x<out.width;++x)if(out.pixels[y*out.width+x]<128){
        if(y>last+1)all.push_back({});
        last=y;auto& b=all.back();b.x0=std::min(b.x0,x);b.x1=std::max(b.x1,x);b.y0=std::min(b.y0,y);b.y1=std::max(b.y1,y);}
    return all;}
static bool At(const Page& page,const TextStyle& style,int x,int y,TextWordHit& hit,const std::function<bool(int,Page&)>& more={}){
    const int before=bitmaps;const bool ok=TextWordAt(page,&font,kSpacing,kGap,kW,kH,x,y,hit,style,more);
    assert(bitmaps==before);return ok;}  // the drawing buffer belongs to another task
// Every pixel of the word finds it, and it is marked where it was drawn. `letters` are in no other word of the page.
static TextWordHit Check(const Page& page,const TextStyle& style,const std::string& letters,const std::string& word,
                         const std::function<bool(int,Page&)>& more={}){
    const auto boxes=Drawn(page,style,letters);assert(!boxes.empty());TextWordHit first;
    const int fat=style.weight?2:0;  // the ink of the Weight setting may touch the space next to the word
    for(auto& b:boxes)for(int x=b.x0+fat;x<=b.x1-fat;++x)for(int y:{b.y0,(b.y0+b.y1)/2,b.y1}){
        TextWordHit hit;
        if(!At(page,style,x,y,hit,more)||hit.word!=word){std::cerr<<"want "<<word<<" got "<<hit.word<<" at "<<x<<","<<y<<" of "<<b.x0<<".."<<b.x1<<" weight "<<int(style.weight)<<" gap "<<int(style.letter_gap)<<"\n";std::abort();}
        assert(hit.lines.size()==boxes.size());first=hit;}
    for(size_t i=0;i<boxes.size();++i){const auto& l=first.lines[i];const auto& b=boxes[i];
        if(l.x0>b.x0+fat||l.x1<=b.x1-fat||b.x0-l.x0>2||l.x1-b.x1>16)std::cerr<<word<<" marked "<<l.x0<<".."<<l.x1<<", drawn "<<b.x0<<".."<<b.x1<<"\n";
        assert(l.x0<=b.x0+fat&&l.x1>b.x1-fat&&b.x0-l.x0<=2&&l.x1-b.x1<=16+std::max(0,int(style.letter_gap)));
        assert(l.below>b.y1&&l.bottom>=l.below&&l.below-b.y1<=8);}
    return first;}
int main(){
    TextStyle left;left.justify=false;TextStyle full;full.justify=true;TextWordHit hit;
    for(int gap:{0,3})for(int words:{0,8})for(int weight:{0,6})for(auto style:{left,full}){
        style.letter_gap=gap;style.word_gap=words;style.weight=weight;style.indent_chars=2;
        Page page;auto a=Line("the \"qzx,\" hat");a.para_indent=true;auto b=Line("then jkv the",13);auto c=Line("low bu.",25);c.justify=false;
        page.items={a,b,c};page.items[1].text="then jkv the";
        // Left or justified, indented or not, with letter gap and weight: found where it is drawn, without its quotes.
        auto h=Check(page,style,"qzx","qzx");assert(h.source_chapter==2&&h.source_block==1&&h.source_begin==5&&h.source_end==8);
        h=Check(page,style,"jkv","jkv");assert(h.source_begin==18&&h.source_end==21);
        Check(page,style,"bu","bu");
        // A quote or a comma belongs to the word it stands at; a space, the margin and the indent belong to none.
        const auto box=Drawn(page,style,"qzx")[0];
        const int row=(box.y0+box.y1)/2;
        assert(At(page,style,box.x0-3,row,hit)&&hit.word=="qzx"&&At(page,style,box.x1+4,row,hit)&&hit.word=="qzx");
        const auto quote=Drawn(page,style,"\"")[0];
        assert(!At(page,style,quote.x0-4,row,hit)&&!At(page,style,2,row,hit)&&!At(page,style,19,row,hit));
        assert(!At(page,style,-1,row,hit)&&!At(page,style,kW,row,hit)&&!At(page,style,30,-1,hit)&&!At(page,style,30,kH-1,hit));
        if(!style.justify&&!gap&&!words)assert(!At(page,style,kW-2,row,hit));
        const auto end=Drawn(page,style,"bu")[0];assert(!At(page,style,kW-2,(end.y0+end.y1)/2,hit));
        // Between two paragraphs.
        page.items[1].para_gap_before=true;const auto up=Drawn(page,style,"qzx")[0],down=Drawn(page,style,"jkv")[0];
        int none=0;for(int y=up.y1;y<down.y0;++y)none+=!At(page,style,up.x0+1,y,hit);assert(none>=kGap-1);
        Check(page,style,"jkv","jkv");
        // A picture above moves the text down, and is no word itself.
        PageItem image;image.kind=ContentKind::kImage;image.image_w=50;image.image_h=70;page.items.insert(page.items.begin(),image);
        Check(page,style,"jkv","jkv");assert(!At(page,style,20,30,hit));
        // Titles: centred, of one line and of two; a centred line of a poem.
        Page title;auto t=Line("the vj bat");t.chapter_title=true;auto two=Line("qk\nxz one");two.chapter_title=true;two.para_gap_before=true;
        auto poem=Line("a gu e");poem.centered=true;poem.justify=false;title.items={t,two,poem};
        Check(title,style,"vj","vj");Check(title,style,"qk","qk");Check(title,style,"xz","xz");Check(title,style,"gu","gu");
        assert(!At(title,style,3,(Drawn(title,style,"qk")[0].y0+4),hit));
    }
    // A word cut by a hyphen that is not in the book, over one page or two, and over three lines.
    for(auto style:{left,full}){
        style.indent_chars=2;
        Page page;auto a=Line("too exam-",10);a.hyphenated=true;a.source_end=18;auto b=Line("jkvq to",18);page.items={a,b};
        auto h=Check(page,style,"examjkvq","examjkvq");assert(h.source_begin==14&&h.source_end==22&&h.lines.size()==2&&h.word=="examjkvq");
        const auto dash=Drawn(page,style,"-")[0];assert(h.lines[0].x1>dash.x1&&At(page,style,dash.x0+1,dash.y0,hit)&&hit.word=="examjkvq");
        Page first,second;first.items={a};second.items={b};int asked=0;
        const auto next=[&](int d,Page& o){++asked;o=d>0?second:first;return true;};
        const auto edge=[&](const Page& p,const char* letters){const auto box=Drawn(p,style,letters)[0];assert(At(p,style,box.x0+1,box.y0,hit,next));};
        edge(first,"xm");assert(hit.word=="examjkvq"&&hit.lines.size()==1&&hit.source_end==22);
        edge(second,"jkvq");assert(hit.word=="examjkvq"&&hit.lines.size()==1&&hit.source_begin==14);
        asked=0;edge(second,"o");assert(hit.word=="to"&&asked<=1);
        // Not there: the part that can be seen is all there is.
        const auto box=Drawn(first,style,"xm")[0];assert(At(first,style,box.x0,box.y0,hit)&&hit.word=="exam");
        // The next paragraph or a picture never goes on with it.
        second.items[0].para_indent=true;edge(first,"xm");assert(hit.word=="exam");
        // One long word over three lines, touched in the middle or at an end.
        auto x=Line("abc-",0),y=Line("def-",3),z=Line("ghi",6);x.hyphenated=y.hyphenated=true;Page three;three.items={x,y,z};
        h=Check(three,style,"abcdefghi","abcdefghi");assert(h.source_begin==0&&h.source_end==9);
        // A hyphen of the book stays, also at the end of a line. A dash does not join.
        Page own;own.items={Line("a well-",0),Line("jkvq xz",7)};h=Check(own,style,"wel-jkvq","well-jkvq");assert(h.source_begin==2&&h.source_end==11);
        own.items={Line("a well\u2014",0),Line("jkvq xz",9)};Check(own,style,"jkvq","jkvq");
        // Text without places (TXT): only a hyphen can tell that a word goes on.
        for(auto& i:own.items)i.source_block=UINT32_MAX;
        own.items[0].text="a we";Check(own,style,"jkvq","jkvq");
        own.items[0].text="a we-";Check(own,style,"wejkvq","we-jkvq");
        // A cut without a hyphen, as after a slash or in a very long word: joined when nothing is between the two lines.
        own.items={Line("a we",0),Line("jkvq xz",4)};Check(own,style,"wejkvq","wejkvq");
        own.items[1].source_begin=5;own.items[1].source_end=12;Check(own,style,"jkvq","jkvq");
    }
    // Signs inside a word stay, signs around it go; a mark and a soft hyphen are part of it.
    const auto word=[&](const std::string& text,int x){Page p;p.items={Line(text)};return At(p,left,x,20,hit)?hit.word:std::string("-");};
    assert(word("don't",18)=="don't"&&word("don\u2019t",38)=="don\u2019t"&&word("'tis",2)=="tis"&&word("dogs' x",30)=="dogs");
    assert(word("(well-known)",30)=="well-known"&&word("one--two",8)=="one"&&word("one\u2014two",62)=="two"&&word("... x",3)=="-");
    assert(word("re\u00ADad",25)=="read"&&word("cafe\u0301 x",40)=="cafe\u0301"&&word("\u4E2D\u6587",5)=="-"&&word("42nd",3)=="42nd");
    assert(word("",3)=="-");Page empty;assert(!At(empty,left,3,3,hit));
    // A page that does not fit was never drawn.
    Page tall;for(int i=0;i<40;++i)tall.items.push_back(Line("word"));assert(!At(tall,left,3,3,hit));
    std::cout<<"PASS word under a finger: left, justified, indent, gap, weight, titles, cut words, spaces and margins\n";
}
"""

lookup = r'''
#include "monoleaf_stardict.h"
#include <cassert>
#include <iostream>
using namespace stardict;
static std::string All(const std::string& w){std::string s;for(auto& f:BaseForms(w))s+=f+" ";return s;}
int main(int,char** argv){
    const std::string dir=argv[1];int refused=0;
    // The first good set by name; the ones that are packed, cut short or for 64-bit offsets are passed over.
    assert(StarDict::Find(dir+"/none",&refused).base.empty()&&refused==0);
    assert(StarDict::Find(dir+"/bad",&refused).base.empty()&&refused==5);
    auto files=StarDict::Find(dir+"/good",&refused);assert(files.base==dir+"/good/B set/main"&&files.name=="Main set"&&files.types=="m"&&refused==1);
    StarDict d;DictionaryEntry e;assert(d.Lookup("word",e)==DictionaryResult::kNoEntry);  // no dictionary
    d.Use(files);
    // Every word of 40000, with few reads of the index each.
    int most=0;const auto find=[&](const std::string& w){const auto r=d.Lookup(w,e);most=std::max(most,d.IndexReads());return r==DictionaryResult::kFound?e.word+"="+e.text:r==DictionaryResult::kNoEntry?"none":"unreadable";};
    for(int i=0;i<40000;i+=7){char w[16];std::snprintf(w,sizeof(w),"w%05dx",i);assert(find(w)==std::string(w)+"=text of "+w);}
    assert(most<=12);most=0;
    assert(find("aardvark")=="aardvark=first"&&find("zyzzyva")=="zyzzyva=last"&&find("aaa")=="none"&&find("zzz")=="none"&&find("w00001xx")=="none");
    // Capitals: the word as it is written, then in small letters, then as the dictionary has it.
    assert(find("May")=="May=month"&&find("may")=="may=can"&&find("MAY")=="may=can"&&find("PARIS")=="Paris=city"&&find("paris")=="Paris=city");
    // Two entries of one word are both shown.
    assert(find("bank")=="bank=money\n\nriver side"&&find("Banks")=="bank=money\n\nriver side");
    // The endings of English, and the word itself first.
    assert(find("cities")=="city=town"&&find("hoped")=="hope=wish"&&find("hopped")=="hop=jump"&&find("stopping")=="stop=halt"&&find("passed")=="pass=go");
    assert(find("larger")=="large=big"&&find("biggest")=="big=large"&&find("happiest")=="happy=glad"&&find("boxes")=="box=case"&&find("horses")=="horse=animal");
    assert(find("Dog\u2019s")=="dog=animal"&&find("dogs\u2019")=="dog=animal"&&find("well\u2010known")=="well-known=famous"&&find("better")=="better=more good");
    assert(find("\u00C9clair")=="\u00E9clair=cake"&&find("o\uFB03ce")=="office=room"&&find("ti\u00ADme")=="time=hour");
    assert(find("trees")=="none"&&find("")=="none"&&find(std::string(300,'a'))=="none"&&find("\u0111i")=="none");
    assert(most<=12*8);
    assert(All("Cried")=="cried cry crie "&&All("glass")==""&&All("falling")=="fall fal falle "&&All("is")==""&&All("as")=="");
    // Long texts end with a sign, and never inside a letter.
    assert(find("long").size()<=StarDict::kMaxTextBytes+5&&e.text.size()>StarDict::kMaxTextBytes-8&&e.text.substr(e.text.size()-4)==" \u2026");
    assert(e.text.size()%3==1&&e.text.substr(e.text.size()-7,3)=="\u1EC1");
    // Fields that name their own types; HTML; pictures and sounds are passed over.
    d.Use(StarDict::Find(dir+"/fields"));assert(d.Files().types.empty());
    assert(find("cat")=="cat=/k\u00E6t/\nan animal"&&find("dog")=="dog=animal & friend");
    d.Use(StarDict::Find(dir+"/tm"));assert(find("cat")=="cat=/kat/\nan animal");
    // The files are gone or cut after they were found; the next good set is not spoiled by it.
    d.Use(StarDict::Find(dir+"/gone"));assert(!d.Files().base.empty());
    std::remove((dir+"/gone/x.dict").c_str());assert(find("cat")=="unreadable");
    std::remove((dir+"/gone/x.idx").c_str());assert(find("cat")=="unreadable");
    d.Use(StarDict::Find(dir+"/noise"));assert(!d.Files().base.empty()&&find("cat")=="unreadable"&&find("w")=="unreadable");
    d.Use(files);assert(find("may")=="may=can");
    // HTML as the dictionaries have it.
    assert(Text("h","<div class=\"x\"><b>run</b> <i>v.</i><ol><li>move &lt;fast&gt;</li><li>a&nbsp;b &#8212; &#x41;</li></ol></div>")=="run v.\n\u2022 move <fast>\n\u2022 a b \u2014 A");
    assert(Text("h","a<style>p{x}</style> <br/>b<p></p><p>c")=="a\nb\nc"&&Text("h","AT&T &unknown; &#0; <b>x")=="AT&T &unknown; &#0; x");
    assert(Text("m","a <b>x</b>\r\n\n\n\nb\t c ")=="a x b c"&&Text("m","1 < 2\n\n\n\n3 > 2\n")=="1 < 2\n\n3 > 2"&&Text("m",std::string("a\xFF\xC3 b\x01",7))=="a b");
    assert(Text("",std::string("tkat\0mx\0",8))=="/kat/\nx"&&Text("",std::string("W\0\0\0\2ABmx",9))=="x"&&Text("",std::string("W\0\0",3))==""&&Text("","")=="");
    // Letters the font lacks: a pronunciation goes as a whole, never in pieces.
    const auto ascii=[](uint32_t c){return c>=32&&c<127;};
    assert(Shown("run /r\u028Cn/ v. [r\u028Cn] go",ascii)=="run v. go"&&Shown("/kat/ an [old] cat",ascii)=="/kat/ an [old] cat");
    assert(Shown("and/or \u2022 x",ascii)=="and/or  x"&&Shown("either/or \u028C a",ascii)=="either/or  a"&&Shown("/r\u028C/",ascii)=="");
    std::cout<<"PASS dictionary files: search, endings, capitals, HTML, broken files\n";
}
'''


def order(word):  # as StarDict sorts: without the case of ASCII letters, then by bytes
    b = word.encode()
    return bytes(c + 32 if 65 <= c <= 90 else c for c in b), b


def write(folder, name, entries, types="m", extra="", book="Set"):
    folder.mkdir(parents=True, exist_ok=True)
    index, text = b"", b""
    for word, data in sorted(entries, key=lambda e: order(e[0])):
        data = data if isinstance(data, bytes) else data.encode()
        index += word.encode() + b"\0" + struct.pack(">II", len(text), len(data))
        text += data
    (folder / f"{name}.idx").write_bytes(index)
    (folder / f"{name}.dict").write_bytes(text)
    kind = f"sametypesequence={types}\n" if types else ""
    (folder / f"{name}.ifo").write_text(f"StarDict's dict ifo file\nversion=2.4.2\nbookname={book}\nwordcount={len(entries)}\n"
                                        f"idxfilesize={len(index)}\n{kind}{extra}")


def sets(d):
    few = [("cat", "an animal"), ("dog", "another")]
    main_set = [(f"w{i:05d}x", f"text of w{i:05d}x") for i in range(40000)]
    main_set += [("aardvark", "first"), ("zyzzyva", "last"), ("May", "month"), ("may", "can"), ("Paris", "city"),
                 ("bank", "money"), ("bank", "river side"), ("city", "town"), ("hope", "wish"), ("hop", "jump"),
                 ("stop", "halt"), ("pass", "go"), ("large", "big"), ("big", "large"), ("happy", "glad"), ("box", "case"),
                 ("horse", "animal"), ("dog", "animal"), ("well-known", "famous"), ("better", "more good"), ("bet", "wager"),
                 ("éclair", "cake"), ("office", "room"), ("time", "hour"), ("long", "ề" * 9000)]
    write(d / "good/B set", "main", main_set, book="Main set")
    write(d / "good/C set", "other", few)
    write(d / "good/.hidden", "no", few)
    write(d / "good", "A", few)
    (d / "good/A.dict").rename(d / "good/A.dict.dz")
    for name in ("empty", "wide", "head", "noidx"):
        write(d / "bad", name, few, extra="idxoffsetbits=64\n" if name == "wide" else "")
    (d / "bad/empty.dict").write_bytes(b"")
    (d / "bad/head.ifo").write_text("something else\n")
    (d / "bad/noidx.idx").unlink()
    (d / "bad/zero.ifo").write_bytes(b"")
    (d / "bad/readme.txt").write_text("x")
    write(d / "fields", "x", [("cat", b"tk\xc3\xa6t\0man animal\0"),
                              ("dog", b"W\0\0\0\3abch<p>animal &amp; <b>friend</b></p>\0")], types="")
    write(d / "tm", "x", [("cat", b"kat\0an animal")], types="tm")
    write(d / "gone", "x", few)
    write(d / "noise", "x", few)
    (d / "noise/x.idx").write_bytes(bytes(range(1, 256)) * 200)


flags = ["g++", "-std=c++17", "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-Wall", "-Wextra"]
with tempfile.TemporaryDirectory() as temp:
    folder = Path(temp)
    for name, text in stubs.items():
        (folder / name).parent.mkdir(parents=True, exist_ok=True)
        (folder / name).write_text(text)
    for name in ("reader_types.h", "monoleaf_word_hints.h", "monoleaf_text_styles.h", "vertical_text.h", "bengali_letters.h", "reader_letters.h", "text_spacing.h", "page_text_raster.cc",
                 "monoleaf_stardict.h", "monoleaf_stardict.cc"):
        shutil.copy(reader / name, folder / name)
    shutil.copy(main / "infra/mono_ink.h", folder / "infra/mono_ink.h")
    (folder / "words.cc").write_text(words)
    (folder / "lookup.cc").write_text(lookup)
    subprocess.run(flags + ["-I", temp, str(folder / "words.cc"), str(folder / "page_text_raster.cc"), "-o", str(folder / "words")], check=True)
    subprocess.run([str(folder / "words")], check=True)
    subprocess.run(flags + ["-I", temp, str(folder / "lookup.cc"), str(folder / "monoleaf_stardict.cc"), "-o", str(folder / "lookup")], check=True)
    sets(folder / "sets")
    subprocess.run([str(folder / "lookup"), str(folder / "sets")], check=True)

# One measure of the page: the picture and the finger use the same walk and the same places of the letters.
raster = (reader / "page_text_raster.cc").read_text()
assert raster.count("= PlaceTextRow(") == 2 and raster.count("WalkTextRows(page, font") == 2
# A held word does not turn the page as well, and nothing is asked of the card when there is no dictionary.
tap = (main / "ui/apps/book/reader/book_layout_worker.cc").read_text().split("void OnReadContentClicked(", 1)[1].split("\n}\n", 1)[0]
assert tap.index("if (DictionaryTookTouch()) {\n        return;") < tap.index("BookTapZonesHit(")
nav = (main / "ui/apps/book/book_nav.cc").read_text()
assert "DictionaryAttachHold(obj);" in nav.split("void AttachReadBodyInput(", 1)[1].split("\n}\n", 1)[0]
assert "DictionaryDetachHold(obj);" in nav.split("void DetachReadBodyInput(", 1)[1].split("\n}\n", 1)[0]
card = (main / "ui/apps/book/reader/monoleaf_dictionary_card.cc").read_text()
ready = card.split("bool PageCanBeRead() {", 1)[1].split("\n}\n", 1)[0]
for part in ("return s_available.load()", "ReadChrome::kReading", "!reader.session->VerticalWriting()", "!reader.text_outdated",
             "!ReaderPageChanging()", "!BookFontReloadBusy()"):
    assert part in ready, part
assert "constexpr uint32_t kHoldMs = 600;" in card and "lv_indev_wait_release(input);" in card
# The files are read by the Storage worker only; an answer that comes too late shows nothing.
assert card.count("TaskDomain::Storage") == 2 and card.count("SdAccessTransaction transaction;") == 2
late = card.split("void ApplyLookup(", 1)[1].split("ShowCard(", 1)[0]
assert "lookup->token != s_token.load()" in late and "!PageCanBeRead()" in late
# The card goes with its page: a new page, leaving the book, standby, the settings.
for name, function in (("ui/apps/book/reader/book_reader_body.cc", "void RenderReaderPage("),
                       ("ui/apps/book/reader/book_reader_overlay.cc", "void ShowReadSettingsSheet(")):
    assert "CloseDictionaryCard();" in (main / name).read_text().split(function, 1)[1].split("\n}\n", 1)[0], name
assert "CloseDictionaryCard();" in nav and "CloseDictionaryCard();" in (main / "ui/apps/book/book_vk.cc").read_text()
assert "!DictionaryCardActive()" in (main / "ui/apps/book/reader/book_auto_turn.cc").read_text()
# What somebody reads or looks up is not written to the log.
for call in re.findall(r"ESP_LOG\w\(.*?\);", card, re.S):
    assert "word" not in call and ".text" not in call.replace("entry.text.size()", ""), call
print("PASS dictionary wiring: hold, late answers, closing, log")

# The page is laid out again from inside its own click (the tap that closes the Fonts sheet). LVGL 9.5 then only marks the
# handlers that are taken off, finds them again at every further call, and clears them when the click is over.
events = r"""
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>
struct lv_event_t{int code;struct lv_obj_t* on;};
using lv_event_cb_t=void(*)(lv_event_t*);
enum{LV_EVENT_PRESSED=1,LV_EVENT_LONG_PRESSED,LV_EVENT_LONG_PRESSED_REPEAT,LV_EVENT_CLICKED};
#define LV_OBJ_FLAG_CLICKABLE 2
struct Handler{lv_event_cb_t cb;int code;bool gone;};
struct lv_obj_t{std::vector<Handler> list;bool walking=false;};
static int removals=0;
static void Clear(lv_obj_t* o){if(o->walking)return;std::vector<Handler> kept;for(auto& h:o->list)if(!h.gone)kept.push_back(h);o->list=kept;}
static uint32_t lv_obj_remove_event_cb(lv_obj_t* o,lv_event_cb_t cb){
    if(++removals>100){std::puts("the handlers are taken off without end");std::exit(1);}
    uint32_t n=0;for(auto& h:o->list)if(h.cb==cb){h.gone=true;++n;}Clear(o);return n;}
static void lv_obj_add_event_cb(lv_obj_t* o,lv_event_cb_t cb,int code,void*){o->list.push_back({cb,code,false});}
static void lv_obj_add_flag(lv_obj_t*,int){}
static void Send(lv_obj_t* o,int code){
    const bool outer=!o->walking;o->walking=true;const size_t n=o->list.size();lv_event_t e{code,o};
    for(size_t i=0;i<n;++i){const auto h=o->list[i];if(!h.gone&&h.code==code)h.cb(&e);}
    if(outer){o->walking=false;Clear(o);}}
static void HapticAttachClick(lv_obj_t*){}
static void HapticDetachClick(lv_obj_t*){}
static struct{bool down;} s_hold;
static int held=0,clicks=0,again=0;
static void OnHold(lv_event_t*){++held;}
static void OnReadContentClicked(lv_event_t*);
@FUNCTIONS@
static void OnReadContentClicked(lv_event_t* e){++clicks;if(again==1)AttachReadBodyInput(e->on);if(again==2){AttachReadBodyInput(e->on);AttachReadBodyInput(e->on);}if(again==3)DetachReadBodyInput(e->on);}
int main(){
    lv_obj_t page;
    for(int i=0;i<3;++i){AttachReadBodyInput(&page);assert(page.list.size()==4);}
    for(again=0;again<3;++again)for(int i=1;i<=20;++i){
        clicks=held=removals=0;Send(&page,LV_EVENT_PRESSED);Send(&page,LV_EVENT_LONG_PRESSED);Send(&page,LV_EVENT_LONG_PRESSED_REPEAT);Send(&page,LV_EVENT_CLICKED);
        assert(held==3&&clicks==1&&page.list.size()==4);}
    clicks=0;Send(&page,LV_EVENT_CLICKED);assert(clicks==1&&page.list.empty());  // the contents list: no touch of the page
    Send(&page,LV_EVENT_CLICKED);assert(clicks==1);
}
"""
def function(source, head):
    return head + source.split(head, 1)[1].split("\n}\n", 1)[0] + "\n}\n"
with tempfile.TemporaryDirectory() as tmp:
    folder = Path(tmp)
    (folder / "hold.cc").write_text(events.replace("@FUNCTIONS@", "".join([
        function(card, "void DictionaryAttachHold("), function(card, "void DictionaryDetachHold("),
        function(nav, "void DetachReadBodyInput("), function(nav, "void AttachReadBodyInput(")])))
    subprocess.run([*flags, "-Wno-missing-field-initializers", str(folder / "hold.cc"), "-o", str(folder / "hold")], check=True)
    subprocess.run([str(folder / "hold")], check=True)
# The same must not come back anywhere else.
for path in [*main.rglob("*.cc"), *main.rglob("*.h")]:
    assert not re.search(r"(while|for)\s*\([^{;]*remove_event", path.read_text(errors="replace")), path
print("PASS the page is laid out again from its own click: the handlers are changed once, without a loop")
