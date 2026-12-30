"""Taps on - and + of the letter size: how long until the last one is seen. The firmware's rule, run on the host.

A model with one panel, not a measurement: the work of a change can be given up for the next tap, a picture that was handed
to the panel cannot. The times are the ones of a 1.9.0 device log. A single tap has to gain what is not waited for, and
quick taps must not lose by it, except for the first pair, from which their pace is known.
"""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
book = root / "overlay/main/ui/apps/book"
program = r"""
#include "monoleaf_step_pace.h"
#include <cassert>
#include <iostream>
#include <vector>
constexpr int kWork=136,kDraw=120,kPanel=690;
// When each tap was seen, in ms after it.
template<class Delay> static std::vector<int> Run(const std::vector<int>& taps,Delay&& delay){
    std::vector<int> seen(taps.size(),-1);size_t next=0,done=0;int start=-1,ready=-1,panel=0,drawing=0;
    for(int t=1;done<taps.size();++t){
        if(t<drawing)continue;  // the task that takes the taps is drawing
        for(;next<taps.size()&&taps[next]<=t;++next){
            const bool under_way=start>=0||ready>=0||t<panel;
            start=t+static_cast<int>(delay(taps[next],under_way));ready=-1;}
        if(start>=0&&t>=start+kWork){ready=static_cast<int>(next);start=-1;}
        if(ready>=0&&t>=panel){drawing=t+kDraw;panel=drawing+kPanel;for(;done<static_cast<size_t>(ready);++done)seen[done]=panel-taps[done];ready=-1;}
    }
    return seen;}
static std::vector<int> Before(const std::vector<int>& taps){return Run(taps,[](int,bool){return 90u;});}
static std::vector<int> Now(const std::vector<int>& taps){StepPace pace;return Run(taps,[&](int t,bool busy){return pace.Tap(int64_t{t}*1000,busy);});}
int main(){
    const auto once=[](int n,int apart){std::vector<int> taps;for(int i=0;i<n;++i)taps.push_back(1000+i*apart);return taps;};
    // Ten steps, 3 s apart: each one is seen sooner by what was waited for.
    const auto slow=once(10,3000);const auto a=Before(slow),b=Now(slow);
    for(size_t i=0;i<slow.size();++i)assert(b[i]==a[i]-89);
    int pairs=0;
    for(int apart=100;apart<=300;apart+=5)for(int n:{2,3,10}){
        // Someone who always taps quickly: after the first round it is as it was.
        std::vector<int> taps;for(int round=0;round<4;++round)for(int i=0;i<n;++i)taps.push_back(1000+round*6000+i*apart);
        const auto before=Before(taps),now=Now(taps);
        for(size_t i=n;i<taps.size();++i)assert(now[i]==before[i]);
        ++pairs;
    }
    {   // One quick pair, then single taps: the first of those still waits, the ones after it do not.
        const auto taps=std::vector<int>{1000,1180,8000,12000,16000};const auto before=Before(taps),now=Now(taps);
        assert(now[2]==before[2]&&now[3]==before[3]-89&&now[4]==before[4]-89);
    }
    {   // What the change before is still doing is never started over at once.
        StepPace pace;assert(pace.Tap(5000000,true)==StepPace::kStepMs&&pace.Tap(9000000,false)==StepPace::kNowMs);
    }
    std::cout<<"PASS taps on - and +: a single one starts at once, "<<pairs<<" quick rhythms are as before\n";
}
"""
# Quick taps wait for one picture: the hold of the first tap is made longer by each one after it, but not without end.
hold = r"""
#include <cstdint>
static int64_t now_us=0;
#include "monoleaf_frame_hold.h"
#include <cassert>
#include <iostream>
int main(){
    const auto until=[]{return frame_hold::until_us.load();};
    now_us=5000000;frame_hold::Extend(800,9000000);assert(!frame_hold::Active()&&until()==0);  // nothing is waited for
    frame_hold::Begin(1300);assert(until()==6300000);
    now_us=5200000;frame_hold::Extend(800,7300000);assert(until()==6300000);                   // never shorter
    now_us=6000000;frame_hold::Extend(800,7300000);assert(until()==6800000);
    now_us=6700000;frame_hold::Extend(800,7300000);assert(until()==7300000);                   // the longest
    now_us=7200000;frame_hold::Extend(800,7300000);assert(until()==7300000&&frame_hold::Active());
    now_us=7300000;assert(!frame_hold::Active());frame_hold::Extend(800,9000000);assert(!frame_hold::Active());
    now_us=8000000;frame_hold::Begin(1300);now_us=8100000;frame_hold::Extend(800,0);assert(until()==9300000);  // of another page
    std::cout<<"PASS several taps wait for one picture\n";
}
"""
with tempfile.TemporaryDirectory() as folder:
    folder = Path(folder)
    (folder / "monoleaf_frame_hold.h").write_text(
        (root / "overlay/main/ui/common/drawing/adapter/monoleaf_frame_hold.h").read_text())
    (folder / "esp_log.h").write_text("#pragma once\n#define ESP_LOGI(tag, ...) ((void)(tag))\n")
    (folder / "esp_timer.h").write_text("#pragma once\nstatic int64_t esp_timer_get_time(){return now_us;}\n")
    (folder / "hold.cc").write_text(hold)
    subprocess.run(["g++", "-std=c++20", "-O1", "-Wall", "-Wextra", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                    "-I", str(folder), str(folder / "hold.cc"), "-o", str(folder / "hold")], check=True)
    subprocess.run([str(folder / "hold")], check=True)

with tempfile.TemporaryDirectory() as folder:
    folder = Path(folder)
    (folder / "monoleaf_step_pace.h").write_text((book / "reader/monoleaf_step_pace.h").read_text())
    (folder / "test.cc").write_text(program)
    subprocess.run(["g++", "-std=c++20", "-O2", "-Wall", "-Wextra", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                    "-I", str(folder), str(folder / "test.cc"), "-o", str(folder / "test")], check=True)
    subprocess.run([str(folder / "test")], check=True)

debounce = (book / "reader/book_layout_debounce.cc").read_text()
picture = debounce[debounce.index("void HoldLayoutPicture() {"):]
picture = picture[:picture.index("\n}")]
assert picture.index("frame_hold::Active()") < picture.index("frame_hold::Extend(") < picture.index("frame_hold::Begin(")
delay = debounce[debounce.index("uint32_t LayoutStepDelay() {"):]
delay = delay[:delay.index("\n}")]
for sign in ("s_picture_from_us != 0", "layout_debounce_timer", "layout_again", "BookFontReloadBusy()", "TextPictureNotSeen()"):
    assert sign in delay, sign
sheet = (book / "settings/book_settings_sheet.cc").read_text()
step = sheet[sheet.index("static void AtelierStep(lv_event_t* event){"):]
# Asked before the picture of this very tap is waited for, which would look like a change that is under way.
assert step.index("LayoutStepDelay()") < step.index("HoldLayoutPicture();") < step.index("ScheduleLayoutApply(true,delay);")
