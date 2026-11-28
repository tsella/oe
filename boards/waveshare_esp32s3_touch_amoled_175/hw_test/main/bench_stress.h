// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
//
// On-Silicon Hardware Driver Micro-Benchmark & Multi-Core Stress Suite
// Invoked via USB-Serial/JTAG CLI commands: `bench` and `stress`.
#pragma once

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "hw_test_gen.h"
#include "oe_axp2101.h"
#include "oe_ble.h"
#include "oe_board.h"
#include "oe_btn.h"
#include "oe_co5300.h"
#include "oe_cst9217.h"
#include "oe_es7210.h"
#include "oe_es8311.h"
#include "oe_ext_io.h"
#include "oe_gfx.h"
#include "oe_i2c_bus.h"
#include "oe_pcf85063.h"
#include "oe_power.h"
#include "oe_qmi8658.h"
#include "oe_sd.h"
#include "oe_tca9554.h"
#include "oe_ui.h"
#include "oe_wifi.h"

static int cmp_u32_asc(const void *a, const void *b) {
    uint32_t ua = *(const uint32_t *)a;
    uint32_t ub = *(const uint32_t *)b;
    return (ua > ub) - (ua < ub);
}

typedef void (*oe_bench_fn_t)(int iter, void *ctx);

static void run_one_bench(const char *name, int reps, oe_bench_fn_t fn, void *ctx) {
    static uint32_t s_samples[512];
    if (reps > 512) {
        reps = 512;
    }
    // Warm-up pass
    fn(0, ctx);

    uint64_t total_us  = 0;
    uint64_t total_cyc = 0;
    for (int i = 0; i < reps; i++) {
        uint32_t c0 = esp_cpu_get_cycle_count();
        int64_t  t0 = esp_timer_get_time();
        fn(i, ctx);
        int64_t  dt = esp_timer_get_time() - t0;
        uint32_t dc = esp_cpu_get_cycle_count() - c0;
        uint32_t us = (dt > 0) ? (uint32_t)dt : 0u;
        s_samples[i] = us;
        total_us  += us;
        total_cyc += dc;
    }
    qsort(s_samples, (size_t)reps, sizeof(uint32_t), cmp_u32_asc);
    uint32_t min_us = s_samples[0];
    uint32_t med_us = s_samples[reps / 2];
    int      p99_i  = (reps * 99) / 100;
    if (p99_i >= reps) {
        p99_i = reps - 1;
    }
    uint32_t p99_us  = s_samples[p99_i];
    uint32_t max_us  = s_samples[reps - 1];
    double   avg_us  = (double)total_us / (double)reps;
    uint32_t avg_cyc = (uint32_t)(total_cyc / (uint64_t)reps);

    printf("  %-20s | n=%3d | min=%5lu | avg=%7.1f | med=%5lu | p99=%5lu | max=%5lu us | cyc=%7lu\n",
           name, reps,
           (unsigned long)min_us, avg_us, (unsigned long)med_us,
           (unsigned long)p99_us, (unsigned long)max_us, (unsigned long)avg_cyc);
}

// ---- Individual Benchmark Callbacks ----
typedef struct {
    oe_ui_ctx_t      *ui_ctx;
    oe_gfx_surface_t *front;
    int16_t           pcm[512];
    oe_mic_meter_t    meter;
} oe_bench_ctx_t;

static void b_disp_circle_full(int i, void *c) {
    (void)i;
    oe_bench_ctx_t *bc = (oe_bench_ctx_t *)c;
    oe_co5300_push_circle_full(bc->front->px);
}

static void b_disp_rect_320x240(int i, void *c) {
    (void)i;
    oe_bench_ctx_t *bc = (oe_bench_ctx_t *)c;
    oe_co5300_push_rect(bc->front->px, 72, 112, 391, 351);
}

static void b_disp_rect_120x60(int i, void *c) {
    (void)i;
    oe_bench_ctx_t *bc = (oe_bench_ctx_t *)c;
    oe_co5300_push_rect(bc->front->px, 172, 200, 291, 259);
}

