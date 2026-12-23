from pathlib import Path
import re
root = Path(__file__).resolve().parents[1] / "overlay/main"
board = (root / "boards/metalio-e-ink4-plus/config.h").read_text()
assert re.search(r"BOARD_DISPLAY_FULL_REFRESH_OPTIONS\s+\{5, 10, 15, 20\}", board)
assert re.search(r"BOARD_DISPLAY_PARTIALS_PER_FULL\s+10\b", board)
refresh = (root / "ui/common/drawing/adapter/epdiy/epd_refresh.cc").read_text()
assert 'settings.GetInt("full_refresh_n", BOARD_DISPLAY_PARTIALS_PER_FULL)' in refresh
assert 'settings.SetInt("full_refresh_n", full_refresh_count.load())' in refresh
priv = (root / "ui/apps/book/book_screen_priv.h").read_text()
size = int(re.search(r"kReadFontPageSize\s*=\s*(\d+)", priv).group(1))
assert size == 24
for columns in (3, 6):
    rows = (size + columns - 1) // columns
    coords = {(i % columns, i // columns) for i in range(size)}
    assert len(coords) == size and max(y for x, y in coords) < rows
sheet = (root / "ui/apps/book/settings/book_settings_sheet.cc").read_text()
assert "const int i = order[slot];" in sheet
assert "static_cast<intptr_t>(i)" in sheet
assert "MlFontOpenFamily" not in sheet
assert "slot % columns" in sheet and "slot / columns" in sheet
settings = (root / "ui/apps/settings/settings_screen.cc").read_text()
assert "for(int count:kEpdFullRefreshOptions)" in settings
assert "EpdSetFullRefreshCount(value)" in settings
print("PASS refresh option/default/persistence wiring and compact font-grid source checks")

# Quality defaults retain periodic GC and physical error recovery.
assert re.search(r"BOARD_REFRESH_PROFILE_DEFAULT\s+0\b", board)
assert re.search(r"BOARD_READER_AA_DEFAULT\s+1\b", board)
assert re.search(r"BOARD_READER_AA_STRENGTH_DEFAULT\s+2\b", board)
assert "d153q_refresh" in refresh
assert "MonoleafRestoreUiQuality();" in refresh
assert "page_refresh_due || (!typing && partials_before >= refresh_limit)" in refresh  # 1.5.6: postponed while typing
assert "epd_refresh_route::Select(promote || reset_gray, analysis.writes_gray" in refresh
assert "Drive::Gc ? MODE_GC16" in refresh and "Drive::Gl ? MODE_GL16 : MODE_DU" in refresh
assert "my_waveform_fast_du()" in refresh
assert "profile >= 2 || ota_progress" in refresh
assert "state_unknown" in refresh
print("PASS Clear with AA, pixel-aware DU/GL, periodic GC and recovery preserved")
