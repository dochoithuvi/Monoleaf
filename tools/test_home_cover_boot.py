"""Home cover after power-on (1.5.7, 1.5.8): the cover loads off the busy storage queue, falls back to the saved cover, and
asks again at once when the card was mounted while it was decoding."""
import os
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
home = (ROOT / "ui/home/home_minimal.cc").read_text()

request = home[home.index("static void RequestHero("):home.index("void HomeMinimal_PrewarmCover(")]
jobs = (ROOT / "business/reader/monoleaf_epub_jobs.cc").read_text()
library = (ROOT / "ui/home/monoleaf_library.cc").read_text()
assert "epub.DecodeCoverImageToL8(max_w,max_h,result->image,&s_covers_paused)" in request
# A book that opens ends the decode, and that is not remembered as a cover that cannot be read.
assert "else if(!pause.Hit()){\n                                MlCoverMemoNoteFailed(" in request
opening = (ROOT / "ui/apps/book/reader/book_open_worker.cc").read_text()
opening = opening[opening.index("void QueueReaderOpen() {"):]
assert opening.index("HomeMinimal_PauseCovers();") < opening.index("HoldOpeningPicture(")
for again in ("void HomeMinimal_PrewarmCover(", "void HomeMinimal_Build("):
    body = home[home.index(again):]
    assert "s_covers_paused.store(false);" in body[:body.index(";", body.index(";") + 1) + 1], again
assert "if(gen==s_cover_gen.load())SaveBookCoverSidecarFromL8" in request
assert "options.generation=&s_cover_epoch;" in library and "options.abort=&job.control->abort;" in library
assert "EpubCoverGenerationChanged(options)" in jobs
assert jobs.rindex("EpubCoverGenerationChanged(options)") < jobs.index("SaveBookCoverSidecarFromL8")
assert "},TaskDomain::Image);" in request, "hero cover runs beside the boot-time storage jobs"
assert "TaskDomain::Storage" not in request
# Every early exit before the decode is named in the log line.
for outcome in ("card_unavailable", "card_quiescing", "card_remounted", "book_missing", '"ok"'):
    assert outcome in request, outcome
assert 'ESP_LOGI(kTag,"hero cover %s' in request
# The saved cover is the last resort for EPUB too, read from the saved file without opening the book again.
last = request[request.index("if(result->image.empty()){\n                    if(decoded||known_missing"):]
assert "LoadSavedCover(path,max_w,max_h,result->image)" in last.split("}else{", 1)[0]
assert request.count("DecodeCoverImageToL8(") == 1 and request.count("BookCoverLoader_LoadBookDetailCover(") == 1

# 1.5.8: a cover the book does not have, or a small one already saved at its own size, is not decoded again.
memo_src = (ROOT / "business/reader/monoleaf_cover_memo.cc").read_text()
assert 'SD_PATH_BOOK_CACHE "/ml_cover_memo.tsv"' in memo_src
assert "MlCoverMemoFind(path,static_cast<uint64_t>(st.st_size),st.st_mtime,memo)" in request
decode_at = request.index("epub.DecodeCoverImageToL8(")
assert request.rindex("&&!known_missing){", 0, decode_at) > request.index("bool known_missing="), "known missing skips decode"
assert "MlCoverMemoNoteFailed(" in request and "MlCoverMemoNoteDecoded(" in request
assert "result->final=true;" in request
loads = home[home.index("static void LoadCovers("):]
loads = loads[:loads.index("\n}\n")]
assert loads.index("MlCoverMemoKnownMissing(s.path)") < loads.index("RequestHero(")
known = memo_src[memo_src.index("bool MlCoverMemoKnownMissing("):]
assert "std::try_to_lock" in known, "the UI thread never waits on the memo file"
assert "heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < kDefiniteFreePsram" in memo_src