static void b_disp_rect_32x32(int i, void *c) {
    (void)i;
    oe_bench_ctx_t *bc = (oe_bench_ctx_t *)c;
    oe_co5300_push_rect(bc->front->px, 216, 216, 247, 247);
}

static void b_disp_bri_same(int i, void *c) {
    (void)i;
    (void)c;
    oe_co5300_set_brightness(200);
}

static void b_disp_bri_alt(int i, void *c) {
    (void)c;
    oe_co5300_set_brightness((i & 1) ? 200 : 201);
}

static void b_tp_poll_idle(int i, void *c) {
    (void)i;
    (void)c;
    oe_touch_sample_t tp = {};
    oe_cst9217_poll(&tp);
}

static void b_imu_read_6dof(int i, void *c) {
    (void)i;
    (void)c;
    oe_imu_sample_t s = {};
    oe_qmi8658_read(&s);
}

static void b_imu_read_temp(int i, void *c) {
    (void)i;
    (void)c;
    float tc = 0.0f;
    oe_qmi8658_read_temp_c(&tc);
}

static void b_imu_read_both(int i, void *c) {
    (void)i;
    (void)c;
    oe_imu_sample_t s = {};
    float tc = 0.0f;
    oe_qmi8658_read(&s);
    oe_qmi8658_read_temp_c(&tc);
}

static void b_pmic_status(int i, void *c) {
    (void)i;
    (void)c;
    oe_pmic_status_t ps = {};
    oe_pmic_read_status(&ps);
}

static void b_pmic_telemetry(int i, void *c) {
    (void)i;
    (void)c;
    oe_pmic_telemetry_t pt = {};
    oe_pmic_read_telemetry(&pt);
}

static void b_pmic_rails(int i, void *c) {
    (void)i;
    (void)c;
    oe_pmic_rails_t r = {};
    oe_pmic_read_rails(&r);
}

static void b_pmic_irq(int i, void *c) {
    (void)i;
    (void)c;
    oe_pmic_irq_events_t ev = {};
    oe_pmic_poll_irq(&ev);
}

static void b_btn_poll_both(int i, void *c) {
    (void)i;
    (void)c;
    uint32_t hold = 0;
    (void)oe_btn_boot_poll_event(&hold);
    (void)oe_btn_pwr_poll_event(&hold);
}

static void b_mic_meter_256(int i, void *c) {
    (void)i;
    oe_bench_ctx_t *bc = (oe_bench_ctx_t *)c;
    oe_mic_meter_process(&bc->meter, bc->pcm, 256, 2);
}

static void b_ext_adc_mv(int i, void *c) {
    (void)i;
    (void)c;
    int mv = 0;
    (void)oe_ext_adc_read_mv(OE_EXT_GPIO_17, &mv);
}

static void b_ui_idle_step(int i, void *c) {
    (void)c;
    oe_touch_sample_t tp = {};
    (void)hw_test_frame(&tp, esp_timer_get_time() + i * 16000LL);
}

static void b_ui_full_repaint_3b(int i, void *c) {
    (void)i;
    oe_bench_ctx_t *bc = (oe_bench_ctx_t *)c;
    oe_touch_sample_t tp = {};
    oe_ui_invalidate_all(bc->ui_ctx);
    int64_t t = esp_timer_get_time();
    for (int b = 0; b < 4; b++) {
        bool busy = hw_test_frame(&tp, t + b * 16000LL);
        if (!busy && !oe_gfx_is_dirty(hw_test_front())) {
            break;
        }
    }
}

