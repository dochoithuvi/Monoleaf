#pragma once
/*
 * Monoleaf: extra white drive for the 8-grey GL table used by Balanced/Fast page turns.
 *
 * The 8-grey table drives black -> white for 10 white phases, the 16-grey Clear table for 18.
 * The shorter drive leaves a faint copy of the previous page on the paper, and because
 * white -> white pixels are not driven at all, the copy builds up over several turns.
 *
 * This keeps every phase of the source table and inserts MY_GRAY8_EXTRA_WHITE phases
 * before its trailing hold phases:
 *  - every transition to white that is still pushing white in the last driven phase
 *    keeps pushing white (10 -> 14 white phases, still below Clear's 18);
 *  - white -> white gets one white tick, as Clear's 16-grey table already does
 *    (gl16_white_tick in my_waveform.c).
 * Other transitions idle through the inserted phases. Grey targets are unchanged.
 *
 * LUT layout matches epdiy: data[phase][to][from / 4], 2 bits per source level,
 * 0 = hold, 1 = towards black, 2 = towards white.
 */
#include <stdint.h>
#include <string.h>

#define MY_GRAY8_EXTRA_WHITE 4
#define MY_GRAY8_HOLD_PHASES 2

static inline int my_gray8_lut_get(const uint8_t (*data)[16][4], int f, int to, int from) {
    return (data[f][to][from / 4] >> (6 - 2 * (from % 4))) & 3;
}

static inline void my_gray8_lut_or(uint8_t (*data)[16][4], int f, int to, int from, int action) {
    data[f][to][from / 4] |= (uint8_t)(action << (6 - 2 * (from % 4)));
}

/* src has `frames` phases, dst has frames + MY_GRAY8_EXTRA_WHITE. Returns dst's phase count,
 * or 0 if src does not end with the expected hold phases (dst then must not be used). */
static inline int my_gray8_white_push_build(const uint8_t (*src)[16][4], int frames, uint8_t (*dst)[16][4]) {
    const int body = frames - MY_GRAY8_HOLD_PHASES;
    if (body < 1) {
        return 0;
    }
    for (int f = body; f < frames; ++f) {
        for (int to = 0; to < 16; ++to) {
            for (int b = 0; b < 4; ++b) {
                if (src[f][to][b] != 0) {
                    return 0;
                }
            }
        }
    }
    memcpy(dst, src, (size_t)body * sizeof(dst[0]));
    memset(dst[body], 0, (size_t)MY_GRAY8_EXTRA_WHITE * sizeof(dst[0]));
    for (int from = 0; from < 15; ++from) {
        if (my_gray8_lut_get(src, body - 1, 15, from) == 2) {
            for (int k = 0; k < MY_GRAY8_EXTRA_WHITE; ++k) {
                my_gray8_lut_or(dst, body + k, 15, from, 2);
            }
        }
    }
    my_gray8_lut_or(dst, body + MY_GRAY8_EXTRA_WHITE - 1, 15, 15, 2);
    memcpy(dst[body + MY_GRAY8_EXTRA_WHITE], src[body], (size_t)MY_GRAY8_HOLD_PHASES * sizeof(dst[0]));
    return frames + MY_GRAY8_EXTRA_WHITE;
}
