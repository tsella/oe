// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

// ============================================================================
// Virtual-Clock Stepped Video Recorder (USB-Serial/JTAG -> Host ffmpeg MP4)
// ============================================================================
// Zero cost when inactive: no RAM allocated, no branches in the 60 FPS loop.
// Triggered by 'Z' over USB-Serial/JTAG. Captures exact pixel-for-pixel frames
// (stream demos via oe_co5300_set_stream_capture(fb_next), framebuffer demos
// directly from fb_cur) using a host-driven virtual clock (e.g. 16,667 us/frame)
// and emulated touch inputs, compressed with circular PackBits RGB565-BE RLE.

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "hal/usb_serial_jtag_ll.h"

#include "oe_co5300.h"
#include "oe_gfx.h"
#include "oe_power.h"
#include "demos/demo_api.h"

static bool vrec_read_exact(uint8_t *dst, size_t n, uint32_t timeout_ms) {
    size_t got = 0;
    int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000LL;
    while (got < n) {
        if (usb_serial_jtag_ll_rxfifo_data_available()) {
            size_t chunk = n - got;
            if (chunk > 64) chunk = 64;
            got += usb_serial_jtag_ll_read_rxfifo(dst + got, (uint32_t)chunk);
            deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000LL;
        } else {
            if (esp_timer_get_time() >= deadline) return false;
            vTaskDelay(1);
        }
    }
    return true;
}

static bool vrec_write_all(const uint8_t *src, size_t n, uint32_t timeout_ms = 5000) {
    size_t sent = 0;
    int64_t stall_start = 0;
    size_t since_yield = 0;
    size_t last_w = 0;
    while (sent < n) {
        if (usb_serial_jtag_ll_txfifo_writable()) {
            size_t chunk = n - sent;
            if (chunk > 64) chunk = 64;
            uint32_t w = usb_serial_jtag_ll_write_txfifo(src + sent, (uint32_t)chunk);
            sent += w;
            since_yield += w;
            last_w = w;
            stall_start = 0;
            // Full 64-byte packets auto-commit; flush only if partial or final < 64 bytes
            if (w > 0 && w < 64) {
                usb_serial_jtag_ll_txfifo_flush();
            }
            if (since_yield >= 32768) {
                since_yield = 0;
                vTaskDelay(1); // Feed IDLE/WDT every 32 KB without throttling 64 B packets
            }
        } else {
            int64_t now = esp_timer_get_time();
            if (stall_start == 0) {
                stall_start = now;
            } else if (now - stall_start > (int64_t)timeout_ms * 1000LL) {
                return false;
            }
            // Spin-wait briefly for USB-FS IN token (~50-150 us) before sleeping a full tick
            if (now - stall_start < 2000LL) {
                esp_rom_delay_us(15);
            } else {
                vTaskDelay(1);
            }
        }
    }
    if (last_w == 0 || last_w == 64) {
        // Ensure any queued bytes are flushed cleanly
        usb_serial_jtag_ll_txfifo_flush();
    }
    return true;
}

static inline uint32_t vrec_adler32(const uint8_t *data, size_t len) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < len; i++) {
        a += data[i];
        if (a >= 65521u) a -= 65521u;
        b += a;
        if (b >= 65521u) b -= 65521u;
    }
    return (b << 16) | a;
}

