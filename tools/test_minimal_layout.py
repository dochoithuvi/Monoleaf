"""Source and native geometry guards; not a replacement for physical E-Ink qualification."""
from pathlib import Path
import subprocess
import sys
import tempfile
root=Path(__file__).resolve().parents[1]/"overlay/main"
home=(root/"ui/home/home_minimal.cc").read_text()
screen=(root/"ui/home/home_screen.cc").read_text()
prefs=(root/"business/reader/book_reader_prefs.cc").read_text()
snap=(root/"business/reader/book_home_snapshot.cc").read_text()
sheet=(root/"ui/apps/book/settings/book_settings_sheet.cc").read_text()
quick=(root/"ui/common/widgets/screen_frontlight.cc").read_text()
assert "BuildReadingHome(s.root,width,height,cover_w,cover_h)" in home
assert "else BuildAtelier(s.root,width,height,cover_w,cover_h)" in home
assert "s_recent_epoch.fetch_add(1)" in home and "const bool same_epoch=result->epoch==s_recent_epoch.load();" in home
assert "result->mount!=SdAccessMountGeneration()" in home
assert "std::string recent_paths[3]" in home and "path==s.path||n>=3" in home
assert "BookHomeSnapshotLoadRecentAbsPaths(recent_paths)" in home
assert "ScreenFrontlightShow();" in home and "OnLibraryClicked" in home
assert "classic?status.height:0" in screen
assert 'GetInt("home_classic",-1)' in snap and 'SetInt("home_classic",static_cast<int>(style))' in snap
assert "kDefaultFooterMask = kBookReaderFooterPercent | kBookReaderFooterPages" in prefs
assert "kDefaultFooterLayout = kBookReaderFooterBottom" in prefs
assert 'const char* names[]={LangString_BOOK_INFO_OFF,LangString_BOOK_INFO_MINIMAL,LangString_BOOK_INFO_FULL,LangString_BOOK_INFO_CLASSIC};' in sheet  # Info bar, on the first page of the sheet
assert "ApplyInformationGeometry(area);" in sheet
assert "ScreenFrontlightHide();UiOpenApp(UiAppId::Settings);" in quick
assert "ScreenFrontlightSetHomeSettingsAction" not in screen
assert "ScreenFrontlightSetHomeSettingsAction" not in quick
assert '#include "ui/home/' not in quick
# Native portrait coordinates: cover, title (two lines), author, progress and MRU cards do not overlap.
# Match the actual coordinates, rather than just asserting disconnected numbers.
for token in ("w=368*width/684;h=522*height/1216;", "ReadingCoverFrame(width,height,cover_w,cover_h);", "pos(s.cover,158,145)",
              "pos(s.title,36,685)", "pos(s.author,36,775)", "pos(track,90,825)",
              "pos(s.percent,540,810)", "pos(divider,36,854)", "pos(card,x,922)"):
    assert token in home, token
