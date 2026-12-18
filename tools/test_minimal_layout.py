"""Source and native geometry guards; not a replacement for physical E-Ink qualification."""
from pathlib import Path
import subprocess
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
# Exercise the same C++ mask and toolbar geometry used by the firmware.
glyph_dir=root/"ui/apps/book/settings"
assert "book_sheet_glyphs::ForEachMaskRect" in sheet
assert "book_sheet_glyphs::FitToolbar(" in sheet
assert "SheetIconColor(lv_obj_get_child(chip, 0)" in sheet
assert "lv_obj_set_style_image_recolor(lv_obj_get_child(chip,0)" not in sheet
assert "for (int i : {previous, selected})" in sheet
assert "geometry.edge : normal_edge" in sheet
native=r"""
#include "book_sheet_glyphs.h"
#include <cassert>
#include <cstring>
#include <vector>
using namespace book_sheet_glyphs;
int main() {
    for (auto glyph : {SheetGlyph::Contents, SheetGlyph::Fonts, SheetGlyph::Bookmark, SheetGlyph::Settings}) {
        const auto& rows = MaskFor(glyph);
        for (const char* row : rows) assert(std::strlen(row) == 16);
        for (int size : {1, 8, 16, 17, 26, 30, 40, 45, 46, 49, 50, 64}) {
            std::vector<int> pixels(size * size, 0), expected(size * size, 0);
            int count = 0;
            ForEachMaskRect(rows, size, [&](int x, int y, int w, int h) {
                assert(x >= 0 && y >= 0 && w > 0 && h > 0 && x+w <= size && y+h <= size);
                ++count;
                for (int yy=y; yy<y+h; ++yy)
                    for (int xx=x; xx<x+w; ++xx) ++pixels[yy*size+xx];
            });
            for (int y=0; y<16; ++y) for (int x=0; x<16; ++x)
                if (rows[y][x]=='#')
                    for (int yy=y*size/16; yy<(y+1)*size/16; ++yy)
                        for (int xx=x*size/16; xx<(x+1)*size/16; ++xx)
                            expected[yy*size+xx]=1;
            assert(pixels == expected);
            if (size>=16 && glyph==SheetGlyph::Fonts) assert(count <= 20);
            if (size>=16 && glyph==SheetGlyph::Bookmark) assert(count <= 11);
        }
    }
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
print("PASS Minimal/Classic Home, native reader icon geometry, exact merged pixels and tab recolouring guards")
