"""Source and native geometry guards; not a replacement for physical E-Ink qualification."""
from pathlib import Path
import re
root=Path(__file__).resolve().parents[1]/"overlay/main"
home=(root/"ui/home/home_minimal.cc").read_text()
screen=(root/"ui/home/home_screen.cc").read_text()
prefs=(root/"business/reader/book_reader_prefs.cc").read_text()
snap=(root/"business/reader/book_home_snapshot.cc").read_text()
sheet=(root/"ui/apps/book/settings/book_settings_sheet.cc").read_text()
quick=(root/"ui/common/widgets/screen_frontlight.cc").read_text()
assert "BuildReadingHome(s.root,width,height,cover_w,cover_h)" in home
assert "else BuildAtelier(s.root,width,height,cover_w,cover_h)" in home
assert "s_recent_epoch.fetch_add(1)" in home and "result->epoch!=s_recent_epoch.load()" in home
assert "result->mount!=SdAccessMountGeneration()" in home
assert "std::string recent_paths[3]" in home and "path==s.path||n>=3" in home
assert "BookHomeSnapshotLoadRecentAbsPaths(recent_paths)" in home
assert "ScreenFrontlightShow();" in home and "OnLibraryClicked" in home
assert "classic?status.height:0" in screen
assert 'GetInt("home_classic",0)' in snap and 'SetInt("home_classic",classic?1:0)' in snap
assert "kDefaultFooterMask = kBookReaderFooterPercent | kBookReaderFooterPages" in prefs
assert "kDefaultFooterLayout = kBookReaderFooterBottom" in prefs
assert 'const char* presets[]={"Minimal","Immersive","Classic"}' in sheet
assert "ApplyInformationGeometry(area);" in sheet
assert "ScreenFrontlightHide();s_home_settings();" in quick
assert "ScreenFrontlightSetHomeSettingsAction" in screen
assert '#include "ui/home/' not in quick
# Native portrait coordinates: cover, title (two lines), author, progress and MRU cards do not overlap.
# Match the actual coordinates, rather than just asserting disconnected numbers.
for token in ("cover_w=X(368);cover_h=Y(522)", "pos(s.cover,158,145)",
              "pos(s.title,36,685)", "pos(s.author,36,775)", "pos(track,90,825)",
              "pos(s.percent,540,810)", "pos(divider,36,854)", "pos(card,x,922)"):
    assert token in home, token
assert 145+522<685 and 685+84<775 and 775+32<810 and 825+5<854
assert 922+284<=1216 and 36+2*210+192<=684-36 and 2*158+368==684
assert "scale_limit=parent==s.cover?4096:256" in home
for w,h in ((180,270),(328,470),(416,592),(800,1200),(600,400),(400,600)):
    for mw,mh in ((364,518),(416,592)):
        scale=max(1,min(4096,mw*256//w,mh*256//h))
        assert w*scale//256<=mw and h*scale//256<=mh
        assert min(mw-w*scale//256,mh-h*scale//256)<=max(1,max(w,h)//256+1)
# Icon masks must stay in bounds at both the toolbar and small ribbon sizes.
for name in ("kSheetFontMask","kSheetBookmarkMask"):
    body=re.search(rf'{name}\[16\] = \{{(.*?)\}};',sheet,re.S).group(1)
    rows=re.findall(r'"([.#]+)"',body)
    assert len(rows)==16 and all(len(r)==16 for r in rows)
    assert sum(r.count("#") for r in rows)>50
    for size in (16,17,26,30,49,50):
        for y,row in enumerate(rows):
            for m in re.finditer(r"#+",row):
                x0,x1=m.start()*size//16,m.end()*size//16
                y0,y1=y*size//16,(y+1)*size//16
                assert 0<=x0<x1<=size and 0<=y0<y1<=size
assert "SheetMask(icon,kSheetFontMask,size)" in sheet
assert "SheetMask(icon,kSheetBookmarkMask,size)" in sheet
assert "SheetStroke(" not in sheet
assert "lv_obj_set_style_radius(bar,0,0)" in sheet
print("PASS Minimal/Classic Home, bounded recent cover lifecycle, reading presets and native layout guards")