assert 145+522<685 and 685+84<775 and 775+32<810 and 825+5<854
assert 922+284<=1216 and 36+2*210+192<=684-36 and 2*158+368==684
assert "scale_limit=enlarge||parent==s.cover?4096:256" in home
for w,h in ((180,270),(328,470),(416,592),(800,1200),(600,400),(400,600)):
    for mw,mh in ((364,518),(416,592)):
        scale=max(1,min(4096,mw*256//w,mh*256//h))
        assert w*scale//256<=mw and h*scale//256<=mh
        assert min(mw-w*scale//256,mh-h*scale//256)<=max(1,max(w,h)//256+1)
# Exercise the actual native-size A8 rasterizer.
glyph_dir=root/"ui/apps/book/settings"
assert "book_sheet_glyphs::Rasterize(glyph, size, stride, asset->pixels)" in sheet
assert "image.header.cf = LV_COLOR_FORMAT_A8" in sheet
assert "lv_image_set_inner_align(icon, LV_IMAGE_ALIGN_CENTER)" in sheet
assert "EpdSetContentRole(icon, EpdContentRole::ApplicationImage)" in sheet
assert "SheetIconColor(lv_obj_get_child(chip, 0)" in sheet
assert "for (int i : {previous, selected})" in sheet
assert "geometry.edge : normal_edge" in sheet
assert "lv_image_cache_drop(&image)" in sheet and "lv_image_header_cache_drop(&image)" in sheet
assert "std::array<SheetGlyphAssetPtr,5>" in sheet
native=r"""
#include "book_sheet_glyphs.h"
#include <cassert>
#include <vector>
#include <set>
using namespace book_sheet_glyphs;
int main() {
    for (auto glyph : {SheetGlyph::Contents, SheetGlyph::Fonts, SheetGlyph::Bookmark, SheetGlyph::Settings}) {
        for (int size : {16,17,23,26,28,30,32,40,45,46,49,64}) {
            const int stride=size+3;
            std::vector<uint8_t> guarded(stride*size+2, 0x5a);
            Rasterize(glyph,size,stride,guarded.data()+1);
            assert(guarded.front()==0x5a && guarded.back()==0x5a);
            std::set<int> levels;
            int solid=0, soft=0, empty=0;
            for (int y=0;y<size;++y) {
                for (int x=0;x<size;++x) {
                    const int a=guarded[1+y*stride+x];
                    levels.insert(a);
                    solid+=a==255; empty+=a==0; soft+=a>0 && a<255;
                }
                for (int x=size;x<stride;++x) assert(guarded[1+y*stride+x]==0);
            }
            assert((size<26 || solid>0) && empty>0 && soft>size/2 && levels.size()>=5);
            assert(solid+soft<size*size*3/4);
            std::vector<uint8_t> second(stride*size);
            Rasterize(glyph,size,stride,second.data());
            assert(std::equal(second.begin(),second.end(),guarded.begin()+1));
        }
    }
    assert(Ink(SheetGlyph::Bookmark,{16,3.5f}));
    assert(!Ink(SheetGlyph::Bookmark,{16,14}));
    assert(Ink(SheetGlyph::Bookmark,{16,21.5f}));
    assert(!Ink(SheetGlyph::Bookmark,{16,28}));
    assert(Ink(SheetGlyph::Fonts,{8.9f,5.6f}));
    assert(!Ink(SheetGlyph::Fonts,{23,20.3f}));
    assert(Ink(SheetGlyph::Fonts,{27.5f,20.3f}));
    auto verify = [](int w, int h, int refw, int refh) {
        auto sx=[&](int n){return (n*refw+240)/480;};
        auto sy=[&](int n){return (n*refh+400)/800;};
        const int nav=std::min(sy(48),h/7)+4, tab=(w-12)/4;
        auto g=FitToolbar(tab,nav,sx(56),sx(32),sx(18),sy(6),sy(10));
        const int old_cell=std::max(24,std::min(nav-sy(12),sx(56)));
        const int old_edge=std::max(16,std::min(sx(26),old_cell-sy(18)));
        assert(g.edge > old_edge);
        assert(g.edge <= g.cell && g.cell <= nav-4 && g.chip_width <= tab);
        assert(g.edge <= g.chip_width);
        assert(g.edge >= 28);
    };
    verify(480,800,480,800);
    verify(684,1216,684,1216);
    verify(1216,684,684,1216);
    for(int nav : {8, 12, 24, 48, 80}) for(int tab : {4, 12, 30, 170}) {
        auto g=FitToolbar(tab,nav,80,46,26,9,15);
        assert(g.edge>0 && g.edge<=g.cell && g.edge<=g.chip_width);
        assert(g.cell<=nav-4 && g.chip_width<=tab);
    }
}
"""
with tempfile.TemporaryDirectory() as tmp:
    source=Path(tmp)/"glyph_test.cc"
    binary=Path(tmp)/"glyph_test"
    source.write_text(native)
    subprocess.run(["g++","-std=c++17","-Wall","-Wextra","-Werror","-I",str(glyph_dir),str(source),"-o",str(binary)],check=True)
    subprocess.run([str(binary)],check=True)
print("PASS Minimal/Classic Home, native A8 glyph coverage, buffer bounds and toolbar geometry")
polish = (root/"assets/locales/pl-PL.inc").read_text()
for text in ("Zaimportuj książki", "Ostatnio otwarte książki pojawią się tutaj.", "Twoja pierwsza książka"):
    assert text in polish, text
letters = "ąćęłńóśźżĄĆĘŁŃÓŚŹŻ"
assert len(letters) == 18 and all(letter in polish for letter in "ąćęłńóśźż")
library=(root/"ui/home/monoleaf_library.cc").read_text()
assert "LangFormatBookCount" in library
assert "LV_LABEL_LONG_WRAP" in home
assert 'LANG_LOCALE("pl-PL", "Polski", kPlpl),' in (root/"assets/lang_home.cc").read_text()
print("PASS Polish long-label fixtures and plural-aware Home composition")
# The third Home style has its own geometry and Library checks.
subprocess.run([sys.executable,str(Path(__file__).with_name("test_one_book.py"))],check=True)
