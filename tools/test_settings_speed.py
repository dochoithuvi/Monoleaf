"""Settings and the reading menu: what a tap has to change comes in one picture. Firmware code, run on the host.

Each part takes the functions as they are in the firmware and gives them a screen, a card and a clock of its own. This
counts pictures and compares pixels; how long a picture takes on the panel is for a device log to say.
"""
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
import shutil
import subprocess
import tempfile

main = Path(__file__).resolve().parents[1] / "overlay/main"
reader = main / "business/reader"
book = main / "ui/apps/book"
fonts = (book / "settings/book_font_multi.cc").read_text()
debounce = (book / "reader/book_layout_debounce.cc").read_text()
screen = (main / "ui/apps/settings/settings_screen.cc").read_text()
sheet = (book / "settings/book_settings_sheet.cc").read_text()
frame_hold = (main / "ui/common/drawing/adapter/monoleaf_frame_hold.h").read_text()

styles_test = (Path(__file__).with_name("test_text_styles.py")).read_text()
space = {}
exec(styles_test[styles_test.index("stubs = {"):styles_test.index('program = r"""')], space)
stubs = space["stubs"]


def part(text, begin, end):
    start = text.index(begin)
    return text[start:text.index(end, start)]


clock = r"""
#include <cassert>
#include <cstdint>
#include <iostream>
static int64_t now_us=1000000;
inline int64_t esp_timer_get_time(){return now_us;}
template <class... T> void Unused(const T&...) {}
#define ESP_LOGI(...) Unused(__VA_ARGS__)
#define ESP_LOGE(...) Unused(__VA_ARGS__)
#define TAG "test"
""" + frame_hold.replace("#pragma once", "").replace("#include <esp_timer.h>", "")

