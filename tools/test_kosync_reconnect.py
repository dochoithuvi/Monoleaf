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
inline bool KosyncRequestPush(const std::string&,int,int,std::function<void(bool)> done,bool only_if_connected) {
    if(only_if_connected && !connected){ ++offline_skips; if(done) done(false); return true; }
    ++pushes; if(done) done(push_ok); return true;
}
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
    NetworkReady();assert(pulls==0);
    Open(); assert(pulls==1);Offline();
    monoleaf_network::Inputs offline{};
    offline.enabled=true;
    monoleaf_network::NotifyOnline(monoleaf_network::Resolve(offline));
    assert(pulls==1);
    NetworkReady();assert(pulls==2);
    NetworkReady();assert(pulls==2);
    Remote(750);assert(jumps==1 && state.reader.session->progress==750);
    MonoleafKosyncOnBookClosing();assert(pushes==0 && monoleaf_network::online_observer==nullptr);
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
    MonoleafKosyncOnBookClosing();assert(live_timer==nullptr);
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
    connected=true;MonoleafKosyncOnPowerOff();assert(pushes==before+7);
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
