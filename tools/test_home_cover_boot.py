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
assert "epub.DecodeCoverImageToL8(max_w,max_h,result->image)" in request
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
recent_memo = home[home.index("static bool LoadRecentCoverFromMemo"):home.index("static void LoadRecentCovers(int w,int h){")]
assert "MlCoverMemoFind" in recent_memo and "LoadSavedCover" in recent_memo
assert "definitely_missing = out.empty()" in recent_memo
recent_load = home[home.index("static void LoadRecentCovers(int w,int h){"):home.index("static void OnRecentClicked")]
assert recent_load.index("LoadRecentCoverFromMemo") < recent_load.index("BookCoverLoader_LoadBookDetailCover")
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
assert "if(!decoded&&!SdAccessIsQuiescing())result->definitely_missing=true;" in recent_load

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
later = request.index("if(details_later)LoadHeroDetails(path,mount);")
assert request.index("ScreenLvAsync(ApplyCover,raw)") < later
assert "details_later=info.format==BookFormat::kEpub&&author.empty()&&!result->image.empty();" in request
details = home[home.index("struct HeroDetails {"):home.index("// Warm the next Home/standby after the reader")]
source = r'''
#include <cassert>
#include <cstdint>
#include <memory>
#include <new>
#include <string>
#define ESP_LOGI(tag,format,value) ((void)(value))
static unsigned mount_now=1; static bool card=true, opens=true, quiet=false; static int title_sets=0, author_sets=0;
static unsigned SdAccessMountGeneration(){return mount_now;} static bool SdAccessIsQuiescing(){return quiet;}
struct SdAccessTransaction{explicit operator bool()const{return card;}};
static int64_t esp_timer_get_time(){return 0;}
struct EpubDocument{bool Open(const char*,bool){return opens;}std::string Title(){return "Real title";}std::string Author(){return "Author";}void Close(){}};
struct Label{std::string text;}; struct Home{bool root=true;std::string path="a";Label* title=nullptr;Label* author=nullptr;} s;
struct Hero{std::string path="a",title,author;unsigned mount=1;} s_hero;
static bool HeroMatches(const std::string& p){return s_hero.path==p&&s_hero.mount==mount_now;}
static const char* lv_label_get_text(Label* l){return l->text.c_str();}
static void lv_label_set_text(Label* l,const char* t){l->text=t;++author_sets;}
static void SetHomeTitle(const std::string& t){s.title->text=t;++title_sets;}
static bool ScreenLvAsync(void(*f)(void*),void* a){f(a);return true;}
''' + details + r'''
int main(){
    Label title{"file name"},author; s.title=&title;s.author=&author;
    LoadHeroDetails("a",1);
    assert(title.text=="Real title"&&author.text=="Author"&&s_hero.author=="Author"&&title_sets==1&&author_sets==1);
    LoadHeroDetails("a",1);assert(title_sets==1&&author_sets==1);         // same text: no extra refresh
    s.path="b";author.text="Other";LoadHeroDetails("a",1);assert(author.text=="Other");  // another book on Home
    s.path="a";s_hero.author.clear();
    card=false;LoadHeroDetails("a",1);card=true;opens=false;LoadHeroDetails("a",1);opens=true;
    quiet=true;LoadHeroDetails("a",1);quiet=false;LoadHeroDetails("a",7);
    assert(s_hero.author.empty()&&author_sets==1);
    s.root=false;LoadHeroDetails("a",1);assert(s_hero.author=="Author");   // Home closed: kept for the next one
}
'''
with tempfile.TemporaryDirectory() as tmp:
    cc = Path(tmp) / "details.cc"
    cc.write_text(source)
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", str(cc), "-o",
                    str(Path(tmp) / "details")], check=True)
    subprocess.run([str(Path(tmp) / "details")], check=True)
print("home cover boot ok")