font_program = clock + r"""
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <functional>
#include <new>
#include <string>
#include <vector>
#define SD_PATH_FONT_SRC "/sd/fonts_ttf"
#define SD_PATH_FONTS "/sd/fonts"
struct lv_timer_t{void(*run)(lv_timer_t*);uint32_t period;};
static lv_timer_t* timer=nullptr;
static lv_timer_t* lv_timer_create(void(*run)(lv_timer_t*),uint32_t period,void*){assert(!timer);return timer=new lv_timer_t{run,period};}
static void lv_timer_del(lv_timer_t* t){assert(t==timer);delete t;timer=nullptr;}
static void lv_timer_set_period(lv_timer_t* t,uint32_t period){t->period=period;}
enum class StorageErrorCode{None,NoMemory,Submit};enum class StorageStage{None,DirectoryRead};
struct StorageError{StorageErrorCode code=StorageErrorCode::None;StorageStage stage=StorageStage::None;int system_error=0;};
struct Card{std::vector<std::string> files;unsigned mount=1;int read_ms=150,count_ms=400;bool fails=false;};static Card card;
static unsigned SdAccessMountGeneration(){return card.mount;}
static bool SdAccessIsQuiescing(){return false;}
static bool SdIsValidFileName(const char* n){return n[0]!='\0';}
static bool IsTtfFileName(const char* n){return std::strstr(n,".ttf")!=nullptr;}
static constexpr int kReadFontPageSize=6;
struct ReadFontEntry{std::string file;int size_px=0;};
// The folder reader: starts when it is polled, has the page after read_ms and the count after count_ms.
struct SdDirectoryPage{
    struct Entry{std::string path;int metric=0;};
    struct Result{int page=0;bool ok=false;StorageError error;std::vector<Entry> entries;};
    using Filter=bool(*)(const char*,bool);
    bool pending=false,busy=false;int64_t since=0;int page=0;bool counted=false;int requests=0;std::string locate;
    void Request(std::vector<std::string>,Filter,int p,int,bool,void(*)(Entry&),bool,const std::string&,bool,const std::string& l){page=p;locate=l;pending=true;busy=false;counted=false;++requests;}
    bool Poll(Result& r){
        if(pending){pending=false;busy=true;since=now_us;return false;}
        if(!busy||now_us-since<card.read_ms*1000)return false;
        busy=false;r={};if(!locate.empty())for(size_t i=0;i<card.files.size();++i)if("/sd/fonts_ttf/"+card.files[i]==locate)page=int(i)/6;
        r.page=page;r.ok=!card.fails;for(size_t i=page*6;r.ok&&i<card.files.size()&&i<size_t(page*6+6);++i)r.entries.push_back({"/sd/fonts_ttf/"+card.files[i]});return true;}
    void Cancel(){pending=busy=counted=false;since=INT64_MAX/2;}
    int Pages()const{return Counted()?std::max(1,int(card.files.size()+5)/6):1;}
    bool Counted()const{return !pending&&!busy&&since<INT64_MAX/4&&since>0&&now_us-since>=card.count_ms*1000;}
};
static bool FontDirectoryFilter(const char*,bool){return true;}
static void FontDirectoryMetadata(SdDirectoryPage::Entry&){}
struct BookUiState{enum class ReadChrome{kNone,kSettings};enum class TtfMode{kNone,kBusy};
    struct{bool standby_paused=false;void* read_scr=nullptr;ReadChrome read_chrome=ReadChrome::kNone;}reader;
    struct{TtfMode ttf_mode=TtfMode::kNone;}ttf;
    struct{std::vector<ReadFontEntry> font_entries;int font_list_page=0,reader_tab=1;unsigned font_list_revision=0;int64_t font_requested_us=0;
        bool font_loading_shown=false,font_scan_loading=false,font_scan_failed=false,font_multi=false;StorageError font_scan_error;void* settings_sheet=nullptr;}settings;};
static BookUiState state;static BookUiState& Book_State(){return state;}
static std::string font_file="c.ttf";static const char* BookReaderPrefsFontFile(){return font_file.c_str();}
static int paints=0;static void RequestSettingsSheetPaint(){++paints;}
static bool ReadingSheetFontPagesShown();static void MlForgetFontListing(){}
static void CancelReadFontScan();static void StartReadFontScan(bool=false);static void PrepareReadFontList();static void ForgetReadFontList();static void ReadFontListShown();
""" + part(fonts, "static SdDirectoryPage s_font_directory;", "static bool FontDirectoryFilter(") \
    + part(fonts, "static void ReadFontScanTick(lv_timer_t*);", "bool DeleteReadFontFile(") \
    + part(fonts, "void PrepareReadFontList() {", "// ---------- TTF") + r"""
static int shown_pages=0;static bool ReadingSheetFontPagesShown(){return shown_pages==FontListPageCount();}
struct Seen{int pictures=0,first_ms=-1;std::vector<std::string> last;bool empty_seen=false;};
// The screen draws when something changed and no hold is active; one picture keeps the panel for 700 ms.
static Seen Watch(int ms,bool dirty){
    Seen s;int64_t start=now_us,free=now_us,tick=now_us;int done=paints;
    for(;now_us-start<ms*1000;now_us+=5000){
        if(timer&&now_us-tick>=timer->period*1000){tick=now_us;timer->run(timer);}
        if(paints!=done){done=paints;dirty=true;if(state.settings.reader_tab==1)ReadFontListShown();shown_pages=FontListPageCount();}
        if(dirty&&!frame_hold::Active()&&now_us>=free){dirty=false;free=now_us+700000;++s.pictures;if(s.first_ms<0)s.first_ms=int((now_us-start)/1000);
            s.last.clear();if(!state.settings.font_scan_loading)for(auto& e:state.settings.font_entries)s.last.push_back(e.file);s.empty_seen|=s.last.empty();}
    }
    return s;}
static Seen OpenFonts(){state.settings.reader_tab=1;state.reader.read_chrome=BookUiState::ReadChrome::kSettings;state.settings.settings_sheet=&state;state.reader.read_scr=&state;
    StartReadFontScan(true);ReadFontListShown();shown_pages=FontListPageCount();return Watch(3000,true);}
static void Close(){CancelReadFontScan();state.reader.read_chrome=BookUiState::ReadChrome::kNone;assert(!timer&&!frame_hold::Active());now_us+=1000000;}
int main(){
    for(char c='a';c<='k';++c)card.files.push_back(std::string(1,c)+".ttf");
    // First time: the folders are read before the picture, which has the list; the page count is a second one here.
    auto s=OpenFonts();assert(!s.empty_seen&&s.last.size()==6&&s.last[0]=="a.ttf"&&s.first_ms>=150&&s.first_ms<=200&&s.pictures==2);Close();
    // Again: at once, and nothing after it, because the folders did not change.
    s=OpenFonts();assert(s.pictures==1&&s.first_ms==0&&s.last.size()==6);Close();
    // A font was added by USB: the kept list first, then the new one.
    card.files.insert(card.files.begin(),"0.ttf");s=OpenFonts();assert(s.pictures==2&&s.first_ms==0&&s.last[0]=="0.ttf");Close();
    // Another card is not shown the fonts of the last one.
    card.mount=2;card.files={"c.ttf","z.ttf"};s=OpenFonts();assert(!s.empty_seen&&s.last==card.files&&s.first_ms>=150);Close();
    // The list is read while another tab of the menu is open; the sheet then opens with it.
    ForgetReadFontList();state.settings.reader_tab=3;state.reader.read_chrome=BookUiState::ReadChrome::kSettings;state.reader.read_scr=&state;
    const int before=paints;PrepareReadFontList();assert(!frame_hold::Active());Watch(1000,false);assert(paints==before&&!timer);
    s=OpenFonts();assert(s.pictures==1&&s.first_ms==0&&s.last==card.files);Close();
    // Tapped while that reading is on its way: it is taken over, not started again.
    ForgetReadFontList();state.settings.reader_tab=3;state.reader.read_chrome=BookUiState::ReadChrome::kSettings;PrepareReadFontList();Watch(100,false);
    const int requests=s_font_directory.requests;s=OpenFonts();assert(s_font_directory.requests==requests&&!s.empty_seen&&s.first_ms<=80);Close();
    // A slow card: the sheet does not wait longer than the hold for it.
    ForgetReadFontList();card.read_ms=2000;s=OpenFonts();assert(s.first_ms>=255&&s.first_ms<=265&&s.last==card.files);Close();card.read_ms=150;
    // A card that fails ends the hold and keeps nothing.
    ForgetReadFontList();card.fails=true;s=OpenFonts();assert(state.settings.font_scan_failed&&s.first_ms<=200);Close();card.fails=false;
    s=OpenFonts();assert(s.last==card.files&&!state.settings.font_scan_failed);Close();
    // The font in use is on the second page.
    ForgetReadFontList();card.files.clear();for(char c='a';c<='k';++c)card.files.push_back(std::string(1,c)+".ttf");font_file="j.ttf";
    s=OpenFonts();assert(state.settings.font_list_page==1&&s.last.size()==5);Close();s=OpenFonts();assert(s.pictures==1&&state.settings.font_list_page==1);Close();
    // The built-in font is in no folder: the first page, and no search for it every time.
    ForgetReadFontList();font_file="built-in.ttf";s=OpenFonts();assert(state.settings.font_list_page==0);Close();s=OpenFonts();assert(s.pictures==1&&s.first_ms==0);Close();
    std::cout<<"fonts list ok\n";
}
"""

