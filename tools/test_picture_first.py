"""What is saved for the reader waits for the page that was asked for. Firmware code with a clock of its own, on the host.

Counts writes and orders them against the picture; how long a picture takes is for a device log to say.
"""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
main = root / "overlay/main"


def part(name, begin, end="\n}\n"):
    text = (main / name).read_text()
    start = text.index(begin)
    return text[start:text.index(end, start)]


files = {
    "esp_timer.h": "#pragma once\n#include <cstdint>\ninline int64_t now_us=1000000;\ninline int64_t esp_timer_get_time(){return now_us;}\n",
    "esp_log.h": "#pragma once\ntemplate<class... T> void NoLog(const T&...){}\n#define ESP_LOGI(...) NoLog(__VA_ARGS__)\n"
                 "#define ESP_LOGW(...) NoLog(__VA_ARGS__)\n#define ESP_LOGE(...) NoLog(__VA_ARGS__)\n#define ESP_LOGD(...) NoLog(__VA_ARGS__)\n",
    "freertos/FreeRTOS.h": "#pragma once\n#define pdMS_TO_TICKS(ms) (ms)\n",
    # Time only passes while the storage task waits; the test says what the screen does meanwhile.
    "freertos/task.h": "#pragma once\n#include <functional>\n#include \"esp_timer.h\"\ninline std::function<void()> meanwhile;\n"
                       "inline void vTaskDelay(int ms){now_us+=ms*1000;if(meanwhile)meanwhile();}\n",
    "nvs_flash.h": "#pragma once\nusing nvs_handle_t=unsigned;using esp_err_t=int;\n",
    "monoleaf_audio.h": "#pragma once\n#include <string>\ninline void MlActivityNote(const std::string&){}\n",
    "book_library.h": "#pragma once\ninline constexpr const char* kDefaultBooksDir=\"/sd/books\";\n",
    "infra/storage/sd_paths.h": "#pragma once\n#include <cstddef>\n#define SD_WEB_PATH_CAPACITY 256\n#define SD_MOUNT_POINT \"/sd\"\n"
                                "#define SD_PATH_BOOKS \"/sd/books\"\ninline bool SdIsValidRelativePath(const char* p,size_t n){size_t i=0;while(p[i])++i;return i&&i<n;}\n",
    "infra/storage/settings.h": r"""#pragma once
#include <cstdint>
#include <map>
#include <string>
#include "esp_timer.h"
inline std::map<std::string,std::string> flash;inline int commits=0;inline int64_t commit_us=0;inline bool flash_fails=false;
class Settings{public:Settings(const std::string&,bool=false){}
std::string GetString(const std::string& k,const std::string& d=""){return flash.count(k)?flash[k]:d;}
bool SetString(const std::string& k,const std::string& v){flash[k]=v;return true;}
int32_t GetInt(const std::string& k,int32_t d=0){return flash.count(k)?std::stoi(flash[k]):d;}
bool SetInt(const std::string& k,int32_t v){flash[k]=std::to_string(v);return true;}
bool EraseKey(const std::string& k){flash.erase(k);return true;}
bool GetBool(const std::string& k,bool d=false){return GetInt(k,d)!=0;}
bool ReadFailed()const{return false;}
bool Commit(){if(flash_fails)return false;++commits;commit_us=now_us;return true;}};
""",
    "sysmgmt/tasks/task_executor.h": r"""#pragma once
#include <deque>
#include <functional>
enum class TaskDomain{Storage};inline std::deque<std::function<void()>> jobs;
struct TaskExecutor{static bool Schedule(std::function<void()> f,TaskDomain){jobs.push_back(std::move(f));return true;}};
inline void RunJobs(){while(!jobs.empty()){auto f=std::move(jobs.front());jobs.pop_front();f();}}
""",
}
program = r"""
#include "book_home_snapshot.h"
#include "infra/monoleaf_picture_first.h"
#include "infra/storage/settings.h"
#include "sysmgmt/tasks/task_executor.h"
#include <cassert>
#include <iostream>
namespace pf=picture_first;
static unsigned Saved(){return flash.count("hs_sec")?std::stoul(flash["hs_sec"]):0;}
int main(){
    // Nothing is coming: nothing waits.
    assert(pf::WaitDrawn()==0&&pf::WaitSeen()==0);
    // The place in the book waits until the page is drawn, a setting until the panel is done with it.
    const auto screen=[](int64_t drawn,int64_t seen){meanwhile=[=]{if(now_us>=drawn&&pf::Drawing())pf::Given();if(now_us>=seen)pf::Seen();};};
    int64_t t=now_us;pf::Coming(1300);screen(t+300000,t+1000000);assert(pf::WaitDrawn()==300000);assert(pf::WaitSeen()==700000);
    // A picture that never comes ends the wait by itself, and so does a panel that never answers.
    meanwhile=nullptr;pf::Coming(600);assert(pf::WaitSeen()==600000);
    pf::Coming(600);pf::Given();assert(!pf::Drawing()&&pf::WaitDrawn()==0&&pf::WaitSeen()==1200000);
    // However many taps follow each other, one wait has an end.
    meanwhile=[]{pf::Coming(1300);};pf::Coming(1300);assert(pf::WaitSeen()==1500000);
    meanwhile=nullptr;pf::Cancel();assert(pf::WaitSeen()==0);
    // Frames nobody waits for (a clock, a key) hold nothing back; and a book that is closed or put to sleep does not either.
    pf::Given();assert(!pf::Showing());pf::Coming(600);pf::Given();pf::Cancel();assert(!pf::Showing());

    // An hour of reading, a page every 7 s, the check every 45 s.
    flash={{"hs_sec","100"},{"hs_days","1;0:0;20261230:100;"},{"hs_ok","1"}};
    assert(BookHomeSnapshotHydrateFromNvs());RunJobs();commits=0;
    now_us=70000000;const int64_t begin=now_us;int64_t folded=begin,page=begin,check=begin;unsigned lost=0;
    const auto fold=[&]{const unsigned s=(now_us-folded)/1000000;folded+=int64_t(s)*1000000;if(s)BookHomeSnapshotAddReadingSeconds(20261230,s);};
    while(now_us<begin+3600ll*1000000){now_us+=100000;
        if(now_us-page>=7000000){page=now_us;fold();RunJobs();}
        if(now_us-check>=45000000){check=now_us;fold();BookHomeSnapshotSaveReadingSeconds();RunJobs();assert(Saved()==100+unsigned((folded-begin)/1000000));}
        lost=std::max(lost,100+unsigned((now_us-begin)/1000000)-Saved());}
    assert(commits<=82&&lost<=46);const int paged=commits;
    // It is all there in memory for Home, and closing the book saves the rest, once.
    now_us+=30000000;fold();const unsigned all=100+unsigned((folded-begin)/1000000);
    assert(BookHomeSnapshotLoadAggregateStats().total_seconds==all);RunJobs();assert(Saved()<all);
    commits=0;BookHomeSnapshotSaveReadingSeconds();RunJobs();assert(Saved()==all&&commits==1&&flash["hs_days"].find("20261230:"+std::to_string(all))!=std::string::npos);
    BookHomeSnapshotSaveReadingSeconds();RunJobs();assert(commits==1);
    // Without the check it still comes to the flash after a minute.
    commits=0;for(int i=0;i<12;++i){now_us+=10000000;fold();RunJobs();}assert(commits>=1&&commits<=2);
    // A finished book is saved at once, and what could not be written is written the next time.
    commits=0;BookHomeSnapshotUpdateFinishedCount(false,true);RunJobs();assert(commits==1&&flash["hs_fin"]=="1");
    now_us+=5000000;fold();flash_fails=true;BookHomeSnapshotSaveReadingSeconds();RunJobs();flash_fails=false;commits=0;
    BookHomeSnapshotNoteOpenedBook("/sd/books/a.epub");RunJobs();assert(commits>=1&&Saved()==BookHomeSnapshotLoadAggregateStats().total_seconds);
    // The flash is written after the picture, not while it is made.
    now_us+=5000000;fold();t=now_us;pf::Coming(600);screen(t+150000,t+850000);BookHomeSnapshotSaveReadingSeconds();RunJobs();assert(commit_us>=t+850000);
    std::cout<<"picture first: "<<paged<<" writes in an hour of 514 pages, at most "<<lost<<" s of the total not saved\n";
}
"""
with tempfile.TemporaryDirectory() as tmp:
    folder = Path(tmp)
    for name, text in files.items():
        (folder / name).parent.mkdir(parents=True, exist_ok=True)
        (folder / name).write_text(text)
    for name in ("infra/monoleaf_picture_first.h", "business/reader/book_home_snapshot.h", "business/reader/book_home_snapshot.cc"):
        target = folder / (name if name.startswith("infra/") else Path(name).name)
        target.write_text((main / name).read_text())
    (folder / "test.cc").write_text(program)
    subprocess.run(["g++", "-std=c++20", "-O1", "-Wall", "-Wextra", "-Wno-unused-function", "-fsanitize=address,undefined",
                    "-fno-sanitize-recover=all", "-I", str(folder), str(folder / "test.cc"),
                    str(folder / "book_home_snapshot.cc"), "-o", str(folder / "test")], check=True)
    subprocess.run([str(folder / "test")], check=True)