# Recent covers use the saved-cover memo path before the shared decoder, and retain retry handling.
recent_memo = home[home.index("static bool LoadRecentCoverFromMemo"):home.index("static void ReadRecentCover(")]
assert "MlCoverMemoFind" in recent_memo and "LoadSavedCover" in recent_memo
assert "definitely_missing = out.empty()" in recent_memo
recent_load = home[home.index("static void LoadRecentCovers(int w,int h){"):home.index("static void OnRecentClicked")]
recent_read = home[home.index("static void ReadRecentCover("):home.index("static void LoadRecentCovers(int w,int h){")]
assert recent_read.index("LoadRecentCoverFromMemo") < recent_read.index("BookCoverLoader_LoadBookDetailCover")
assert "s_recent_pending_mask" in home and "s_recent_retry_us" in home

# Transient recent-cover failures are retried, while definitive missing covers are not retried.
retry_helper = home[home.index("static void ScheduleRecentCoverRetry"):home.index("static void ApplyRecentCover")]
assert "definitely_missing" in retry_helper and "s_recent_retry_us.store" in retry_helper
apply_recent = home[home.index("static void ApplyRecentCover"):home.index("static bool LoadRecentCoverFromMemo")]
assert "ScheduleRecentCoverRetry(*result)" in apply_recent
assert "result->definitely_missing" in home
# Retries are per slot, bounded with backoff, and never reload a visible cover.
assert "kMaxRecentCoverRetries" in retry_helper
assert "s_recent_retry_count[slot].store(next)" in retry_helper
assert "kRecentCoverRetryBaseUs << (next - 1)" in retry_helper
assert "RecentCoverReady(i)" in recent_load
assert "s_recent_retry_count[i].load()>=kMaxRecentCoverRetries" in recent_load
assert "errno==ENOENT" in recent_load and "errno==ENOTDIR" in recent_load
assert "guard.definitely_missing=true" in recent_load
assert "s_recent_cover_ready_mask.fetch_or" in apply_recent
assert "if(!decoded&&!SdAccessIsQuiescing())result.definitely_missing=true;" in recent_read

# The shared loader (library, shelf, recent covers) uses the memo before opening the book.
loader_src = (ROOT / "business/reader/book_cover_sidecar.cc").read_text()
loader = loader_src[loader_src.index("bool BookCoverLoader_LoadBookDetailCover("):]
assert loader.index("MlCoverMemoFind(info.path") < loader.index("LoadCoverFromDocument(info, auth")
assert "!skip_document && LoadCoverFromDocument(info, auth, unavailable, abort)" in loader
assert "MlCoverMemoNoteFailed(info.path, info.file_size, info.mtime, unavailable)" in loader

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp) / "card"
    (root / "cache").mkdir(parents=True)
    binary = os.path.join(tmp, "test_cover_memo")
    repo = ROOT.parents[1]
    subprocess.run(["c++", "-std=c++17", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-fno-omit-frame-pointer", f'-DTEST_ROOT="{root}"',
                    "-I", str(repo / "tools/stubs_font_fallback"), "-I", str(ROOT),
                    str(repo / "tools/test_cover_memo.cc"), str(ROOT / "business/reader/monoleaf_cover_memo.cc"),
                    "-o", binary], check=True)
    for phase in ("first", "remount"):
        subprocess.run([binary, phase], check=True)

apply = home[home.index("static void ApplyCover("):home.index("static void RequestHero(")]
remount = apply[apply.index("if(result->mount!=SdAccessMountGeneration()){"):]
assert remount.index("s.cover_retry_us=0;") < remount.index("return;"), "retry at once after a remount"
assert "s.cover_retry_us=result->final?INT64_MAX:" in apply, "no timer retries for a settled cover"

