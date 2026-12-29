"""Home shows the covers it still has in its first picture, also after a standby, and only then asks the card whether
the books are the same files. Coming back from a book used to load the three recent covers again every time."""
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
home = (ROOT / "ui/home/home_minimal.cc").read_text()


def chunk(first, after):
    start = home.index(first)
    return home[start:home.index(after, start)]


source = r'''
#include <atomic>
#include <cassert>
#include <cstdint>
#include <functional>
#include <memory>
#include <new>
#include <string>
#include <vector>
#include <sys/stat.h>
#include "ui/home/monoleaf_kept_covers.h"
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define LV_OBJ_FLAG_HIDDEN 1
static const char* kTag="t";
static unsigned mount_now=1; static bool quiet=false; static int64_t now_us=1;
static unsigned SdAccessMountGeneration(){return mount_now;} static bool SdAccessIsQuiescing(){return quiet;}
static int64_t esp_timer_get_time(){return now_us;}
struct SdAccessTransaction{explicit operator bool()const{return !quiet;}};
struct RasterImage{int id=0;bool empty()const{return id==0;}};
// Widgets: a box holds its label and the picture. `changes` counts what the panel would have to draw again.
static int changes=0;
struct lv_obj_t{std::vector<lv_obj_t*> kids;lv_obj_t* parent=nullptr;int image=0;bool hidden=false;std::string text;};
static uint32_t lv_obj_get_child_count(lv_obj_t* o){return o->kids.size();}
static lv_obj_t* lv_obj_get_child(lv_obj_t* o,int i){return i<0?o->kids[o->kids.size()+i]:o->kids[i];}
static void lv_obj_delete(lv_obj_t* o){auto& k=o->parent->kids;for(size_t i=0;i<k.size();++i)if(k[i]==o){k.erase(k.begin()+i);break;}delete o;++changes;}
static void lv_obj_set_flag(lv_obj_t* o,int,bool v){o->hidden=v;} static void lv_obj_add_flag(lv_obj_t* o,int){o->hidden=true;}
static void lv_obj_clear_flag(lv_obj_t* o,int){o->hidden=false;} static void lv_label_set_text(lv_obj_t* o,const char* t){o->text=t;}
static const char* lv_label_get_text(lv_obj_t* o){return o->text.c_str();}
static void lv_timer_ready(int*){}
static bool AttachHeroImage(lv_obj_t* p,const std::shared_ptr<RasterImage>& i,int,int){auto* o=new lv_obj_t;o->parent=p;o->image=i->id;p->kids.push_back(o);++changes;return true;}
struct HomeUi{bool root=false,minimal=true;std::string path;lv_obj_t *cover=nullptr,*fallback=nullptr,*title=nullptr,*author=nullptr;bool cover_ready=false;
    int cover_w=1,cover_h=1;int64_t cover_retry_us=0;int* timer=nullptr;std::string recent_paths[3];lv_obj_t* recent_covers[3]={};
    lv_obj_t* recent_fallbacks[3]={};lv_obj_t* recent_names[3]={};bool recent_shown[3]={};int recent_cover_w=139,recent_cover_h=199;} s;
static void SetHomeTitle(const std::string&){} static void ShowOneBookCover(){}
static bool MlCoverMemoKnownMissing(const std::string&){return false;}
static std::atomic<uint32_t> s_recent_epoch{0},s_recent_pending_mask{0},s_recent_cover_ready_mask{0},s_cover_gen{0};
static std::atomic<int64_t> s_recent_retry_us{0}; static std::atomic<unsigned> s_recent_retry_count[3]={0,0,0};
static constexpr unsigned kMaxRecentCoverRetries=3; static constexpr int64_t kRecentCoverRetryBaseUs=1000000;
static std::string s_pending_hero; static bool ApplyEarlyCover(){return false;}
// The card and the task that reads it.
struct File{size_t size;int64_t mtime;int cover;}; static std::vector<std::pair<std::string,File>> card; static int decodes=0;
static File* OnCard(const std::string& p){for(auto& f:card)if(f.first==p)return &f.second;return nullptr;}
static int CardStat(const char* p,struct stat* st){auto* f=OnCard(p);if(!f){errno=ENOENT;return -1;}st->st_size=f->size;st->st_mtime=f->mtime;return 0;}
#define stat(p,st) CardStat(p,st)
static std::vector<std::function<void()>> tasks,ui;
enum class TaskDomain{Storage,Image}; struct TaskExecutor{static bool Schedule(std::function<void()> f,TaskDomain){tasks.push_back(std::move(f));return true;}};
static bool ScreenLvAsync(void(*f)(void*),void* a){ui.push_back([=]{f(a);});return true;}
static void Run(){while(!tasks.empty()||!ui.empty()){auto t=std::move(tasks);tasks.clear();for(auto& f:t)f();auto u=std::move(ui);ui.clear();for(auto& f:u)f();}}
enum class HomeStyle{Minimal,Classic,OneBook}; static HomeStyle style=HomeStyle::Minimal;
static HomeStyle BookHomeSnapshotHomeStyle(){return style;} static bool HomeMinimal_IsClassic(){return style==HomeStyle::Classic;}
static std::vector<std::string> activity; static void BookHomeSnapshotLoadRecentAbsPaths(std::vector<std::string>& v){v=activity;}
static void MlActivityRecent(std::vector<std::string>&){}
#define DISPLAY_CONTENT_W 680
#define DISPLAY_CONTENT_H 1210
struct RecentCoverResult;
static void ReadRecentCover(const std::string&,const struct ::stat&,bool,size_t,int64_t,uint32_t,RecentCoverResult&);
''' + chunk("static void RecentCoverFrame(", "/* ---------- Điều hướng") \
    + chunk("static std::atomic<bool> s_covers_paused{false};", "static std::string s_pending_hero;") \
    + chunk("struct CoverResult {", "// The saved cover file beside the book") \
    + chunk("static bool HeroMatches(", "static void FreeCoverImage(") \
    + chunk("static bool ShowCachedHero() {", "// At power-on the cover is often decoded") \
    + r'''
// Stands in for the worker of the big cover; the comparison is the one of RequestHero.
static void RequestHero(const std::string& path,int,int){
    if(HeroMatches(path))return;
    const auto gen=s_cover_gen.fetch_add(1)+1; const auto mount=mount_now;
    const bool kept=HeroKept(path);const size_t kept_bytes=kept?s_hero.bytes:0;const int64_t kept_mtime=kept?s_hero.mtime:0;
    tasks.push_back([=]{auto* r=new CoverResult;r->gen=gen;r->path=path;r->mount=mount;if(auto* f=OnCard(path);f&&!quiet){
        r->bytes=f->size;r->mtime=f->mtime;
        if(kept&&kept_bytes==r->bytes&&kept_mtime==r->mtime)r->unchanged=r->final=true;
        else{++decodes;r->image.id=f->cover;r->final=true;}}
        ScreenLvAsync(ApplyCover,r);});
}
''' + chunk("static void LoadCovers(int max_w,int max_h){", "/* ---------- Tự nhập") \
    + chunk("struct RecentCoverResult {", "static bool LoadRecentCoverFromMemo(") + r'''
static void ReadRecentCover(const std::string& path,const struct ::stat& st,bool kept,size_t kept_bytes,int64_t kept_mtime,uint32_t,RecentCoverResult& r){
    r.bytes=st.st_size;r.mtime=st.st_mtime;r.title="Title of "+path;
    if(kept&&kept_bytes==r.bytes&&kept_mtime==r.mtime){r.unchanged=true;return;}
    ++decodes;r.image.id=OnCard(path)->cover;r.definitely_missing=r.image.empty();
}
''' + chunk("static void LoadRecentCovers(int w,int h){", "static void OnRecentClicked(") + r'''
static lv_obj_t* Box(lv_obj_t*& label){auto* b=new lv_obj_t;label=new lv_obj_t;label->parent=b;b->kids.push_back(label);return b;}
static void Leave(){s_recent_epoch.fetch_add(1);s_recent_pending_mask=0;s_recent_retry_us=0;s_recent_cover_ready_mask=0;for(auto& c:s_recent_retry_count)c=0;s=HomeUi{};}
static void Home(){
    Leave();s.root=true;s.path=activity[0];s.cover=Box(s.fallback);
    RecentCoverFrame(DISPLAY_CONTENT_W,DISPLAY_CONTENT_H,s.recent_cover_w,s.recent_cover_h);
    for(int i=0;i<3&&i+1<int(activity.size());++i){s.recent_paths[i]=activity[i+1];s.recent_covers[i]=Box(s.recent_fallbacks[i]);s.recent_names[i]=new lv_obj_t;s.recent_names[i]->text="file";}
    LoadRecentCovers(s.recent_cover_w,s.recent_cover_h);LoadCovers(1,1);
}
static int Shown(lv_obj_t* box){return box->kids.size()>1?box->kids[1]->image:0;}
static bool All(int hero,int a,int b,int c){return Shown(s.cover)==hero&&Shown(s.recent_covers[0])==a&&Shown(s.recent_covers[1])==b&&Shown(s.recent_covers[2])==c;}
static void Open(const std::string& path){
    std::vector<std::string> next{path};for(auto& p:activity)if(p!=path)next.push_back(p);activity=next;
    Leave();RequestHero(path,1,1);WarmRecentCovers(path);Run();
}
int main(){
    card={{"a",{10,1,1}},{"b",{20,2,2}},{"c",{30,3,3}},{"d",{40,4,4}},{"e",{50,5,5}}};
    activity={"a","b","c","d","e"};
    Home();assert(All(0,0,0,0));Run();assert(All(1,2,3,4)&&decodes==4&&!s.recent_fallbacks[0]->text.size()&&s.recent_fallbacks[0]->hidden);
    // The names of the books come with their covers.
    for(int i=0;i<3;++i)assert(s.recent_names[i]->text=="Title of "+activity[i+1]);
    // The same book again: all four are in the first picture, and asking the card changes nothing on it.
    Open("a");decodes=0;Home();assert(All(1,2,3,4));changes=0;Run();assert(All(1,2,3,4)&&changes==0&&decodes==0);
    assert(s_recent_cover_ready_mask==7&&s_recent_retry_us==0);
    // Asleep in the book: the card was mounted again.
    Open("a");++mount_now;assert(!HeroMatches("a"));decodes=0;Home();assert(All(1,2,3,4));changes=0;Run();
    assert(changes==0&&decodes==0&&HeroMatches("a"));
    // The card is mounted again while the cover is decoded (asleep right after opening): it is kept for the sleep, and Home
    // still compares it.
    s_hero=HeroCache{};RequestHero("a",1,1);++mount_now;Leave();{auto t=std::move(tasks);tasks.clear();for(auto& f:t)f();}
    s.root=false;Run();assert(HeroKept("a"));Home();assert(Shown(s.cover)==1);changes=0;Run();assert(changes==0);
    Leave();s_hero=HeroCache{};RequestHero("a",1,1);{auto t=std::move(tasks);tasks.clear();for(auto& f:t)f();}++mount_now;Run();
    assert(HeroKept("a")&&!HeroMatches("a"));decodes=0;Home();assert(Shown(s.cover)==1);changes=0;Run();
    assert(changes==0&&decodes==0&&HeroMatches("a"));
    // Another recent book: the one before it moves down, and its small cover was made ready while reading.
    Open("c");decodes=0;Home();assert(All(3,1,2,4));changes=0;Run();assert(changes==0&&decodes==0);
    Open("e");decodes=0;Home();assert(All(5,3,1,2));changes=0;Run();assert(changes==0&&decodes==0);
    // A replaced book shows its new cover, in both places; a deleted one its name.
    ++mount_now;OnCard("e")->mtime=9;OnCard("e")->cover=55;OnCard("c")->size=31;OnCard("c")->cover=33;
    card.erase(card.begin());                                               // a
    Home();assert(All(5,3,1,2));Run();assert(All(55,33,1,2));
    card.push_back({"a",{10,7,0}});++mount_now;Home();Run();               // a: a new file without a cover
    assert(All(55,33,0,2)&&!s.recent_fallbacks[1]->hidden&&s.recent_fallbacks[0]->hidden);
    // The card is busy: what is kept stays, and it is asked again later.
    ++mount_now;quiet=true;Home();Run();assert(Shown(s.cover)==55&&Shown(s.recent_covers[0])==33&&s_recent_retry_us>0);
    quiet=false;now_us+=20000000;LoadCovers(1,1);LoadRecentCovers(s.recent_cover_w,s.recent_cover_h);changes=0;Run();
    assert(changes==0&&HeroMatches("e")&&s_recent_cover_ready_mask!=0);
    // A result for a Home that is gone never reaches the next page, but is kept for the next Home.
    Leave();s_kept_recents=decltype(s_kept_recents){};Home();
    {auto running=std::move(tasks);tasks.clear();for(auto& f:running)f();}
    Leave();Run();Home();assert(Shown(s.recent_covers[0])==33);Run();
    // A book opens while the covers of the one before it are still being loaded: they stop, and the next page asks again.
    style=HomeStyle::Minimal;s_kept_recents=decltype(s_kept_recents){};Leave();WarmRecentCovers("e");assert(tasks.size()==1);
    decodes=0;HomeMinimal_PauseCovers();Run();assert(decodes==0);WarmRecentCovers("e");Run();assert(decodes==0);
    s_covers_paused=false;WarmRecentCovers("e");{const CoverPause pause;assert(!pause.Hit());HomeMinimal_PauseCovers();s_covers_paused=false;assert(pause.Hit());}
    Run();assert(decodes==3);
    // The other styles have no recent covers: nothing is read for them.
    Leave();style=HomeStyle::OneBook;s_kept_recents=decltype(s_kept_recents){};WarmRecentCovers("e");assert(tasks.empty());
    // The store keeps the newest, once per book.
    kept_covers::Store<int,2> store;const auto put=[&](const char* p,int w,int v){store.Put(p,w,1,0,0,std::make_shared<int>(v));};
    put("x",1,1);put("y",1,2);assert(*store.Find("x",1,1)->image==1);put("z",1,3);assert(!store.Find("y",1,1)&&store.Find("x",1,1));
    put("x",2,4);assert(!store.Find("x",1,1)&&*store.Find("x",2,1)->image==4&&store.Find("z",1,1));store.Forget("z");assert(!store.Find("z",1,1));
}
'''
with tempfile.TemporaryDirectory() as tmp:
    cc = Path(tmp) / "kept.cc"
    cc.write_text(source)
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-Wno-unused-variable",
                    "-fsanitize=address,undefined", "-I", str(ROOT), str(cc), "-o", str(Path(tmp) / "kept")], check=True)
    subprocess.run([str(Path(tmp) / "kept")], check=True, env={"ASAN_OPTIONS": "detect_leaks=0"})

