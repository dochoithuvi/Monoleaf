#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../output_common/render_method.h"

#ifdef RENDER_METHOD_LCD

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <rom/cache.h>

#include "../epd_internals.h"
#include "../output_common/line_queue.h"
#include "../output_common/lut.h"
#include "../output_common/spatial_wipe.h"
#include "../output_common/render_context.h"
#include "boards/common/display/epdiy/panel/epd_board.h"
#include "boards/common/display/epdiy/epdiy.h"
#include "lcd_driver.h"
#include "render_lcd.h"

// declare vector optimized line mask application.
void epd_apply_line_mask_VE(uint8_t* line, const uint8_t* mask, int mask_len);

// Monoleaf: the feeders prepare phase k+1 while phase k is on the panel. Each
// phase has its own LUT and line-owner table (two slots, used in turn). When
// the second slot cannot be allocated the loop falls back to one slot, which
// keeps the old "prepare after the scan" order.
static uint8_t* s_lut_alt;
static uint8_t* s_threads_alt;
static int s_threads_alt_len;
static uint8_t* s_frame_lut[2];
static uint8_t* s_frame_spatial[2];
static uint8_t* s_frame_threads[2];
static bool s_overlap;
static atomic_int s_lut_frame; // newest phase whose slot is ready for the feeders
static uint8_t* volatile s_scan_threads; // line owners of the phase being scanned

static inline int frame_slot(int frame) {
    return s_overlap ? (frame & 1) : 0;
}

static void IRAM_ATTR record_underflow(RenderContext_t* ctx,int reason,int thread) {
    if(!ctx->fault_reason) {
        ctx->fault_phase=ctx->scan_frame+1;
        ctx->fault_line=ctx->lines_consumed;
        ctx->fault_thread=thread;
        ctx->fault_ready=ctx->lines_consumed<ctx->lines_total ?
            __atomic_load_n(&ctx->line_ready[ctx->lines_consumed],__ATOMIC_ACQUIRE)
                >= ctx->scan_frame+1 : -1;
        for(int i=0;i<NUM_RENDER_THREADS;++i) {
            ctx->fault_write[i]=atomic_load_explicit(&ctx->line_queues[i].current,memory_order_acquire);
            ctx->fault_read[i]=atomic_load_explicit(&ctx->line_queues[i].last,memory_order_acquire);
        }
        ctx->fault_reason=reason;
    }
    ctx->error|=EPD_DRAW_EMPTY_LINE_QUEUE;
}

__attribute__((optimize("O3"))) static bool IRAM_ATTR
retrieve_line_isr(RenderContext_t* ctx, uint8_t* buf) {
    if (ctx->lines_consumed >= ctx->lines_total) {
        return false;
    }
    int thread = s_scan_threads[ctx->lines_consumed];
    BaseType_t awoken = pdFALSE;

    // Queue commit is the authoritative release/acquire publication. A producer
    // can be preempted AFTER lq_commit but BEFORE publishing line_ready. That
    // separate flag is useful for prefill, but cannot reject a readable queue.
    if (thread < 0 || thread >= NUM_RENDER_THREADS) {
        record_underflow(ctx,1,thread);
        memset(buf, 0x00, ctx->display_width / 4);
        ctx->lines_consumed += 1;
        return awoken;
    }

    LineQueue_t* lq = &ctx->line_queues[thread];

    if (lq_read(lq, buf) != 0) {
        record_underflow(ctx,2,thread);
        memset(buf, 0x00, ctx->display_width / 4);
    } else if (xPortInIsrContext()
               && atomic_exchange_explicit(&ctx->feed_waiting[thread], false, memory_order_acq_rel)) {
        // 任务侧启动仅取走首个 bounce；由首个 EOF 统一唤醒，避免逐行切换。
        xSemaphoreGiveFromISR(ctx->feed_space[thread], &awoken);
    }

    if (ctx->lines_consumed >= ctx->display_height) {
        memset(buf, 0x00, ctx->display_width / 4);
    }
    ctx->lines_consumed += 1;
    return awoken;
}

