"""Reader text anti-aliasing tone (Low / Medium / High / Sharp): arithmetic on the host and wiring in the UI."""
import subprocess
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
ROOT = REPO / "overlay/main"

TEST = r"""
#include <cstdio>
#include <cstdlib>
#include "business/reader/text_aa_tone.h"
using namespace text_aa_tone;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s line %d\n", #c, __LINE__); return 1; } } while (0)
int main() {
    // Pure ink and paper never change, at every strength (also out of range).
    for (int s = -2; s <= 6; ++s) { CHECK(Map(0, s) == 0); CHECK(Map(255, s) == 255); }
    // Low / Medium / High keep the earlier arithmetic exactly.
    for (int p = 1; p < 255; ++p) {
        for (int s = 0; s <= 2; ++s) {
            const int darken = (2 - s) * 2;
            CHECK(Map(p, s) == p - p * darken / 5);
        }
    }
    CHECK(!Changes(2) && Changes(0) && Changes(1) && Changes(3));
    CHECK(ClampStrength(9) == kStrengthSharp && ClampStrength(-1) == kStrengthLow);
    // Sharp: monotonic, faint coverage -> paper, heavy coverage -> ink, a narrow grey ramp between.
    int greys = 0;
    for (int p = 1; p < 256; ++p) CHECK(Map(p, 3) >= Map(p - 1, 3));
    for (int p = 1; p < 255; ++p) {
        const int v = Map(p, 3);
        if (p <= kSharpInk) CHECK(v == 0);
        if (p >= kSharpPaper) CHECK(v == 255);
        if (v != 0 && v != 255) ++greys;
    }
    CHECK(greys == kSharpPaper - kSharpInk - 1);
    CHECK(Map((kSharpInk + kSharpPaper) / 2, 3) > 120 && Map((kSharpInk + kSharpPaper) / 2, 3) < 136);
    std::printf("text_aa_tone ok: %d grey inputs remain grey in Sharp\n", greys);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "t.cc"
    exe = Path(tmp) / "t"
    src.write_text(TEST)
    subprocess.run(["c++", "-std=c++17", "-O1", "-Wall", "-Werror", "-I", str(ROOT), str(src), "-o", str(exe)],
                   check=True)
    print(subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout.strip())

raster = (ROOT / "business/reader/page_text_raster.cc").read_text()
assert '#include "text_aa_tone.h"' in raster
assert "text_aa_tone::Changes(strength)" in raster and "text_aa_tone::Map(" in raster
assert "pixel -= pixel * darken / 5" not in raster, "darkening must come from text_aa_tone only"

prefs = (ROOT / "business/reader/book_reader_prefs.cc").read_text()
assert "text_aa_tone::kStrengthMax," in prefs

config = (ROOT / "sysmgmt/storage/user_config.cc").read_text()
assert 'CFG_INT("reader", "aa_strength", BOARD_READER_AA_STRENGTH_DEFAULT, 0, 3)' in config

board = (ROOT / "boards/metalio-e-ink4-plus/config.h").read_text()
assert "#define BOARD_READER_AA_STRENGTH_DEFAULT 2" in board, "Sharp is opt-in; the default stays High"

sheet = (ROOT / "ui/apps/book/settings/book_settings_sheet.cc").read_text()
assert 'kAaSharpLabel = "Sharp"' in sheet
assert "const int levels[] = {10, 11, 12, 13};" in sheet
assert "0,text_aa_tone::kStrengthMax,BookReaderPrefsAntialias()" in sheet
assert "std::clamp(value,0,2)+1" not in sheet

display = (ROOT / "ui/apps/settings/settings_screen.cc").read_text()
assert display.count('"Sharp (crisp edges)"') == 2
assert "lv_slider_set_range(slider,0,text_aa_tone::kStrengthMax)" in display
print("text_aa_tone wiring ok")