static void run_driver_benchmarks(oe_ui_ctx_t *ui_ctx, oe_gfx_surface_t *front) {
    static oe_bench_ctx_t bc;
    memset(&bc, 0, sizeof(bc));
    bc.ui_ctx = ui_ctx;
    bc.front  = hw_test_front() ? hw_test_front() : front;
    oe_mic_meter_init(&bc.meter);
    for (int i = 0; i < 512; i++) {
        bc.pcm[i] = (int16_t)(((i * 1973) & 0x3FFF) - 8192);
    }

    oe_power_set_cpu_boost(true);
    oe_qmi8658_set_active(true);

    // Ensure UI is settled to clean before benchmarking idle step
    oe_touch_sample_t idle_tp = {};
    for (int k = 0; k < 6; k++) {
        (void)hw_test_frame(&idle_tp, esp_timer_get_time());
    }

    printf("\n=== OE SILICON DRIVER MICRO-BENCHMARKS (@ 240 MHz) ===\n");
    printf("  %-20s | %-5s | %-9s | %-11s | %-9s | %-9s | %-12s | %-11s\n",
           "Driver Operation", "Reps", "Min", "Avg", "Median", "P99", "Max", "Avg Cycles");
    printf("  ---------------------+-------+-----------+-------------+-----------+-----------+--------------+------------\n");

    run_one_bench("disp_circle_full",    40, b_disp_circle_full,   &bc);
    run_one_bench("disp_rect_320x240",   50, b_disp_rect_320x240,  &bc);
    run_one_bench("disp_rect_120x60",   100, b_disp_rect_120x60,   &bc);
    run_one_bench("disp_rect_32x32",    100, b_disp_rect_32x32,    &bc);
    run_one_bench("disp_bri_same",      100, b_disp_bri_same,      &bc);
    run_one_bench("disp_bri_alt",       100, b_disp_bri_alt,       &bc);
    oe_co5300_set_brightness(200);
    run_one_bench("tp_poll_idle",       500, b_tp_poll_idle,       &bc);
    run_one_bench("imu_read_6dof",      100, b_imu_read_6dof,      &bc);
    run_one_bench("imu_read_temp",      100, b_imu_read_temp,      &bc);
    run_one_bench("imu_read_both",      100, b_imu_read_both,      &bc);
    run_one_bench("pmic_status",        100, b_pmic_status,        &bc);
    run_one_bench("pmic_telemetry",     100, b_pmic_telemetry,     &bc);
    run_one_bench("pmic_rails",         100, b_pmic_rails,         &bc);
    run_one_bench("pmic_irq",           100, b_pmic_irq,           &bc);
    run_one_bench("btn_poll_both",      500, b_btn_poll_both,      &bc);
    run_one_bench("mic_meter_256",      500, b_mic_meter_256,      &bc);
    run_one_bench("ext_adc_mv",          50, b_ext_adc_mv,         &bc);
    run_one_bench("ui_idle_step",       500, b_ui_idle_step,       &bc);
    run_one_bench("ui_full_repaint_3b",  20, b_ui_full_repaint_3b, &bc);
    printf("=== END BENCHMARKS ===\n\n");
}

// ============================================================================
// Multi-Core Hardware Pressure Test & Memory Leak Suite (`stress`)
// ============================================================================
typedef struct {
    volatile bool     stop;
    atomic_uint       ops;
    atomic_uint       errs;
    SemaphoreHandle_t done_sem;
} oe_stress_worker_t;

static void stress_i2c_worker_a(void *arg) {
    oe_stress_worker_t *w = (oe_stress_worker_t *)arg;
    uint32_t iter = 0;
    while (!w->stop) {
        oe_imu_sample_t imu = {};
        if (!oe_qmi8658_read(&imu) || !imu.present) {
            atomic_fetch_add(&w->errs, 1u);
        }
        float tc = 0.0f;
        if (oe_qmi8658_read_temp_c(&tc) != ESP_OK || tc < -20.0f || tc > 85.0f) {
            atomic_fetch_add(&w->errs, 1u);
        }
        oe_pmic_telemetry_t pt = {};
        oe_pmic_read_telemetry(&pt);
        if (!pt.valid || pt.vsys_mv < 2800 || pt.vsys_mv > 5600) {
            atomic_fetch_add(&w->errs, 1u);
        }
        if ((iter & 7u) == 0u) {
            if (oe_es8311_set_volume(70 + (int)(iter & 3u)) != ESP_OK) {
                atomic_fetch_add(&w->errs, 1u);
            }
        }
        atomic_fetch_add(&w->ops, 4u);
        iter++;
        vTaskDelay(1);
    }
    xSemaphoreGive(w->done_sem);
    vTaskDelete(NULL);
}

