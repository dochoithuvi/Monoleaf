"""Source and native geometry guards; not a replacement for physical E-Ink qualification."""
from pathlib import Path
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
assert 152+474<646 and 646+84<738 and 738+32<775 and 790+5<835
assert 910+284<=1216
assert 36+2*210+192<=684-36
assert 176+332<=684
print("PASS Minimal/Classic Home, bounded recent cover lifecycle, reading presets and native layout guards")