# 1.6.2: a saved cover is posted before the book is opened for its title and author, and the text that comes later
# reaches the screen and the cached cover.
later = request.index("if(details_later&&!pause.Hit())LoadHeroDetails(path,mount);")
assert request.index("ScreenLvAsync(ApplyCover,raw)") < later
assert "details_later=info.format==BookFormat::kEpub&&author.empty()&&!result->image.empty();" in request
details = home[home.index("struct HeroDetails {"):home.index("// Warm the next Home/standby after the reader")]
source = r'''
#include <cassert>
#include <cstdint>
#include <memory>
#include <new>
#include <string>
#include <sys/stat.h>
#define ESP_LOGI(tag,format,value) ((void)(value))
#define stat(path,st) ((st)->st_size=5,present?0:-1)
static unsigned mount_now=1; static bool card=true, opens=true, quiet=false; static int title_sets=0, author_sets=0;
static unsigned SdAccessMountGeneration(){return mount_now;} static bool SdAccessIsQuiescing(){return quiet;}
struct SdAccessTransaction{explicit operator bool()const{return card;}};
static int64_t esp_timer_get_time(){return 0;}
static bool present=true,known=false; static int opened=0;
static bool MonoleafLibrary_ReadKnownBook(const std::string&,size_t size,std::string& t,std::string& a){if(known&&size==5){t="Kept title";a="Kept author";}return known;}
struct EpubDocument{bool Open(const char*,bool){++opened;return opens;}std::string Title(){return "Real title";}std::string Author(){return "Author";}void Close(){}};
struct Label{std::string text;}; struct Home{bool root=true;std::string path="a";Label* title=nullptr;Label* author=nullptr;} s;
struct Hero{std::string path="a",title,author;unsigned mount=1;} s_hero;
static bool HeroMatches(const std::string& p){return s_hero.path==p&&s_hero.mount==mount_now;}
static const char* lv_label_get_text(Label* l){return l->text.c_str();}
static void lv_label_set_text(Label* l,const char* t){l->text=t;++author_sets;}
static void SetHomeTitle(const std::string& t){s.title->text=t;++title_sets;}
static int up_in=0,ticks=0;                                               // the screen takes results after so many looks
static bool ScreenIsUp(){return up_in==0;} static int pdMS_TO_TICKS(int ms){return ms;} static void vTaskDelay(int){++ticks;if(up_in)--up_in;}
static bool ScreenLvAsync(void(*f)(void*),void* a){if(!ScreenIsUp())return false;f(a);return true;}
''' + details + r'''
int main(){
    Label title{"file name"},author; s.title=&title;s.author=&author;
    LoadHeroDetails("a",1);
    assert(title.text=="Real title"&&author.text=="Author"&&s_hero.author=="Author"&&title_sets==1&&author_sets==1);
    LoadHeroDetails("a",1);assert(title_sets==1&&author_sets==1);         // same text: no extra refresh
    s.path="b";author.text="Other";LoadHeroDetails("a",1);assert(author.text=="Other");  // another book on Home
    s.path="a";s_hero.author.clear();
    // The names kept for the Library: the book is not opened.
    known=true;opened=0;LoadHeroDetails("a",1);assert(title.text=="Kept title"&&author.text=="Kept author"&&opened==0);
    known=false;title.text="Real title";author.text="Other";author_sets=1;s_hero.author.clear();
    card=false;LoadHeroDetails("a",1);card=true;opens=false;LoadHeroDetails("a",1);opens=true;
    quiet=true;LoadHeroDetails("a",1);quiet=false;LoadHeroDetails("a",7);
    assert(s_hero.author.empty()&&author_sets==1);
    s.root=false;LoadHeroDetails("a",1);assert(s_hero.author=="Author");   // Home closed: kept for the next one
    s_hero.author.clear();up_in=30;LoadHeroDetails("a",1);assert(s_hero.author=="Author"&&ticks==30);  // power-on: waits
    s_hero.author.clear();up_in=1000;LoadHeroDetails("a",1);assert(s_hero.author.empty()&&ticks==130);  // but not for ever
}
'''
with tempfile.TemporaryDirectory() as tmp:
    cc = Path(tmp) / "details.cc"
    cc.write_text(source)
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", str(cc), "-o",
                    str(Path(tmp) / "details")], check=True)
    subprocess.run([str(Path(tmp) / "details")], check=True)

# 1.7.8: the cover is asked for as soon as the settings are read, a result that comes before the screen takes results is
# kept (it was thrown away and decoded again five seconds later), and the first picture of Home has it.
assert "if(!ScreenIsUp()||!ScreenLvAsync(ApplyCover,raw))KeepEarlyCover(raw);" in request
app = (ROOT / "ui/application_ui.cc").read_text()
assert app.index("BookHomeSnapshotHydrateFromNvs();") < app.index("if (!BookScreen::BootResumeWaiting()) {") < \
    app.index("HomeMinimal_PrepareFirstCover();")
