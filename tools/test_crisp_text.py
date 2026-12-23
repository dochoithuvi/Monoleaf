"""Crisp (black/white) reading: everything that changes on a page turn must stay black/white.

One changed grey pixel sends the whole page through the 48-phase grey waveform instead of the 20-phase DU, so the info
bars have to follow the reading text. The ink rule itself is executed for every coverage value.
"""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1] / "overlay/main"
body = (root / "ui/apps/book/reader/book_reader_body.cc").read_text()
footer = (root / "ui/apps/book/reader/book_toc_footer.cc").read_text()
policy = (root / "ui/common/drawing/rendering/epd_content_policy.cc").read_text()
raster = (root / "business/reader/page_text_raster.cc").read_text()
settings = (root / "ui/apps/settings/settings_screen.cc").read_text()
sheet = (root / "ui/apps/book/settings/book_settings_sheet.cc").read_text()

# Info bars: black/white exactly when the text is, and only touched when that changes (setting a role redraws them).
assert "const bool mono_info = !BookReaderPrefsAntialias() && background != 3;" in body
assert "for (auto* host : {st.reader.info_header, st.reader.footer_host})" in body
assert "host && mono_info != EpdHasContentRole(host)" in body
assert "EpdSetContentRole(host, EpdContentRole::UiMonochrome) : EpdClearContentRole(host)" in body
track = footer[footer.index("static void DrawAtelierProgress"):footer.index("void CreateBookInformationLabels")]
assert "line.color = mono ? UiColorForeground() : lv_color_hex(0xaaaaaa);" in track
assert "line.round_start = line.round_end = !mono;" in track

# One ink rule for reading text and black/white labels.
assert raster.count("MonoInk(") == 2 and not re.search(r">=\s*128", raster)
assert "TYPE_LABEL ? kMonoInkCoverage - 1 : 127" in policy

# Both choosers offer Crisp next to the three smooth strengths; nothing turns anti-aliasing back on by itself.
for text in (settings, sheet):
    assert '{"Crisp","Strong","Medium","Light"}' in text
    assert "BookReaderPrefsSetAntialias(look>=0);" in text
    assert "BookReaderPrefsSetAntialias(1)" not in text

with tempfile.TemporaryDirectory() as temp:
    source, exe = Path(temp) / "ink.cc", Path(temp) / "ink"
    source.write_text('''#include "infra/mono_ink.h"
#include <cassert>
int main() {
    assert(!MonoInk(0) && MonoInk(255));
    // 2-bit UI fonts carry 0, 85, 170, 255: one third is paper, two thirds is ink.
    assert(!MonoInk(85) && MonoInk(170));
    for (int c = 0; c < 256; ++c) assert(MonoInk(c) == (c > kMonoInkCoverage - 1));
}
''')
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(root), str(source), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("PASS crisp text: info bars follow the text, one ink rule, no silent anti-aliasing")
