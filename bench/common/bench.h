// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once
// Four-way UI benchmark (see bench/README.md). The same 7 scenes are built against:
//   stock     - Waveshare BSP + esp_lvgl_port + LVGL 8.4 (40 MHz QSPI)
//   lvgl_oe   - LVGL 8.4 flushing through oe_co5300 (80 MHz QSPI ping-pong DMA)
//   oe        - oe_lvgl_compat + oe_ui on the oe_* drivers
//   oe_native - pure native oe_ui (no oe_lvgl_compat) on the oe_* drivers
// Each port owns its LVGL loop and calls bench_frame() once per frame that reached the panel.
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *name;       // Printed in every result row
    const char *ui;         // UI stack
    const char *driver;     // Display driver + bus clock
    bool (*lock)(void);     // Take the LVGL lock (blocking)
    void (*unlock)(void);
} bench_port_t;

// Called by the port after each frame: render + flush time until the last pixel left DMA,
// and the pixels pushed in that frame.
void bench_frame(uint32_t us, uint32_t px);
// Called by the port to report time spent in its LVGL handler (frames and non-frames), for CPU %
void bench_handler_time(uint32_t us);
// Called by the port with time spent pushing pixels to the panel (synchronous drivers only)
void bench_push_time(uint32_t us);
// Called by the port with the number of rectangles pushed
void bench_push_rects(uint32_t n);

// Builds the scenes (with the LVGL lock held by the caller) and runs every scene in turn,
// printing one [BENCH] row per scene and a [BENCH_DONE] line. Blocks; call from its own task.
void bench_build_ui(void);
void bench_run(const bench_port_t *port);

#ifdef __cplusplus
}
#endif
