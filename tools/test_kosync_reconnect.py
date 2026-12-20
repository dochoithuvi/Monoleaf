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
inline int jumps=0,pushes=0,pulls=0;
inline std::function<void(bool,const KosyncRemote&)> pending;
inline bool KosyncRequestPull(const std::string&,std::function<void(bool,const KosyncRemote&)> f) {
    ++pulls; pending=std::move(f); return true;
}
inline bool KosyncRequestPush(const std::string&,int,int,std::function<void(bool)>) {
    ++pushes; return true;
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
    std::puts("PASS real KoSync reader controller: reconnect once, local navigation wins, no stale jump/push or auth retry");
}
''')
    exe=tmp/"test"
    subprocess.run(["g++","-std=c++17","-O2","-Wall","-Wextra","-Werror","-I",str(tmp),"-I",str(root),
                    str(source),str(test),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
