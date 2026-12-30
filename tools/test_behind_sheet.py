"""A page that changes behind the open reading sheet: what is drawn again. Compiled and run on the host with a small LVGL.

The rule: every pixel of the page that can be seen is drawn again, nothing of the sheet is, and when the sheet itself has moved
everything is. No claim about the time on the device.
"""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
main = root / "overlay/main"
lvgl = r"""#pragma once
#include <cassert>
#include <cstdint>
#include <vector>
struct lv_area_t{int32_t x1=0,y1=0,x2=0,y2=0;};
struct lv_display_t{int off=0;std::vector<lv_area_t> drawn;};
struct lv_obj_t{lv_area_t at,next;bool hidden=false,gone=false;int radius=0;};
inline lv_display_t display;inline std::vector<lv_obj_t*> objects;inline int layouts=0;
#define LV_PART_MAIN 0
inline lv_display_t* lv_obj_get_display(lv_obj_t*){return &display;}
inline void lv_display_enable_invalidation(lv_display_t* d,bool on){d->off+=on?-1:1;assert(d->off>=0);}
inline void lv_obj_invalidate_area(lv_obj_t*,const lv_area_t* a){if(!display.off)display.drawn.push_back(*a);}
inline void lv_obj_invalidate(lv_obj_t* o){lv_obj_invalidate_area(o,&o->at);}
inline lv_obj_t* lv_obj_get_screen(lv_obj_t*){return objects[0];}
inline bool lv_obj_is_valid(lv_obj_t* o){return o&&!o->gone;}
inline bool lv_obj_is_visible(lv_obj_t* o){return !o->hidden;}
inline void lv_obj_get_coords(lv_obj_t* o,lv_area_t* a){*a=o->at;}
inline int32_t lv_obj_get_style_radius(lv_obj_t* o,int){return o->radius;}
// Sizes that were set take effect here, as in LVGL.
inline void lv_obj_update_layout(lv_obj_t*){++layouts;for(auto* o:objects)if(o->next.x2&&(o->next.y1!=o->at.y1||o->next.y2!=o->at.y2)){lv_obj_invalidate(o);o->at=o->next;lv_obj_invalidate(o);}}
"""
program = r"""
#include "monoleaf_quiet_build.h"
#include <iostream>
static bool Drawn(int x,int y){for(const auto& a:display.drawn)if(x>=a.x1&&x<=a.x2&&y>=a.y1&&y<=a.y2)return true;return false;}
int main(){
    lv_obj_t screen{{0,0,683,1215},{},false,false,0},page{{24,24,659,1190},{},false,false,0};
    const auto start=[&](lv_obj_t& sheet){display={};objects={&screen,&page,&sheet};page.at={24,24,659,1190};page.next={};};
    for(const lv_area_t at:{lv_area_t{0,540,683,1215},lv_area_t{4,540,679,1215},lv_area_t{0,40,683,1215},lv_area_t{0,500,400,900},lv_area_t{0,0,683,1215}})
        for(int radius:{0,17}){
            lv_obj_t sheet{at,{},false,false,radius};start(sheet);
            {QuietBehind behind(&screen,&sheet);lv_obj_invalidate(&page);lv_obj_invalidate(&screen);assert(display.drawn.empty());
             behind.Openly([&]{const lv_area_t own{1,2,3,4};lv_obj_invalidate_area(&screen,&own);});assert(display.drawn.size()==1);display.drawn.clear();
             lv_obj_invalidate(&page);assert(display.drawn.empty());}
            assert(display.off==0);
            for(int y=0;y<1216;y+=1)for(int x=0;x<684;x+=1){
                const bool on=x>=at.x1&&x<=at.x2&&y>=at.y1&&y<=at.y2;
                const bool corner_row=on&&(y<at.y1+radius||y>at.y2-radius);
                if(!on)assert(Drawn(x,y));else if(!corner_row)assert(!Drawn(x,y));}
            // Afterwards everything counts again, once.
            const size_t n=display.drawn.size();lv_obj_invalidate(&page);assert(display.drawn.size()==n+1);
        }
    const auto whole=[]{return Drawn(0,0)&&Drawn(683,1215)&&Drawn(300,900);};
    {   // The sheet moves, is closed, is opened or goes away meanwhile: the whole screen.
        lv_obj_t sheet{{0,540,683,1215},{},false,false,17};
        start(sheet);{QuietBehind b(&screen,&sheet);sheet.next={0,700,683,1215};}assert(whole()&&display.off==0);sheet.next={};
        start(sheet);{QuietBehind b(&screen,&sheet);sheet.hidden=true;}assert(whole()&&display.off==0);
        start(sheet);{QuietBehind b(&screen,&sheet);sheet.hidden=false;lv_obj_invalidate(&screen);}assert(whole()&&display.off==0);
        start(sheet);{QuietBehind b(&screen,&sheet);sheet.gone=true;}assert(whole()&&display.off==0);
    }
    {   // What was new on the sheet before is drawn, with its new place.
        lv_obj_t sheet{{0,540,683,1215},{},false,false,17},row{{10,800,600,850},{10,820,600,870},false,false,0};start(sheet);objects.push_back(&row);
        {QuietBehind b(&screen,&sheet);}assert(Drawn(300,810)&&Drawn(300,860)&&!Drawn(300,1000));
    }
    {   // End() twice, and no sheet at all: as without it, and no layout of its own.
        lv_obj_t sheet{{0,540,683,1215},{},false,false,17};start(sheet);
        QuietBehind b(&screen,&sheet);b.End();const size_t n=display.drawn.size();b.End();assert(display.drawn.size()==n&&display.off==0);
        lv_obj_invalidate(&screen);assert(whole());
        start(sheet);layouts=0;QuietBehind none(&screen,nullptr);lv_obj_invalidate(&page);assert(display.drawn.size()==1&&layouts==0);
        none.Openly([]{});none.End();assert(display.drawn.size()==1&&display.off==0&&layouts==0);
    }
    {   // A sheet that is built anew: it is drawn, and what it uncovered; the page above it is not.
        lv_obj_t sheet{{0,40,683,1215},{},false,false,0};start(sheet);
        {QuietBuild quiet(&sheet);const lv_area_t before=sheet.at;sheet.next={0,540,683,1215};lv_obj_update_layout(&sheet);quiet.Changed(&sheet,before);}
        assert(display.off==0&&!Drawn(300,39)&&Drawn(300,40)&&Drawn(300,539)&&Drawn(300,1215));
        start(sheet);{QuietBuild quiet(&sheet);quiet.Changed(&sheet,sheet.at);}assert(!Drawn(300,539)&&Drawn(300,540)&&Drawn(683,1215));
    }
    std::cout<<"PASS behind the sheet: all that can be seen of the page is drawn, the sheet is not\n";
}
"""
with tempfile.TemporaryDirectory() as folder:
    folder = Path(folder)
    (folder / "lvgl.h").write_text(lvgl)
    (folder / "monoleaf_quiet_build.h").write_text((main / "ui/common/drawing/adapter/monoleaf_quiet_build.h").read_text())
    (folder / "test.cc").write_text(program)
    subprocess.run(["g++", "-std=c++20", "-O2", "-Wall", "-Wextra", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                    "-I", str(folder), str(folder / "test.cc"), "-o", str(folder / "test")], check=True)
    subprocess.run([str(folder / "test")], check=True)

