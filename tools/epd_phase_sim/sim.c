// SPDX-License-Identifier: GPL-3.0-or-later
// Host simulation of the Monoleaf phase loop: two feeder threads, an "ISR"
// thread that scans 8 lines per bounce at the panel's line time, and checks
// that every scanned line carries the right line number and phase marker.
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

__thread int sim_in_isr;
int sim_fail_alt;
static int sim_feed_delay_us;

#include "output_lcd/render_lcd.c"
#include "output_common/line_queue.c"
#include "output_common/render_context.c"

SemaphoreHandle_t sim_sem(int initial, int max) {
    SimSem* s = calloc(1, sizeof(*s));
    pthread_mutex_init(&s->m, NULL);
    pthread_cond_init(&s->c, NULL);
    s->count = initial; s->max = max;
    return s;
}
static void deadline_in(struct timespec* ts, unsigned ms) {
    clock_gettime(CLOCK_REALTIME, ts);
    ts->tv_sec += ms / 1000; ts->tv_nsec += (long)(ms % 1000) * 1000000;
    if (ts->tv_nsec >= 1000000000) { ts->tv_sec++; ts->tv_nsec -= 1000000000; }
}
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t ms) {
    pthread_mutex_lock(&s->m);
    struct timespec ts; deadline_in(&ts, ms == portMAX_DELAY ? 100000 : ms);
    while (s->count == 0) {
        if (ms == 0 || pthread_cond_timedwait(&s->c, &s->m, &ts) == ETIMEDOUT) {
            if (s->count == 0) { pthread_mutex_unlock(&s->m); return pdFALSE; }
        }
    }
    s->count--;
    pthread_mutex_unlock(&s->m);
    return pdTRUE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t s) {
    pthread_mutex_lock(&s->m);
    int ok = s->count < s->max;
    if (ok) s->count++;
    pthread_cond_broadcast(&s->c);
    pthread_mutex_unlock(&s->m);
    return ok;
}
static __thread SimTask* self_task;
void xTaskNotifyGive(TaskHandle_t t) {
    pthread_mutex_lock(&t->m); t->notify++; pthread_cond_broadcast(&t->c); pthread_mutex_unlock(&t->m);
}
unsigned ulTaskNotifyTake(BaseType_t clear, TickType_t ms) {
    (void)ms; SimTask* t = self_task;
    pthread_mutex_lock(&t->m);
    while (!t->notify) pthread_cond_wait(&t->c, &t->m);
    unsigned v = t->notify; t->notify = clear ? 0 : v - 1;
    pthread_mutex_unlock(&t->m);
    return v;
}

// ---- panel / driver stubs
static EpdDisplay_t s_display = { .width = 1216, .height = 684, .bus_width = 8, .bus_speed = 20 };
const EpdDisplay_t* epd_get_display() { return &s_display; }
void epd_set_mode(bool on) { (void)on; }

static line_cb_func_t s_line_cb; static void* s_line_payload;
static frame_done_func_t s_done_cb; static void* s_done_payload;
void epd_lcd_line_source_cb(line_cb_func_t f, void* p) { s_line_cb = f; s_line_payload = p; }
void epd_lcd_frame_done_cb(frame_done_func_t f, void* p) { s_done_cb = f; s_done_payload = p; }
static pthread_mutex_t s_isr_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_isr_c = PTHREAD_COND_INITIALIZER;
static int s_isr_go, s_isr_abort, s_isr_busy, s_scan_us;
static int64_t s_spv;
static long s_bad_lines, s_lines_seen;
static int s_expect_frame_hold[64];
void epd_lcd_start_frame() {
    pthread_mutex_lock(&s_isr_m); s_isr_go = 1; s_isr_busy = 1; s_spv = esp_timer_get_time();
    pthread_cond_broadcast(&s_isr_c); pthread_mutex_unlock(&s_isr_m);
}
void epd_lcd_abort_frame() {
    pthread_mutex_lock(&s_isr_m); s_isr_abort = 1;
    while (s_isr_busy) { pthread_mutex_unlock(&s_isr_m); usleep(50); pthread_mutex_lock(&s_isr_m); }
    s_isr_abort = 0; s_isr_go = 0; pthread_mutex_unlock(&s_isr_m);
}
bool epd_lcd_scan_failed(void) { return false; }
int epd_lcd_get_scan_time_us(void) { return s_scan_us; }
int64_t epd_lcd_get_spv_start_us(void) { return s_spv; }
void epd_lcd_get_stream_stats(int* a, int* b) { *a = 0; *b = 0; }

