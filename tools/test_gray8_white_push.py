"""Extra white drive for the 8-grey Balanced/Fast page-turn table: arithmetic on the host and wiring.

Set MONOLEAF_UPSTREAM to a Cloud Zao checkout to also check the real 8-grey table.
"""
import os
import subprocess
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
WAVE = REPO / "overlay/main/boards/common/display/epdiy/waveforms"

TEST = r"""
#include <cstdio>
#include <cstring>
#include "my_gray8_white_push.h"
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s line %d\n", #c, __LINE__); return 1; } } while (0)
#ifdef REAL_TABLE
#include REAL_TABLE
#define SRC e0470_gray8_gl16_data
#define FRAMES E0470_GRAY8_GL16_FRAMES
#else
// Synthetic table with the shape of the real one: 30 phases, last two hold,
// black -> white = 10 white phases ending in phase 27, mid grey -> white = black then white,
// black -> grey 7 ends with three white phases, white -> white idle.
#define FRAMES 30
static uint8_t synth[FRAMES][16][4];
#define SRC synth
static void make() {
    for (int f = 18; f < 28; ++f) my_gray8_lut_or(synth, f, 15, 0, 2);
    for (int f = 13; f < 18; ++f) my_gray8_lut_or(synth, f, 15, 12, 1);
    for (int f = 18; f < 28; ++f) my_gray8_lut_or(synth, f, 15, 12, 2);
    for (int f = 18; f < 28; ++f) my_gray8_lut_or(synth, f, 0, 15, 1);
    for (int f = 25; f < 28; ++f) my_gray8_lut_or(synth, f, 7, 0, 2);
}
#endif
static uint8_t dst[FRAMES + MY_GRAY8_EXTRA_WHITE][16][4];
static int count(const uint8_t (*d)[16][4], int frames, int to, int from, int action) {
    int n = 0;
    for (int f = 0; f < frames; ++f) n += my_gray8_lut_get(d, f, to, from) == action;
    return n;
}
int main() {
#ifndef REAL_TABLE
    make();
#endif
    const int out = my_gray8_white_push_build(SRC, FRAMES, dst);
    CHECK(out == FRAMES + MY_GRAY8_EXTRA_WHITE);
    const int body = FRAMES - MY_GRAY8_HOLD_PHASES;
    // Driven phases are copied unchanged, hold phases stay last and idle.
    CHECK(std::memcmp(dst, SRC, sizeof(dst[0]) * body) == 0);
    for (int f = out - MY_GRAY8_HOLD_PHASES; f < out; ++f)
        for (int to = 0; to < 16; ++to) for (int b = 0; b < 4; ++b) CHECK(dst[f][to][b] == 0);
    int extended = 0;
    for (int to = 0; to < 16; ++to) {
        for (int from = 0; from < 16; ++from) {
            const int w0 = count(SRC, FRAMES, to, from, 2), w1 = count(dst, out, to, from, 2);
            const int b0 = count(SRC, FRAMES, to, from, 1), b1 = count(dst, out, to, from, 1);
            CHECK(b1 == b0);  // never more black drive
            if (to != 15) { CHECK(w1 == w0); continue; }
            if (from == 15) { CHECK(w0 == 0 || w1 == w0); CHECK(w1 - w0 <= 1); continue; }
            if (my_gray8_lut_get(SRC, body - 1, 15, from) == 2) {
                CHECK(w1 == w0 + MY_GRAY8_EXTRA_WHITE);
                // The extra phases follow the source white run without a gap.
                for (int k = 0; k < MY_GRAY8_EXTRA_WHITE; ++k) CHECK(my_gray8_lut_get(dst, body + k, 15, from) == 2);
                CHECK(w1 <= 18);  // never more white drive than the 16-grey Clear table
                ++extended;
            } else {
                CHECK(w1 == w0);
            }
        }
    }
    CHECK(extended >= 2);
    CHECK(my_gray8_lut_get(dst, body + MY_GRAY8_EXTRA_WHITE - 1, 15, 15) == 2);
    // A table without idle hold phases is rejected.
    static uint8_t bad[FRAMES][16][4];
    std::memcpy(bad, SRC, sizeof(bad));
    bad[FRAMES - 1][15][0] = 0x80;
    CHECK(my_gray8_white_push_build(bad, FRAMES, dst) == 0);
    std::printf("gray8 white push ok: %d -> %d phases, %d white transitions extended\n", FRAMES, out, extended);
    return 0;
}
"""


def run(extra_flags):
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "t.cc"
        exe = Path(tmp) / "t"
        src.write_text(TEST)
        subprocess.run(["c++", "-std=c++17", "-O1", "-Wall", "-Werror", "-I", str(WAVE), *extra_flags, str(src),
                        "-o", str(exe)], check=True)
        print(subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout.strip())


run([])
upstream = os.environ.get("MONOLEAF_UPSTREAM")
if upstream:
    text = (Path(upstream) / "main/boards/common/display/epdiy/waveforms/my_gray8_gl16.h").read_text()
    start = text.index("static const uint8_t e0470_gray8_gl16_data")
    table = text[start:text.index("};", start) + 2]
    with tempfile.TemporaryDirectory() as tmp:
        header = Path(tmp) / "real_gray8.h"
        header.write_text("#include <cstdint>\n#define E0470_GRAY8_GL16_FRAMES 30\n" + table + "\n")
        run([f'-DREAL_TABLE="{header}"'])

wave = (WAVE / "my_waveform.c").read_text()
assert '#include "my_gray8_white_push.h"' in wave
assert "gray8_white_push_build();" in wave
assert "s_gray8_gl_phases.luts = (const uint8_t*)s_gray8_push_data;" in wave
assert ".luts = (const uint8_t*)e0470_gray8_gl16_data" in wave, "source table stays as fallback"
print("gray8 white push wiring ok")