change_program = clock + r"""
#include <atomic>
#include <algorithm>
struct Coalesce{std::atomic<uint32_t> seq{0},done{0};};static Coalesce s_settings_sheet_paint;
static void ScreenPaintCoalesceReset(Coalesce* c){c->done.store(c->seq.load());}
struct BookUiState{enum class ReadChrome{kNone,kSettings};struct{ReadChrome read_chrome=ReadChrome::kSettings;}reader;struct{bool reader_sheet_scrolling=false;}settings;};
static BookUiState state;static BookUiState& Book_State(){return state;}
static int sheets=0;static void RefreshSettingsSheet(){++sheets;}
static bool finger=false;static bool TouchUiFingerIsDown(){return finger;}
static constexpr uint32_t kLayoutDebounceMs=300;
""" + part(debounce, "static uint32_t s_layout_delay_ms", "void DrawUncoveredText() {") + r"""
int main(){
    (void)s_layout_delay_ms;(void)kLayoutTouchRetryMs;
    // The text is ready in time: the sheet and the text leave together, with nothing to merge.
    HoldLayoutPicture();assert(frame_hold::Active());now_us+=300000;s_settings_sheet_paint.seq=1;ShowLayoutPicture("text");
    assert(!frame_hold::Active()&&sheets==1&&frame_hold::TakeWhole()&&!frame_hold::TakeWhole());
    // Without a change waiting, drawing text does not touch the screen's timing.
    ShowLayoutPicture("text");assert(sheets==1&&!frame_hold::TakeWhole());
    // It takes longer: the sheet does not wait for it, and the text follows.
    HoldLayoutPicture();now_us+=1299000;assert(frame_hold::Active());now_us+=2000;assert(!frame_hold::Active());
    ShowLayoutPicture("text");assert(!frame_hold::TakeWhole());
    // Quick steps do not push the first picture away.
    HoldLayoutPicture();now_us+=400000;HoldLayoutPicture();now_us+=901000;assert(!frame_hold::Active());ShowLayoutPicture("text");
    // A finger on the sheet keeps its controls as they are.
    HoldLayoutPicture();s_settings_sheet_paint.seq=2;finger=true;ShowLayoutPicture("failed");assert(sheets==1&&!frame_hold::Active());
    // The other work waits until the text is on its way to the panel, and not longer than a moment when it never is.
    now_us+=1000000;assert(!TextPictureUnderWay());ShowLayoutPicture("text");assert(TextPictureUnderWay());
    now_us+=200000;assert(TextPictureUnderWay());frame_hold::Drawn();assert(!TextPictureUnderWay());
    ShowLayoutPicture("text");now_us+=399000;assert(TextPictureUnderWay());now_us+=2000;assert(!TextPictureUnderWay());
    std::cout<<"font change ok\n";
}
"""