static void stress_i2c_worker_b(void *arg) {
    oe_stress_worker_t *w = (oe_stress_worker_t *)arg;
    uint32_t iter = 0;
    while (!w->stop) {
        oe_touch_sample_t tp = {};
        oe_cst9217_poll(&tp);
        oe_pmic_rails_t rails = {};
        if (oe_pmic_read_rails(&rails) != ESP_OK) {
            atomic_fetch_add(&w->errs, 1u);
        }
        oe_pmic_irq_events_t irqs = {};
        if (oe_pmic_poll_irq(&irqs) != ESP_OK) {
            atomic_fetch_add(&w->errs, 1u);
        }
        uint32_t hold = 0;
        (void)oe_btn_boot_poll_event(&hold);
        (void)oe_btn_pwr_poll_event(&hold);
        if ((iter & 7u) == 0u) {
            if (oe_es7210_get_state() != OE_MIC_ST_UNINIT) {
                if (oe_es7210_set_gain_db(OE_MIC_CH1_MASK | OE_MIC_CH2_MASK, 24.0f) != ESP_OK) {
                    atomic_fetch_add(&w->errs, 1u);
                }
            }
        }
        atomic_fetch_add(&w->ops, 4u);
        iter++;
        vTaskDelay(1);
    }
    xSemaphoreGive(w->done_sem);
    vTaskDelete(NULL);
}

static atomic_uint s_stress_mic_cb_chunks;

static void stress_mic_cb(const int16_t *pcm, size_t frames, int channels,
                          const oe_mic_meter_t *meter, void *user_ctx) {
    (void)pcm;
    (void)channels;
    (void)meter;
    (void)user_ctx;
    if (frames > 0) {
        atomic_fetch_add(&s_stress_mic_cb_chunks, 1u);
    }
}