# Who says that a page is coming, and who waits.
nav = "ui/apps/book/book_nav.cc"
publish = part(nav, "static void PublishReaderPage(")
assert publish.index("picture_first::Coming(") < publish.index("->SaveProgress();") < publish.index("RequestRenderReaderPage();")
debounce = "ui/apps/book/reader/book_layout_debounce.cc"
assert "picture_first::Coming(kLayoutPictureHoldMs);" in part(debounce, "void HoldLayoutPicture() {")
assert "picture_first::Coming(picture_first::kDrawMs);" in part(debounce, "void ShowLayoutPicture(")
flush = part("ui/common/drawing/adapter/epdiy/lv_adapter_epdiy.cc", "static void flush_cb(")
assert flush.index("picture_first::Given();") < flush.index("EpdSubmit(")
epd = (main / "ui/common/drawing/adapter/epdiy/epd_refresh.cc").read_text()
assert epd.count("picture_first::Seen();") == 1
assert epd.index("completed.store(consumed") < epd.index("if (submitted == sequence) {\n                picture_first::Seen();")
prefs = part("business/reader/book_reader_prefs.cc", "static void PersistTask(")
assert prefs.index("picture_first::WaitSeen();") < prefs.index("s_persist_mutex")
drain = part("business/reader/book_session.cc", "static void DrainProgressWrites() {")
assert drain.index("picture_first::WaitDrawn();") < drain.index("progress_write_mu") < drain.index("book_file_mu")
# The reading time is saved on every way out, and none of them waits for a picture.
retire = part(nav, "bool RetireReaderSession() {")
assert retire.index("picture_first::Cancel();") < retire.index("EndReadingTimeTracking();") < retire.index("BookHomeSnapshotSaveReadingSeconds();")
sleep = part("ui/apps/book/book_vk.cc", "void BookScreen::OnEnterStandby() {")
assert sleep.index("picture_first::Cancel();") < sleep.index("PauseReadingTimeForStandby();") < sleep.index("BookHomeSnapshotSaveReadingSeconds();") < sleep.index("return;")
off = part("ui/apps/book/book_screen.cc", "bool BookScreen::PreparePowerOff() {")
assert off.index("EndReadingTimeTracking();") < off.index("BookHomeSnapshotSaveReadingSeconds();") < off.index("TaskExecutor::Schedule(")
assert "BookHomeSnapshotSaveReadingSeconds();" in part("ui/apps/book/book_geom.cc", "void OnReadTimeCheckpoint(")
print("picture first wiring: ok")