display_program = clock + r"""
#include <algorithm>
#include <vector>
#define LV_PART_MAIN 0
struct lv_obj_t{std::vector<lv_obj_t*> children;int h=0,y=0,built=0;};
struct lv_timer_t{void(*run)(lv_timer_t*);};
static lv_timer_t* timer=nullptr;static bool timers=true;
static lv_timer_t* lv_timer_create(void(*run)(lv_timer_t*),uint32_t,void*){assert(!timer);return timers?timer=new lv_timer_t{run}:nullptr;}
static void lv_timer_delete(lv_timer_t* t){assert(t==timer);delete t;timer=nullptr;}
static uint32_t lv_tick_get(){return uint32_t(now_us/1000);}static uint32_t lv_tick_elaps(uint32_t t){return lv_tick_get()-t;}
static int height=600;static lv_obj_t page_;static struct{lv_obj_t* content_page=&page_;}s_ui;
static int lv_obj_get_height(lv_obj_t* o){return o==&page_?height:o->h;}static int lv_obj_get_y(lv_obj_t* o){return o->y;}
static uint32_t lv_obj_get_child_count(lv_obj_t* o){return o->children.size();}
static lv_obj_t* lv_obj_get_child(lv_obj_t* o,int i){return o->children.at(i<0?o->children.size()+i:i);}
static void lv_obj_update_layout(lv_obj_t* o){int y=0;for(auto* c:o->children){c->y=y;y+=c->h+8;}}
static void lv_obj_delete(lv_obj_t* o){auto& c=page_.children;const auto at=std::find(c.begin(),c.end(),o);assert(at!=c.end());c.erase(at);delete o;}
static lv_obj_t* Add(int h,int id){auto* o=new lv_obj_t{{},h,0,id};page_.children.push_back(o);return o;}
static lv_obj_t* MlBox(lv_obj_t*,bool){return Add(0,0);}static void lv_obj_set_size(lv_obj_t* o,int,int h){o->h=h;}
static void DisplayHomeLayout(lv_obj_t*){Add(110,1);Add(90,1);}static void DisplayLibraryView(lv_obj_t*){Add(110,2);Add(40,2);}
static void DisplayPreview(lv_obj_t*){Add(160,3);}static void DisplayReadingText(lv_obj_t*){Add(110,4);Add(70,4);}
static void DisplayRefresh(lv_obj_t*){Add(110,5);Add(110,5);}static void DisplayPictures(lv_obj_t*){Add(256,6);Add(180,6);}
static void DisplayMore(lv_obj_t*){Add(192,7);}
""" + part(screen, "static constexpr void (*kDisplaySections[])", "static void ShowAtelierCategory(int cat){") + r"""
static int Bottom(){auto* last=page_.children.back();return last->y+last->h;}
static void Clean(){CancelDisplayRest();for(auto* c:page_.children)delete c;page_.children.clear();}
static std::vector<int> Order(){std::vector<int> o;for(auto* c:page_.children)o.push_back(c->built);return o;}
int main(){
    const std::vector<int> whole={1,1,2,2,3,4,4,5,5,6,6,7};
    BuildAtelierDisplay(&page_);lv_obj_update_layout(&page_);
    // The screen is full, and the later sections wait for the first picture.
    assert(timer&&page_.children.size()<whole.size()&&page_.children.back()->built==0);
    auto* space=page_.children.back();assert(space->y>=height);
    timer->run(timer);assert(timer);now_us+=300000;timer->run(timer);assert(timer);
    frame_hold::Drawn();timer->run(timer);assert(!timer&&Order()==whole);const int full=Bottom();
    // The next time the scroll bar is right from the first picture on.
    Clean();BuildAtelierDisplay(&page_);lv_obj_update_layout(&page_);assert(timer&&Bottom()==full);
    // Leaving the page before the rest is there leaves nothing behind.
    Clean();assert(!timer);
    // Nothing is drawn (the screen is asleep, or the page was opened behind another one): it is completed anyway.
    BuildAtelierDisplay(&page_);now_us+=1501000;timer->run(timer);assert(!timer&&Order()==whole&&Bottom()==full);
    // Chosen a second time while it is open: built once.
    Clean();BuildAtelierDisplay(&page_);Clean();BuildAtelierDisplay(&page_);frame_hold::Drawn();timer->run(timer);assert(Order()==whole);
    // No timer to be had, and a screen that shows everything: the page is whole at once.
    Clean();timers=false;BuildAtelierDisplay(&page_);assert(Order()==whole);
    Clean();height=5000;BuildAtelierDisplay(&page_);assert(Order()==whole);
    Clean();std::cout<<"display page ok\n";
}
"""

