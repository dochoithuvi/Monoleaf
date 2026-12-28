"""Screen pixels to panel pixels: the paths that write pairs, and white in runs, give the pixels of the plain one-by-one
path, in every orientation, for clipped areas and unaligned buffers. Compiles the real epd_prepare.h. Host check only."""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
gamma = re.search(r"^#define BOARD_DISPLAY_GRAY_GAMMA\s+([0-9.]+)",
                  (ROOT / "boards/metalio-e-ink4-plus/config.h").read_text(), re.M).group(1)
TEST = r'''
#include "ui/common/drawing/rendering/epd_prepare.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>
int main() {
    constexpr int W = 304, H = 172;
    static uint8_t want[W / 2 * H], have[W / 2 * H];
    static_assert(kEpdL8Level[255] == 15);
    std::mt19937 r(5);
    for (int k = 0; k < 12000; ++k) {
        const int o = r() % 4;
        const int lw = o % 2 ? W : H, lh = o % 2 ? H : W;
        int x1 = r() % lw, y1 = r() % lh, x2 = x1 + r() % (lw - x1), y2 = y1 + r() % (lh - y1);
        if (r() % 4 == 0) x1 = 0, x2 = lw - 1;
        const int left = r() % 3 ? 0 : r() % (x1 + 1), stride = (x2 - left + 4) & ~3;  // the buffer may start further left
        const size_t size = size_t(stride) * (y2 - y1 + 1);
        std::vector<uint8_t> buffer(size + 4, 255);
        uint8_t* pixels = buffer.data() + (r() % 3 ? 0 : 1 + r() % 3);
        if (k % 4 == 0) for (size_t i = 0; i < size; ++i) pixels[i] = r();
        else for (int n = r() % 60; n > 0; --n) pixels[r() % size] = r() % 2 ? r() : 254;
        std::memset(want, k, sizeof want); std::memset(have, k, sizeof have);
        int bx, by, xx = 0, xy = 0, yx = 0, yy = 0;
        if (o == 0) bx = y1, by = H - 1 - x1, xy = -1, yx = 1;
        else if (o == 1) bx = x1, by = y1, xx = 1, yy = 1;
        else if (o == 2) bx = W - 1 - y1, by = x1, xy = 1, yx = -1;
        else bx = W - 1 - x1, by = H - 1 - y1, xx = -1, yy = -1;
        if (r() % 5 == 0) bx += int(r() % 40) - 20, by += int(r() % 40) - 20;  // partly off the panel
        EpdBlitScalar(want, pixels, stride, left, y1, x1, y1, x2, y2, W, H, bx, by, xx, xy, yx, yy, false);
        EpdBlitL8(have, pixels, stride, left, y1, x1, y1, x2, y2, W, H, bx, by, xx, xy, yx, yy);
        assert(std::memcmp(want, have, sizeof want) == 0);
    }
    std::puts("PASS panel pixels: every path writes the same pixels");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    Path(tmp, "config.h").write_text(f"#define BOARD_DISPLAY_GRAY_GAMMA {gamma}\n")
    Path(tmp, "t.cc").write_text(TEST)
    subprocess.run(["g++", "-std=c++20", "-Wall", "-Wextra", "-O1", "-g", "-fsanitize=address,undefined",
                    "-fno-sanitize-recover=all", f"-I{tmp}", f"-I{ROOT}", f"{tmp}/t.cc", "-o", f"{tmp}/t"], check=True)
    subprocess.run([f"{tmp}/t"], check=True)
