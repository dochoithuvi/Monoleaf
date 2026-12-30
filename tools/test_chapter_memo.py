"""The text of a chapter from memory is the text its file gives, wherever the reading stops. Compiled, run on the host.

The real HTML reader feeds the real memo; every stream through the memo is compared with a plain read of the chapter.
"""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
reader = root / "overlay/main/business/reader"

text = (root / "tools/test_text_styles.py").read_text()
stubs = {"reader": reader}
exec(text[text.index("stubs = {"):text.index('program = r"""')], stubs)
stubs = stubs["stubs"]

program = r"""
#include "monoleaf_chapter_memo.h"
#include <cassert>
#include <cstdlib>
#include <iostream>
#include <random>
using namespace chapter_memo;
static int taken=0,allowed=1<<20;
static Memory memory{[](size_t n)->void*{if(taken>=allowed)return nullptr;++taken;return std::malloc(n);},[](void* p){--taken;std::free(p);}};
struct Event{bool anchor;std::string name;uint32_t block=0,offset=0;ContentBlock text;};
static bool Same(const Event& a,const Event& b){
    if(a.anchor!=b.anchor||a.name!=b.name||a.block!=b.block||a.offset!=b.offset)return false;
    const auto &x=a.text,&y=b.text;
    if(x.kind!=y.kind||x.text!=y.text||x.image_href!=y.image_href||x.image_width!=y.image_width||x.image_height!=y.image_height||
       x.chapter_title!=y.chapter_title||x.continuation!=y.continuation||x.continues!=y.continues||x.styles.size()!=y.styles.size())return false;
    for(size_t i=0;i<x.styles.size();++i)if(x.styles[i].begin!=y.styles[i].begin||x.styles[i].style!=y.styles[i].style)return false;
    return true;}
static std::string Chapter(unsigned seed,int paragraphs){
    std::mt19937 random(seed);std::string out="<html><head><title>x</title></head><body><h1 id='top'>Chương một</h1>";
    const char* words[]={"đường ","reading ","một ","<i>nghiêng</i> ","<b>đậm</b> ","&amp; ","a ","<span id='s'>chỗ</span> "};
    for(int i=0;i<paragraphs;++i){
        if(random()%9==0){out+="<img src='p"+std::to_string(i)+".jpg'/>";continue;}
        out+="<p id='p"+std::to_string(i)+"'>";for(int n=random()%(i%13==5?3000:90);n>=0;--n)out+=words[random()%8];out+="</p>";}
    return out+"</body></html>";}
static int reads=0;
static bool ReadFile(const std::string& html,const ContentBlockSink& sink,const HtmlAnchorSink& anchors,bool broken=false){
    static const text_styles::Sheets sheets;
    ++reads;HtmlBlockParser parser("OPS",sink,anchors,&sheets);const size_t end=broken?html.size()/2:html.size();
    for(size_t i=0;i<end;i+=2048)if(!parser.Feed(reinterpret_cast<const uint8_t*>(html.data())+i,std::min<size_t>(2048,end-i)))return false;
    return !broken&&parser.Finish();}
// Reads until `stop` blocks have been taken; through the memo when there is one.
struct Result{std::vector<Event> events;bool ok=false,file=true;From from=From::kNew;};
static Result Take(Memos* memos,int chapter,const std::string& html,bool with_anchors,size_t stop,bool broken=false,size_t pass=SIZE_MAX,int group=-1,bool page=false){
    Result r;size_t blocks=0;
    const ContentBlockSink sink=[&](ContentBlock&& b){r.events.push_back({false,"",0,0,std::move(b)});return ++blocks<stop;};
    HtmlAnchorSink anchors;if(with_anchors)anchors=[&](const std::string& n,uint32_t b,uint32_t o){r.events.push_back({true,n,b,o,{}});};
    if(!memos){r.ok=ReadFile(html,sink,anchors,broken);return r;}
    From from;
    r.ok=memos->Stream(chapter,group<0?chapter:group,page,sink,anchors,
        [&](const ContentBlockSink& s,const HtmlAnchorSink& a){return ReadFile(html,s,a,broken);},[&]{return pass--!=0;},from);
    r.file=from!=From::kMemory;r.from=from;return r;}
static void Check(const Result& a,const Result& b){
    assert(a.ok==b.ok&&a.events.size()==b.events.size());for(size_t i=0;i<a.events.size();++i)assert(Same(a.events[i],b.events[i]));}
int main(){
    size_t cases=0;
    for(int limit:{1<<20,3,1,0})for(unsigned seed=1;seed<=3;++seed){
        allowed=limit;Memos memos(memory);std::mt19937 random(seed);
        const std::string chapters[]={Chapter(seed,40),Chapter(seed+50,6),Chapter(seed+90,110)};
        for(int step=0;step<30;++step){
            const int c=random()%3;const bool anchors=c!=1;
            const size_t stop=random()%4==0?SIZE_MAX:1+random()%150;
            Check(Take(&memos,c,chapters[c],anchors,stop),Take(nullptr,c,chapters[c],anchors,stop));++cases;
            assert(taken<=limit);}
        memos.Clear();assert(taken==0&&memos.Bytes()==0);
    }
    allowed=1<<20;
    {   // A place that was read before is found without the file; the rest is read from it once.
        Memos memos(memory);const auto html=Chapter(7,120);
        Take(&memos,3,html,true,60);reads=0;
        auto again=Take(&memos,3,html,true,60);assert(reads==0&&!again.file);
        auto all=Take(&memos,3,html,true,SIZE_MAX);assert(reads==1&&all.file&&all.ok);
        all=Take(&memos,3,html,true,SIZE_MAX);assert(reads==1&&!all.file&&all.ok);
        Take(&memos,4,Chapter(8,10),true,SIZE_MAX);reads=0;
        Take(&memos,3,html,true,SIZE_MAX);assert(reads==0);  // the next chapter does not push this one out
    }
    {   // A chapter that cannot be read to its end fails every time, and is not taken for complete.
        Memos memos(memory);const auto html=Chapter(9,120);
        for(int i=0;i<3;++i){Check(Take(&memos,1,html,true,SIZE_MAX,true),Take(nullptr,1,html,true,SIZE_MAX,true));}
        Check(Take(&memos,1,html,true,SIZE_MAX),Take(nullptr,1,html,true,SIZE_MAX));
    }
    {   // Leaving while known text is passed over ends the call, and nothing is given twice or out of order.
        Memos memos(memory);const auto html=Chapter(10,120);
        Take(&memos,1,html,false,50);auto left=Take(&memos,1,html,false,SIZE_MAX,false,20);
        assert(!left.ok&&left.events.size()==50);
        Check(Take(&memos,1,html,false,SIZE_MAX),Take(nullptr,1,html,false,SIZE_MAX));
    }
    const auto page_of=[&](Memos& memos,int file,int group,const std::string& html){return Take(&memos,file,html,false,5,false,SIZE_MAX,group,true);};
    const auto pass_over=[&](Memos& memos,int file,int group,const std::string& html){
        auto got=Take(&memos,file,html,false,SIZE_MAX,false,SIZE_MAX,group);Check(got,Take(nullptr,file,html,false,SIZE_MAX));return got.from;};
    {   // A chapter of the contents that is many files: laid out again, it is not read again. Nor is it after the next one.
        Memos memos(memory);std::vector<std::string> files;for(int i=0;i<26;++i)files.push_back(Chapter(100+i,5));
        for(int i=0;i<12;++i)assert(pass_over(memos,i,0,files[i])==From::kNew);
        for(int change=0;change<3;++change){
            assert(!page_of(memos,7,0,files[7]).file);
            for(int i=0;i<12;++i)assert(pass_over(memos,i,0,files[i])==From::kMemory);}
        for(int i=12;i<26;++i)pass_over(memos,i,12,files[i]);
        assert(!page_of(memos,7,0,files[7]).file);
        assert(memos.Bytes()<=Memos::kTotal*kPiece);
    }
    {   // More than there is room for: what a pass kept stays, the rest is read each time, and the page always finds room.
        Memos memos(memory);const std::string big[]={Chapter(201,280),Chapter(202,280),Chapter(203,280),Chapter(204,280)};
        for(int i=0;i<4;++i)pass_over(memos,i,0,big[i]);
        assert(size_t(taken)<=Memos::kTotal+1&&memos.Bytes()<=Memos::kTotal*kPiece);
        assert(pass_over(memos,0,0,big[0])==From::kMemory);
        assert(pass_over(memos,3,0,big[3])!=From::kMemory);
        assert(page_of(memos,3,0,big[3]).ok==false);assert(!page_of(memos,3,0,big[3]).file);
        assert(size_t(taken)<=Memos::kTotal+1);
        for(int i=4;i<8;++i)pass_over(memos,i,4,big[i-4]);  // the next chapter takes the room of this one, the page's last
        assert(size_t(taken)<=Memos::kTotal+1);
    }
    {   // The page that is read stays while the chapter after it is laid out, although it was read before the others.
        Memos memos(memory);std::vector<std::string> files;for(int i=0;i<41;++i)files.push_back(Chapter(300+i,3));
        page_of(memos,0,0,files[0]);
        for(int i=1;i<20;++i)pass_over(memos,i,0,files[i]);
        for(int i=20;i<41;++i)pass_over(memos,i,20,files[i]);
        assert(!page_of(memos,0,0,files[0]).file&&pass_over(memos,1,0,files[1])==From::kPushed);
        memos.Clear();assert(taken==0&&pass_over(memos,40,20,files[40])==From::kDropped);
        Memos kept(memory);kept.Swap(memos);assert(memos.Bytes()==0&&pass_over(kept,40,20,files[40])==From::kMemory);
        assert(pass_over(memos,40,20,files[40])==From::kNew);
    }
    {   // Others need the memory: a page takes what its neighbours hold, and goes on without any.
        allowed=4;Memos memos(memory);const auto small=Chapter(400,3),other=Chapter(401,3);
        for(int i=0;i<6;++i)pass_over(memos,i,0,small);
        assert(taken<=4);page_of(memos,9,0,other);assert(!page_of(memos,9,0,other).file);
        memos.Clear();allowed=0;assert(page_of(memos,9,0,other).from==From::kDropped);allowed=1<<20;
    }
    assert(taken==0);
    std::cout<<cases<<" reads";
}
"""