above_program = r"""
#include "page_text_raster.h"
#include <cassert>
#include <cstring>
#include <iostream>
#include <random>
size_t PageItemsAbove(const Page&,const lv_font_t*,int,lv_coord_t,int,int,int=-1);
static lv_font_t font{24,6,[](const lv_font_t* f,lv_font_glyph_dsc_t* d,uint32_t c){*d={f,12,uint16_t(c==' '?0:8),uint16_t(c==' '?0:16+c%7),2,int16_t(c%5==0?-6:0),c};return true;},
    [](lv_font_glyph_dsc_t* d,lv_draw_buf_t* b)->const void*{for(int y=0;y<d->box_h;++y)std::memset(b->data+y*b->header.stride,60+(d->cp*37+y*11)%196,d->box_w);return b;},nullptr};
int main(){
    std::mt19937 random(5);size_t less=0;
    for(int round=0;round<1500;++round){
        const int page_h=300+random()%500,spacing=random()%120,gap=random()%30,line_gap=random()%3?-1:int(random()%40);
        Page page;for(int i=0,n=2+random()%14;i<n;++i){PageItem item;for(int k=random()%14;k>=0;--k)item.text+=char('a'+random()%26);
            item.para_gap_before=random()%4==0;item.chapter_title=random()%11==0;if(item.chapter_title&&random()%2)item.text+="\nname";if(random()%17==0)item.text.clear();page.items.push_back(item);}
        TextStyle style;style.justify=false;style.line_gap=line_gap;const bool aa=random()%2;
        RasterImage whole,top;if(!RasterPageTextToL8(page,&font,spacing,gap,240,page_h,random()%2,whole,aa,nullptr,style))continue;
        const int underline=0;if(!RasterPageTextToL8(page,&font,spacing,gap,240,page_h,underline,whole,aa,nullptr,style))continue;
        const int visible=1+random()%(page_h+40);const size_t count=PageItemsAbove(page,&font,spacing,gap,page_h,visible,line_gap);
        assert(count<=page.items.size());if(count==page.items.size()||count==0)continue;
        ++less;Page above;above.items.assign(page.items.begin(),page.items.begin()+count);
        assert(RasterPageTextToL8(above,&font,spacing,gap,240,page_h,underline,top,aa,nullptr,style));assert(top.width==whole.width);
        // Above the sheet the same pixels, also where marks of the row behind it reach over that row's upper edge.
        for(int y=0;y<visible&&y<whole.height;++y)for(int x=0;x<whole.width;++x){
            const int part=y<top.height?top.pixels[y*top.width+x]:255;assert(part==whole.pixels[y*whole.width+x]);}
    }
    assert(less>100);
    PageItem image;image.kind=ContentKind::kImage;Page mixed;mixed.items.resize(3);mixed.items.push_back(image);
    assert(PageItemsAbove(mixed,&font,50,0,600,100)==4);  // a page with a picture is always drawn whole
    std::cout<<less<<" partly covered pages ok\n";
}
"""


