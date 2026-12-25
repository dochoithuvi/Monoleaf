"""Run the actual UI-side Sync controller with small host fakes for the device and network."""
from pathlib import Path
import subprocess
import tempfile

root=Path(__file__).resolve().parents[1]/"overlay/main"
source=root/"ui/apps/book/reader/monoleaf_kosync_reader.cc"
with tempfile.TemporaryDirectory() as tmp:
    tmp=Path(tmp)
    fake={
        "esp_log.h": '#pragma once\n#define ESP_LOGI(tag,...) ((void)(tag))\n',
        "ui/apps/book/book_nav.h": '#pragma once\n#include "fakes.h"\n',
        "ui/apps/book/book_screen_priv.h": '#pragma once\n#include "fakes.h"\n',
        "ui/apps/book/reader/book_reader_overlay.h": '#pragma once\n#include "fakes.h"\n',
        "ui/common/runtime/lvgl/ui_dispatch.h": '#pragma once\n#include "fakes.h"\n',
        "ui/common/widgets/screen_common.h": '#pragma once\n#include "fakes.h"\n',
        "lvgl.h": '#pragma once\n#include "fakes.h"\n',
        "sysmgmt/power/policy/power_policy.h": '#pragma once\n#include "fakes.h"\n',
        "fakes.h": r'''#pragma once
#include <atomic>
#include <string>
#include <memory>
#include <functional>
#include "business/reader/monoleaf_kosync.h"
#include "ui/apps/book/reader/monoleaf_kosync_reader.h"
enum class BookFormat { kEpub };
struct SessionInfo { std::string path="book.epub"; BookFormat format=BookFormat::kEpub; };
struct BookSession {
    enum class NavigationKind { kProgress };
    SessionInfo info;
    int progress=100;
    bool IsOpen() const { return true; }
    const SessionInfo& Info() const { return info; }
    int ReadingProgressX10() const { return progress; }
    int ChapterIndex() const { return 0; }
};
struct State {
    struct Reader {
        std::unique_ptr<BookSession> session=std::make_unique<BookSession>();
        void* content=this;
        std::atomic<bool> opening{false};
        std::atomic<unsigned> open_token{1};
        bool deferred_cleanup=false,standby_paused=false,prefs_reopen_pending=false,layout_again=false;
    } reader;
};
inline State state;
inline State& Book_State(){ return state; }
inline int jumps=0,pushes=0,pulls=0,toasts=0,offline_skips=0;
inline bool connected=true,push_ok=true;
struct lv_timer_t { void(*cb)(lv_timer_t*); };
inline lv_timer_t* live_timer=nullptr;
inline lv_timer_t* lv_timer_create(void(*cb)(lv_timer_t*),unsigned,void*) { live_timer=new lv_timer_t{cb}; return live_timer; }
inline void lv_timer_delete(lv_timer_t* t) { if(t==live_timer) live_timer=nullptr; delete t; }
inline unsigned now_ms=1000;
inline unsigned lv_tick_get() { return now_ms; }
inline unsigned lv_tick_elaps(unsigned t) { return now_ms-t; }
inline void Tick(unsigned minutes=1) { now_ms+=minutes*60000u; if(live_timer) live_timer->cb(live_timer); }
inline bool KosyncNetworkConnected() { return connected; }
inline void ScreenShowToast(const char*) { ++toasts; }
inline std::function<void(bool,const KosyncRemote&)> pending;
inline bool KosyncRequestPull(const std::string&,std::function<void(bool,const KosyncRemote&)> f) {
    ++pulls; pending=std::move(f); return true;
}
inline int power_off_pushes=0;
inline bool KosyncRequestPush(const std::string&,int,int,std::function<void(bool)> done,bool only_if_connected,bool power_off) {
    power_off_pushes+=power_off;
    if(only_if_connected && !connected){ ++offline_skips; if(done) done(false); return true; }
    ++pushes; if(done) done(push_ok); return true;
}
inline int cancels=0,retries=0,note_permille=0,note_highest=0;
inline bool book_open=false;
struct PowerPolicy { static PowerPolicy& GetInstance() { static PowerPolicy p; return p; } void NotifyBookOpen(bool open) { book_open=open; } };
inline void KosyncCancelPull() { ++cancels; if(pending) { auto f=std::move(pending); pending=nullptr; f(false,{}); } }
inline void KosyncRetryPushes() { ++retries; }
inline bool config_loaded=true;
inline bool KosyncConfigLoaded() { return config_loaded; }
inline void KosyncNotePosition(const std::string&,int permille,int highest) { note_permille=permille; note_highest=highest; }
inline bool RequestReaderNavigation(BookSession::NavigationKind,int target) {
    ++jumps; state.reader.session->progress=target; MonoleafKosyncOnReaderNavigation(); return true;
}
inline void HideReadChrome() {}
inline void RequestRenderReaderPage() {}
inline bool ScreenLvAsync(void(*fn)(void*),void* data){ fn(data); return true; }
'''
    }
    for name,content in fake.items():
        path=tmp/name
        path.parent.mkdir(parents=True,exist_ok=True)
        path.write_text(content)
    test=tmp/"test.cc"
    test.write_text(r'''
#include "fakes.h"
#include "ui/common/drawing/rendering/monoleaf_network_view.h"
#include <cassert>
#include <cstdio>
void Open() {
    ++state.reader.open_token;
    state.reader.session->progress=100;
    MonoleafKosyncOnBookOpened();
}
void Offline() {
    auto reply=std::move(pending);
    KosyncRemote r{};r.network_unavailable=true;reply(false,r);
}
void Remote(int position) {
    auto reply=std::move(pending);
    KosyncRemote r{};r.found=true;r.permille=position;reply(true,r);
}
void NetworkReady() {
    monoleaf_network::Inputs inputs{};
    inputs.enabled=true;
    inputs.connected=true;
    monoleaf_network::NotifyOnline(monoleaf_network::Resolve(inputs));
}
int main(){
    NetworkReady();assert(pulls==0 && !book_open);
    Open(); assert(pulls==1 && book_open);Offline();
    monoleaf_network::Inputs offline{};
    offline.enabled=true;
    monoleaf_network::NotifyOnline(monoleaf_network::Resolve(offline));
    assert(pulls==1);
    NetworkReady();assert(pulls==2);
    NetworkReady();assert(pulls==2);
    Remote(750);assert(jumps==1 && state.reader.session->progress==750);
    MonoleafKosyncOnBookClosing();assert(pushes==0 && cancels==0 && retries==1);
    NetworkReady();assert(pulls==2 && retries==2);        // book closed: kept uploads still go out
    Open();Offline();MonoleafKosyncOnReaderNavigation();
    NetworkReady();assert(pulls==3);
    Open();Offline();MonoleafKosyncOnBookClosing();
    NetworkReady();assert(pulls==4);
    Open(); { auto reply=std::move(pending); reply(false,{}); }
    NetworkReady();assert(pulls==5);
    Open();Offline();NetworkReady();assert(pulls==7);
    Offline();NetworkReady();assert(pulls==7);
    Open();auto stale=std::move(pending);
    Open();KosyncRemote r{};r.found=true;r.permille=999;stale(true,r);
    assert(jumps==1 && state.reader.session->progress==100);
    MonoleafKosyncOnReaderNavigation();Remote(222);assert(jumps==1);
    assert(toasts==1);
    // Background push while reading. Wi-Fi off: nothing before a page turn, and Wi-Fi is woken at most every 15 min.
    MonoleafKosyncOnBookClosing();assert(live_timer==nullptr && !book_open);
    int before=pushes;
    connected=false;
    Open();assert(live_timer!=nullptr);Remote(100);Tick(1);assert(pushes==before);
    state.reader.session->progress=120;MonoleafKosyncOnReaderNavigation();
    Tick(5);assert(pushes==before);                 // 6 min after open: too soon to wake Wi-Fi
    Tick(9);assert(pushes==before+1);               // 15 min: one wake push
    Tick(1);assert(pushes==before+1);               // position unchanged: nothing more
    state.reader.session->progress=130;
    Tick(5);assert(pushes==before+1);               // changed, but only 6 min since the last wake push
    state.reader.standby_paused=true;Tick(20);assert(pushes==before+1);   // never while in standby
    state.reader.standby_paused=false;Tick(1);assert(pushes==before+2);
    // Wi-Fi already on: push without waking it, at most once a minute.
    connected=true;state.reader.session->progress=140;Tick(1);assert(pushes==before+3 && offline_skips==0);
    state.reader.session->progress=150;Tick(1);assert(pushes==before+4);
    MonoleafKosyncOnBookClosing();assert(pushes==before+4 && live_timer==nullptr);   // 150 already sent
    // A failed background push pauses background pushes, but closing still uploads.
    connected=false;
    Open();Remote(100);state.reader.session->progress=150;MonoleafKosyncOnReaderNavigation();
    push_ok=false;Tick(15);assert(pushes==before+5);
    push_ok=true;state.reader.session->progress=160;connected=true;Tick(20);assert(pushes==before+5);
    MonoleafKosyncOnBookClosing();assert(pushes==before+6);
    // Power-off uploads only when the network is already connected.
    Open();Remote(100);state.reader.session->progress=170;MonoleafKosyncOnReaderNavigation();
    connected=false;MonoleafKosyncOnPowerOff();assert(pushes==before+6 && offline_skips==1 && live_timer==nullptr);
    Open();Remote(100);state.reader.session->progress=180;MonoleafKosyncOnReaderNavigation();
    connected=true;config_loaded=false;MonoleafKosyncOnPowerOff();assert(pushes==before+6);  // would read flash
    config_loaded=true;MonoleafKosyncOnPowerOff();assert(pushes==before+7);
    assert(power_off_pushes==2);  // kept in flash, whatever becomes of the upload
    // Going back from 40% to 10%: the server answers its old 40% again and the book stays at 10%.
    Open();Remote(400);assert(state.reader.session->progress==400);
    state.reader.session->progress=100;MonoleafKosyncOnReaderNavigation();
    MonoleafKosyncOnBookClosing();assert(note_permille==100 && note_highest==400);
    const int jumped=jumps;
    Open(); { auto reply=std::move(pending);pending=nullptr;KosyncRemote old{};old.found=old.outdated=true;old.permille=400;reply(true,old); }
    assert(jumps==jumped && state.reader.session->progress==100);
    // Closing before the answer ends the pull; a failure of that book's upload does not pause the next book.
    push_ok=false;state.reader.session->progress=150;MonoleafKosyncOnReaderNavigation();MonoleafKosyncOnBookClosing();
    push_ok=true;before=cancels;
    Open();MonoleafKosyncOnBookClosing();assert(cancels==before+1);
    Open();Remote(100);before=pushes;state.reader.session->progress=160;MonoleafKosyncOnReaderNavigation();
    Tick(1);assert(pushes==before+1);
    std::puts("PASS real KoSync reader controller: reconnect once, local navigation wins, no stale jump/push or auth retry; "
              "background push free while online, Wi-Fi woken at most every 15 min, paused after a failure; "
              "power-off push only when connected");
}
''')
    exe=tmp/"test"
    subprocess.run(["g++","-std=c++17","-O2","-Wall","-Wextra","-Werror","-I",str(tmp),"-I",str(root),
                    str(source),str(test),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)

# The document hash belongs to one version of the file: a book replaced under the same name gets a new one.
client=(root/"business/reader/monoleaf_kosync.cc").read_text()
hash_code=client[client.index("static std::mutex s_hash_mutex;"):client.index("// KOReader kosync \"Filename\" method")]
code=r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <sys/stat.h>
static int reads=0; static bool card=true;
struct Md5 { std::string all; void Update(const uint8_t* p,size_t n){++reads;all.append(reinterpret_cast<const char*>(p),n);} std::string HexDigest(){return all;} };
struct SdAccessTransaction { explicit operator bool() const { return card; } };
'''+hash_code+r'''
static void Put(const char* path,const char* text){FILE* f=std::fopen(path,"wb");std::fputs(text,f);std::fclose(f);}
int main(int,char** argv){
    const std::string path=argv[1];
    card=false;assert(PartialMd5(path).empty());card=true;
    Put(argv[1],"first");assert(PartialMd5(path)=="first"&&reads==1);
    assert(PartialMd5(path)=="first"&&reads==1);
    Put(argv[1],"second one");assert(PartialMd5(path)=="second one"&&reads==2);
    card=false;assert(PartialMd5(path)=="second one"&&reads==2);
}
'''
with tempfile.TemporaryDirectory() as tmp:
    (Path(tmp)/"hash.cc").write_text(code)
    subprocess.run(["g++","-std=c++17","-Wall",str(Path(tmp)/"hash.cc"),"-o",str(Path(tmp)/"hash")],check=True)
    subprocess.run([str(Path(tmp)/"hash"),str(Path(tmp)/"book.epub")],check=True)
print("PASS KoSync hash follows a replaced book")

# The real client over a fake server, network and workers: congestion, kept uploads, going back.
fakes={
    "esp_log.h": "#pragma once\n#define ESP_LOGI(t,...) ((void)(t))\n#define ESP_LOGW(t,...) ((void)(t))\n#define ESP_LOGE(t,...) ((void)(t))\n#define ESP_LOGD(t,...) ((void)(t))\n",
    "esp_timer.h": '#pragma once\n#include "sim.h"\ninline long long esp_timer_get_time(){return sim::now_us;}\n',
    "cJSON.h": r"""#pragma once
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
// Flat objects only, written as key=value; with a leading # for numbers.
struct cJSON { std::map<std::string,cJSON*> items; bool number=false; double valuedouble=0; std::string text; char* valuestring=nullptr; };
inline cJSON* cJSON_CreateObject(){return new cJSON;}
inline void cJSON_AddStringToObject(cJSON* o,const char* k,const char* v){auto* i=new cJSON;i->text=v;i->valuestring=i->text.data();o->items[k]=i;}
inline void cJSON_AddNumberToObject(cJSON* o,const char* k,double v){auto* i=new cJSON;i->number=true;i->valuedouble=v;o->items[k]=i;}
inline char* cJSON_PrintUnformatted(cJSON* o){std::string s;for(auto& [k,i]:o->items)s+=k+"="+(i->number?"#"+std::to_string(i->valuedouble):i->text)+";";return strdup(s.c_str());}
inline cJSON* cJSON_Parse(const char* t){auto* o=new cJSON;std::string s=t;size_t a=0;while(a<s.size()){size_t e=s.find(';',a),q=s.find('=',a);std::string k=s.substr(a,q-a),v=s.substr(q+1,e-q-1);if(v[0]=='#')cJSON_AddNumberToObject(o,k.c_str(),std::atof(v.c_str()+1));else cJSON_AddStringToObject(o,k.c_str(),v.c_str());a=e+1;}return o;}
inline const cJSON* cJSON_GetObjectItemCaseSensitive(const cJSON* o,const char* k){auto i=o->items.find(k);return i==o->items.end()?nullptr:i->second;}
inline bool cJSON_IsNumber(const cJSON* i){return i&&i->number;}
inline bool cJSON_IsString(const cJSON* i){return i&&!i->number;}
inline void cJSON_Delete(cJSON* o){if(!o)return;for(auto& [k,i]:o->items)delete i;delete o;}
inline void cJSON_free(void* p){std::free(p);}
""",
    "sim.h": r"""#pragma once
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
namespace sim {
inline long long now_us=1;
inline bool online=true, reachable=true, keep_furthest=false;
inline int requests=0, network_jobs_max=0, status=200, writes=0;
inline std::map<std::string,std::string> server;   // document -> stored record
inline std::map<std::string,double> place;
inline std::string order;
inline std::map<std::string,std::string> nvs;
inline std::function<void()> during;               // runs in the middle of a request
}
""",
    "boards/common/board/board.h": r"""#pragma once
#include "sim.h"
#include "cJSON.h"
struct Http {
    bool cancelled=false; std::string body,answer; long long deadline=0;
    void SetTimeout(int){} void SetRequestDeadline(long long d){deadline=d;} void SetHeader(const std::string&,const std::string&){}
    void SetContent(std::string&& b){body=std::move(b);} void Close(){} void Cancel(){cancelled=true;}
    bool Open(const std::string& method,const std::string& url){
        ++sim::requests; if(!(deadline>sim::now_us)) std::abort();
        if(sim::during){auto f=std::move(sim::during);sim::during=nullptr;f();}
        if(cancelled||!sim::reachable)return false;
        sim::order+=method[0];
        if(sim::status!=200)return true;
        if(method=="PUT"){
            cJSON* o=cJSON_Parse(body.c_str());const std::string id=o->items["document"]->text;const double at=o->items["percentage"]->valuedouble;
            if(!sim::keep_furthest||at>=sim::place[id]){sim::place[id]=at;sim::server[id]=body;}
            cJSON_Delete(o);
        }else answer=sim::server[url.substr(url.rfind('/')+1)];
        return true;
    }
    int GetStatusCode(){return sim::status;} std::string ReadAll(){return answer;}
};
struct Network { std::unique_ptr<Http> CreateHttp(int){return std::make_unique<Http>();} };
struct Board {
    static Board& GetInstance(){static Board b;return b;}
    bool IsWifiConfigMode(){return false;} bool IsNetworkReady(){return sim::online;} bool EnsureNetworkReady(int){return sim::online;}
    Network* GetNetwork(){static Network n;return &n;} std::string GetUuid(){return "me";}
};
""",
    "boards/common/storage/sd_access.h": "#pragma once\nstruct SdAccessTransaction { explicit operator bool() const { return true; } };\n",
    "infra/storage/settings.h": r"""#pragma once
#include "sim.h"
struct Settings { Settings(const char*,bool){}
    bool GetBool(const std::string& k,bool d){return sim::nvs.count(k)?sim::nvs[k]=="1":d;} std::string GetString(const std::string& k,const std::string& d){return sim::nvs.count(k)?sim::nvs[k]:d;}
    bool SetBool(const std::string& k,bool v){sim::nvs[k]=v?"1":"0";return true;} bool SetString(const std::string& k,const std::string& v){sim::nvs[k]=v;++sim::writes;return true;}
    bool Commit(){return true;} bool ReadFailed()const{return false;} };
""",
    "sysmgmt/power/policy/power_policy.h": "#pragma once\nenum class PowerNeed{OtaDownload};struct PowerNeedHold{explicit PowerNeedHold(PowerNeed){} ~PowerNeedHold(){}};\n",
    "sysmgmt/tasks/task_executor.h": r"""#pragma once
#include <algorithm>
#include "sim.h"
enum class TaskDomain{Network,Storage};
struct TaskExecutor {
    static std::deque<std::function<void()>>& Jobs(TaskDomain d){static std::deque<std::function<void()>> jobs[2];return jobs[int(d)];}
    static bool Schedule(std::function<void()> f,TaskDomain d){auto& q=Jobs(d);if(q.size()>=(d==TaskDomain::Network?4u:16u))return false;q.push_back(std::move(f));
        if(d==TaskDomain::Network)sim::network_jobs_max=std::max<int>(sim::network_jobs_max,q.size());
        return true;}
    static void Run(TaskDomain d){auto& q=Jobs(d);while(!q.empty()){auto f=std::move(q.front());q.pop_front();f();}}
};
""",
}
code=r"""
#include <algorithm>
#include <cassert>
#include <cstdio>
#include "business/reader/monoleaf_kosync.cc"
static void Storage(){TaskExecutor::Run(TaskDomain::Storage);}
static void Settle(){for(int i=0;i<4;++i){Storage();TaskExecutor::Run(TaskDomain::Network);}}
static std::string Id(const std::string& name){return KosyncMd5Hex(name);}
static void Other(const std::string& book,double at,long long when){
    const std::string id=Id(book);sim::place[id]=at;
    sim::server[id]="percentage=#"+std::to_string(at)+";device=other;device_id=other;timestamp=#"+std::to_string(when)+";";
}
static KosyncRemote Pull(const std::string& book){
    KosyncRemote got;int calls=0;assert(KosyncRequestPull(book,[&](bool ok,const KosyncRemote& r){++calls;assert(ok);got=r;}));Settle();assert(calls==1);return got;
}
// As the settings page does it: the client answers from RAM after its first read.
static void Enable(bool on){auto c=KosyncLoadConfig();c.enabled=on;assert(KosyncSaveConfig(c));}
static double Place(const std::string& book){return sim::place[Id(book)];}
int main(){
    sim::nvs={{"enabled","1"},{"user","reader"},{"key","k"},{"match_fn","1"}};
    // Offline, eight books opened and closed: one job on the shared worker, every caller answered, nothing lost.
    sim::online=false;int answers=0,failures=0;
    for(int i=0;i<8;++i){
        const std::string book="b"+std::to_string(i);
        assert(KosyncRequestPull(book,[&](bool ok,const KosyncRemote&){++answers;assert(!ok);}));Storage();
        KosyncCancelPull();
        assert(KosyncRequestPush(book,100+i,0,[&](bool ok){assert(!ok);++failures;}));Storage();
    }
    assert(sim::network_jobs_max==1);Settle();
    assert(answers==8&&failures==8&&sim::requests==0&&s_pushes.size()==8);
    // A later position of a book replaces the kept one. Not retried before the gap is over; sent once online.
    assert(KosyncRequestPush("b3",333,0,{}));Settle();assert(s_pushes.size()==8);
    sim::online=true;KosyncRetryPushes();Settle();assert(sim::requests==0);
    sim::now_us+=kMaxRetryGapUs;KosyncRetryPushes();Settle();
    // Each kept upload asks first whether another device has read on since.
    assert(s_pushes.empty()&&sim::requests==16&&Place("b3")>0.3329&&Place("b7")>0.1069);
    KosyncRetryPushes();Settle();assert(sim::requests==16&&sim::nvs["unsent"].empty());
    // A pull ended while its request runs: no answer used, the upload of that book follows at once.
    Other("b1",0.5,1);sim::order.clear();bool ended=false;
    assert(KosyncRequestPull("b1",[&](bool ok,const KosyncRemote&){assert(!ok);ended=true;}));Storage();
    sim::during=[]{KosyncCancelPull();assert(KosyncRequestPush("b1",200,0,{}));Storage();};
    Settle();assert(ended&&sim::order=="P"&&Place("b1")<0.21);
    // Closed and reopened at once: the upload goes before the pull.
    sim::order.clear();assert(KosyncRequestPush("b1",210,0,{}));assert(KosyncRequestPull("b1",{}));Settle();assert(sim::order=="PG");
    // A server that keeps the furthest position: back from 40% to 10%, it still answers 40%, which is not news.
    sim::keep_furthest=true;Other("book",0.4,2000000000);
    auto r=Pull("book");assert(r.found&&!r.outdated&&r.permille==400);
    KosyncNotePosition("book",100,400);assert(KosyncRequestPush("book",100,0,{}));Settle();
    assert(Place("book")>0.39);r=Pull("book");assert(r.found&&r.outdated);
    const int writes=sim::writes;KosyncNotePosition("book",120,120);Settle();assert(sim::writes==writes);  // reading on: no flash write
    s_left.clear();s_left_loaded=false;                                                              // after a restart
    r=Pull("book");assert(r.outdated);
    Other("book",0.45,2000000001);r=Pull("book");assert(!r.outdated&&r.permille==450);                 // really new
    KosyncNotePosition("book",410,410);Settle();assert(sim::nvs["left"].empty());
    // An ordinary server took the lower position: 40% from another device later is news again.
    sim::keep_furthest=false;KosyncNotePosition("two",100,400);assert(KosyncRequestPush("two",100,0,{}));Settle();
    r=Pull("two");assert(r.same_device&&!r.outdated);Settle();
    Other("two",0.4,2000000002);r=Pull("two");assert(!r.outdated);
    // Read here offline, after the other device saved: this one is newer. Before it: the other one is.
    for(const bool newer_here:{true,false}){
        Other("three",0.3,newer_here?1600000000:4000000000);
        sim::online=false;assert(KosyncRequestPush("three",600,0,{}));Settle();sim::online=true;
        r=Pull("three");assert(r.outdated==newer_here);assert(s_pushes.empty());
        assert(newer_here?Place("three")>0.59:Place("three")<0.31);
    }
    // Closed without Wi-Fi, then switched off: the position is known after the start, and the older one of another device
    // does not move the book back (from 6.4% to 1.8% in the report). It goes out with the next connection.
    const auto restart=[]{s_pushes.clear();s_unsent.clear();s_unsent_loaded=false;s_left.clear();s_left_loaded=false;s_retry_at_us=0;};
    Other("five",0.018,1600000000);
    sim::online=false;assert(KosyncRequestPush("five",64,3,{}));Settle();restart();sim::online=true;
    r=Pull("five");assert(r.outdated&&r.permille==18);assert(Place("five")>0.0639&&sim::nvs["unsent"].empty());
    restart();Other("five",0.2,4000000000);r=Pull("five");assert(!r.outdated&&r.permille==200);          // sent: news is news
    // The same with the power gone before the upload could even be tried, and without Wi-Fi after the start.
    Other("six",0.018,1600000000);
    sim::online=true;assert(KosyncRequestPush("six",64,3,{},true,true));Storage();restart();
    TaskExecutor::Jobs(TaskDomain::Network).clear();s_lane_scheduled=false;
    sim::online=false;ended=false;assert(KosyncRequestPull("six",[&](bool ok,const KosyncRemote&){ended=!ok;}));Settle();
    assert(ended&&s_pushes.size()==1&&!sim::nvs["unsent"].empty());
    sim::online=true;sim::now_us+=kMaxRetryGapUs;KosyncRetryPushes();Settle();
    assert(s_pushes.empty()&&Place("six")>0.0639&&sim::nvs["unsent"].empty());
    // Switched off for days while another device read on: that one is not overwritten, whether its book is opened or not.
    for(const bool opened:{true,false}){
        Other("seven",0.018,1600000000);
        sim::online=false;assert(KosyncRequestPush("seven",64,3,{}));Settle();restart();
        Other("seven",0.3,4000000000);sim::online=true;
        r=Pull(opened?"seven":"else");assert(!opened||(!r.outdated&&r.permille==300));
        assert(s_pushes.empty()&&Place("seven")>0.29&&Place("seven")<0.31&&sim::nvs["unsent"].empty());
    }
    // Online the flash is not written; offline once per position, however often the upload is tried.
    {
        sim::online=true;int before=sim::writes;assert(KosyncRequestPush("eight",500,0,{}));Settle();assert(sim::writes==before);
        sim::online=false;assert(KosyncRequestPush("eight",510,0,{}));Settle();assert(sim::writes==before+1);
        for(int i=0;i<3;++i){sim::now_us+=kMaxRetryGapUs;KosyncRetryPushes();Settle();}
        assert(sim::writes==before+1&&s_pushes.size()==1);
        sim::online=true;sim::now_us+=kMaxRetryGapUs;KosyncRetryPushes();Settle();assert(sim::writes==before+2&&s_pushes.empty());
    }
    // Damaged entries are skipped, whole ones used, never more than fit.
    {
        const std::string id=Id("nine"),good=id+":700:-1:1700000000:1;";
        for(const std::string& bad:{std::string("x"),std::string(";;:"),id,id+":",id+":1:2:3",id+":1001:0:1700000000:1;",id+":5:0:0:1;",
                                    id+":5:0:1700000000:2;",id+":5:0:1700000000:1:9;","Z"+id.substr(1)+":5:0:1700000000:1;"}){
            restart();sim::nvs["unsent"]=bad+(bad.back()==';'?"":";")+good;assert(LoadUnsent());
            assert(s_pushes.size()==1&&s_pushes[0].permille==700&&s_pushes[0].chapter==-1&&s_pushes[0].waiting);
        }
        restart();std::string many;for(int i=0;i<40;++i)many+=Id(std::to_string(i))+":5:0:1700000000:1;";
        sim::nvs["unsent"]=many;assert(LoadUnsent()&&s_pushes.size()==kMaxWaitingPushes&&s_unsent.size()==kMaxWaitingPushes);
        sim::nvs["unsent"].clear();restart();
    }
    // A refusal is final, a server fault is kept; switching sync off drops what is kept.
    sim::status=401;assert(KosyncRequestPush("four",1,0,{}));Settle();assert(s_pushes.empty());
    sim::status=503;assert(KosyncRequestPush("four",1,0,{}));Settle();assert(s_pushes.size()==1);
    Enable(false);sim::now_us+=kMaxRetryGapUs*2;KosyncRetryPushes();Settle();assert(s_pushes.empty());
    // No room on the network worker: the pull is answered, the upload kept.
    Enable(true);sim::status=200;
    for(int i=0;i<4;++i)assert(TaskExecutor::Schedule([]{},TaskDomain::Network));
    ended=false;assert(KosyncRequestPull("b1",[&](bool ok,const KosyncRemote&){ended=!ok;}));Storage();assert(ended);
    assert(KosyncRequestPush("b1",300,0,{}));Storage();assert(s_pushes.size()==1);Settle();
    sim::now_us+=kMaxRetryGapUs;KosyncRetryPushes();Settle();assert(s_pushes.empty()&&Place("b1")>0.29);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    tmp=Path(tmp)
    for name,content in fakes.items():
        path=tmp/name;path.parent.mkdir(parents=True,exist_ok=True);path.write_text(content)
    (tmp/"client.cc").write_text(code)
    subprocess.run(["g++","-std=c++17","-O1","-g","-fsanitize=address,undefined","-fno-sanitize-recover=all","-Wall","-Wextra","-Werror",
                    "-I",str(tmp),"-I",str(root),str(tmp/"client.cc"),"-o",str(tmp/"client")],check=True)
    subprocess.run([str(tmp/"client")],check=True)
print("PASS KoSync client: one network job, latest position per book kept and sent later, going back is not undone")