// PackBits-style RGB565-BE RLE over visible circular pixels (g_demo_cx0[y]..g_demo_cx1[y]):
//   ctrl in 0..127   -> repeat next 1 pixel (ctrl + 1) times      (3 bytes total)
//   ctrl in 128..255 -> copy next (ctrl - 127) literal pixels     (1 + 2*N bytes)
// Worst-case expansion is <0.8% even on pure noise, while black regions compress ~60x.
static size_t vrec_encode_circle_rle(const uint16_t *fb_be, uint8_t *out, size_t cap) {
    size_t o = 0;
    for (int y = 0; y < OE_DISP_H; y++) {
        int x0 = g_demo_cx0[y];
        int x1 = g_demo_cx1[y];
        if (x0 > x1) continue;
        const uint16_t *row = fb_be + (size_t)y * OE_DISP_W;
        int x = x0;
        while (x <= x1) {
            uint16_t px = row[x];
            // Check for a run of >= 2 identical pixels
            int run = 1;
            while (x + run <= x1 && run < 128 && row[x + run] == px) {
                run++;
            }
            if (run >= 2) {
                if (o + 3 > cap) return 0;
                out[o++] = (uint8_t)(run - 1);
                out[o++] = (uint8_t)(px & 0xFFu);        // byte 0 in memory (BE hi)
                out[o++] = (uint8_t)((px >> 8) & 0xFFu); // byte 1 in memory (BE lo)
                x += run;
            } else {
                // Collect literal run until we hit a repeat of >= 2 or reach 128 pixels
                int lit_start = x;
                int lit = 1;
                x++;
                while (x <= x1 && lit < 128) {
                    if (x + 1 <= x1 && row[x] == row[x + 1]) break;
                    x++;
                    lit++;
                }
                if (o + 1 + (size_t)lit * 2 > cap) return 0;
                out[o++] = (uint8_t)(127 + lit);
                memcpy(out + o, row + lit_start, (size_t)lit * 2);
                o += (size_t)lit * 2;
            }
        }
    }
    return o;
}