def build(folder, name, text, extra=()):
    source = folder / f"{name}.cc"
    source.write_text(text)
    subprocess.run(["g++", "-std=c++20", "-O1", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-Wall",
                    "-Wextra", "-Wno-unused-function", "-I", str(folder), str(source), *map(str, extra), "-o",
                    str(folder / name)], check=True)
    return subprocess.run([str(folder / name)], check=True, stdout=subprocess.PIPE, text=True).stdout.strip()


with tempfile.TemporaryDirectory(prefix="monoleaf-settings-") as directory:
    folder = Path(directory)
    for name, text in stubs.items():
        (folder / name).parent.mkdir(parents=True, exist_ok=True)
        (folder / name).write_text(text)
    for name in ("reader_types.h", "monoleaf_text_styles.h", "vertical_text.h", "text_spacing.h", "page_text_raster.cc"):
        shutil.copy(reader / name, folder / name)
    shutil.copy(main / "infra/mono_ink.h", folder / "infra/mono_ink.h")
    with ThreadPoolExecutor(4) as pool:
        jobs = [pool.submit(build, folder, *job) for job in (
            ("fonts", font_program), ("change", change_program), ("display", display_program),
            ("above", above_program, [folder / "page_text_raster.cc"]))]
        print("; ".join(job.result() for job in jobs))

# The page that waits for its lower part is given up wherever the page is left.
# The firmware build refuses these: the reader's core and what lies under it do not use the screens' files.
for layer in ("business", "infra"):
    for source in (main / layer).rglob("*"):
        if source.suffix in {".cc", ".h", ".c"}:
            assert '#include "ui/' not in source.read_text(encoding="utf-8"), source
assert "CancelDisplayRest();" in part(screen, "static void TearDownActiveTab() {", "\n}")
assert part(screen, "static lv_obj_t* CreateInternal() {", "s_ui = {};").rstrip().endswith("still there")
assert "BuildAtelierDisplay(s_ui.content_page);" in part(screen, "static void ShowAtelierCategory(int cat){", "static void ShowHome(){")
# One picture for a chosen font or size: the sheet is not drawn before the text, and not again after it.
select = part(fonts, "void OnSheetFontSelect(lv_event_t* e) {", "\n}")
assert select.index("HoldLayoutPicture();") < select.index("ScheduleLayoutApply(true, kLayoutNowMs);")
assert "RequestSettingsSheetPaint();\n    ScheduleLayoutApply" not in fonts
assert "else if (!ReadingSheetShowsLayout())" in (book / "reader/book_reader_overlay.cc").read_text()
# Pixels of a page that was drawn in part are never kept for the page itself.
body = (book / "reader/book_reader_body.cc").read_text()
assert "st.reader.text_outdated = prepared->partial;" in body
work = (book / "reader/book_page_work.cc").read_text()
assert "!work->result->prefetch && background == 0" in work and "!st.reader.text_outdated" in work