static void run_driver_stress_suite(oe_gfx_surface_t *front, bool *io_ble_inited, bool *io_wifi_inited, bool *io_mic_inited) {
    printf("\n=== OE SILICON PRESSURE & CONCURRENCY STRESS SUITE ===\n");
    oe_power_set_cpu_boost(true);
    oe_qmi8658_set_active(true);
    if (!*io_mic_inited) {
        if (oe_es7210_init() == ESP_OK) {
            *io_mic_inited = true;
        }
    }

    int pass = 0, fail = 0;
    size_t dram_start  = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    size_t psram_start = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    bool   heap_ok_0   = heap_caps_check_integrity_all(true);
    printf("[INIT] Free DRAM=%u B | Free PSRAM=%u B | HeapIntegrity=%s\n",
           (unsigned)dram_start, (unsigned)psram_start, heap_ok_0 ? "OK" : "CORRUPT");

    // ------------------------------------------------------------------------
    // S1: Dual-Core I2C + QSPI Display Contention Hammer
    // ------------------------------------------------------------------------
    {
        uint32_t rec_before = oe_cst9217_get_recovery_count();
        oe_stress_worker_t wa = {}, wb = {};
        wa.done_sem = xSemaphoreCreateBinary();
        wb.done_sem = xSemaphoreCreateBinary();
        xTaskCreatePinnedToCore(stress_i2c_worker_a, "st_i2c_a", 4096, &wa, 4, NULL, 0);
        xTaskCreatePinnedToCore(stress_i2c_worker_b, "st_i2c_b", 4096, &wb, 4, NULL, 1);

        for (int f = 0; f < 60; f++) {
            oe_co5300_push_circle_full(front->px);
            oe_co5300_set_brightness((f & 1) ? 198 : 200);
            if ((f & 15) == 0) {
                oe_co5300_set_smooth_dimming((f & 16) != 0);
            }
        }
        oe_co5300_set_smooth_dimming(false);
        oe_co5300_set_brightness(200);

        wa.stop = true;
        wb.stop = true;
        bool j_a = (xSemaphoreTake(wa.done_sem, pdMS_TO_TICKS(1000)) == pdTRUE);
        bool j_b = (xSemaphoreTake(wb.done_sem, pdMS_TO_TICKS(1000)) == pdTRUE);
        vSemaphoreDelete(wa.done_sem);
        vSemaphoreDelete(wb.done_sem);

        uint32_t rec_after = oe_cst9217_get_recovery_count();
        uint32_t tot_ops   = atomic_load(&wa.ops) + atomic_load(&wb.ops);
        uint32_t tot_errs  = atomic_load(&wa.errs) + atomic_load(&wb.errs);
        if (j_a && j_b && tot_errs == 0 && rec_after == rec_before) {
            printf("[PASS] S1 Dual-Core I2C+QSPI Hammer : %lu I2C ops + 60 QSPI frames, 0 errs, 0 recoveries\n",
                   (unsigned long)tot_ops);
            pass++;
        } else {
            printf("[FAIL] S1 Dual-Core I2C+QSPI Hammer : join=%d/%d ops=%lu errs=%lu tp_rec=%lu->%lu\n",
                   (int)j_a, (int)j_b, (unsigned long)tot_ops, (unsigned long)tot_errs,
                   (unsigned long)rec_before, (unsigned long)rec_after);
            fail++;
        }
    }

    // ------------------------------------------------------------------------
    // S2: Full-Duplex I2S Audio Preemption & ES7210 Standby Torture
    // ------------------------------------------------------------------------
    {
        int s2_errs = 0;
        static int16_t s_sine[512];
        for (int i = 0; i < 512; i++) {
            s_sine[i] = (int16_t)(sinf((float)i * 0.1963495f) * 6000.0f);
        }
        atomic_store(&s_stress_mic_cb_chunks, 0u);
        if (oe_es7210_start_capture(stress_mic_cb, NULL) != ESP_OK) {
            s2_errs++;
        }
        for (int k = 0; k < 10; k++) {
            if (oe_es8311_async_pcm(s_sine, 512, 40 + (k * 3)) != ESP_OK) {
                s2_errs++;
            }
            vTaskDelay(pdMS_TO_TICKS(18));
            if ((k & 1) == 1) {
                oe_es8311_stop();
            }
        }
        oe_es8311_stop();
        for (int w = 0; w < 25 && (oe_es8311_is_busy() || oe_es8311_get_state() == OE_AUD_ST_PLAYING); w++) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        if (oe_es8311_get_state() != OE_AUD_ST_IDLE_MUTED) {
            printf("  [S2 detail] ES8311 not IDLE_MUTED after stop (state=%d)\n", (int)oe_es8311_get_state());
            s2_errs++;
        }
        if (oe_es7210_stop_capture() != ESP_OK) {
            s2_errs++;
        }
        uint32_t cb_chunks = atomic_load(&s_stress_mic_cb_chunks);
        if (cb_chunks < 4u) {
            printf("  [S2 detail] Expected >=4 async mic chunks during full-duplex, got %lu\n",
                   (unsigned long)cb_chunks);
            s2_errs++;
        }
        // Standby cycle + verify LRCK_RATE_MODE didn't regress to 87.5% zeros
        if (oe_es7210_set_standby(true) != ESP_OK)  { s2_errs++; }
        if (oe_es7210_set_standby(false) != ESP_OK) { s2_errs++; }
        int16_t rx_buf[512] = {};
        size_t got = 0;
        (void)oe_es7210_read_pcm(rx_buf, 256, &got, 200); // flush 1 block
        if (oe_es7210_read_pcm(rx_buf, 256, &got, 200) != ESP_OK || got != 256) {
            printf("  [S2 detail] Post-standby read_pcm failed (got=%u)\n", (unsigned)got);
            s2_errs++;
        } else {
            int zeros = 0;
            for (size_t i = 0; i < got; i++) {
                if (rx_buf[i * 2] == 0) {
                    zeros++;
                }
            }
            if (zeros > 180) {
                printf("  [S2 detail] Excessive mic zero samples after standby: %d/256\n", zeros);
                s2_errs++;
            }
        }
        if (s2_errs == 0) {
            printf("[PASS] S2 Full-Duplex Audio Torture : 10 preempts + %lu RX chunks + standby/wake clean\n",
                   (unsigned long)cb_chunks);
            pass++;
        } else {
            printf("[FAIL] S2 Full-Duplex Audio Torture : %d errors\n", s2_errs);
            fail++;
        }
    }

    // ------------------------------------------------------------------------
    // S3: IMU & Touch Mode-Switch Torture
    // ------------------------------------------------------------------------
    {
        int s3_errs = 0;
        oe_imu_cfg_t orig_cfg = OE_IMU_CFG_DEFAULT();
        oe_qmi8658_get_config(&orig_cfg);

        for (int r = 0; r < 4; r++) {
            oe_imu_cfg_t cfg = orig_cfg;
            cfg.acc_range = (oe_imu_acc_range_t)r;
            cfg.gyr_range = (oe_imu_gyr_range_t)r;
            if (oe_qmi8658_configure(&cfg) != ESP_OK) { printf("  [S3 detail] cfg r=%d failed\n", r); s3_errs++; }
        }
        if (oe_qmi8658_pedometer_enable() != ESP_OK)  { printf("  [S3 detail] pedo_en failed\n"); s3_errs++; }
        uint32_t steps = 0;
        if (oe_qmi8658_pedometer_get_steps(&steps) != ESP_OK) { printf("  [S3 detail] pedo_steps failed\n"); s3_errs++; }
        if (oe_qmi8658_pedometer_disable() != ESP_OK) { printf("  [S3 detail] pedo_dis failed\n"); s3_errs++; }

        if (oe_qmi8658_enable_tap(true) != ESP_OK)    { printf("  [S3 detail] tap_en failed\n"); s3_errs++; }
        oe_imu_motion_events_t mev = {};
        if (oe_qmi8658_poll_motion_events(&mev) != ESP_OK) { printf("  [S3 detail] motion_poll failed\n"); s3_errs++; }
        if (oe_qmi8658_enable_tap(false) != ESP_OK)   { printf("  [S3 detail] tap_dis failed\n"); s3_errs++; }

        oe_imu_raw_sample_t fifo_buf[16];
        size_t fifo_got = 0;
        if (oe_qmi8658_fifo_enable(4) != ESP_OK)      { printf("  [S3 detail] fifo_en failed\n"); s3_errs++; }
        vTaskDelay(pdMS_TO_TICKS(25));
        if (oe_qmi8658_fifo_read(fifo_buf, 16, &fifo_got) != ESP_OK || fifo_got == 0) {
            printf("  [S3 detail] FIFO read got=%u\n", (unsigned)fifo_got);
            s3_errs++;
        }
        if (oe_qmi8658_fifo_disable() != ESP_OK)      { printf("  [S3 detail] fifo_dis failed\n"); s3_errs++; }

        oe_imu_selftest_t st = {};
        if (oe_qmi8658_self_test(&st) != ESP_OK || !st.accel_pass || !st.gyro_pass) {
            printf("  [S3 detail] IMU self_test A=%d G=%d\n", (int)st.accel_pass, (int)st.gyro_pass);
            s3_errs++;
        }

        if (oe_qmi8658_enable_wom(120, 4) != ESP_OK)  { printf("  [S3 detail] wom_en failed\n"); s3_errs++; }
        if (oe_qmi8658_disable_wom() != ESP_OK)       { printf("  [S3 detail] wom_dis failed\n"); s3_errs++; }
        oe_qmi8658_set_active(false);
        oe_qmi8658_set_active(true);
        if (oe_qmi8658_configure(&orig_cfg) != ESP_OK) { printf("  [S3 detail] orig_cfg failed\n"); s3_errs++; }

        oe_imu_sample_t post = {};
        for (int w = 0; w < 40; w++) {
            if (oe_qmi8658_read(&post) && post.present) {
                break; // First published sample after wake MUST already be settled!
            }
            vTaskDelay(pdMS_TO_TICKS(15));
        }
        float g_mag = sqrtf(post.ax * post.ax + post.ay * post.ay + post.az * post.az);
        if (!post.present || g_mag < 0.65f || g_mag > 1.35f) {
            printf("  [S3 detail] Post-torture gravity out of range: |g|=%.2f (%.2f,%.2f,%.2f)\n",
                   (double)g_mag, (double)post.ax, (double)post.ay, (double)post.az);
            s3_errs++;
        }

        // Touch sleep/LP-gesture cycle
        uint32_t rec0 = oe_cst9217_get_recovery_count();
        if (oe_cst9217_set_lp_gesture_mode(true) != ESP_OK)  { s3_errs++; }
        if (oe_cst9217_set_lp_gesture_mode(false) != ESP_OK) { s3_errs++; }
        if (oe_cst9217_set_sleep(true) != ESP_OK)            { s3_errs++; }
        if (oe_cst9217_set_sleep(false) != ESP_OK)           { s3_errs++; }
        oe_touch_sample_t tp = {};
        oe_cst9217_poll(&tp);
        if (oe_cst9217_get_recovery_count() != rec0) {
            printf("  [S3 detail] CST9217 recovery incremented during sleep/wake!\n");
            s3_errs++;
        }

        if (s3_errs == 0) {
            printf("[PASS] S3 IMU+Touch Mode Torture    : FIFO(%u)+ST+WoM+Pedo+Tap+TP sleep OK (|g|=%.2f)\n",
                   (unsigned)fifo_got, (double)g_mag);
            pass++;
        } else {
            printf("[FAIL] S3 IMU+Touch Mode Torture    : %d errors\n", s3_errs);
            fail++;
        }
    }

    // ------------------------------------------------------------------------
    // S4: EXT_IO Pin-Mux Thrash & Variant Guard Verification
    // ------------------------------------------------------------------------
    {
        int s4_errs = 0;
        const oe_board_info_t *bi = oe_board_get_info();
        if (bi && !bi->has_tca9554) {
            if (oe_ext_gpio_is_safe(16)) { s4_errs++; }
            if (oe_sd_mount() != ESP_ERR_NOT_SUPPORTED) { s4_errs++; }
        }
        int last_mv = -1;
        for (int k = 0; k < 20; k++) {
            if (oe_ext_gpio_config_out(OE_EXT_GPIO_17, k & 1) != ESP_OK) { s4_errs++; }
            if (oe_ext_pwm_init(OE_EXT_GPIO_17, 2000) != ESP_OK)         { s4_errs++; }
            if (oe_ext_pwm_set_duty(OE_EXT_GPIO_17, 512) != ESP_OK)      { s4_errs++; }
            if (oe_ext_pwm_deinit(OE_EXT_GPIO_17) != ESP_OK)            { s4_errs++; }
            if (oe_ext_adc_read_mv(OE_EXT_GPIO_17, &last_mv) != ESP_OK || last_mv < 0 || last_mv > 3500) {
                s4_errs++;
            }
            if (oe_ext_gpio_config_in(OE_EXT_GPIO_17, false, false) != ESP_OK) { s4_errs++; }
        }
        if (s4_errs == 0) {
            printf("[PASS] S4 EXT_IO Pin-Mux Thrash     : 20x GPIO->PWM->ADC->IN cycles OK (last=%dmV)\n", last_mv);
            pass++;
        } else {
            printf("[FAIL] S4 EXT_IO Pin-Mux Thrash     : %d errors (last=%dmV)\n", s4_errs, last_mv);
            fail++;
        }
    }

    // ------------------------------------------------------------------------
    // S5: BLE + Wi-Fi Coexistence, ADC2-under-RF & Heap-Leak Detector
    // ------------------------------------------------------------------------
    {
        int s5_errs = 0;
        if (!*io_ble_inited) {
            oe_ble_cfg_t bcfg = OE_BLE_CFG_DEFAULT();
            if (oe_ble_init(&bcfg) == ESP_OK) {
                *io_ble_inited = true;
            }
        }
        if (!*io_wifi_inited) {
            oe_wifi_init_cfg_t wcfg = {};
            if (oe_wifi_init(&wcfg) == ESP_OK) {
                *io_wifi_inited = true;
            }
        }

        size_t dram_c1 = 0, psram_c1 = 0;
        int adc_rf_timeouts = 0;
        for (int cyc = 0; cyc < 4; cyc++) {
            if (oe_ble_start_advertising() != ESP_OK) { s5_errs++; }
            if (oe_ble_set_device_name((cyc & 1) ? "OE_STRESS_A" : "OE_STRESS_B") != ESP_OK) { s5_errs++; }
            if (oe_ble_beacon_start_bthome(88, 2500, (uint8_t)cyc) != ESP_OK) { s5_errs++; }
            (void)oe_ble_update_battery(88);

            if (oe_wifi_softap_start("OE-STRESS-AP", "12345678", 6) != ESP_OK) {
                printf("  [S5 detail] cyc %d softap_start failed\n", cyc);
                s5_errs++;
            }
            if (oe_wifi_espnow_init(NULL, NULL) != ESP_OK) {
                printf("  [S5 detail] cyc %d espnow_init failed\n", cyc);
                s5_errs++;
            }
            for (int p = 0; p < 5; p++) {
                const char *msg = "STRESS_PKT";
                if (oe_wifi_espnow_send(NULL, msg, 10) != ESP_OK) {
                    s5_errs++;
                }
                // Test ADC2 read concurrently while Wi-Fi RF is active!
                int mv = 0;
                esp_err_t ae = oe_ext_adc_read_mv(OE_EXT_GPIO_18, &mv);
                if (ae == ESP_ERR_TIMEOUT) {
                    adc_rf_timeouts++;
                } else if (ae != ESP_OK) {
                    s5_errs++;
                }
            }
            if (oe_wifi_espnow_deinit() != ESP_OK) { s5_errs++; }
            if (oe_wifi_softap_stop() != ESP_OK)   { s5_errs++; }
            if (oe_ble_sleep(true) != ESP_OK)      { s5_errs++; }
            if (oe_ble_sleep(false) != ESP_OK)     { s5_errs++; }

            vTaskDelay(pdMS_TO_TICKS(40));
            if (cyc == 0) {
                dram_c1  = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
                psram_c1 = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
            }
        }
        size_t dram_c4  = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        size_t psram_c4 = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        long dram_delta  = (long)dram_c4 - (long)dram_c1;
        long psram_delta = (long)psram_c4 - (long)psram_c1;

        // Flag steady leak > 512 B across 3 full radio teardown/bringup cycles
        if (dram_delta < -512 || psram_delta < -512) {
            printf("  [S5 detail] Potential radio cycle leak: dDRAM=%ld B, dPSRAM=%ld B\n",
                   dram_delta, psram_delta);
            s5_errs++;
        }
        if (s5_errs == 0) {
            printf("[PASS] S5 BLE+WiFi Coex & Leak Test : 4 full cycles OK (dDRAM=%+ldB dPSRAM=%+ldB adc_to=%d)\n",
                   dram_delta, psram_delta, adc_rf_timeouts);
            pass++;
        } else {
            printf("[FAIL] S5 BLE+WiFi Coex & Leak Test : %d errs (dDRAM=%+ldB dPSRAM=%+ldB adc_to=%d)\n",
                   s5_errs, dram_delta, psram_delta, adc_rf_timeouts);
            fail++;
        }
    }

    bool   heap_ok_end = heap_caps_check_integrity_all(true);
    size_t dram_end    = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    size_t psram_end   = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    if (!heap_ok_end) {
        printf("[FAIL] HEAP INTEGRITY CHECK FAILED AFTER STRESS!\n");
        fail++;
    }
    printf("[END ] Free DRAM=%u B | Free PSRAM=%u B | HeapIntegrity=%s\n",
           (unsigned)dram_end, (unsigned)psram_end, heap_ok_end ? "OK" : "CORRUPT");
    printf("=== STRESS SUMMARY: %d PASS, %d FAIL ===\n\n", pass, fail);
}