# In the reader: the sheet's own changes and whatever else is started from there are not part of it.
body = (main / "ui/apps/book/reader/book_reader_body.cc").read_text()
page = body[body.index("void RenderReaderPage() {"):body.index("void ShowReaderPageLoading() {")]
assert page.index("QuietBehind behind(") < page.index("UpdateReadFooter();") < page.index("ApplyReaderPageGeometry(")
for call in ("ApplyReaderLayoutLive(false);", 'if (drawn) ShowLayoutPicture("text");'):
    assert page.count(call) == 1 and "behind.End();" in page[page.index(call) - 90:page.index(call)], call
assert page.count("RequestReaderNavigation(") == 2 and "behind.End();\n        RequestReaderNavigation(" in page
assert "behind.Openly([] { RequestReaderNavigation(" in page
sheet = (main / "ui/apps/book/settings/book_settings_sheet.cc").read_text()
size = sheet[sheet.index("void ResizeReadingBottomSheet() {"):sheet.index("void SelectReadingSheetTab(")]
assert "const int side = kReadingCardSideInset;" in size and "const int width = LV_HOR_RES;" in size
# A sheet that is opened again has its place before it is shown, and building it does not draw the page above it.
rebuild = sheet[sheet.index("void RebuildSettingsSheet() {"):sheet.index("void ResizeReadingBottomSheet() {")]
assert rebuild.index("lv_obj_get_coords(sheet, &before);") < rebuild.index("QuietBuild quiet(sheet);") < rebuild.index("lv_obj_update_layout(sheet);")
assert "if (status() == status_before) {\n            quiet.Changed(sheet, before);" in rebuild
overlay = (main / "ui/apps/book/reader/book_reader_overlay.cc").read_text()
show = overlay[overlay.index("void SetReadSettingsSheetVisible("):overlay.index("void HideReadChrome() {")]
assert show.index("ApplyReaderChromeSize();") < show.index("lv_obj_update_layout(") < show.index("SetHidden(st.settings.settings_sheet, false);")