static void vrec_run_session(const oe_demo_t *demo,
                             oe_gfx_surface_t *fb_cur,
                             oe_gfx_surface_t *fb_next,
                             const demo_sys_ctx_t *live_sys) {
    if (!demo || !fb_cur || !fb_next || !live_sys) return;

    // 360 KB temporary PSRAM staging buffer (max circular PackBits size ~343 KB)
    static constexpr size_t RLE_CAP = 360 * 1024;
    uint8_t *rle_buf = (uint8_t *)heap_caps_malloc(RLE_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!rle_buf) {
        const char *err_msg = "\n<<<VREC_ERR_OOM>>>\n";
        vrec_write_all((const uint8_t *)err_msg, strlen(err_msg));
        return;
    }

    // Seed fb_next with fb_cur once so partial-rect stream demos preserve their outer bezel/chrome
    if (fb_cur->px && fb_next->px) {
        memcpy(fb_next->px, fb_cur->px, (size_t)OE_DISP_W * OE_DISP_H * sizeof(uint16_t));
    }

    // Silence all ESP_LOG output so telemetry / Wi-Fi / driver logs never corrupt binary frames
    const oe_pwr_profile_t saved_profile = oe_power_get_profile();
    esp_log_level_set("*", ESP_LOG_NONE);
    oe_power_set_profile(OE_PWR_PROFILE_PERFORMANCE);
    oe_power_notify_activity();

    const char *ready_msg = "\n<<<VREC_READY>>>\n";
    vrec_write_all((const uint8_t *)ready_msg, strlen(ready_msg));

    demo_sys_ctx_t vsys = *live_sys;
    vsys.imu.tilt_x = 0.0f;
    vsys.imu.tilt_y = 0.0f;
    vsys.imu.shake  = 0.0f;
    int64_t  v_now_us  = live_sys->now_us;
    uint32_t frame_idx = 0;
    int16_t  start_x   = 0;
    int16_t  start_y   = 0;

    while (true) {
        uint8_t op = 0;
        if (!vrec_read_exact(&op, 1, 15000)) {
            break; // Host idle timeout -> cleanly return to live 60 FPS mode
        }
        if (op == 'Q') {
            break;
        }
        if (op != 'S') {
            continue; // Ignore stray CR/LF
        }

        // Command 'S' payload (11 bytes, little-endian):
        //   uint16_t dt_us, uint8_t flags (bit0=pressed, bit1=just_pressed, bit2=just_released),
        //   int16_t x, int16_t y, int16_t vx, int16_t vy
        uint8_t pkt[11];
        if (!vrec_read_exact(pkt, sizeof(pkt), 5000)) {
            break;
        }
        uint16_t dt_us = (uint16_t)(pkt[0] | ((uint16_t)pkt[1] << 8));
        if (dt_us < 1000) dt_us = 16667;
        uint8_t flags = pkt[2];
        int16_t tx = (int16_t)(pkt[3] | ((uint16_t)pkt[4] << 8));
        int16_t ty = (int16_t)(pkt[5] | ((uint16_t)pkt[6] << 8));
        int16_t vx = (int16_t)(pkt[7] | ((uint16_t)pkt[8] << 8));
        int16_t vy = (int16_t)(pkt[9] | ((uint16_t)pkt[10] << 8));
        if (tx < 0) tx = 0;
        else if (tx >= OE_DISP_W) tx = OE_DISP_W - 1;
        if (ty < 0) ty = 0;
        else if (ty >= OE_DISP_H) ty = OE_DISP_H - 1;
        if (vx < -4000) vx = -4000;
        else if (vx > 4000) vx = 4000;
        if (vy < -4000) vy = -4000;
        else if (vy > 4000) vy = 4000;

        oe_touch_sample_t tp = {};
        tp.pressed       = (flags & 0x01u) != 0;
        tp.just_pressed  = (flags & 0x02u) != 0;
        tp.just_released = (flags & 0x04u) != 0;
        tp.x             = tx;
        tp.y             = ty;
        tp.vx            = (float)vx;
        tp.vy            = (float)vy;
        if (tp.just_pressed) {
            start_x = tx;
            start_y = ty;
        }
        tp.start_x = start_x;
        tp.start_y = start_y;

        v_now_us += (int64_t)dt_us;
        vsys.now_us = v_now_us;
        vsys.dt_s   = (float)dt_us / 1000000.0f;
        oe_power_notify_activity();

        // Arm stream capture into fb_next (never clobbers fb_cur chrome strips!)
        oe_co5300_set_stream_capture(fb_next->px);
        bool drew = demo->step_and_render(fb_cur, &tp, true, &vsys);
        oe_co5300_set_stream_capture(NULL);

        uint32_t streamed = oe_co5300_stream_capture_chunks();
        if (streamed == 0 && drew) {
            int r_cnt = 0;
            oe_gfx_flush(fb_cur, &r_cnt);
        }

        const uint16_t *src_px = (streamed > 0) ? fb_next->px : fb_cur->px;
        size_t rle_len = vrec_encode_circle_rle(src_px, rle_buf, RLE_CAP);
        if (rle_len == 0) break;
        uint32_t csum  = vrec_adler32(rle_buf, rle_len);

        uint8_t hdr[16];
        hdr[0]  = 'O'; hdr[1] = 'E'; hdr[2] = 'V'; hdr[3] = 'F';
        hdr[4]  = (uint8_t)(frame_idx & 0xFFu);
        hdr[5]  = (uint8_t)((frame_idx >> 8) & 0xFFu);
        hdr[6]  = (uint8_t)((frame_idx >> 16) & 0xFFu);
        hdr[7]  = (uint8_t)((frame_idx >> 24) & 0xFFu);
        hdr[8]  = (uint8_t)(rle_len & 0xFFu);
        hdr[9]  = (uint8_t)((rle_len >> 8) & 0xFFu);
        hdr[10] = (uint8_t)((rle_len >> 16) & 0xFFu);
        hdr[11] = (uint8_t)((rle_len >> 24) & 0xFFu);
        hdr[12] = (uint8_t)(csum & 0xFFu);
        hdr[13] = (uint8_t)((csum >> 8) & 0xFFu);
        hdr[14] = (uint8_t)((csum >> 16) & 0xFFu);
        hdr[15] = (uint8_t)((csum >> 24) & 0xFFu);

        if (!vrec_write_all(hdr, sizeof(hdr)) || !vrec_write_all(rle_buf, rle_len)) {
            break;
        }
        // macOS AppleUSBCDCACMData uses 16 KB Bulk IN URBs that only complete early on a
        // short USB packet (<64 B). When rle_len is an exact multiple of 64, send a 1-byte
        // trailer so the host URB flushes immediately (skipped by next frame's "OEVF" sync).
        if ((rle_len & 63u) == 0) {
            uint8_t short_pkt = 0xAA;
            if (!vrec_write_all(&short_pkt, 1)) break;
        }
        frame_idx++;
    }

    oe_co5300_set_stream_capture(NULL);
    free(rle_buf);
    oe_power_set_profile(saved_profile);
    esp_log_level_set("*", ESP_LOG_INFO);
    const char *done_msg = "\n<<<VREC_DONE>>>\n";
    vrec_write_all((const uint8_t *)done_msg, strlen(done_msg));
}