/// start the next frame in the current update cycle
static void IRAM_ATTR handle_lcd_frame_done(RenderContext_t* ctx) {
    epd_lcd_frame_done_cb(NULL, NULL);
    epd_lcd_line_source_cb(NULL, NULL);

    const bool dma_failed = epd_lcd_scan_failed();
    BaseType_t task_awoken = pdFALSE;
    if (dma_failed || ctx->lines_consumed < ctx->lines_total) {
        record_underflow(ctx, dma_failed ? 4 : 3, -1);
        for (int i = 0; i < NUM_RENDER_THREADS; ++i) {
            xSemaphoreGiveFromISR(ctx->feed_space[i], &task_awoken);
        }
    }
    xSemaphoreGiveFromISR(ctx->frame_done, &task_awoken);

    portYIELD_FROM_ISR();
}

// Phases start no closer than this, start to start. 85 Hz was the old target;
// 12 ms matches the cadence that other firmware runs on this same panel. It
// also stops the scheduler from running late phases back to back to catch up.
#ifndef EPD_PHASE_HZ
#define EPD_PHASE_HZ 85
#endif
#ifndef EPD_MIN_PHASE_US
#define EPD_MIN_PHASE_US 12000
#endif
static const int s_phase_floor_us =
    EPD_MIN_PHASE_US > (1000000 + EPD_PHASE_HZ - 1) / EPD_PHASE_HZ
        ? EPD_MIN_PHASE_US
        : (1000000 + EPD_PHASE_HZ - 1) / EPD_PHASE_HZ;
static const int s_prefill_lines = 63;
static StaticSemaphore_t s_scan_lock_storage;
static SemaphoreHandle_t s_scan_lock;

// Serialize only task-side start/stop. Never hold an interrupt-disabled lock
// while starting the LCD or waiting for a feeder on the other core.
static void scan_lock(void) {
    if (xSemaphoreTake(s_scan_lock, pdMS_TO_TICKS(2000)) != pdTRUE) {
        ESP_LOGE("epd_lcd", "scan start/stop did not quiesce");
        abort();
    }
}

static void cancel_scan(RenderContext_t* ctx) {
    atomic_store_explicit(&ctx->feed_cancelled, true, memory_order_release);
    for (int i = 0; i < NUM_RENDER_THREADS; ++i) {
        xSemaphoreGive(ctx->feed_space[i]);
    }
    scan_lock();
    // 停机并等待旧 ISR 退出后，才可清理回调及其上下文。
    epd_lcd_abort_frame();
    epd_lcd_line_source_cb(NULL, NULL);
    epd_lcd_frame_done_cb(NULL, NULL);
    xSemaphoreGive(s_scan_lock);
}

static bool start_scan(RenderContext_t* ctx) {
    scan_lock();
    if (atomic_load_explicit(&ctx->feed_cancelled, memory_order_acquire)) {
        xSemaphoreGive(s_scan_lock);
        return false;
    }
    epd_lcd_line_source_cb((line_cb_func_t)&retrieve_line_isr, ctx);
    epd_lcd_start_frame();
    xSemaphoreGive(s_scan_lock);
    return true;
}

static int last_phase_average, last_phase_minimum, last_phase_maximum;
void epd_lcd_get_timing(int* average,int* minimum,int* maximum) {
    *average=__atomic_load_n(&last_phase_average,__ATOMIC_RELAXED);
    *minimum=__atomic_load_n(&last_phase_minimum,__ATOMIC_RELAXED);
    *maximum=__atomic_load_n(&last_phase_maximum,__ATOMIC_RELAXED);
}

// Monoleaf 1.9.0: how long the feeders computed rather than waited, for the summary in the log. While they compute, the
// page behind the panel gets nothing from that core. Each feeder writes its own entry.
static int s_feed_waited_us[NUM_RENDER_THREADS];
static atomic_int s_feed_busy_us;
int epd_lcd_take_feed_busy_us(void) {
    return atomic_exchange_explicit(&s_feed_busy_us, 0, memory_order_relaxed);
}