static void sleep_until(int64_t t) { while (esp_timer_get_time() < t) { int64_t d = t - esp_timer_get_time(); if (d > 60) usleep(d - 50); } }

static void* isr_thread(void* arg) {
    (void)arg; sim_in_isr = 1;
    uint8_t buf[304];
    for (;;) {
        pthread_mutex_lock(&s_isr_m);
        while (!s_isr_go) pthread_cond_wait(&s_isr_c, &s_isr_m);
        s_isr_go = 0; pthread_mutex_unlock(&s_isr_m);
        RenderContext_t* ctx = s_line_payload;
        const int64_t start = esp_timer_get_time();
        int aborted = 0;
        for (int l = 0; l < 684 && !aborted; l += 8) {
            sleep_until(start + (int64_t)(l + 8) * 169 * 10 / 10); // 10x the 16.9 us line, host wake-ups are slow
            for (int i = 0; i < 8 && l + i < 684; ++i) {
                pthread_mutex_lock(&s_isr_m); aborted = s_isr_abort; line_cb_func_t cb = s_line_cb; pthread_mutex_unlock(&s_isr_m);
                if (aborted || !cb) { aborted = 1; break; }
                memset(buf, 0xEE, sizeof buf);
                cb(ctx, buf);
                const int line = buf[0] | buf[1] << 8;
                const int frame = ctx->scan_frame;
                const int want = s_expect_frame_hold[frame] ? 0 : frame + 1;
                ++s_lines_seen;
                if (!(ctx->error) && (line != l + i || buf[2] != want)) {
                    if (s_bad_lines < 5) fprintf(stderr, "bad line frame=%d l=%d got line=%d marker=%d want=%d\n", frame, l + i, line, buf[2], want);
                    ++s_bad_lines;
                }
            }
        }
        s_scan_us = (int)(esp_timer_get_time() - start);
        pthread_mutex_lock(&s_isr_m); frame_done_func_t done = s_done_cb; void* p = s_done_payload; pthread_mutex_unlock(&s_isr_m);
        if (!aborted && done) done(p);
        pthread_mutex_lock(&s_isr_m); s_isr_busy = 0; pthread_mutex_unlock(&s_isr_m);
    }
    return NULL;
}

// ---- LUT: marker = frame + 1, all zero for hold frames
static void sim_build(uint8_t* lut, const EpdWaveformPhases* phases, int frame) {
    (void)phases; memset(lut, 0, 1024);
    if (!s_expect_frame_hold[frame]) { lut[0] = (uint8_t)(frame + 1); lut[1] = 0x55; }
}
static void sim_lookup(const uint32_t* ld, uint8_t* out, const uint8_t* lut, uint32_t width) {
    (void)width; const uint8_t* in = (const uint8_t*)ld;
    out[0] = in[0]; out[1] = in[1]; out[2] = lut[0];
    if (sim_feed_delay_us) { int64_t t = esp_timer_get_time() + sim_feed_delay_us; while (esp_timer_get_time() < t) {} }
}

static RenderContext_t* g_ctx;
static void* feeder(void* arg) {
    int id = (int)(intptr_t)arg;
    self_task = g_ctx->feed_tasks[id];
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        lcd_calculate_frame(g_ctx, id);
        xSemaphoreGive(g_ctx->feed_done_smphr[id]);
    }
    return NULL;
}

static const EpdWaveformPhases s_phases = { .phases = 34 };
static const EpdWaveformPhases* s_ranges[1] = { &s_phases };
static const EpdWaveformMode s_mode = { .type = 5, .temp_ranges = 1, .range_data = s_ranges };
static const EpdWaveformMode* s_modes[1] = { &s_mode };
static const EpdWaveform s_wave = { .num_modes = 1, .num_temp_ranges = 1, .mode_data = s_modes };

static int run(RenderContext_t* ctx, int frames) {
    ctx->error = EPD_DRAW_SUCCESS;
    ctx->cycle_frames = frames;
    ctx->lines_prepared = 0; ctx->lines_consumed = 0; ctx->current_frame = 0;
    s_bad_lines = 0; s_lines_seen = 0;
#ifndef SIM_UPSTREAM
    if (sim_fail_alt) { free(s_lut_alt); s_lut_alt = NULL; }
#endif
    const int64_t t = esp_timer_get_time();
    lcd_do_update(ctx);
    const int ms = (int)((esp_timer_get_time() - t) / 1000);
    fprintf(stderr, "  -> error=0x%x bad=%ld seen=%ld ms=%d\n", ctx->error, s_bad_lines, s_lines_seen, ms);
    return ctx->error ? -1 : (s_bad_lines ? -2 : ms);
}