request = chunk("static void RequestHero(", "void HomeMinimal_PrewarmCover(")
compare = request.index("if(kept&&kept_bytes==result->bytes&&kept_mtime==result->mtime){")
read = chunk("static void ReadRecentCover(const std::string& path,const struct stat& st", "static void LoadRecentCovers(")
assert read.index("MonoleafLibrary_ReadKnownBook(") < read.index("result.unchanged=true;return;")
assert request.index("if(stat(path.c_str(),&st)!=0)outcome") < compare < request.index("MlAudioDecodeCover(")
assert "WarmRecentCovers(path);" in chunk("void HomeMinimal_PrewarmCover(", "void HomeMinimal_PrepareFirstCover(")
# "All books" lies below the line over the recent books and no longer covers a part of it.
reading = chunk("static void BuildReadingHome(", "static void BuildOneBook(")
assert "pos(divider,36,854);" in reading and "pos(all,458,856);" in reading

# Audiobooks: covers in memory come with the names, and are only compared with the card.
audio = (ROOT / "ui/home/monoleaf_audiobooks.cc").read_text()
load = audio[audio.index("void LoadCovers(){"):audio.index("std::string RowMeta(")]
assert load.index("GetListThumbnailNow(") < load.index("TaskExecutor::Schedule(") < load.index("MlAudioCoverCurrent(") < \
    load.index("!MlAudioDecodeCover(")
print("home kept covers ok")