static void pace_phase(int64_t deadline_us) {
    for (;;) {
        if (esp_timer_get_time() >= deadline_us) {
            break;
        }
        vTaskDelay(0);
    }
}

static void notify_feeders(RenderContext_t* ctx) {
    // 两份通知发布后才恢复本核调度，避免一方先填满队列。
    vTaskSuspendAll();
    xTaskNotifyGive(ctx->feed_tasks[!xPortGetCoreID()]);
    xTaskNotifyGive(ctx->feed_tasks[xPortGetCoreID()]);
    xTaskResumeAll();
}

// Feeders that wait for the next phase's slot sleep on feed_space; a spare
// give only makes them look again.
static void wake_feeders(RenderContext_t* ctx) {
    for (int i = 0; i < NUM_RENDER_THREADS; ++i) {
        xSemaphoreGive(ctx->feed_space[i]);
    }
}

static bool wait_feeders(RenderContext_t* ctx, unsigned* active) {
    for (int i = 0; i < NUM_RENDER_THREADS; ++i) {
        if (!(*active & (1u << i))) continue;
        if (xSemaphoreTake(ctx->feed_done_smphr[i], pdMS_TO_TICKS(2000)) != pdTRUE) {
            ESP_LOGE("epd_lcd", "feed %d timeout @frame %d", i, ctx->current_frame);
            ctx->error |= EPD_DRAW_EMPTY_LINE_QUEUE;
            return false;
        }
        *active &= ~(1u << i);
    }
    return true;
}