int main(void) {
    static RenderContext_t ctx;
    g_ctx = &ctx;
    ctx.display_width = 1216; ctx.display_height = 684; ctx.lines_total = 684;
    ctx.area = (EpdRect){ 0, 0, 1216, 684 }; ctx.crop_to = ctx.area;
    ctx.mode = MODE_GL16 | MODE_PACKING_1PPB_DIFFERENCE;
    ctx.waveform = &s_wave;
    uint8_t* data = calloc(1216, 684);
    for (int l = 0; l < 684; ++l) { data[l * 1216] = l & 255; data[l * 1216 + 1] = l >> 8; }
    ctx.data_ptr = data;
    ctx.conversion_lut = malloc(1024); ctx.conversion_lut_size = 1024;
    ctx.lut_build_func = sim_build; ctx.lut_lookup_func = (lut_func_t)sim_lookup;
    ctx.frame_done = xSemaphoreCreateBinary(); ctx.prefill_done = xSemaphoreCreateBinary();
    ctx.line_threads = malloc(684); ctx.line_ready = calloc(684, 1);
    ctx.line_mask = malloc(304);
    for (int i = 0; i < 2; ++i) {
        ctx.feed_done_smphr[i] = xSemaphoreCreateBinary();
        ctx.feed_space[i] = xSemaphoreCreateBinary();
        ctx.line_queues[i] = lq_init(32, 304);
        ctx.feed_tasks[i] = calloc(1, sizeof(SimTask));
        pthread_mutex_init(&ctx.feed_tasks[i]->m, NULL); pthread_cond_init(&ctx.feed_tasks[i]->c, NULL);
    }
    pthread_t th;
    pthread_create(&th, NULL, isr_thread, NULL);
    for (int i = 0; i < 2; ++i) pthread_create(&th, NULL, feeder, (void*)(intptr_t)i);

    int failures = 0;
    // 34 phases: two leading holds, a hold in the middle, two trailing holds.
    memset(s_expect_frame_hold, 0, sizeof s_expect_frame_hold);
    s_expect_frame_hold[0] = s_expect_frame_hold[1] = s_expect_frame_hold[20] = 1;
    s_expect_frame_hold[32] = s_expect_frame_hold[33] = 1;
    for (int round = 0; round < 4; ++round) {
        sim_fail_alt = round & 1;
        fprintf(stderr, "round %d overlap=%d\n", round, !sim_fail_alt);
        if (run(&ctx, 34) < 0) ++failures;
        // The two leading holds are skipped; the middle and trailing ones stay.
        if (s_lines_seen != 32 * 684) { fprintf(stderr, "scanned %ld lines\n", s_lines_seen); ++failures; }
    }
    // A single phase, and all-hold updates keep their last phase.
    memset(s_expect_frame_hold, 0, sizeof s_expect_frame_hold);
    sim_fail_alt = 0;
    if (run(&ctx, 1) < 0) ++failures;
    for (int i = 0; i < 3; ++i) s_expect_frame_hold[i] = 1;
    if (run(&ctx, 3) < 0) ++failures;
    // Slow feeders: the scan outruns them, the update must fail cleanly and
    // the next update must still work.
    memset(s_expect_frame_hold, 0, sizeof s_expect_frame_hold);
    sim_feed_delay_us = 600;
    fprintf(stderr, "slow feeders (expect underrun)\n");
    int r = run(&ctx, 10);
    if (r != -1) { fprintf(stderr, "expected underrun\n"); ++failures; }
    sim_feed_delay_us = 0;
    for (int i = 0; i < 2; ++i) lq_reset(&ctx.line_queues[i]);
    if (run(&ctx, 10) < 0) ++failures;
    fprintf(stderr, failures ? "FAIL %d\n" : "PASS\n", failures);
    return failures != 0;
}
void epd_apply_line_mask_VE(uint8_t* line, const uint8_t* mask, int mask_len) { (void)line; (void)mask; (void)mask_len; }
void epd_apply_line_mask(uint8_t* line, const uint8_t* mask, int mask_len) { (void)line; (void)mask; (void)mask_len; }