startup = app[app.index("static lv_obj_t* CreateStartupPage("):app.index("static bool IsPageWaveVisible() {")]
assert startup.index("HomeScreen::Create()") < startup.index("HomeMinimal_TakeFirstCover(kFirstCoverMs)")
assert loads.index("ApplyEarlyCover();") < loads.index("ShowCachedHero()")
timer = home[home.index("static void OnTimer(lv_timer_t*) {"):]
assert timer.index("ApplyEarlyCover();") < timer.index("LoadCovers(s.cover_w,s.cover_h)")
# The early request asks for the frame of the page that will be shown.
prepare = home[home.index("void HomeMinimal_PrepareFirstCover(){"):home.index("static void LoadCovers(")]
assert "ReadingCoverFrame(DISPLAY_CONTENT_W,DISPLAY_CONTENT_H,w,h);" in prepare and "w-=4;h-=4;" in prepare
assert "ReadingCoverFrame(width,height,cover_w,cover_h);" in home and "s.cover_w=cover_w-4;s.cover_h=cover_h-4;" in home
early = home[home.index("static std::atomic<CoverResult*> s_early_cover"):home.index("struct HeroDetails {")]
source = r'''
#include <atomic>
#include <cassert>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
static int64_t now=0; static std::function<void()> at_tick;
static int64_t esp_timer_get_time(){return now;} static int pdMS_TO_TICKS(int ms){return ms;}
static void vTaskDelay(int ms){now+=ms*1000;if(at_tick)at_tick();}
struct CoverResult{uint32_t gen=0;static int live;CoverResult(uint32_t g):gen(g){++live;}~CoverResult(){--live;}}; int CoverResult::live=0;
static std::atomic<uint32_t> s_cover_gen{1},s_hero_finished{0}; static uint32_t s_pending_gen=1; static std::string s_pending_hero="a";
struct Home{bool root=true;std::string path="a";bool cover_ready=false;} s;
static void ApplyCover(void* p){std::unique_ptr<CoverResult> r(static_cast<CoverResult*>(p));if(r->gen==s_cover_gen.load())s.cover_ready=true;}
''' + early + r'''
int main(){
    // Decoded before Home was built, or while it waits.
    KeepEarlyCover(new CoverResult(1));assert(HomeMinimal_TakeFirstCover(500)&&now==0);
    s={};at_tick=[]{if(now==120000)KeepEarlyCover(new CoverResult(1));};assert(HomeMinimal_TakeFirstCover(500)&&now==120000);
    // Not in time: Home is drawn without it, and it is still there for the timer.
    s={};now=0;at_tick=nullptr;assert(!HomeMinimal_TakeFirstCover(500)&&now==500000);
    KeepEarlyCover(new CoverResult(1));assert(ApplyEarlyCover()&&s.cover_ready&&!ApplyEarlyCover());
    // No cover to come: no wait. Neither without a book, nor when nothing was asked for.
    s={};now=0;s_hero_finished=1;assert(!HomeMinimal_TakeFirstCover(500)&&now==0);s_hero_finished=0;
    s_pending_hero.clear();assert(!HomeMinimal_TakeFirstCover(500)&&now==0);s_pending_hero="a";
    s.path.clear();assert(!HomeMinimal_TakeFirstCover(500)&&now==0);s={};
    // An older request's cover is not shown, and only the latest is kept.
    KeepEarlyCover(new CoverResult(0));KeepEarlyCover(new CoverResult(0));assert(CoverResult::live==1);
    ApplyEarlyCover();assert(!s.cover_ready&&CoverResult::live==0);
}
'''
with tempfile.TemporaryDirectory() as tmp:
    cc = Path(tmp) / "early.cc"
    cc.write_text(source)
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", str(cc), "-o",
                    str(Path(tmp) / "early")], check=True)
    subprocess.run([str(Path(tmp) / "early")], check=True)
print("home cover boot ok")