with tempfile.TemporaryDirectory(prefix="monoleaf-memo-") as directory:
    d = Path(directory)
    for name, body in stubs.items():
        if name in ("page_text_raster.h", "reader_page_render.h"):
            continue
        path = d / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(body)
    for name in ("html_content.h", "html_content.cc", "reader_types.h", "monoleaf_text_styles.h", "monoleaf_chapter_memo.h",
                 "vertical_text.h", "bengali_letters.h", "reader_letters.h"):
        (d / name).write_text((reader / name).read_text())
    (d / "test.cc").write_text(program)
    subprocess.run(["g++", "-std=c++20", "-O2", "-fsanitize=address,undefined", "-Wall", "-Wextra", "-I", str(d),
                    str(d / "test.cc"), str(d / "html_content.cc"), "-o", str(d / "test")], check=True)
    result = subprocess.run([str(d / "test")], check=True, capture_output=True, text=True).stdout

session = (reader / "book_session.cc").read_text()
body = session[session.index("bool BookSession::PaginateSourceChapter("):session.index("void BookSession::DropChapterMemos()")]
use = body[body.index("const ChapterMemoUse use{"):]
# The memo of the session that owns the file, under its lock; comics, which are one picture a chapter, are left out.
assert "owner->chapter_memo_mu_, owner->chapter_memo_drop_, owner->chapter_memos_" in use
assert body.index("epub && page_images_mode_") < body.index("const ChapterMemoUse use{")
assert "!ok && from_file && error_ == BookReadError::kInvalidData" in body
# It is optional memory: given back when others need it, and never kept over a card or a book that may be another one.
for owner in ("void BookSession::ReclaimOptionalMemory(void* context) {", "void BookSession::DetachSdHandles() {",
              "void BookSession::Close() {"):
    start = session.index(owner)
    assert "DropChapterMemos();" in session[start:session.index("\n}", start)], owner
# A page is looked for in the file it is in, not in all files of the chapter before it.
files = session[session.index("bool BookSession::PaginateChapter("):session.index("bool BookSession::ShowChapterPage(")]
assert files.index("if (preview && raw < preview->source_chapter) {\n            continue;") < files.index("PaginateSourceChapter(source, built")
assert "std::try_to_lock" in session[session.index("void BookSession::DropChapterMemos()"):][:300]
assert "FirmwarePsramCanAllocate(bytes, kFirmwarePsramReserveBytes)" in session
print(f"chapter text from memory equals the file: {result}, with enough, little and no memory")
