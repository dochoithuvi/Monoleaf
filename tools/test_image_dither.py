"""Dithering of pictures to the panel's 16 grey levels: matrix, arithmetic (run on the host) and where it applies."""
import os
import re
import subprocess
import sys
import tempfile
from collections import Counter
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
ROOT = REPO / "overlay/main"
sys.path.insert(0, str(REPO / "tools"))
import build_dither_matrix  # noqa: E402

# The committed matrix is the generator's output, and every threshold is used equally often (16 or 17 of 4096
# positions), so a fraction f of a level is rounded up at f of the positions.
table = build_dither_matrix.thresholds()
header = (ROOT / "ui/common/drawing/rendering/epd_blue_noise.h").read_text()
assert header == build_dither_matrix.render_source(table), "run: python3 tools/build_dither_matrix.py source"
assert len(table) == build_dither_matrix.SIZE ** 2 == 4096
counts = Counter(table)
assert sorted(counts) == list(range(255)) and set(counts.values()) <= {16, 17}


def spread(values, size, block):
    """Standard deviation of the number of set positions per block x block area, for a quarter-on pattern."""
    on = [1 if v < 64 else 0 for v in values]
    sums = [sum(on[(by + y) * size + bx + x] for y in range(block) for x in range(block))
            for by in range(0, size, block) for bx in range(0, size, block)]
    mean = sum(sums) / len(sums)
    return (sum((s - mean) ** 2 for s in sums) / len(sums)) ** 0.5


# Blue noise: set positions are spread far more evenly than chance would spread them (about 3.5 for 16 of 64).
assert spread(table, 64, 8) < 1.5, spread(table, 64, 8)

# The arithmetic, with the real headers, for the board's tone curve and for others the constant tables must survive.
config = (ROOT / "boards/metalio-e-ink4-plus/config.h").read_text()
board_gamma = re.search(r"^#define BOARD_DISPLAY_GRAY_GAMMA\s+([0-9.]+)", config, re.M).group(1)
reports = []
with tempfile.TemporaryDirectory() as tmp:
    for gamma in dict.fromkeys([board_gamma, "1.0", "1.6", "2.4"]):
        include = Path(tmp) / f"gamma-{gamma}"
        include.mkdir()
        (include / "config.h").write_text(f"#pragma once\n#define BOARD_DISPLAY_GRAY_GAMMA {gamma}\n")
        binary = str(include / "test_image_dither")
        subprocess.run(["g++", "-std=gnu++20", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-I", str(include), "-I", str(ROOT),
                        str(REPO / "tools/test_image_dither.cc"), "-o", binary], check=True)
        reports.append(subprocess.run([binary], check=True, capture_output=True, text=True).stdout.strip())

policy = (ROOT / "ui/common/drawing/rendering/epd_content_policy.cc").read_text()
adapter = (ROOT / "ui/common/drawing/adapter/epdiy/lv_adapter_epdiy.cc").read_text()
prefs = (ROOT / "infra/monoleaf_status_prefs.h").read_text()
settings = (ROOT / "ui/apps/settings/settings_screen.cc").read_text()

# Only photographic content is dithered. Reading text, UI text and application images keep plain rounding.
roles = policy.split("static bool DitherRole(EpdContentRole role) {", 1)[1].split("default:", 1)[0]
assert set(re.findall(r"EpdContentRole::(\w+)", roles)) == {
    "Cover", "Illustration", "WallpaperThumbnail", "WallpaperPreview", "Photo", "AssistantImage"}
# Only an image drawn into the 8-bit screen buffer, after blending, and only where its mask lets it through.
hook = policy.split("blend_image();", 2)[1].split("return;", 1)[0]
assert ("if (!binary && !argb && task->type == LV_DRAW_TASK_TYPE_IMAGE && DitherRole(role) && MonoleafImageDither())"
        in hook)
assert "covered[x] == 0" in hook and "EpdDitherL8Row(line + x, end - x, area.x1 + x, area.y1 + y)" in hook
assert policy.count("EpdDitherL8Row(") == 1
# The sleep and power-off picture bypasses LVGL and is dithered where it is written to the panel buffer.
blit = adapter.split("static bool BlitL8ToEpdFullScreen(const RasterImage& img) {", 1)[1].split("\n}\n", 1)[0]
assert "const bool dither = MonoleafImageDither();" in blit
assert "kEpdLevelL8[EpdDitherLevel(value, static_cast<unsigned>(lx + left)," in blit

# One setting, on by default, stored with the other display preferences and offered under Settings > Display.
assert 'kImageDitherKey = "img_dither"' in prefs
getter = prefs.split("inline bool MonoleafImageDither() {", 1)[1].split("\n}\n", 1)[0]
assert re.search(r"kImageDitherKey,\s*1\)", getter), getter
assert 'SettingsCreateToggle(images,"Smooth image tones",DisplayImageDither)' in settings
assert "lv_obj_set_state(tones,LV_STATE_CHECKED,MonoleafImageDither());" in settings
assert "Smooth image tones keeps the detail of dark pictures." in settings

print("PASS image dithering: matrix reproducible and even; " + "; ".join(reports))