// Second slot for phase k+1. Kept for the life of the renderer except the
// spatial LUTs, which only some draws use.
static bool prepare_slots(RenderContext_t* ctx) {
    s_frame_lut[0] = ctx->conversion_lut;
    s_frame_spatial[0] = ctx->spatial_luts;
    s_frame_threads[0] = ctx->line_threads;
    s_frame_lut[1] = s_frame_spatial[1] = s_frame_threads[1] = NULL;
    if (ctx->conversion_lut_size > (1u << 10)) return false;
    if (s_lut_alt == NULL) {
        s_lut_alt = heap_caps_malloc(1u << 10, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
    }
    if (s_threads_alt == NULL || s_threads_alt_len < ctx->lines_total) {
        heap_caps_free(s_threads_alt);
        s_threads_alt = heap_caps_malloc(ctx->lines_total, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
        s_threads_alt_len = s_threads_alt != NULL ? ctx->lines_total : 0;
    }
    if (s_lut_alt == NULL || s_threads_alt == NULL) return false;
    if (ctx->spatial_luts != NULL) {
        s_frame_spatial[1] = heap_caps_malloc(10 * 256, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
        if (s_frame_spatial[1] == NULL) return false;
    }
    s_frame_lut[1] = s_lut_alt;
    s_frame_threads[1] = s_threads_alt;
    return true;
}

static void release_slots(void) {
    heap_caps_free(s_frame_spatial[1]);
    s_frame_spatial[1] = NULL;
}

// Fills the slot of `frame`. The slot's previous phase must be fully scanned.
static void build_frame(RenderContext_t* ctx, int frame) {
    const int slot = frame_slot(frame);
    const EpdWaveformPhases* phases
        = ctx->waveform->mode_data[ctx->waveform_index]->range_data[ctx->waveform_range];
    if (s_frame_spatial[slot] != NULL) {
        epd_spatial_build(s_frame_spatial[slot], phases, frame);
        epd_spatial_prepare_pairs(s_frame_spatial[slot], s_frame_lut[slot]);
    } else {
        ctx->lut_build_func(s_frame_lut[slot], phases, frame);
    }
    memset(s_frame_threads[slot], NUM_RENDER_THREADS, ctx->lines_total);
}

static void publish_frame(RenderContext_t* ctx, int frame) {
    atomic_store_explicit(&s_lut_frame, frame, memory_order_release);
    wake_feeders(ctx);
}

// A phase that drives no pixel at all, judged from the LUT that was built
// for it. Only leading ones are skipped; trailing holds stay as designed.
static bool frame_drives_nothing(RenderContext_t* ctx, int frame) {
    if (ctx->mode & MODE_EPDIY_MONOCHROME) return false;
    const int slot = frame_slot(frame);
    const uint8_t* lut = s_frame_lut[slot];
    if (s_frame_spatial[slot] != NULL) {
        for (int band = 0; band < 10; ++band) {
            if (lut[band] != EPD_SPATIAL_ZERO) return false;
        }
        return true;
    }
    if (ctx->conversion_lut_size > (1u << 10)) return false;
    for (int i = 0; i < (1 << 10); ++i) {
        if (lut[i]) return false;
    }
    return true;
}

void lcd_do_update(RenderContext_t* ctx) {
    if (ctx->cycle_frames<=0 || ctx->lines_total<=0) return;
    if (s_scan_lock == NULL) {
        s_scan_lock = xSemaphoreCreateMutexStatic(&s_scan_lock_storage);
        assert(s_scan_lock != NULL);
    }
    const int64_t cycle_start=esp_timer_get_time();
    int64_t previous_phase_start=0, period_total=0;
    int period_min=INT32_MAX, period_max=0, periods=0;
    int completed_frames=0;
    int64_t previous_spv_start=0,spv_total=0;
    int spv_periods=0;
    int64_t scan_total=0;
    int scan_min=INT32_MAX,scan_max=0,eof_gap_max=0,eof_work_max=0;
    int64_t setup_us=0, idle_total=0, previous_frame_end=0;
    int idle_max=0, idle_samples=0;
    unsigned active=0;
    ctx->fault_reason=0;
    ctx->scan_frame=0;
    atomic_store_explicit(&ctx->feed_cancelled,false,memory_order_release);

    s_overlap=prepare_slots(ctx);
    memset(ctx->line_ready,0,ctx->lines_total);
    int first=0;
    build_frame(ctx,first);
    while (first<ctx->cycle_frames-1 && frame_drives_nothing(ctx,first)) {
        ++first;
        build_frame(ctx,first);
    }
    s_scan_threads=s_frame_threads[frame_slot(first)];
    ctx->current_frame=first;
    atomic_store_explicit(&ctx->lines_prepared,first*ctx->lines_total,memory_order_relaxed);
    atomic_store_explicit(&s_lut_frame,first,memory_order_release);

    epd_set_mode(1);
    ESP_LOGD("epd_lcd", "update %d frames (from %d), lines=%d overlap=%d", ctx->cycle_frames,
             first, ctx->lines_total, s_overlap);

    active=(1u<<NUM_RENDER_THREADS)-1;
    notify_feeders(ctx);
    for (int k=first;k<ctx->cycle_frames;++k) {
        if (xSemaphoreTake(ctx->prefill_done,pdMS_TO_TICKS(2000))!=pdTRUE) {
            ESP_LOGE("epd_lcd","scan trigger timeout @frame %d",k+1);
            ctx->error|=EPD_DRAW_EMPTY_LINE_QUEUE;
            goto failed;
        }
        if (ctx->error) goto failed;
        if (previous_phase_start) pace_phase(previous_phase_start+s_phase_floor_us);
        const int64_t phase_start=esp_timer_get_time();
        if (previous_phase_start) {
            const int period=(int)(phase_start-previous_phase_start);
            if (period<period_min) period_min=period;
            if (period>period_max) period_max=period;
            period_total+=period; ++periods;
        } else {
            setup_us=phase_start-cycle_start;
        }
        if (previous_frame_end) {
            const int idle=(int)(phase_start-previous_frame_end);
            idle_total+=idle; ++idle_samples;
            if (idle>idle_max) idle_max=idle;
        }
        previous_phase_start=phase_start;
        ctx->scan_frame=k;
        ctx->current_frame=k;
        ctx->lines_consumed=0;
        s_scan_threads=s_frame_threads[frame_slot(k)];
        epd_lcd_frame_done_cb((frame_done_func_t)handle_lcd_frame_done,ctx);
        if (!start_scan(ctx)) goto failed;

        // Phase k-1 is fully on the panel, so its slot is free for k+1.
        if (s_overlap && k+1<ctx->cycle_frames) {
            build_frame(ctx,k+1);
            publish_frame(ctx,k+1);
        }

        if (xSemaphoreTake(ctx->frame_done,pdMS_TO_TICKS(2000))!=pdTRUE) {
            ESP_LOGE("epd_lcd","LCD frame %d/%d timeout err=0x%x consumed=%d/%d",
                k+1,ctx->cycle_frames,ctx->error,ctx->lines_consumed,ctx->lines_total);
            ctx->error|=EPD_DRAW_EMPTY_LINE_QUEUE;
            goto failed;
        }
        previous_frame_end=esp_timer_get_time();
        if (ctx->error) goto failed;

        if (!s_overlap && k+1<ctx->cycle_frames) {
            build_frame(ctx,k+1);
            publish_frame(ctx,k+1);
        }

        ++completed_frames;
        const int64_t spv_start=epd_lcd_get_spv_start_us();
        if (previous_spv_start) {
            spv_total+=spv_start-previous_spv_start;
            ++spv_periods;
        }
        previous_spv_start=spv_start;
        const int scan_us=epd_lcd_get_scan_time_us();
        scan_total+=scan_us;
        if (scan_us<scan_min) scan_min=scan_us;
        if (scan_us>scan_max) scan_max=scan_us;
        int eof_gap=0,eof_work=0;
        epd_lcd_get_stream_stats(&eof_gap,&eof_work);
        if (eof_gap>eof_gap_max) eof_gap_max=eof_gap;
        if (eof_work>eof_work_max) eof_work_max=eof_work;
    }
    // Every line of the last phase was consumed, so the feeders have claimed
    // past the end and are returning.
    if (!wait_feeders(ctx,&active)) goto failed;
    goto finished;

failed:
    cancel_scan(ctx);
    // 全部生产者确认退出后才能复用队列和 LUT。
    if (!wait_feeders(ctx,&active)) {
        ESP_LOGE("epd_lcd","feed failed to stop; retaining live buffers");
        abort();
    }
    xSemaphoreTake(ctx->frame_done,0);
    if(ctx->fault_reason) {
        int eof_gap=0,eof_work=0;
        epd_lcd_get_stream_stats(&eof_gap,&eof_work);
        ESP_LOGE("epd_lcd","stream fault reason=%d phase=%d/%d line=%d/%d owner=%d ready=%d q0=%d/%d q1=%d/%d prefill=%d eof_gap=%dus eof_work=%dus overlap=%d",
            ctx->fault_reason,ctx->fault_phase,ctx->cycle_frames,ctx->fault_line,ctx->lines_total,
            ctx->fault_thread,ctx->fault_ready,ctx->fault_write[0],ctx->fault_read[0],
            ctx->fault_write[1],ctx->fault_read[1],s_prefill_lines,eof_gap,eof_work,s_overlap);
    }
    for (int i=0;i<NUM_RENDER_THREADS;++i) lq_reset(&ctx->line_queues[i]);

finished:
    while (xSemaphoreTake(ctx->prefill_done,0)==pdTRUE) {}
    for (int i=0;i<NUM_RENDER_THREADS;++i) {
        atomic_store_explicit(&ctx->feed_waiting[i],false,memory_order_release);
        xSemaphoreTake(ctx->feed_space[i],0);
    }
    epd_lcd_line_source_cb(NULL, NULL);
    epd_lcd_frame_done_cb(NULL, NULL);
    release_slots();
    s_scan_threads=ctx->line_threads;

    epd_set_mode(0);
    if (spv_periods>0) {
        const int millihz=(int)(1000000000LL*spv_periods/spv_total);
        ESP_LOGD("EpdTiming","SPV=%d.%03dHz period_us=%d samples=%d completed=%d",
            millihz/1000,millihz%1000,(int)(spv_total/spv_periods),spv_periods,completed_frames);
    }
    if (periods) {
        __atomic_store_n(&last_phase_average,(int)(period_total/periods),__ATOMIC_RELAXED);
        __atomic_store_n(&last_phase_minimum,period_min,__ATOMIC_RELAXED);
        __atomic_store_n(&last_phase_maximum,period_max,__ATOMIC_RELAXED);
    }
    // One line per refresh (debug level): how long the phases took, the idle
    // time between two scans and the work before the first one.
    ESP_LOGD("EpdTiming","turn phases=%d skipped=%d done=%d overlap=%d cycle_ms=%d setup_us=%d "
        "period_us=%d/%d/%d scan_us=%d/%d/%d idle_us=%d/%d eof_gap_max=%d eof_work_max=%d",
        ctx->cycle_frames,first,completed_frames,s_overlap,
        (int)((esp_timer_get_time()-cycle_start)/1000),(int)setup_us,
        periods ? (int)(period_total/periods) : 0,periods ? period_min : 0,period_max,
        completed_frames ? (int)(scan_total/completed_frames) : 0,completed_frames ? scan_min : 0,scan_max,
        idle_samples ? (int)(idle_total/idle_samples) : 0,idle_max,
        eof_gap_max,eof_work_max);
}

__attribute__((optimize("O3"))) static bool IRAM_ATTR
push_pixels_isr(RenderContext_t* ctx, uint8_t* buf) {
    // Output no-op outside of drawn area
    if (ctx->lines_consumed < ctx->area.y) {
        memset(buf, 0, ctx->display_width / 4);
    } else if (ctx->lines_consumed >= ctx->area.y + ctx->area.height) {
        memset(buf, 0, ctx->display_width / 4);
    } else {
        memcpy(buf, ctx->static_line_buffer, ctx->display_width / 4);
    }
    ctx->lines_consumed += 1;
    return pdFALSE;
}

/**
 * Populate the line mask for use in epd_push_pixels.
 */
static void push_pixels_populate_line(RenderContext_t* ctx, int color) {
    // Select fill pattern by draw color
    int fill_byte = 0;
    switch (color) {
        case 0:
            fill_byte = DARK_BYTE;
            break;
        case 1:
            fill_byte = CLEAR_BYTE;
            break;
        default:
            fill_byte = 0x00;
    }

    // Compute a line mask based on the drawn area
    uint8_t* dirtyness = malloc(ctx->display_width / 2);
    assert(dirtyness != NULL);

    memset(dirtyness, 0, ctx->display_width / 2);

    for (int i = 0; i < ctx->display_width; i++) {
        if ((i >= ctx->area.x) && (i < ctx->area.x + ctx->area.width)) {
            dirtyness[i / 2] |= i % 2 ? 0xF0 : 0x0F;
        }
    }
    epd_populate_line_mask(ctx->line_mask, dirtyness, ctx->display_width / 4);

    // mask the line pattern with the populated mask
    memset(ctx->static_line_buffer, fill_byte, ctx->display_width / 4);
    epd_apply_line_mask(ctx->static_line_buffer, ctx->line_mask, ctx->display_width / 4);

    free(dirtyness);
}

void epd_push_pixels_lcd(RenderContext_t* ctx, short time, int color) {
    xSemaphoreTake(ctx->frame_done, 0);
    ctx->fault_reason = 0;
    ctx->current_frame = 0;
    ctx->scan_frame = 0;
    ctx->lines_total = ctx->display_height;
    ctx->lines_consumed = 0;
    ctx->static_line_buffer = malloc(ctx->display_width / 4);
    assert(ctx->static_line_buffer != NULL);

    push_pixels_populate_line(ctx, color);
    epd_lcd_frame_done_cb((frame_done_func_t)handle_lcd_frame_done, ctx);
    epd_lcd_line_source_cb((line_cb_func_t)&push_pixels_isr, ctx);

    epd_set_mode(1);
    epd_lcd_start_frame();
    if (xSemaphoreTake(ctx->frame_done, pdMS_TO_TICKS(2000)) != pdTRUE) {
        ctx->error |= EPD_DRAW_EMPTY_LINE_QUEUE;
        epd_lcd_abort_frame();
        epd_lcd_line_source_cb(NULL, NULL);
        epd_lcd_frame_done_cb(NULL, NULL);
        ESP_LOGE("epd_lcd", "clear scan timed out");
    }
    epd_set_mode(0);

    if (ctx->error) {
        ESP_LOGE("epd_lcd", "clear scan failed reason=%d line=%d/%d", ctx->fault_reason,
                 ctx->lines_consumed, ctx->lines_total);
    }

    free(ctx->static_line_buffer);
    ctx->static_line_buffer = NULL;
}

#define int_min(a, b) (((a) < (b)) ? (a) : (b))

static uint8_t* IRAM_ATTR wait_line_buffer(RenderContext_t* ctx,LineQueue_t* queue,int thread) {
    int64_t wait_start=0;
    for (;;) {
        if (atomic_load_explicit(&ctx->feed_cancelled,memory_order_acquire)
            || (ctx->error & EPD_DRAW_EMPTY_LINE_QUEUE)) {
            atomic_store_explicit(&ctx->feed_waiting[thread],false,memory_order_release);
            return NULL;
        }
        uint8_t* buffer=lq_current(queue);
        if (buffer!=NULL) return buffer;
        const int64_t now=esp_timer_get_time();
        if (!wait_start) wait_start=now;
        if (now-wait_start>=1000000) {
            ctx->error|=EPD_DRAW_EMPTY_LINE_QUEUE;
            return NULL;
        }
        // 先发布等待状态再复查，避免消费发生在检查与阻塞之间而丢失唤醒。
        atomic_store_explicit(&ctx->feed_waiting[thread],true,memory_order_release);
        buffer=lq_current(queue);
        if (buffer!=NULL) {
            atomic_store_explicit(&ctx->feed_waiting[thread],false,memory_order_release);
            return buffer;
        }
        if (!atomic_load_explicit(&ctx->feed_cancelled,memory_order_acquire)) {
            const int remaining_ms=(int)((1000000-(now-wait_start)+999)/1000);
            xSemaphoreTake(ctx->feed_space[thread],pdMS_TO_TICKS(remaining_ms)+1);
            s_feed_waited_us[thread]+=(int)(esp_timer_get_time()-now);
        }
        atomic_store_explicit(&ctx->feed_waiting[thread],false,memory_order_release);
    }
}

// Waits until the update task has filled the slot of `frame`. It does so as
// soon as the scan of frame-1 starts (or ends, without a second slot).
static bool IRAM_ATTR wait_frame_slot(RenderContext_t* ctx,int frame,int thread) {
    int64_t wait_start=0;
    for (;;) {
        if (atomic_load_explicit(&ctx->feed_cancelled,memory_order_acquire)
            || (ctx->error & EPD_DRAW_EMPTY_LINE_QUEUE)) {
            return false;
        }
        if (atomic_load_explicit(&s_lut_frame,memory_order_acquire)>=frame) return true;
        const int64_t now=esp_timer_get_time();
        if (!wait_start) wait_start=now;
        if (now-wait_start>=1000000) {
            ctx->error|=EPD_DRAW_EMPTY_LINE_QUEUE;
            return false;
        }
        const int remaining_ms=(int)((1000000-(now-wait_start)+999)/1000);
        xSemaphoreTake(ctx->feed_space[thread],pdMS_TO_TICKS(remaining_ms)+1);
        s_feed_waited_us[thread]+=(int)(esp_timer_get_time()-now);
    }
}

// Claims lines across all phases in order: phase k+1 lines go into the same
// per-thread queues right behind phase k, so the scan reads them in order.
// Claiming the trigger line of a phase tells the update task it can start.
__attribute__((optimize("O3"))) static void IRAM_ATTR
feed_lines(RenderContext_t* ctx, int thread_id) {
    assert(ctx->lut_lookup_func != NULL);

    LineQueue_t* lq = &ctx->line_queues[thread_id];

    // 另一生产者可能已启动并报告欠载；不得再次启动同一帧
    if (ctx->error) {
        return;
    }

    EpdRect area = ctx->area;
    int min_y, max_y, bytes_per_line, _ppB;
    const uint8_t* ptr_start;
    get_buffer_params(ctx, &bytes_per_line, &ptr_start, &min_y, &max_y, &_ppB);

    assert(area.width == ctx->display_width && area.x == 0 && !ctx->error);

    const int total = ctx->lines_total;
    const int end = ctx->cycle_frames * total;
    const int trigger_line = int_min(s_prefill_lines * epd_get_display()->bus_width / 8,
                                     total - 1);
    int frame = -1;
    const uint8_t* lut = NULL;
    const uint8_t* spatial = NULL;
    uint8_t* owners = NULL;
    int index;
    while ((index=atomic_fetch_add(&ctx->lines_prepared,1))<end) {
        if (atomic_load_explicit(&ctx->feed_cancelled, memory_order_acquire)) return;
        const int line_frame = index / total;
        const int l = index - line_frame * total;
        if (line_frame != frame) {
            if (!wait_frame_slot(ctx, line_frame, thread_id)) return;
            frame = line_frame;
            const int slot = frame_slot(frame);
            lut = s_frame_lut[slot];
            spatial = s_frame_spatial[slot];
            owners = s_frame_threads[slot];
        }
        owners[l]=(uint8_t)thread_id;
        // 短帧在最后一行触发；裁剪外的空白扫描行同样占用队列容量。
        if (l==trigger_line) {
            xSemaphoreGive(ctx->prefill_done);
        }

        if (l < min_y || l >= max_y
            || (ctx->drawn_lines != NULL && !ctx->drawn_lines[l - area.y])) {
            uint8_t* buf=wait_line_buffer(ctx,lq,thread_id);
            if (buf==NULL) return;
            memset(buf, 0x00, lq->element_size);
            lq_commit(lq);
            __atomic_store_n(&ctx->line_ready[l],frame+1,__ATOMIC_RELEASE);
            continue;
        }

        const uint8_t* ptr = ptr_start + bytes_per_line * (l - min_y);
#if !CONFIG_IDF_TARGET_ESP32S31
        Cache_Start_DCache_Preload((uint32_t)ptr, ctx->display_width, 0);
#endif
        uint32_t* lp = (uint32_t*)ptr;

        uint8_t* buf=wait_line_buffer(ctx,lq,thread_id);
        if (buf==NULL) return;

        if(spatial) epd_spatial_line((const uint8_t*)lp,buf,ctx->display_width,
            spatial,lut,ctx->spatial_bands,ctx->spatial_by_y,l);
        else ctx->lut_lookup_func(lp, buf, lut, ctx->display_width);
        if (ctx->line_mask_active) {
            epd_apply_line_mask_VE(buf, ctx->line_mask, ctx->display_width / 4);
        }
        lq_commit(lq);
        __atomic_store_n(&ctx->line_ready[l],frame+1,__ATOMIC_RELEASE);
    }
}

void IRAM_ATTR lcd_calculate_frame(RenderContext_t* ctx, int thread_id) {
    const int64_t started = esp_timer_get_time();
    s_feed_waited_us[thread_id] = 0;
    feed_lines(ctx, thread_id);
    atomic_fetch_add_explicit(&s_feed_busy_us,
        (int)(esp_timer_get_time() - started) - s_feed_waited_us[thread_id], memory_order_relaxed);
}

#endif
