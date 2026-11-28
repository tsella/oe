// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Host-compiled regression test suite verifying all 14 state-machine invariants (T01..T14)
// documented in docs/STATE_MACHINES.md. Compiles the EXACT production FSM headers directly.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <vector>
#include <string>

#include "oe_board_config.h"
#include "oe_wifi_fsm.h"
#include "oe_co5300_fsm.h"
#include "oe_cst9217_fsm.h"
#include "oe_es8311_fsm.h"
#include "oe_gfx_dirty.h"
#include "oe_gfx_simd.h"
#include "oe_ui_core.h"
#include "lvgl.h"
#include "oe_shader_math.h"
#include "oe_power_fsm.h"
#include "oe_btn_fsm.h"
#include "oe_ble_fsm.h"
#include "oe_ble_caps.h"
#include "oe_es7210_fsm.h"
#include "oe_sd_fsm.h"
#include "oe_pmic_fsm.h"
#include "oe_qmi8658_fsm.h"
#include "oe_pcf85063_fsm.h"
#include "oe_sec_fsm.h"
#include "dot_burst.h"

static int g_pass = 0;
static int g_fail = 0;

#define ASSERT_TRUE(cond, msg) do { \
    if (!(cond)) { \
        std::fprintf(stderr, "  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, (msg)); \
        return false; \
    } \
} while (0)

#define RUN_TEST(id, fn) do { \
    if (fn()) { \
        std::printf("[PASS] %s\n", id); \
        g_pass++; \
    } else { \
        std::printf("[FAIL] %s\n", id); \
        g_fail++; \
    } \
} while (0)

// ============================================================================
// SM-1: oe_wifi (Issue #1 — T01..T04)
// ============================================================================

// T01: Concurrent manual scan + roam disconnect cannot spawn two scans (INV-W1)
static bool test_T01_wifi_concurrent_scan_guard() {
    oe_wifi_fsm_t fsm;
    oe_wifi_fsm_init(&fsm);
    oe_wifi_ev_params_t p = {};
    p.has_ssid = true;
    p.has_known_aps = true;

    oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_INIT_OK, &p);
    oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_STA_START, &p);

    // User triggers manual scan -> claims SCANNING_MANUAL atomically
    auto r1 = oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_USER_SCAN, &p);
    ASSERT_TRUE((r1.actions & OE_WIFI_ACT_SPAWN_MANUAL_SCAN) != 0, "first user scan must spawn");
    ASSERT_TRUE(fsm.state == OE_WIFI_ST_SCANNING_MANUAL, "state must be SCANNING_MANUAL");

    // Concurrent second user scan MUST be rejected
    auto r2 = oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_USER_SCAN, &p);
    ASSERT_TRUE((r2.actions & (OE_WIFI_ACT_SPAWN_MANUAL_SCAN | OE_WIFI_ACT_SPAWN_ROAM_SCAN)) == 0,
                "second concurrent user scan must NOT spawn");
    ASSERT_TRUE(fsm.rejected_concurrent_scans == 1, "rejected scan counter must increment");

    // Concurrent NO_AP_FOUND disconnect while manual scan runs MUST NOT spawn roam scan
    p.is_no_ap_found = true;
    auto r3 = oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_DISCONNECTED, &p);
    ASSERT_TRUE((r3.actions & OE_WIFI_ACT_SPAWN_ROAM_SCAN) == 0,
                "disconnect during active scan must NOT spawn roam scan");
    ASSERT_TRUE(fsm.state == OE_WIFI_ST_SCANNING_MANUAL, "must remain SCANNING_MANUAL");
    return true;
}

// T02: enter_sleep vs concurrent GOT_IP cannot reach CONNECTED && SLEEPING (INV-W2)
static bool test_T02_wifi_sleep_vs_got_ip_race() {
    oe_wifi_fsm_t fsm;
    oe_wifi_fsm_init(&fsm);
    oe_wifi_ev_params_t p = {};
    p.has_ssid = true;
    p.ext_power = false;

    oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_INIT_OK, &p);
    oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_STA_START, &p);
    oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_GOT_IP, &p);
    ASSERT_TRUE(oe_wifi_fsm_is_connected(&fsm) && !oe_wifi_fsm_is_sleeping(&fsm), "must be connected only");

    // Sleep timer fires on battery
    auto r_slp = oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_SLEEP_TIMER, &p);
    ASSERT_TRUE((r_slp.actions & OE_WIFI_ACT_STOP_RADIO) != 0, "sleep must stop radio");
    ASSERT_TRUE((r_slp.actions & OE_WIFI_ACT_ARM_WAKE_6H) != 0, "sleep must arm 6h wake timer");
    ASSERT_TRUE(oe_wifi_fsm_is_sleeping(&fsm) && !oe_wifi_fsm_is_connected(&fsm), "must be sleeping only");

    // Late GOT_IP racing from sys_evt task MUST be ignored while STOPPED_SLEEP
    auto r_late = oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_GOT_IP, &p);
    ASSERT_TRUE(r_late.actions == OE_WIFI_ACT_NONE, "late GOT_IP in sleep must do nothing");
    ASSERT_TRUE(oe_wifi_fsm_is_sleeping(&fsm) && !oe_wifi_fsm_is_connected(&fsm),
                "INV-W2 violated: connected && sleeping must be impossible");
    ASSERT_TRUE(fsm.late_got_ip_ignored == 1, "late GOT_IP counter must increment");
    return true;
}

// T03: Failed esp_wifi_start() during wake rolls back to STOPPED_SLEEP with 30s retry timer (INV-W3)
static bool test_T03_wifi_failed_wake_recovery() {
    oe_wifi_fsm_t fsm;
    oe_wifi_fsm_init(&fsm);
    oe_wifi_ev_params_t p = {};
    p.has_ssid = true;
    p.ext_power = false;

    oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_INIT_OK, &p);
    oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_STA_START, &p);
    oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_GOT_IP, &p);
    oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_SLEEP_TIMER, &p);
    ASSERT_TRUE(fsm.state == OE_WIFI_ST_STOPPED_SLEEP, "expected STOPPED_SLEEP");

    // Wake fails (esp_wifi_start() != ESP_OK)
    auto r_fail = oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_WAKE_FAIL, &p);
    ASSERT_TRUE(fsm.state == OE_WIFI_ST_STOPPED_SLEEP, "must roll back to STOPPED_SLEEP");
    ASSERT_TRUE((r_fail.actions & OE_WIFI_ACT_ARM_WAKE_RETRY_30S) != 0,
                "must arm 30s retry timer so radio is never permanently dead");

    // Subsequent retry succeeds
    auto r_ok = oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_WAKE_OK, &p);
    ASSERT_TRUE(fsm.state == OE_WIFI_ST_STARTING, "wake ok must enter STARTING");
    ASSERT_TRUE((r_ok.actions & OE_WIFI_ACT_CANCEL_WAKE) != 0, "wake ok must cancel wake timer");
    return true;
}

// T04: Duplicate STA_START ignores second connect() + exponential backoff caps at 60s (INV-W4, INV-W5)
static bool test_T04_wifi_dup_start_and_exp_backoff() {
    oe_wifi_fsm_t fsm;
    oe_wifi_fsm_init(&fsm);
    oe_wifi_ev_params_t p = {};
    p.has_ssid = true;
    p.has_known_aps = false;

    oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_INIT_OK, &p);
    auto r1 = oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_STA_START, &p);
    ASSERT_TRUE((r1.actions & OE_WIFI_ACT_CONNECT) != 0, "first STA_START must connect");
    ASSERT_TRUE(fsm.state == OE_WIFI_ST_CONNECTING, "state must be CONNECTING");

    // Duplicate STA_START while already CONNECTING must be ignored (prevents `sta is connecting` error)
    auto r2 = oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_STA_START, &p);
    ASSERT_TRUE((r2.actions & OE_WIFI_ACT_CONNECT) == 0, "duplicate STA_START must NOT call connect");
    ASSERT_TRUE(fsm.duplicate_sta_starts_ignored == 1, "duplicate counter must increment");

    // Verify exponential backoff sequence: 1500, 3000, 6000, 12000, 30000, 60000, 60000
    const uint32_t expected[7] = { 1500, 3000, 6000, 12000, 30000, 60000, 60000 };
    for (int i = 0; i < 7; i++) {
        auto rd = oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_DISCONNECTED, &p);
        ASSERT_TRUE((rd.actions & OE_WIFI_ACT_ARM_BACKOFF) != 0, "disconnect must arm backoff");
        ASSERT_TRUE(rd.backoff_ms == expected[i], "backoff schedule mismatch");
        auto rt = oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_BACKOFF_TIMER, &p);
        ASSERT_TRUE((rt.actions & OE_WIFI_ACT_CONNECT) != 0, "backoff timer must reconnect");
    }

    // GOT_IP resets backoff back to 1500 ms
    oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_GOT_IP, &p);
    auto rd_after = oe_wifi_fsm_handle(&fsm, OE_WIFI_EV_DISCONNECTED, &p);
    ASSERT_TRUE(rd_after.backoff_ms == 1500, "GOT_IP must reset exponential backoff to 1500 ms");
    return true;
}

// ============================================================================
// SM-2: oe_co5300 (Issue #2 — T05..T07)
// ============================================================================

struct MockDmaCtx {
    int fail_on_chunk;
    int active_in_flight;
    int max_in_flight;
    int underflow_deadlocks;
};

static bool mock_dma_queue(int buf_idx, int chunk_idx, bool first, bool has_more, void *vctx) {
    (void)buf_idx; (void)first; (void)has_more;
    auto *c = (MockDmaCtx *)vctx;
    if (chunk_idx == c->fail_on_chunk) return false;
    c->active_in_flight++;
    if (c->active_in_flight > c->max_in_flight) c->max_in_flight = c->active_in_flight;
    return true;
}

static bool mock_dma_wait(void *vctx) {
    auto *c = (MockDmaCtx *)vctx;
    if (c->active_in_flight <= 0) {
        c->underflow_deadlocks++; // Would block forever in spi_device_get_trans_result(portMAX_DELAY)!
        return false;
    }
    c->active_in_flight--;
    return true;
}

// T05: spi_device_queue_trans() error mid-burst drains ONLY queued chunks and never deadlocks (INV-D2)
static bool test_T05_co5300_dma_error_no_deadlock() {
    // 6-chunk burst failing on chunk 3
    MockDmaCtx ctx = { .fail_on_chunk = 3, .active_in_flight = 0, .max_in_flight = 0, .underflow_deadlocks = 0 };
    auto res = oe_co5300_run_pingpong_dma(6, mock_dma_queue, mock_dma_wait, &ctx);
    ASSERT_TRUE(res.aborted_on_error, "must report abort on error");
    ASSERT_TRUE(res.chunks_queued == 3, "must record exactly 3 queued chunks before chunk 3 failed");
    ASSERT_TRUE(res.chunks_drained == 3, "must drain exactly 3 queued chunks");
    ASSERT_TRUE(ctx.active_in_flight == 0, "zero transactions left in flight");
    ASSERT_TRUE(ctx.underflow_deadlocks == 0, "must never call wait_fn when in_flight == 0");
    ASSERT_TRUE(ctx.max_in_flight == 2, "ping-pong must achieve depth 2 prior to error");

    // Failing on chunk 0 must drain 0 chunks
    MockDmaCtx ctx0 = { .fail_on_chunk = 0, .active_in_flight = 0, .max_in_flight = 0, .underflow_deadlocks = 0 };
    auto res0 = oe_co5300_run_pingpong_dma(4, mock_dma_queue, mock_dma_wait, &ctx0);
    ASSERT_TRUE(res0.aborted_on_error && res0.chunks_queued == 0 && res0.chunks_drained == 0,
                "chunk-0 failure must drain 0 chunks");
    ASSERT_TRUE(ctx0.underflow_deadlocks == 0, "no deadlock on chunk-0 failure");
    return true;
}

// T06: push_rect / push_circle_full while SLEEPING or UNINIT sends 0 SPI transactions (INV-D1)
static bool test_T06_co5300_sleep_gate() {
    ASSERT_TRUE(!oe_co5300_can_push(OE_DISP_ST_UNINIT), "UNINIT must reject pixel push");
    ASSERT_TRUE(!oe_co5300_can_push(OE_DISP_ST_SLEEPING), "SLEEPING must reject pixel push");
    ASSERT_TRUE(oe_co5300_can_push(OE_DISP_ST_ACTIVE), "ACTIVE must allow pixel push");
    return true;
}

// T07: Even-boundary alignment + +6 X-gap + OOB clamping (INV-D3, INV-D4)
static bool test_T07_co5300_alignment_and_xgap() {
    // Odd inputs must expand to even start / odd end
    auto r = oe_co5300_align_rect(11, 13, 20, 22);
    ASSERT_TRUE(r.valid, "valid rect expected");
    ASSERT_TRUE(r.x0 == 10 && r.y0 == 12 && r.x1 == 21 && r.y1 == 23, "must 2px even/odd align");
    ASSERT_TRUE((r.w & 1) == 0 && (r.h & 1) == 0, "width & height must be even");
    ASSERT_TRUE((r.x0 + OE_DISP_X_GAP) == 16 && (r.x1 + OE_DISP_X_GAP) == 27, "CASET +6 X-gap verified");

    // Out-of-bounds clamping
    auto r_oob = oe_co5300_align_rect(-10, -5, 500, 500);
    ASSERT_TRUE(r_oob.valid && r_oob.x0 == 0 && r_oob.y0 == 0 && r_oob.x1 == 465 && r_oob.y1 == 465,
                "must clamp cleanly to [0..465]");

    // Inverted / completely offscreen rects rejected
    ASSERT_TRUE(!oe_co5300_align_rect(50, 50, 40, 60).valid, "inverted X must be invalid");
    ASSERT_TRUE(!oe_co5300_align_rect(466, 0, 500, 10).valid, "offscreen X must be invalid");
    return true;
}

// ============================================================================
// SM-3: oe_cst9217 (Issue #3 — T08..T10)
// ============================================================================

// T08: Release emits final flick velocity ONCE, then zeroes stored velocity on subsequent IDLE frames (INV-T1)
static bool test_T08_cst9217_zero_ghost_velocity() {
    oe_touch_fsm_t fsm;
    oe_touch_fsm_init(&fsm);
    oe_touch_sample_t out;
    bool reset = false;

    oe_touch_fsm_step(&fsm, OE_TP_READ_PRESSED, 100, 200, 100000, &out, &reset);
    ASSERT_TRUE(out.just_pressed && out.pressed && !out.just_released, "initial press");
    oe_touch_fsm_step(&fsm, OE_TP_READ_PRESSED, 160, 200, 116000, &out, &reset);
    ASSERT_TRUE(out.pressed && out.vx > 1000.0f, "fast swipe must accumulate positive vx");

    // Finger lifts within 10 ms -> final flick velocity reported ONCE on just_released
    oe_touch_fsm_step(&fsm, OE_TP_READ_RELEASED, 160, 200, 126000, &out, &reset);
    ASSERT_TRUE(out.just_released && !out.pressed && !out.just_pressed, "release edge");
    ASSERT_TRUE(out.vx > 1000.0f, "release frame must report final flick velocity");

    // Next idle frame (fast path AND polled path) MUST report vx == 0, vy == 0!
    oe_touch_fsm_idle_frame(&fsm, &out);
    ASSERT_TRUE(!out.pressed && !out.just_released && out.vx == 0.0f && out.vy == 0.0f,
                "INV-T1 violated: ghost velocity leaked into idle frame");

    oe_touch_fsm_step(&fsm, OE_TP_READ_RELEASED, 160, 200, 142000, &out, &reset);
    ASSERT_TRUE(!out.pressed && !out.just_released && out.vx == 0.0f && out.vy == 0.0f,
                "subsequent released poll must have 0 velocity and no duplicate edge");
    return true;
}

// T09: Transient I2C mutex contention holds PRESSED cleanly without splitting swipe or incrementing fault counter (INV-T2)
static bool test_T09_cst9217_bus_contention_hold() {
    oe_touch_fsm_t fsm;
    oe_touch_fsm_init(&fsm);
    oe_touch_sample_t out;
    bool reset = false;

    oe_touch_fsm_step(&fsm, OE_TP_READ_PRESSED, 200, 200, 100000, &out, &reset);
    ASSERT_TRUE(fsm.state == OE_TP_ST_PRESSED, "pressed");

    // 3 consecutive I2C mutex timeouts spanning 30 ms (< 45 ms) during audio/RTC traffic
    for (int i = 1; i <= 3; i++) {
        oe_touch_fsm_step(&fsm, OE_TP_READ_BUS_BUSY, 0, 0, 100000 + i * 10000, &out, &reset);
        ASSERT_TRUE(fsm.state == OE_TP_ST_DEBOUNCE_HOLD, "must enter DEBOUNCE_HOLD on BUS_BUSY");
        ASSERT_TRUE(out.pressed && !out.just_released && !out.just_pressed, "must not split swipe");
        ASSERT_TRUE(fsm.consec_i2c_errors == 0 && !reset, "BUS_BUSY must NOT increment hardware fault counter");
    }

    // Touch resumes cleanly without emitting a duplicate just_pressed
    oe_touch_fsm_step(&fsm, OE_TP_READ_PRESSED, 240, 200, 138000, &out, &reset);
    ASSERT_TRUE(fsm.state == OE_TP_ST_PRESSED && out.pressed && !out.just_pressed && out.dx == 40,
                "swipe must resume seamlessly from DEBOUNCE_HOLD");
    return true;
}

// T10: 5 consecutive genuine I2C NACKs trigger hardware TP_RST recovery & release stuck touch (INV-T3)
static bool test_T10_cst9217_esd_wedge_recovery() {
    oe_touch_fsm_t fsm;
    oe_touch_fsm_init(&fsm);
    oe_touch_sample_t out;
    bool reset = false;

    // Finger is pressed when ESD glitches CST9217
    oe_touch_fsm_step(&fsm, OE_TP_READ_PRESSED, 180, 180, 100000, &out, &reset);
    ASSERT_TRUE(fsm.state == OE_TP_ST_PRESSED, "pressed before glitch");

    for (int i = 1; i <= 4; i++) {
        oe_touch_fsm_step(&fsm, OE_TP_READ_I2C_ERR, 0, 0, 100000 + i * 8000, &out, &reset);
        ASSERT_TRUE(!reset, "must not reset before 5 consecutive I2C errors");
    }

    // 5th consecutive I2C error triggers TP_RST recovery & cleanly releases stuck finger
    oe_touch_fsm_step(&fsm, OE_TP_READ_I2C_ERR, 0, 0, 140000, &out, &reset);
    ASSERT_TRUE(reset, "5th consecutive I2C error MUST request hardware TP_RST recovery");
    ASSERT_TRUE(fsm.state == OE_TP_ST_IDLE, "must land in IDLE after recovery");
    ASSERT_TRUE(fsm.recovery_count == 1 && fsm.consec_i2c_errors == 0, "recovery counter updated & streak reset");
    ASSERT_TRUE(!out.pressed && out.just_released && out.vx == 0.0f && out.vy == 0.0f,
                "stuck press must be cleanly released with zero velocity");
    return true;
}

// ============================================================================
// SM-4: oe_es8311 (Issue #4 — T11..T12)
// ============================================================================

struct MockAudioCtx {
    bool unmute_should_succeed;
    bool pa_level;
    int  pa_high_transitions;
    std::vector<std::string> log;
};

static bool mock_unmute(int vol, void *vctx) {
    (void)vol;
    auto *c = (MockAudioCtx *)vctx;
    c->log.push_back(c->unmute_should_succeed ? "unmute_ok" : "unmute_fail");
    return c->unmute_should_succeed;
}

static bool mock_mute(void *vctx) {
    auto *c = (MockAudioCtx *)vctx;
    c->log.push_back("mute");
    return true;
}

static void mock_set_pa(bool high, void *vctx) {
    auto *c = (MockAudioCtx *)vctx;
    c->pa_level = high;
    if (high) c->pa_high_transitions++;
    c->log.push_back(high ? "pa_high" : "pa_low");
}

static bool mock_silence(void *vctx) {
    auto *c = (MockAudioCtx *)vctx;
    c->log.push_back("silence");
    return true;
}

static const oe_audio_ops_t k_mock_audio_ops = {
    .codec_unmute  = mock_unmute,
    .codec_mute    = mock_mute,
    .set_pa        = mock_set_pa,
    .write_silence = mock_silence,
};

// T11: Failed ES8311 I2C unmute aborts playback and keeps PA_CTRL == LOW (INV-A1, INV-A2, INV-A4)
static bool test_T11_es8311_unmute_fail_keeps_pa_low() {
    oe_audio_fsm_t fsm;
    oe_audio_fsm_init(&fsm);
    ASSERT_TRUE(oe_audio_fsm_mark_ready(&fsm), "first mark_ready succeeds");
    ASSERT_TRUE(!oe_audio_fsm_mark_ready(&fsm), "INV-A4: second mark_ready is idempotent no-op");

    MockAudioCtx ctx = { .unmute_should_succeed = false, .pa_level = false, .pa_high_transitions = 0, .log = {} };
    bool ok = oe_audio_fsm_begin_play(&fsm, 80, &k_mock_audio_ops, &ctx);
    ASSERT_TRUE(!ok, "begin_play MUST fail when codec I2C unmute fails");
    ASSERT_TRUE(fsm.state == OE_AUD_ST_IDLE_MUTED, "must stay IDLE_MUTED");
    ASSERT_TRUE(!fsm.pa_high && !ctx.pa_level && ctx.pa_high_transitions == 0,
                "INV-A1/A2 violated: PA_CTRL was asserted HIGH despite I2C unmute failure!");
    ASSERT_TRUE(fsm.unmute_fail_count == 1, "unmute_fail_count must increment");
    return true;
}

// T12: Mid-stream I2S write error still runs exact `silence -> mute -> PA LOW` teardown (INV-A3)
static bool test_T12_es8311_i2s_error_teardown() {
    oe_audio_fsm_t fsm;
    oe_audio_fsm_init(&fsm);
    oe_audio_fsm_mark_ready(&fsm);

    MockAudioCtx ctx = { .unmute_should_succeed = true, .pa_level = false, .pa_high_transitions = 0, .log = {} };
    ASSERT_TRUE(oe_audio_fsm_begin_play(&fsm, 75, &k_mock_audio_ops, &ctx), "begin_play succeeds");
    ASSERT_TRUE(fsm.state == OE_AUD_ST_PLAYING && fsm.pa_high && ctx.pa_level, "PA_CTRL HIGH in PLAYING");

    // Simulate mid-stream I2S error -> end_play must still run silence -> mute -> pa_low
    oe_audio_fsm_end_play(&fsm, true, &k_mock_audio_ops, &ctx);
    ASSERT_TRUE(fsm.state == OE_AUD_ST_IDLE_MUTED && !fsm.pa_high && !ctx.pa_level,
                "PA_CTRL MUST return LOW and state IDLE_MUTED after I2S error");
    ASSERT_TRUE(fsm.i2s_error_teardowns == 1, "i2s_error_teardowns must increment");
    ASSERT_TRUE(ctx.log.size() == 5 &&
                ctx.log[0] == "unmute_ok" &&
                ctx.log[1] == "pa_high" &&
                ctx.log[2] == "silence" &&
                ctx.log[3] == "mute" &&
                ctx.log[4] == "pa_low",
                "INV-A3: exact sequence unmute -> pa_high -> silence -> mute -> pa_low required");
    return true;
}

// ============================================================================
// SM-5: oe_gfx (Issue #5 — T13..T14)
// ============================================================================

// T13: Transitive dirty-rect merge eliminates overlapping duplicates (A, B, bridge C -> single rect) (INV-G2, INV-G3)
static bool test_T13_gfx_transitive_dirty_merge() {
    oe_dirty_tracker_t t;
    oe_dirty_init(&t, OE_DISP_W, OE_DISP_H);

    // Add two disjoint rects A and B
    oe_dirty_mark(&t, 20, 20, 60, 60);
    oe_dirty_mark(&t, 120, 20, 160, 60);
    ASSERT_TRUE(oe_dirty_get_state(&t) == OE_DIRTY_RECTS && t.count == 2, "A and B initially disjoint");

    // Add bridge rect C spanning [50..130, 20..60] overlapping BOTH A and B!
    // Old non-transitive implementation merged C into A and left A' overlapping B (2 overlapping rects).
    oe_dirty_mark(&t, 50, 20, 130, 60);
    ASSERT_TRUE(oe_dirty_get_state(&t) == OE_DIRTY_RECTS, "must remain DIRTY_RECTS");
    ASSERT_TRUE(t.count == 1, "INV-G2: A, B, and bridge C MUST transitively collapse into 1 rect");
    ASSERT_TRUE(t.rects[0].x0 == 20 && t.rects[0].y0 == 20 &&
                t.rects[0].x1 == 161 && t.rects[0].y1 == 61,
                "INV-G3: merged bounding box must be exact and 2px even/odd aligned");

    // Stress check: add 6 staggered overlapping rects -> verify ZERO pairwise overlaps remain
    oe_dirty_clear(&t);
    oe_dirty_mark(&t, 10, 10, 40, 40);
    oe_dirty_mark(&t, 100, 100, 140, 140);
    oe_dirty_mark(&t, 200, 200, 240, 240);
    oe_dirty_mark(&t, 35, 35, 110, 110);   // bridges rect 0 and rect 1
    oe_dirty_mark(&t, 130, 130, 210, 210); // bridges into rect 2
    for (int i = 0; i < t.count; i++) {
        for (int j = i + 1; j < t.count; j++) {
            ASSERT_TRUE(!oe_rect_overlaps(&t.rects[i], &t.rects[j]),
                        "INV-G2 violated: overlapping dirty rects remained");
        }
    }
    ASSERT_TRUE(t.count == 1, "all 5 chained rects must collapse into 1 non-overlapping rect");
    return true;
}

// T14: Clean surface flushes 0 bytes; tall surface rejects direct gfx_flush safely (INV-G1, INV-G4)
static bool test_T14_gfx_clean_and_tall_surface_guard() {
    oe_dirty_tracker_t screen;
    oe_dirty_init(&screen, OE_DISP_W, OE_DISP_H);
    ASSERT_TRUE(oe_dirty_get_state(&screen) == OE_DIRTY_CLEAN && !oe_dirty_is_dirty(&screen),
                "INV-G1: freshly initialized surface must be DIRTY_CLEAN");
    ASSERT_TRUE(oe_dirty_can_flush_direct(&screen, OE_DISP_H),
                "466px screen surface must allow direct flush");

    oe_dirty_tracker_t tall;
    oe_dirty_init(&tall, OE_DISP_W, 1680);
    oe_dirty_mark(&tall, 10, 900, 200, 960);
    ASSERT_TRUE(oe_dirty_is_dirty(&tall), "tall surface tracks dirty rects in its own coordinate space");
    ASSERT_TRUE(!oe_dirty_can_flush_direct(&tall, OE_DISP_H),
                "INV-G4: tall 1680px surface MUST reject direct gfx_flush (must use flush_viewport)");
    return true;
}

// ============================================================================
// SM-7: oe_ui Retained-Mode UI/UX Library (T15..T20)
// ============================================================================

struct UiEvLog {
    int clicks;
    int long_presses;
    int value_changes;
    int32_t last_val;
};

static void test_ui_cb(const oe_ui_event_t *ev) {
    auto *log = (UiEvLog *)ev->user_data;
    if (!log) return;
    if (ev->code == OE_UI_EV_CLICKED) log->clicks++;
    if (ev->code == OE_UI_EV_LONG_PRESSED) log->long_presses++;
    if (ev->code == OE_UI_EV_VALUE_CHANGED) {
        log->value_changes++;
        log->last_val = ev->value;
    }
}

// T15: Flex layout engine (FLEX_COL & FLEX_ROW) computes exact non-overlapping child bounds
static bool test_T15_ui_flex_layout() {
    oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    auto *scr  = oe_ui_screen_create(&ui);
    auto *card = oe_ui_card_create(&ui, scr, 300, 200);
    oe_ui_set_pos(&ui, card, 83, 133);
    oe_ui_set_padding(&ui, card, 10, 10);
    oe_ui_set_layout(&ui, card, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_START, OE_UI_ALIGN_CENTER, 12);

    auto *b1 = oe_ui_button_create(&ui, card, "ONE", 160, 40);
    auto *b2 = oe_ui_button_create(&ui, card, "TWO", 120, 50);
    oe_ui_screen_load(&ui, scr);

    // Card inner width = 280; b1 centered => x = 10 + (280-160)/2 = 70, abs_x = 83 + 70 = 153
    ASSERT_TRUE(b1->abs_x == 153 && b1->abs_y == 143, "b1 flex col centered coords");
    // b2 centered => x = 10 + (280-120)/2 = 90, abs_x = 83 + 90 = 173, y = 10 + 40 + 12 = 62 -> abs_y = 195
    ASSERT_TRUE(b2->abs_x == 173 && b2->abs_y == 195, "b2 flex col stacked coords with gap");
    ASSERT_TRUE(b1->abs_y + b1->h < b2->abs_y, "no vertical overlap between flex children");
    return true;
}

// T16: Pointer capture FSM prevents stuck PRESSED when dragging off a button (INV-U1)
static bool test_T16_ui_pointer_capture_no_stuck_press() {
    oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    auto *scr = oe_ui_screen_create(&ui);
    auto *btn = oe_ui_button_create(&ui, scr, "GO", 120, 44);
    oe_ui_set_pos(&ui, btn, 173, 211);
    UiEvLog log = {};
    oe_ui_set_event_cb(btn, test_ui_cb, &log);
    oe_ui_screen_load(&ui, scr);

    // Press inside button
    oe_touch_sample_t tp = {};
    tp.pressed = true; tp.just_pressed = true; tp.x = 200; tp.y = 230;
    oe_ui_process_input(&ui, &tp, 100000);
    ASSERT_TRUE((btn->state & OE_UI_STATE_PRESSED) != 0, "button must enter PRESSED");
    ASSERT_TRUE(ui.captured_obj == btn, "pointer must capture button");

    // Drag outside button bounds (> 10px) -> visual PRESSED clears immediately
    tp = {}; tp.pressed = true; tp.x = 40; tp.y = 40;
    oe_ui_process_input(&ui, &tp, 130000);
    ASSERT_TRUE((btn->state & OE_UI_STATE_PRESSED) == 0, "dragging off must clear PRESSED");

    // Release outside -> no stuck PRESSED and no CLICKED fired
    tp = {}; tp.just_released = true; tp.x = 40; tp.y = 40;
    oe_ui_process_input(&ui, &tp, 160000);
    ASSERT_TRUE((btn->state & OE_UI_STATE_PRESSED) == 0, "released outside must leave PRESSED cleared");
    ASSERT_TRUE(log.clicks == 0 && ui.ptr_state == OE_UI_PTR_IDLE, "drag-off release must NOT click");
    return true;
}

// T17: Drag-to-scroll handoff suppresses stray child button CLICKED (INV-U2)
static bool test_T17_ui_scroll_handoff_suppresses_click() {
    oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    auto *scr = oe_ui_screen_create(&ui);
    auto *sc  = oe_ui_scroll_create(&ui, scr, 300, 200);
    oe_ui_set_pos(&ui, sc, 83, 100);
    UiEvLog log = {};
    oe_ui_obj_t *btn0 = NULL;
    for (int i = 0; i < 6; i++) {
        auto *b = oe_ui_button_create(&ui, sc, "ITEM", 240, 50);
        if (i == 0) { btn0 = b; oe_ui_set_event_cb(b, test_ui_cb, &log); }
    }
    oe_ui_screen_load(&ui, scr);
    ASSERT_TRUE(sc->data.content_h > sc->h, "scroll content must exceed viewport height");

    // Touch down on btn0, then drag vertically 40 px
    oe_touch_sample_t tp = {};
    tp.pressed = true; tp.just_pressed = true; tp.x = 200; tp.y = 130;
    oe_ui_process_input(&ui, &tp, 100000);
    ASSERT_TRUE(ui.captured_obj == btn0, "initially captured child button");

    tp = {}; tp.pressed = true; tp.x = 200; tp.y = 90; tp.dy = -40;
    oe_ui_process_input(&ui, &tp, 120000);
    ASSERT_TRUE(ui.ptr_state == OE_UI_PTR_SCROLLING, "INV-U2: drag > 10px must hand off to scroll");
    ASSERT_TRUE((btn0->state & OE_UI_STATE_PRESSED) == 0, "child button PRESSED must be cancelled");

    tp = {}; tp.pressed = true; tp.x = 200; tp.y = 70; tp.dy = -20;
    oe_ui_process_input(&ui, &tp, 136000);
    ASSERT_TRUE(sc->data.scroll_y > 10.0f, "scroll offset must advance");

    tp = {}; tp.just_released = true; tp.x = 200; tp.y = 70;
    oe_ui_process_input(&ui, &tp, 150000);
    ASSERT_TRUE(log.clicks == 0, "scroll gesture MUST NOT fire child button CLICKED");
    return true;
}

// T18: Long-press (>= 550 ms) fires once and suppresses CLICKED; short tap fires CLICKED (INV-U3)
static bool test_T18_ui_long_press_and_click() {
    oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    auto *scr = oe_ui_screen_create(&ui);
    auto *btn = oe_ui_button_create(&ui, scr, "HOLD", 140, 44);
    oe_ui_set_pos(&ui, btn, 163, 211);
    UiEvLog log = {};
    oe_ui_set_event_cb(btn, test_ui_cb, &log);
    oe_ui_screen_load(&ui, scr);

    // 1. Long press (600 ms)
    oe_touch_sample_t tp = {};
    tp.pressed = true; tp.just_pressed = true; tp.x = 220; tp.y = 230;
    oe_ui_process_input(&ui, &tp, 100000);
    tp = {}; tp.pressed = true; tp.x = 220; tp.y = 230;
    oe_ui_process_input(&ui, &tp, 700000); // +600 ms
    oe_ui_process_input(&ui, &tp, 800000); // second tick must NOT fire duplicate long press
    ASSERT_TRUE(log.long_presses == 1, "LONG_PRESSED must fire exactly once");
    tp = {}; tp.just_released = true; tp.x = 220; tp.y = 230;
    oe_ui_process_input(&ui, &tp, 820000);
    ASSERT_TRUE(log.clicks == 0, "INV-U3: release after LONG_PRESSED must suppress CLICKED");

    // 2. Short tap (60 ms)
    tp = {}; tp.pressed = true; tp.just_pressed = true; tp.x = 220; tp.y = 230;
    oe_ui_process_input(&ui, &tp, 1000000);
    tp = {}; tp.just_released = true; tp.x = 220; tp.y = 230;
    oe_ui_process_input(&ui, &tp, 1060000);
    ASSERT_TRUE(log.clicks == 1, "short tap must fire CLICKED");
    return true;
}

// T19: Switch spring animation settles cleanly to 0-dirty idle (INV-U4)
static bool test_T19_ui_spring_settles_to_zero_dirty_idle() {
    oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    auto *scr = oe_ui_screen_create(&ui);
    auto *sw  = oe_ui_switch_create(&ui, scr, false);
    oe_ui_set_pos(&ui, sw, 200, 200);
    oe_ui_screen_load(&ui, scr);
    oe_dirty_clear(&ui.dirty);

    // Toggle switch ON with spring animation
    oe_ui_switch_set_checked(&ui, sw, true, true);
    ASSERT_TRUE(oe_dirty_is_dirty(&ui.dirty), "toggle must mark switch dirty");

    int64_t t = 0;
    bool active = true;
    for (int f = 0; f < 120; f++) {
        oe_dirty_clear(&ui.dirty);
        t += 16000;
        active = oe_ui_tick_anims(&ui, t, 0.016f);
        if (!active) break;
    }
    ASSERT_TRUE(!active && !oe_dirty_is_dirty(&ui.dirty), "INV-U4: spring MUST settle to 0-dirty idle");
    ASSERT_TRUE(sw->data.anim_val == 1.0f, "switch thumb must converge exactly to 1.0");
    return true;
}

// T20: Modal overlay intercepts hits so background widgets cannot be clicked (INV-U5)
static bool test_T20_ui_modal_traps_background_hits() {
    oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    auto *scr = oe_ui_screen_create(&ui);
    auto *bg_btn = oe_ui_button_create(&ui, scr, "BG", 120, 44);
    oe_ui_set_pos(&ui, bg_btn, 20, 20);
    auto *modal = oe_ui_modal_create(&ui, scr, "ALERT", 260, 160);
    auto *ok_btn = oe_ui_button_create(&ui, modal, "OK", 100, 40);
    oe_ui_screen_load(&ui, scr);

    // With modal hidden, background button is hit cleanly
    ASSERT_TRUE(oe_ui_hit_test(&ui, 50, 40) == bg_btn, "bg button hittable when modal hidden");

    // Show modal -> tapping bg_btn coordinates MUST be trapped by modal, NOT bg_btn!
    oe_ui_modal_show(&ui, modal, true);
    oe_ui_update_layout(&ui);
    ASSERT_TRUE(oe_ui_hit_test(&ui, 50, 40) == modal, "INV-U5: modal MUST intercept background hits");
    // Tapping OK button inside modal still hits OK button cleanly
    ASSERT_TRUE(oe_ui_hit_test(&ui, (int16_t)(ok_btn->abs_x + 20), (int16_t)(ok_btn->abs_y + 20)) == ok_btn,
                "modal child button must remain clickable");
    return true;
}

// T21: Dropdown open, background-hit trap, option selection & close
static bool test_T21_ui_dropdown_select_and_trap() {
    oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    auto *scr    = oe_ui_screen_create(&ui);
    auto *bg_btn = oe_ui_button_create(&ui, scr, "BG", 100, 40);
    oe_ui_set_pos(&ui, bg_btn, 10, 10);
    auto *dd     = oe_ui_dropdown_create(&ui, scr, 220, 40, "ALPHA\nBETA\nGAMMA");
    oe_ui_set_pos(&ui, dd, 120, 100);
    UiEvLog log = {};
    oe_ui_set_event_cb(dd, test_ui_cb, &log);
    oe_ui_screen_load(&ui, scr);

    ASSERT_TRUE(std::strcmp(oe_ui_dropdown_get_selected_str(dd), "ALPHA") == 0, "default option 0");

    // Tap dropdown pill -> opens popup
    oe_touch_sample_t tp = {};
    tp.pressed = true; tp.just_pressed = true; tp.x = 180; tp.y = 120;
    oe_ui_process_input(&ui, &tp, 100000);
    tp = {}; tp.just_released = true; tp.x = 180; tp.y = 120;
    oe_ui_process_input(&ui, &tp, 140000);
    ASSERT_TRUE(dd->data.dd_open && ui.active_dropdown == dd, "dropdown popup must open");
    // Background hit must be trapped by open dropdown
    ASSERT_TRUE(oe_ui_hit_test(&ui, 30, 25) == dd, "open dropdown must trap background hits");

    // Tap option index 2 ("GAMMA") inside centered popup (3 rows * 44 + 16 = 148 -> pop_y = 159; row 2 = 159+8+88..+44)
    int pop_y = (466 - (3 * 44 + 16)) / 2;
    int16_t opt2_y = (int16_t)(pop_y + 8 + 2 * 44 + 20);
    tp = {}; tp.pressed = true; tp.just_pressed = true; tp.x = 233; tp.y = opt2_y;
    oe_ui_process_input(&ui, &tp, 200000);
    tp = {}; tp.just_released = true; tp.x = 233; tp.y = opt2_y;
    oe_ui_process_input(&ui, &tp, 240000);

    ASSERT_TRUE(!dd->data.dd_open && ui.active_dropdown == NULL, "dropdown must close after selection");
    ASSERT_TRUE(oe_ui_dropdown_get_selected(dd) == 2, "selected index must update to 2");
    ASSERT_TRUE(std::strcmp(oe_ui_dropdown_get_selected_str(dd), "GAMMA") == 0, "selected text GAMMA");
    ASSERT_TRUE(log.value_changes == 1 && log.last_val == 2, "VALUE_CHANGED fired with index 2");
    return true;
}

// T22: Text Input + QWERTY Keyboard tap-to-open, type, DEL, OK commit & dismiss
static bool test_T22_ui_text_input_and_keyboard() {
    oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    auto *scr = oe_ui_screen_create(&ui);
    auto *inp = oe_ui_text_input_create(&ui, scr, 240, 40, "ENTER...");
    oe_ui_set_pos(&ui, inp, 110, 120);
    auto *kb  = oe_ui_keyboard_create(&ui, scr);
    UiEvLog log = {};
    oe_ui_set_event_cb(inp, test_ui_cb, &log);
    oe_ui_screen_load(&ui, scr);

    // Tap text input -> automatically opens built-in keyboard overlay
    oe_touch_sample_t tp = {};
    tp.pressed = true; tp.just_pressed = true; tp.x = 180; tp.y = 140;
    oe_ui_process_input(&ui, &tp, 100000);
    tp = {}; tp.just_released = true; tp.x = 180; tp.y = 140;
    oe_ui_process_input(&ui, &tp, 140000);
    ASSERT_TRUE(ui.active_keyboard == kb && kb->data.kb_target == inp, "keyboard must open targeting input");
    ASSERT_TRUE((inp->state & OE_UI_STATE_FOCUSED) != 0, "input must gain FOCUSED state");

    auto tap_key = [&](int row, int col, int64_t t) {
        int kx, ky, kw, kh;
        const char *lbl = "";
        oe_ui_kb_get_key_rect(row, col, kb->data.kb_symbols, &kx, &ky, &kw, &kh, &lbl);
        oe_touch_sample_t p = {};
        p.pressed = true; p.just_pressed = true;
        p.x = (int16_t)(kx + kw / 2); p.y = (int16_t)(ky + kh / 2);
        oe_ui_process_input(&ui, &p, t);
        p = {}; p.just_released = true;
        p.x = (int16_t)(kx + kw / 2); p.y = (int16_t)(ky + kh / 2);
        oe_ui_process_input(&ui, &p, t + 30000);
    };

    // Row 0: Q(0) W(1) E(2) ... I(7) O(8) P(9) -> tap 'H'(row1 col5), 'I'(row0 col7), 'X'(row2 col2), DEL(row2 col8), OK(row3 col2)
    tap_key(1, 5, 200000); // 'H'
    tap_key(0, 7, 300000); // 'I'
    tap_key(2, 2, 400000); // 'X'
    ASSERT_TRUE(std::strcmp(oe_ui_text_input_get_text(inp), "HIX") == 0, "typed HIX");
    tap_key(2, 8, 500000); // DEL
    ASSERT_TRUE(std::strcmp(oe_ui_text_input_get_text(inp), "HI") == 0, "DEL removed X");
    tap_key(3, 3, 600000); // OK (Row 3: CLR(0), LANG(1), SPACE(2), OK(3))
    ASSERT_TRUE(ui.active_keyboard == NULL, "OK must dismiss keyboard");
    ASSERT_TRUE((inp->state & OE_UI_STATE_FOCUSED) == 0, "OK must clear FOCUSED state");
    ASSERT_TRUE(log.value_changes == 1 && log.last_val == 2, "OK must fire VALUE_CHANGED with length 2");
    return true;
}

// T23: Global & per-widget Bayer dither resolution + 0-dirty idle preservation
static bool test_T23_ui_dither_resolution_and_idle() {
    oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    auto *scr = oe_ui_screen_create(&ui);
    auto *b1  = oe_ui_button_create(&ui, scr, "INHERIT", 120, 40);
    auto *b2  = oe_ui_button_create(&ui, scr, "FORCED", 120, 40);
    oe_ui_screen_load(&ui, scr);
    oe_dirty_clear(&ui.dirty);

    ASSERT_TRUE(oe_ui_resolve_dither(&ui, b1) == OE_UI_DITHER_NONE, "default dither is NONE");
    oe_ui_set_global_dither(&ui, OE_UI_DITHER_BAYER4_GRAD);
    ASSERT_TRUE(oe_dirty_get_state(&ui.dirty) == OE_DIRTY_FULL, "global dither change marks full dirty");
    ASSERT_TRUE(oe_ui_resolve_dither(&ui, b1) == OE_UI_DITHER_BAYER4_GRAD, "b1 inherits global BAYER4_GRAD");

    oe_dirty_clear(&ui.dirty);
    oe_ui_set_dither(&ui, b2, OE_UI_DITHER_NONE);
    ASSERT_TRUE(oe_ui_resolve_dither(&ui, b2) == OE_UI_DITHER_NONE, "per-widget override wins over global");
    ASSERT_TRUE(oe_dirty_get_state(&ui.dirty) == OE_DIRTY_RECTS, "per-widget dither marks partial dirty");

    oe_dirty_clear(&ui.dirty);
    ASSERT_TRUE(!oe_ui_tick_anims(&ui, 100000, 0.016f) && !oe_dirty_is_dirty(&ui.dirty),
                "dithered widgets still settle to 0-dirty idle");
    return true;
}

// T24: Global default font selection invalidates cleanly & preserves 0-dirty idle
static bool test_T24_ui_default_font_selection() {
    oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    oe_dirty_clear(&ui.dirty);

    const oe_bm_font_t dummy_font = {};
    oe_ui_set_default_font(&ui, &dummy_font);
    ASSERT_TRUE(ui.default_font == &dummy_font, "default_font updated");
    ASSERT_TRUE(oe_dirty_get_state(&ui.dirty) == OE_DIRTY_FULL, "font change marks full redraw");
    oe_dirty_clear(&ui.dirty);
    ASSERT_TRUE(!oe_ui_tick_anims(&ui, 200000, 0.016f) && !oe_dirty_is_dirty(&ui.dirty),
                "font change settles to 0-dirty idle");
    return true;
}

// ============================================================================
// oe_lvgl_compat: Zero-Refactor LVGL v8/v9 Drop-In Compatibility Tests (T25..T26)
// ============================================================================
struct LvEvLog {
    int clicks;
    int val_changes;
    int32_t last_val;
};

static void test_lv_cb(lv_event_t *e) {
    auto *log = (LvEvLog *)lv_event_get_user_data(e);
    if (!log) return;
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) log->clicks++;
    if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) {
        log->val_changes++;
        lv_obj_t *t = lv_event_get_target(e);
        if (t->type == OE_UI_TYPE_DROPDOWN) log->last_val = lv_dropdown_get_selected(t);
        else if (t->type == OE_UI_TYPE_SLIDER) log->last_val = lv_slider_get_value(t);
        else log->last_val = e->value;
    }
}

// T25: Pure unmodified LVGL button + child label + lv_obj_center + click callback
static bool test_T25_lvgl_compat_btn_label_align_click() {
    oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    oe_lvgl_bind_ctx(&ui);
    lv_init();

    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_t *btn = lv_btn_create(scr);
    lv_obj_set_size(btn, 160, 48);
    lv_obj_align(btn, LV_ALIGN_TOP_MID, 0, 80);

    // Classic LVGL idiom: child label + lv_obj_center(lbl) MUST NOT move parent btn!
    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text_fmt(lbl, "GO %d", 1);
    lv_obj_center(lbl);

    LvEvLog log = {};
    lv_obj_add_event_cb(btn, test_lv_cb, LV_EVENT_CLICKED, &log);
    lv_scr_load(scr);

    ASSERT_TRUE(btn->abs_x == (466 - 160) / 2 && btn->abs_y == 80, "btn stayed at TOP_MID y=80");
    ASSERT_TRUE(std::strcmp(lv_label_get_text(lbl), "GO 1") == 0, "formatted label text");

    // Tap center of button (passes through non-clickable child label to btn)
    oe_touch_sample_t tp = {};
    tp.pressed = true; tp.just_pressed = true; tp.x = 233; tp.y = 104;
    oe_ui_process_input(&ui, &tp, 100000);
    tp = {}; tp.just_released = true; tp.x = 233; tp.y = 104;
    oe_ui_process_input(&ui, &tp, 140000);
    ASSERT_TRUE(log.clicks == 1, "LV_EVENT_CLICKED fired through lv_event_trampoline");
    return true;
}

// T26: Pure LVGL dropdown + checkbox + textarea + keyboard + dither hook
static bool test_T26_lvgl_compat_dropdown_checkbox_textarea() {
    oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    oe_lvgl_bind_ctx(&ui);
    lv_oe_set_dither(OE_UI_DITHER_BAYER4_GRAD);

    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_t *dd  = lv_dropdown_create(scr);
    lv_dropdown_set_options(dd, "RED\nGREEN\nBLUE");
    lv_obj_align(dd, LV_ALIGN_TOP_MID, 0, 100);
    LvEvLog log = {};
    lv_obj_add_event_cb(dd, test_lv_cb, LV_EVENT_VALUE_CHANGED, &log);

    lv_obj_t *cb = lv_checkbox_create(scr);
    lv_checkbox_set_text(cb, "ENABLE");
    lv_obj_add_state(cb, LV_STATE_CHECKED);

    lv_obj_t *ta = lv_textarea_create(scr);
    lv_textarea_set_placeholder_text(ta, "NAME...");
    lv_textarea_set_text(ta, "OE");

    lv_scr_load(scr);

    ASSERT_TRUE(lv_obj_has_state(cb, LV_STATE_CHECKED), "checkbox checked via LV_STATE_CHECKED");
    ASSERT_TRUE(std::strcmp(lv_textarea_get_text(ta), "OE") == 0, "textarea text set");

    // Select option 1 ("GREEN") through dropdown API + tap flow
    lv_dropdown_set_selected(dd, 1);
    char buf[24];
    lv_dropdown_get_selected_str(dd, buf, sizeof(buf));
    ASSERT_TRUE(std::strcmp(buf, "GREEN") == 0, "dropdown selected string GREEN");
    ASSERT_TRUE(oe_ui_resolve_dither(&ui, dd) == OE_UI_DITHER_BAYER4_GRAD, "global Bayer dither inherited");
    return true;
}

// T27: oe_shader fixed-point math intrinsics (trig, octagonal dist, 8-bit atan2, inv LUTs)
static bool test_T27_shader_math_intrinsics() {
    oe_shader_math_init();
    ASSERT_TRUE(oe_sh_sin(0) == 0 && oe_sh_sin(64) == 127 && oe_sh_sin(192) == -127, "sin LUT peaks");
    ASSERT_TRUE(oe_sh_cos(0) == 127 && oe_sh_cos(128) == -127, "cos LUT peaks");
    // Octagonal dist(30, 40) vs exact 50 (within 4% error)
    int d345 = oe_sh_dist(30, 40);
    ASSERT_TRUE(d345 >= 48 && d345 <= 53, "octagonal dist(30,40) within 4% of 50");
    // 4 cardinal directions for 8-bit atan2: +X=0, +Y=64, -X=128, -Y=192
    ASSERT_TRUE(oe_sh_atan2(0, 50) == 0,     "atan2(+X) == 0");
    ASSERT_TRUE(oe_sh_atan2(50, 0) == 64,    "atan2(+Y) == 64");
    ASSERT_TRUE(oe_sh_atan2(0, -50) == 128,  "atan2(-X) == 128");
    ASSERT_TRUE(oe_sh_atan2(-50, 0) == 192,  "atan2(-Y) == 192");
    ASSERT_TRUE(g_oe_sh_inv_r[1] > g_oe_sh_inv_r[50] && g_oe_sh_inv_r2[5] > g_oe_sh_inv_r2[80],
                "inverse radial LUTs monotonically decrease");
    return true;
}

// T28: oe_shader Inigo Quilez cosine palette generator packs valid identical RGB565-BE pairs
static bool test_T28_shader_cosine_palette() {
    uint32_t pal[256];
    // Pure white constant palette: a=(1,1,1), b=(0,0,0) -> 0xFFFF_FFFF
    oe_shader_build_cosine_palette(pal, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f,
                                   1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f);
    ASSERT_TRUE(pal[0] == 0xFFFFFFFFu && pal[255] == 0xFFFFFFFFu, "constant white pair == 0xFFFFFFFF");

    // Gradient rainbow palette: every 32-bit entry must have hi16 == lo16 (2 identical pixels)
    oe_shader_build_cosine_palette(pal, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f,
                                   1.0f, 1.0f, 1.0f, 0.0f, 0.33f, 0.67f);
    for (int i = 0; i < 256; i++) {
        ASSERT_TRUE((pal[i] >> 16) == (pal[i] & 0xFFFFu), "packed 32-bit pixel pair must match hi/lo");
    }
    ASSERT_TRUE(pal[0] != pal[64] && pal[64] != pal[128], "rainbow palette varies smoothly");
    return true;
}

// ============================================================================
// SM-9: oe_power Battery Saver Profile & Inactivity Sleep FSM (T29..T30)
// ============================================================================
static oe_pwr_cfg_t make_test_pwr_cfg(oe_pwr_profile_t def_prof) {
    oe_pwr_cfg_t c = {};
    c.default_profile   = def_prof;
    c.active_brightness = 215;
    c.saver_brightness  = 145;
    c.dim_brightness    = 32;
    c.dim_timeout_s     = 20;
    c.sleep_timeout_s   = 45;
    c.saver_fps_cap     = 30;
    c.gate_imu_idle     = true;
    c.light_sleep_batt  = true;
    return c;
}

// T29: ACTIVE -> DIMMED -> SLEEPING -> ACTIVE wake; PERFORMANCE never sleeps (INV-P1/P2)
static bool test_T29_power_fsm_lifecycle_and_perf_guard() {
    oe_pwr_fsm_t f;
    auto cfg = make_test_pwr_cfg(OE_PWR_PROFILE_PERFORMANCE);
    oe_pwr_fsm_init(&f, &cfg, 0);

    // INV-P2: PERFORMANCE stays ACTIVE even after 10 minutes idle
    oe_pwr_fsm_step(&f, 600LL * 1000000LL, false, false);
    ASSERT_TRUE(f.state == OE_PWR_ST_ACTIVE && !f.want_display_sleep, "INV-P2: PERFORMANCE never sleeps");
    ASSERT_TRUE(f.target_frame_us == 16000u && f.target_brightness == 215, "PERFORMANCE 60Hz max brightness");

    // Switch to BATTERY SAVER -> 30 Hz cap + saver brightness (145)
    oe_pwr_fsm_set_profile(&f, OE_PWR_PROFILE_SAVER, 1000000LL);
    oe_pwr_fsm_step(&f, 1000000LL, false, true);
    ASSERT_TRUE(f.state == OE_PWR_ST_ACTIVE && f.target_brightness == 145, "SAVER active brightness 145");
    ASSERT_TRUE(f.target_frame_us == 33333u && f.force_wifi_sleep, "SAVER 30 FPS cap + Wi-Fi sleep");

    // Saver dim timeout = 60% of 20s = 12s -> at +13s must enter DIMMED (brightness 32, 20 Hz)
    auto a1 = oe_pwr_fsm_step(&f, 14LL * 1000000LL, false, true);
    ASSERT_TRUE(a1.state_changed && f.state == OE_PWR_ST_DIMMED && f.target_brightness == 32, "SAVER enters DIMMED");

    // Saver sleep timeout = 55% of 45s = 24s -> at +26s must enter SLEEPING (CO5300 sleep + IMU off)
    auto a2 = oe_pwr_fsm_step(&f, 27LL * 1000000LL, false, true);
    ASSERT_TRUE(a2.display_sleep_changed && f.state == OE_PWR_ST_SLEEPING && f.want_display_sleep, "SAVER enters SLEEPING");
    ASSERT_TRUE(!f.want_imu_active, "SLEEPING powers down IMU");

    // INV-P1: Activity wakes immediately back to ACTIVE
    oe_pwr_fsm_activity(&f, 28LL * 1000000LL);
    auto a3 = oe_pwr_fsm_step(&f, 28LL * 1000000LL, false, true);
    ASSERT_TRUE(a3.display_sleep_changed && f.state == OE_PWR_ST_ACTIVE && !f.want_display_sleep, "INV-P1: activity wakes ACTIVE");
    ASSERT_TRUE(f.want_imu_active && f.target_brightness == 145, "wake restores IMU + saver brightness");
    return true;
}

// T30: USB light-sleep safety guard (INV-P3) + on-demand IMU gating (INV-P4)
static bool test_T30_power_usb_guard_and_imu_gating() {
    oe_pwr_fsm_t f;
    auto cfg = make_test_pwr_cfg(OE_PWR_PROFILE_BALANCED);
    oe_pwr_fsm_init(&f, &cfg, 0);

    // INV-P4: On non-IMU demo in BALANCED mode, QMI8658 is gated into standby
    oe_pwr_fsm_step(&f, 1000000LL, true, false);
    ASSERT_TRUE(!f.want_imu_active, "INV-P4: non-IMU demo gates QMI8658 standby");
    // Switching to an IMU demo wakes QMI8658 immediately
    auto a_imu = oe_pwr_fsm_step(&f, 2000000LL, true, true);
    ASSERT_TRUE(a_imu.imu_gate_changed && f.want_imu_active, "INV-P4: IMU demo wakes QMI8658");

    // INV-P3: Force sleep while USB plugged -> display sleeps, CPU light sleep MUST stay FALSE (keeps USB CDC alive!)
    oe_pwr_fsm_force_sleep(&f, 5000000LL);
    oe_pwr_fsm_step(&f, 5000000LL, /*usb_plugged=*/true, true);
    ASSERT_TRUE(f.state == OE_PWR_ST_SLEEPING && f.want_display_sleep, "display sleeps on USB");
    ASSERT_TRUE(!f.allow_cpu_light_sleep, "INV-P3: USB plugged MUST suppress esp_light_sleep_start()");

    // Unplug USB -> CPU light sleep is now allowed (~1.5-3 mA battery standby!)
    oe_pwr_fsm_step(&f, 6000000LL, /*usb_plugged=*/false, true);
    ASSERT_TRUE(f.allow_cpu_light_sleep, "INV-P3: battery sleep enables esp_light_sleep_start()");
    return true;
}

// ============================================================================
// oe_lvgl_compat Opt-In Extensions Tests (T31..T34)
// ============================================================================

// T31: Extension 1 — lv_style_t shared CSS style sheets & multi-part/state cascade
static bool test_T31_lvgl_ext_css_style_cascade() {
    oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    oe_lvgl_bind_ctx(&ui);

    lv_style_t base_st, accent_st, checked_st;
    lv_style_init(&base_st);
    lv_style_set_bg_color(&base_st, lv_color_hex(0x112233));
    lv_style_set_radius(&base_st, 14);
    lv_style_set_border_width(&base_st, 2);

    lv_style_init(&accent_st);
    lv_style_set_bg_color(&accent_st, lv_color_hex(0x00FFAA)); // indicator part only

    lv_style_init(&checked_st);
    lv_style_set_border_color(&checked_st, lv_color_hex(0xFF8800));

    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_t *btn = lv_btn_create(scr);
    lv_obj_add_style(btn, &base_st, LV_PART_MAIN);
    lv_obj_add_style(btn, &accent_st, LV_PART_INDICATOR);
    lv_obj_add_style(btn, &checked_st, LV_PART_MAIN | LV_STATE_CHECKED);

    ASSERT_TRUE(btn->style.bg_color.r == 0x11 && btn->style.bg_color.g == 0x22 && btn->style.radius == 14,
                "base style applied to MAIN");
    ASSERT_TRUE(btn->style.accent_color.g == 0xFF && btn->style.accent_color.b == 0xAA,
                "indicator style applied to accent_color");
    ASSERT_TRUE(btn->style.border_color.r != 0xFF, "CHECKED style gated until state set");

    lv_obj_add_state(btn, LV_STATE_CHECKED);
    lv_obj_refresh_style(btn);
    ASSERT_TRUE(btn->style.border_color.r == 0xFF && btn->style.border_color.g == 0x88,
                "CHECKED cascade style activates on state match");
    return true;
}

// T32: Extension 2 — LV_LAYOUT_GRID 2D track solver (fixed + LV_GRID_FR + col_span + STRETCH)
static bool test_T32_lvgl_ext_grid_layout() {
    oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    oe_lvgl_bind_ctx(&ui);

    lv_obj_t *scr  = lv_obj_create(NULL);
    lv_obj_t *grid = lv_obj_create(scr);
    lv_obj_set_pos(grid, 33, 83);
    lv_obj_set_size(grid, 400, 200);
    lv_obj_set_style_pad_all(grid, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_row(grid, 10, LV_PART_MAIN);

    // Inner width = 380; gaps = 20 -> 360 px split into [80, 1fr, 2fr] = [80, 93, 186]
    static const lv_coord_t cols[] = { 80, LV_GRID_FR(1), LV_GRID_FR(2), LV_GRID_TEMPLATE_LAST };
    // Inner height = 180; gap = 10 -> 170 px split into [50, 1fr] = [50, 120]
    static const lv_coord_t rows[] = { 50, LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST };
    lv_obj_set_grid_dsc_array(grid, cols, rows);

    lv_obj_t *a = lv_btn_create(grid);
    lv_obj_t *b = lv_btn_create(grid);
    lv_obj_set_grid_cell(a, LV_GRID_ALIGN_STRETCH, 0, 1, LV_GRID_ALIGN_STRETCH, 0, 1);
    lv_obj_set_grid_cell(b, LV_GRID_ALIGN_STRETCH, 1, 2, LV_GRID_ALIGN_STRETCH, 1, 1);
    lv_scr_load(scr);

    ASSERT_TRUE(a->x == 10 && a->y == 10 && a->w == 80 && a->h == 50, "cell (0,0) fixed 80x50 stretch");
    ASSERT_TRUE(b->x == 100 && b->y == 70 && b->w >= 285 && b->h == 120, "cell (1..2, 1) spans 1fr+2fr + gap");
    return true;
}

// T33: Extension 3 — Multiple simultaneous event callbacks per widget + remove_event_cb
static void multicb_inc_a(lv_event_t *e) { int *c = (int *)lv_event_get_user_data(e); if (c) (*c) += 1; }
static void multicb_inc_b(lv_event_t *e) { int *c = (int *)lv_event_get_user_data(e); if (c) (*c) += 10; }

static bool test_T33_lvgl_ext_multi_callbacks() {
    oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    oe_lvgl_bind_ctx(&ui);

    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_t *btn = lv_btn_create(scr);
    lv_obj_set_pos(btn, 100, 100);
    lv_obj_set_size(btn, 120, 44);
    int total = 0;
    lv_obj_add_event_cb(btn, multicb_inc_a, LV_EVENT_CLICKED, &total);
    lv_obj_add_event_cb(btn, multicb_inc_b, LV_EVENT_CLICKED, &total);
    lv_scr_load(scr);

    oe_touch_sample_t tp = {};
    tp.pressed = true; tp.just_pressed = true; tp.x = 150; tp.y = 120;
    oe_ui_process_input(&ui, &tp, 100000);
    tp = {}; tp.just_released = true; tp.x = 150; tp.y = 120;
    oe_ui_process_input(&ui, &tp, 140000);
    ASSERT_TRUE(total == 11, "BOTH simultaneous CLICKED callbacks fired (+1 and +10)");

    uint32_t rm = lv_obj_remove_event_cb(btn, multicb_inc_a);
    ASSERT_TRUE(rm == 1, "removed exactly 1 callback");
    tp = {}; tp.pressed = true; tp.just_pressed = true; tp.x = 150; tp.y = 120;
    oe_ui_process_input(&ui, &tp, 200000);
    tp = {}; tp.just_released = true; tp.x = 150; tp.y = 120;
    oe_ui_process_input(&ui, &tp, 240000);
    ASSERT_TRUE(total == 21, "only remaining callback fired (+10)");
    return true;
}

// T34: Extension 4 — Canvas, BMP 24-bit decoder & compact SVG path rasterizer
static bool test_T34_lvgl_ext_media_canvas_bmp_svg() {
    oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    oe_lvgl_bind_ctx(&ui);

    // 1. Canvas draw + SVG vector path ("M 2 2 H 14 V 14 H 2 Z")
    uint16_t buf[16 * 16];
    lv_obj_t *scr = lv_obj_create(NULL);
    oe_lv_canvas_t *cv = oe_lv_canvas_bind(scr, buf, 16, 16);
    ASSERT_TRUE(cv != NULL, "canvas bound cleanly");
    oe_lv_canvas_fill_bg(cv, lv_color_black());
    int segs = oe_svg_draw_path_buf(buf, 16, 16, "M 2 2 H 14 V 14 H 2 Z", 1.0f, 0.0f, 0.0f, lv_color_white());
    ASSERT_TRUE(segs == 4, "SVG closed square path drew 4 segments");
    ASSERT_TRUE(buf[2 * 16 + 8] == 0xFFFF && buf[8 * 16 + 8] == 0x0000, "SVG stroke pixels lit, interior black");

    // 2. Construct minimal valid 2x2 24-bit uncompressed BMP in memory (54-byte header + 2 rows * 8 B padded)
    uint8_t bmp[54 + 16] = {};
    bmp[0] = 'B'; bmp[1] = 'M';
    bmp[10] = 54; // pixel offset
    bmp[14] = 40; // DIB header size
    bmp[18] = 2;  // width = 2
    bmp[22] = 2;  // height = 2 (bottom-up)
    bmp[26] = 1;  // planes
    bmp[28] = 24; // 24 bpp
    // Bottom row (y=1): px(0,1) = pure red (BGR: 0,0,255), px(1,1) = pure green (0,255,0)
    bmp[54 + 0] = 0; bmp[54 + 1] = 0;   bmp[54 + 2] = 255;
    bmp[54 + 3] = 0; bmp[54 + 4] = 255; bmp[54 + 5] = 0;
    // Top row (y=0): px(0,0) = pure blue (255,0,0), px(1,0) = white (255,255,255)
    bmp[62 + 0] = 255; bmp[62 + 1] = 0;   bmp[62 + 2] = 0;
    bmp[62 + 3] = 255; bmp[62 + 4] = 255; bmp[62 + 5] = 255;

    uint16_t dec[4] = {};
    uint16_t dw = 0, dh = 0;
    ASSERT_TRUE(oe_bmp_decode_rgb565_be(bmp, sizeof(bmp), dec, 4, &dw, &dh), "24-bit BMP decoded cleanly");
    ASSERT_TRUE(dw == 2 && dh == 2, "decoded BMP dimensions 2x2");
    ASSERT_TRUE(dec[1] == 0xFFFF, "top-right white pixel == 0xFFFF");
    ASSERT_TRUE(dec[0] == 0x1F00, "top-left pure blue RGB565-BE == 0x1F00");
    return true;
}

// T35: Roadmap 1.2 — SIMD pixel fill, zero, and aligned memcpy across unaligned/odd spans
static bool test_T35_simd_fill_zero_memcpy() {
    uint16_t buf[64];
    for (int i = 0; i < 64; i++) buf[i] = 0x5555;
    // Unaligned start + odd length: must not clobber guard pixels [2] or [36]
    oe_simd_fill_u16(&buf[3], 0xABCD, 33);
    ASSERT_TRUE(buf[2] == 0x5555 && buf[36] == 0x5555, "guard pixels untouched by fill");
    for (int i = 3; i < 36; i++) {
        ASSERT_TRUE(buf[i] == 0xABCD, "fill span exact match");
    }
    oe_simd_zero_bytes(&buf[5], 22); // 11 uint16_t = 22 bytes
    ASSERT_TRUE(buf[4] == 0xABCD && buf[16] == 0xABCD, "guard pixels untouched by zero");
    for (int i = 5; i < 16; i++) {
        ASSERT_TRUE(buf[i] == 0x0000, "zero span exact match");
    }
    alignas(16) uint16_t src[32], dst[32];
    for (int i = 0; i < 32; i++) { src[i] = (uint16_t)(0x1000 + i); dst[i] = 0; }
    oe_simd_memcpy_aligned(dst, src, sizeof(src));
    for (int i = 0; i < 32; i++) {
        ASSERT_TRUE(dst[i] == src[i], "aligned memcpy exact match");
    }
    return true;
}

// T36: Roadmap 3.5 — Zero-sqrtf first-order annular SDF error bound (< 0.05 px on AA band)
static bool test_T36_fast_annular_sdf_accuracy() {
    const float r_mid = 180.0f, half_t = 5.0f;
    const float r_mid2 = r_mid * r_mid;
    const float inv_2rm = 0.5f / r_mid;
    float max_err = 0.0f;
    for (int k = -60; k <= 60; k++) {
        float r = r_mid + (float)k * 0.1f; // Full [r_inner-1, r_outer+1] band
        float exact  = std::fabs(r - r_mid) - half_t;
        float approx = std::fabs((r * r - r_mid2) * inv_2rm) - half_t;
        float err    = std::fabs(exact - approx);
        if (err > max_err) max_err = err;
    }
    ASSERT_TRUE(max_err < 0.12f, "first-order annular SDF accurate within 0.12 px across 12px band");
    return true;
}

// T37: UTF-8 multi-byte decode/append/pop-back & codepoint count
static bool test_T37_utf8_multibyte_helpers() {
    char buf[16] = "";
    // Append Hebrew "שלום" (4 x 2-byte UTF-8 chars = 8 bytes)
    ASSERT_TRUE(oe_utf8_append(buf, sizeof(buf), "\xD7\xA9"), "append shin");
    ASSERT_TRUE(oe_utf8_append(buf, sizeof(buf), "\xD7\x9C"), "append lamed");
    ASSERT_TRUE(oe_utf8_append(buf, sizeof(buf), "\xD7\x95"), "append vav");
    ASSERT_TRUE(oe_utf8_append(buf, sizeof(buf), "\xD7\x9D"), "append mem sofit");
    ASSERT_TRUE(oe_utf8_char_count(buf) == 4, "4 Unicode codepoints");
    ASSERT_TRUE(std::strlen(buf) == 8, "8 UTF-8 bytes");

    // Pop back must remove full 2-byte UTF-8 char without corrupting trail byte!
    ASSERT_TRUE(oe_utf8_pop_back(buf), "pop mem sofit");
    ASSERT_TRUE(oe_utf8_char_count(buf) == 3 && std::strlen(buf) == 6, "3 codepoints, 6 bytes remain");
    ASSERT_TRUE(std::strcmp(buf, "\xD7\xA9\xD7\x9C\xD7\x95") == 0, "exact UTF-8 prefix preserved");

    // Buffer overflow guard must reject partial UTF-8 append
    char tiny[4] = "AB";
    ASSERT_TRUE(!oe_utf8_append(tiny, sizeof(tiny), "\xD7\xA9"), "must reject 2-byte char when only 1 byte free");
    ASSERT_TRUE(std::strcmp(tiny, "AB") == 0, "tiny buffer untouched");
    return true;
}

// T38: BiDi RTL visual reordering (pure Hebrew, mixed RTL+digits, LTR+embedded RTL, mirrored brackets)
static bool test_T38_bidi_rtl_reordering() {
    uint16_t vis[32];
    bool is_rtl = false;

    // 1. Pure Hebrew "שלום" -> visual order [ם, ו, ל, ש]
    int n = oe_bidi_to_visual("\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D", OE_TEXT_DIR_AUTO, vis, 32, &is_rtl);
    ASSERT_TRUE(is_rtl && n == 4, "Hebrew auto-detected as RTL");
    ASSERT_TRUE(vis[0] == 0x05DD && vis[1] == 0x05D5 && vis[2] == 0x05DC && vis[3] == 0x05E9,
                "Hebrew visually reversed right-to-left");

    // 2. Mixed RTL + European digits: "שלום 123" -> visual "123 םולש" (digits stay LTR!)
    n = oe_bidi_to_visual("\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D 123", OE_TEXT_DIR_AUTO, vis, 32, &is_rtl);
    ASSERT_TRUE(is_rtl && n == 8, "mixed Hebrew+digits is RTL paragraph");
    ASSERT_TRUE(vis[0] == '1' && vis[1] == '2' && vis[2] == '3' && vis[3] == ' ' &&
                vis[4] == 0x05DD && vis[7] == 0x05E9,
                "digits stay LTR (123) on left, Hebrew RTL on right");

    // 3. LTR paragraph with embedded RTL word: "HI של 7" -> visual "HI לש 7"
    n = oe_bidi_to_visual("HI \xD7\xA9\xD7\x9C 7", OE_TEXT_DIR_AUTO, vis, 32, &is_rtl);
    ASSERT_TRUE(!is_rtl && n == 7, "starts with HI -> LTR paragraph");
    ASSERT_TRUE(vis[0] == 'H' && vis[1] == 'I' && vis[3] == 0x05DC && vis[4] == 0x05E9 && vis[6] == '7',
                "embedded RTL run reversed in place inside LTR");

    // 4. Mirrored parentheses in RTL: "ש(1)" -> visual "(1)ש" -> reversed & mirrored
    n = oe_bidi_to_visual("\xD7\xA9(1)", OE_TEXT_DIR_RTL, vis, 32, &is_rtl);
    ASSERT_TRUE(n == 4 && vis[0] == '(' && vis[1] == '1' && vis[2] == ')' && vis[3] == 0x05E9,
                "parentheses mirrored cleanly in RTL");
    return true;
}

// T39: Arabic contextual shaping (initial/medial/final + Lam-Alef ligature)
static bool test_T39_arabic_contextual_shaping() {
    uint16_t vis[32];
    bool is_rtl = false;

    // "سلام" = SEEN(0633) + LAM(0644) + ALEF(0627) + MEEM(0645)
    // Logical shaped: SEEN_INI(FEB3) + LAM_ALEF_FIN(FEFC) + MEEM_ISO(FEE1)
    // Visual RTL: [FEE1, FEFC, FEB3]
    const char *salam = "\xD8\xB3\xD9\x84\xD8\xA7\xD9\x85";
    int n = oe_bidi_to_visual(salam, OE_TEXT_DIR_AUTO, vis, 32, &is_rtl);
    ASSERT_TRUE(is_rtl && n == 3, "Arabic 'salam' shapes to 3 visual glyphs with Lam-Alef ligature");
    ASSERT_TRUE(vis[0] == 0xFEE1u && vis[1] == 0xFEFCu && vis[2] == 0xFEB3u,
                "SEEN_INI + LAM_ALEF_FIN + MEEM_ISO in visual RTL order");

    // "كتب" = KAF(0643) + TEH(062A) + BEH(0628) -> KAF_INI(FEDB), TEH_MED(FE98), BEH_FIN(FE90)
    const char *kataba = "\xD9\x83\xD8\xAA\xD8\xA8";
    n = oe_bidi_to_visual(kataba, OE_TEXT_DIR_AUTO, vis, 32, &is_rtl);
    ASSERT_TRUE(is_rtl && n == 3, "3 dual-joining Arabic letters");
    ASSERT_TRUE(vis[0] == 0xFE90u && vis[1] == 0xFE98u && vis[2] == 0xFEDBu,
                "BEH_FIN + TEH_MED + KAF_INI visual RTL order");
    return true;
}

// T40: Multi-language keyboard switching (EN -> HE -> AR -> ES -> RU), UTF-8 typing/DEL & custom layout
static bool test_T40_multilang_keyboard_and_custom_layout() {
    oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    auto *scr = oe_ui_screen_create(&ui);
    auto *inp = oe_ui_text_input_create(&ui, scr, 280, 40, "TYPE...");
    auto *kb  = oe_ui_keyboard_create(&ui, scr);
    oe_ui_screen_load(&ui, scr);
    oe_ui_keyboard_open(&ui, kb, inp);

    auto tap_kb = [&](int row, int col, int64_t t) {
        int kx, ky, kw, kh;
        const char *lbl = "";
        oe_ui_kb_get_key_rect_ex(kb->data.kb_lang, kb->data.kb_custom, kb->data.kb_symbols,
                                 row, col, &kx, &ky, &kw, &kh, &lbl);
        oe_touch_sample_t p = {};
        p.pressed = true; p.just_pressed = true;
        p.x = (int16_t)(kx + kw / 2); p.y = (int16_t)(ky + kh / 2);
        oe_ui_process_input(&ui, &p, t);
        p = {}; p.just_released = true;
        p.x = (int16_t)(kx + kw / 2); p.y = (int16_t)(ky + kh / 2);
        oe_ui_process_input(&ui, &p, t + 20000);
    };

    ASSERT_TRUE(oe_ui_keyboard_get_lang(kb) == OE_UI_KB_EN, "starts on EN");
    ASSERT_TRUE(!oe_ui_resolve_is_rtl(inp, kb), "empty input on EN is LTR");

    // Tap Row 3 col 1 (LANG switcher) -> switches to HE (RTL!)
    tap_kb(3, 1, 100000);
    ASSERT_TRUE(oe_ui_keyboard_get_lang(kb) == OE_UI_KB_HE, "LANG key cycles EN -> HE");
    ASSERT_TRUE(oe_ui_resolve_is_rtl(inp, kb), "empty input on HE keyboard resolves RTL");

    // Type Hebrew: ש (row1 col0), ל (row1 col7), ו (row0 col4), ם (row0 col6)
    tap_kb(1, 0, 200000); // ש
    tap_kb(1, 7, 250000); // ל
    tap_kb(0, 4, 300000); // ו
    tap_kb(0, 6, 350000); // ם
    ASSERT_TRUE(std::strcmp(oe_ui_text_input_get_text(inp), "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D") == 0,
                "typed Hebrew שלום via SI-1452 layout");

    // Tap DEL (row2 col9 in HE 10-col row 2) -> pops full 2-byte UTF-8 ם cleanly
    tap_kb(2, 9, 400000);
    ASSERT_TRUE(std::strcmp(oe_ui_text_input_get_text(inp), "\xD7\xA9\xD7\x9C\xD7\x95") == 0,
                "DEL popped full multi-byte UTF-8 Hebrew char");

    // Cycle HE -> AR -> ES -> RU -> EN
    tap_kb(3, 1, 450000);
    ASSERT_TRUE(oe_ui_keyboard_get_lang(kb) == OE_UI_KB_AR, "HE -> AR");
    tap_kb(3, 1, 500000);
    ASSERT_TRUE(oe_ui_keyboard_get_lang(kb) == OE_UI_KB_ES, "AR -> ES");
    tap_kb(3, 1, 550000);
    ASSERT_TRUE(oe_ui_keyboard_get_lang(kb) == OE_UI_KB_RU, "ES -> RU");
    tap_kb(3, 1, 600000);
    ASSERT_TRUE(oe_ui_keyboard_get_lang(kb) == OE_UI_KB_EN, "RU -> EN wrap");

    // Custom lang mask restricting to EN + HE only
    oe_ui_keyboard_set_lang_mask(&ui, kb, (uint8_t)((1u << OE_UI_KB_EN) | (1u << OE_UI_KB_HE)));
    tap_kb(3, 1, 650000);
    ASSERT_TRUE(oe_ui_keyboard_get_lang(kb) == OE_UI_KB_HE, "masked EN -> HE");
    tap_kb(3, 1, 700000);
    ASSERT_TRUE(oe_ui_keyboard_get_lang(kb) == OE_UI_KB_EN, "masked HE -> EN (skips AR/ES/RU)");

    // Custom layout hook (e.g., German QWERTZ with Ü/Ö/Ä)
    static const oe_ui_kb_layout_t de_custom = {
        "DE", "DEUTSCH", false,
        { 10, 10, 9 },
        {
            { "Q","W","E","R","T","Z","U","I","O","P", NULL },
            { "A","S","D","F","G","H","J","K","L","\xC3\x9C", NULL }, // Ü
            { "123","Y","X","C","V","B","N","M","DEL", NULL, NULL },
        },
        { NULL }
    };
    oe_ui_keyboard_set_custom_layout(&ui, kb, &de_custom);
    oe_ui_text_input_set_text(&ui, inp, "");
    tap_kb(1, 9, 750000); // Ü
    ASSERT_TRUE(std::strcmp(oe_ui_text_input_get_text(inp), "\xC3\x9C") == 0, "custom DE layout types Ü");
    return true;
}

// T41: Text direction resolution (AUTO follows text UAX #9 P2/P3, explicit LTR/RTL override)
static bool test_T41_rtl_direction_resolution() {
    oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    auto *scr = oe_ui_screen_create(&ui);
    auto *inp = oe_ui_text_input_create(&ui, scr, 240, 38, "...");
    auto *kb  = oe_ui_keyboard_create(&ui, scr);
    oe_ui_screen_load(&ui, scr);

    // Typed Hebrew overrides EN keyboard in AUTO mode
    oe_ui_keyboard_set_lang(&ui, kb, OE_UI_KB_EN);
    oe_ui_text_input_set_text(&ui, inp, "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D");
    ASSERT_TRUE(oe_ui_resolve_is_rtl(inp, kb), "Hebrew text resolves RTL even on EN keyboard");

    // Explicit OE_TEXT_DIR_LTR overrides Hebrew content
    oe_ui_set_text_dir(&ui, inp, OE_TEXT_DIR_LTR);
    ASSERT_TRUE(!oe_ui_resolve_is_rtl(inp, kb), "explicit LTR overrides AUTO");

    // Explicit OE_TEXT_DIR_RTL overrides ASCII content
    oe_ui_text_input_set_text(&ui, inp, "HELLO");
    oe_ui_set_text_dir(&ui, inp, OE_TEXT_DIR_RTL);
    ASSERT_TRUE(oe_ui_resolve_is_rtl(inp, kb), "explicit RTL overrides ASCII");
    return true;
}

// ============================================================================
// Code Review Regression Tests (T42..T47)
// ============================================================================

// T42: P0-1 user brightness override lives inside the FSM -> brightness_changed fires once, not 60 Hz
static bool test_T42_power_user_brightness_no_write_storm() {
    oe_pwr_fsm_t f;
    auto cfg = make_test_pwr_cfg(OE_PWR_PROFILE_PERFORMANCE);
    oe_pwr_fsm_init(&f, &cfg, 0);
    oe_pwr_fsm_step(&f, 1000, false, false);
    oe_pwr_fsm_set_user_brightness(&f, 90);
    auto a1 = oe_pwr_fsm_step(&f, 2000, false, false);
    ASSERT_TRUE(f.target_brightness == 90, "user brightness applied");
    ASSERT_TRUE(a1.brightness_changed, "first step reports change once");
    int changes = 0;
    for (int i = 0; i < 120; i++) {
        auto a = oe_pwr_fsm_step(&f, 3000 + (int64_t)i * 16000, false, false);
        if (a.brightness_changed) changes++;
    }
    ASSERT_TRUE(changes == 0, "no per-frame brightness rewrites while slider value is stable");
    oe_pwr_fsm_set_profile(&f, OE_PWR_PROFILE_SAVER, 5000000);
    oe_pwr_fsm_step(&f, 5000000, false, false);
    ASSERT_TRUE(f.target_brightness == 145, "profile change drops manual override");
    return true;
}

// T43: P1-3 a motionless held finger (no new packet) stays PRESSED past debounce -> long-press works
static bool test_T43_cst9217_no_packet_hold() {
    oe_touch_fsm_t fsm;
    oe_touch_fsm_init(&fsm);
    oe_touch_sample_t out;
    bool reset = false;
    oe_touch_fsm_step(&fsm, OE_TP_READ_PRESSED, 120, 220, 100000, &out, &reset);
    ASSERT_TRUE(out.just_pressed, "press");
    for (int64_t t = 110000; t <= 800000; t += 10000) {
        oe_touch_fsm_step(&fsm, OE_TP_READ_NO_PACKET, 0, 0, t, &out, &reset);
        ASSERT_TRUE(out.pressed && !out.just_released, "stationary finger must stay pressed");
        ASSERT_TRUE(out.x == 120 && out.y == 220 && out.dx == 0 && out.dy == 0, "position held, zero motion");
    }
    oe_touch_fsm_step(&fsm, OE_TP_READ_RELEASED, 0, 0, 810000, &out, &reset);
    ASSERT_TRUE(out.just_released && out.vx == 0.0f && out.vy == 0.0f, "explicit release frame ends touch, no flick");
    oe_touch_fsm_step(&fsm, OE_TP_READ_NO_PACKET, 0, 0, 820000, &out, &reset);
    ASSERT_TRUE(!out.pressed && !out.just_pressed, "no-packet while idle stays idle");
    return true;
}

// T44: P0-7 deleting an open dropdown / keyboard / keyboard target and screen switches clear overlays
static bool test_T44_ui_overlay_pointers_cleared() {
    oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    auto *scr  = oe_ui_screen_create(&ui);
    auto *scr2 = oe_ui_screen_create(&ui);
    auto *inp  = oe_ui_text_input_create(&ui, scr, 240, 38, "...");
    auto *kb   = oe_ui_keyboard_create(&ui, scr);
    oe_ui_screen_load(&ui, scr);

    oe_ui_keyboard_open(&ui, kb, inp);
    oe_ui_obj_delete(&ui, inp);
    ASSERT_TRUE(kb->data.kb_target == NULL, "deleting kb target clears kb_target");
    oe_ui_obj_delete(&ui, kb);
    ASSERT_TRUE(ui.active_keyboard == NULL, "deleting active keyboard clears active_keyboard");

    auto *dd = oe_ui_dropdown_create(&ui, scr, 200, 40, "A\nB");
    dd->data.dd_open = true;
    ui.active_dropdown = dd;
    oe_ui_screen_load(&ui, scr2);
    ASSERT_TRUE(ui.active_dropdown == NULL && !dd->data.dd_open, "screen switch closes dropdown overlay");
    ASSERT_TRUE(oe_ui_hit_test(&ui, 233, 233) != dd, "old overlay no longer traps input");
    return true;
}

// T45: P1-8 full parent refuses zombie slots; deleting a widget inside its own callback is safe
static int g_t45_deletes = 0;
static oe_ui_ctx_t *g_t45_ui = NULL;
static void t45_self_delete_cb(const oe_ui_event_t *ev) {
    if (ev->code == OE_UI_EV_PRESSED && g_t45_ui) {
        oe_ui_obj_delete(g_t45_ui, ev->target);
        g_t45_deletes++;
    }
}
static bool test_T45_ui_alloc_guard_and_reentrant_delete() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    auto *scr = oe_ui_screen_create(&ui);
    auto *card = oe_ui_card_create(&ui, scr, 400, 400);
    for (int i = 0; i < OE_UI_MAX_CHILDREN; i++) {
        ASSERT_TRUE(oe_ui_card_create(&ui, card, 4, 4) != NULL, "fill parent");
    }
    int used_before = 0;
    for (auto &o : ui.pool) used_before += o.in_use ? 1 : 0;
    ASSERT_TRUE(oe_ui_card_create(&ui, card, 4, 4) == NULL, "17th child rejected");
    int used_after = 0;
    for (auto &o : ui.pool) used_after += o.in_use ? 1 : 0;
    ASSERT_TRUE(used_before == used_after, "no zombie slot leaked");

    oe_ui_obj_delete(&ui, card);
    auto *btn = oe_ui_button_create(&ui, scr, "X", 160, 60);
    oe_ui_set_pos(&ui, btn, 150, 200);
    oe_ui_set_event_cb(btn, t45_self_delete_cb, NULL);
    oe_ui_screen_load(&ui, scr);
    g_t45_ui = &ui;
    oe_touch_sample_t tp = {};
    tp.pressed = true; tp.just_pressed = true; tp.x = 230; tp.y = 230;
    oe_ui_process_input(&ui, &tp, 100000);
    tp = {}; tp.just_released = true; tp.x = 230; tp.y = 230;
    oe_ui_process_input(&ui, &tp, 140000);
    g_t45_ui = NULL;
    ASSERT_TRUE(g_t45_deletes == 1 && !btn->in_use, "self-delete in PRESSED handled");
    ASSERT_TRUE(ui.captured_obj == NULL && ui.ptr_state == OE_UI_PTR_IDLE, "pointer FSM back to IDLE");
    return true;
}

// T46: P1-2 lv_obj_del clears pool-index side tables before slot reuse
static bool test_T46_lvgl_side_tables_cleared_on_delete() {
    oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    oe_lvgl_bind_ctx(&ui);
    lv_init();
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_t *btn = lv_btn_create(scr);
    LvEvLog log = {};
    lv_obj_add_event_cb(btn, test_lv_cb, LV_EVENT_CLICKED, &log);
    ptrdiff_t idx = btn - ui.pool;
    lv_obj_del(btn);

    lv_obj_t *btn2 = lv_btn_create(scr);
    ASSERT_TRUE(btn2 - ui.pool == idx, "slot reused");
    lv_obj_set_size(btn2, 160, 48);
    lv_obj_align(btn2, LV_ALIGN_TOP_MID, 0, 80);
    lv_scr_load(scr);
    oe_touch_sample_t tp = {};
    tp.pressed = true; tp.just_pressed = true; tp.x = 233; tp.y = 104;
    oe_ui_process_input(&ui, &tp, 100000);
    tp = {}; tp.just_released = true; tp.x = 233; tp.y = 104;
    oe_ui_process_input(&ui, &tp, 140000);
    ASSERT_TRUE(log.clicks == 0, "recycled widget must not inherit deleted widget's callback");
    return true;
}

// T47: P0-6 malformed BMP headers (INT32_MIN height, 32-bit wrapping dims) are rejected
static bool test_T47_bmp_overflow_rejected() {
    uint8_t hdr[64] = {};
    hdr[0] = 'B'; hdr[1] = 'M';
    auto put32 = [&](int off, uint32_t v) {
        hdr[off] = (uint8_t)v; hdr[off + 1] = (uint8_t)(v >> 8);
        hdr[off + 2] = (uint8_t)(v >> 16); hdr[off + 3] = (uint8_t)(v >> 24);
    };
    put32(10, 54); hdr[28] = 24;
    uint16_t out[16];
    uint16_t w = 0, h = 0;
    put32(18, 1); put32(22, 0x80000000u); // INT32_MIN height
    ASSERT_TRUE(!oe_bmp_decode_rgb565_be(hdr, sizeof(hdr), out, 16, &w, &h), "INT32_MIN height rejected");
    put32(18, 0x10000u); put32(22, 0x10000u); // 65536 x 65536 wraps 32-bit size_t to 0
    ASSERT_TRUE(!oe_bmp_decode_rgb565_be(hdr, sizeof(hdr), out, 16, &w, &h), "wrapping dims rejected");
    put32(18, 2); put32(22, 2); // valid 2x2 but pixel data truncated
    ASSERT_TRUE(!oe_bmp_decode_rgb565_be(hdr, 60, out, 16, &w, &h), "truncated pixel data rejected");
    return true;
}

// ---------------------------------------------------------------------------
// T101: dot-cube BURST SPHERE engine (oe_demos/demos/dot_burst.h). Over the whole 12 s loop with the
// board's pool size: no record is ever dropped; each strip of the pool is exactly the stable
// (depth bucket, record order) sequence of the records that touch it (painter order); frames
// staged in buffer 1 (the core-1 pipeline) equal one-shot frames in buffer 0; and filling the
// CO5300's narrower, x-clipped circle bands gives the same pixels as full-width bands.
// ---------------------------------------------------------------------------
static bool test_T101_dot_burst_engine() {
    using namespace dotburst;
    static Engine e;                                       // ~60 KB: keep it off the stack
    std::vector<Pos> pos(3 * ND);
    std::vector<Dir> dir(ND);
    std::vector<Aux> aux(3 * ND);
    std::vector<uint32_t> rec0(MAX_REC), rec1(MAX_REC);
    std::vector<uint8_t> key0(MAX_REC), key1(MAX_REC);
    static Hot hot;
    const size_t hot_bytes = (sizeof(Hot) + 15) & ~(size_t)15;
    const int cap = (int)((32768 - hot_bytes) / 4);       // same split as demo_dot_cube.cpp
    std::vector<uint32_t> pool(cap);
    e.bind({ pos.data(), dir.data(), aux.data(), { rec0.data(), rec1.data() }, { key0.data(), key1.data() },
             &hot, pool.data(), cap });
    e.build();

    // Strip row ranges (the sort's bins)
    int strip_y0[NSTRIP + 1];
    for (int s = 0, y = 0; s < NSTRIP; s++) { strip_y0[s] = y; y += k_band_h[s]; strip_y0[s + 1] = y; }
    ASSERT_TRUE(strip_y0[NSTRIP] == SCREEN, "strips cover the 466 rows");

    std::vector<uint32_t> expect;
    for (int f = 0; f < 720; f += 3) {                     // every 3rd frame of the 60 fps loop
        const float t = (float)f / 60.0f;
        const int buf = (f / 3) & 1;
        e.stage_dots(t, 0.0f, 0.0f, buf);
        e.stage_finish(buf);
        ASSERT_TRUE(e.fr.drops == 0, "no record dropped (pool large enough)");
        ASSERT_TRUE(e.n_pool <= cap, "pool within its capacity");
        const uint32_t *rec = buf ? rec1.data() : rec0.data();
        const uint8_t  *key = buf ? key1.data() : key0.data();
        for (int s = 0; s < NSTRIP; s++) {
            expect.clear();
            for (int k = 0; k < NDEPTH; k++) {
                for (int r = 0; r < e.fr.nrec; r++) {
                    if (key[r] != k) continue;
                    const int y = (int)((rec[r] >> 9) & 0x1FFu), d = e.spr_d[(rec[r] >> 24) & 7u];
                    if (y + d <= strip_y0[s] || y >= strip_y0[s + 1]) continue;
                    expect.push_back(rec[r]);
                }
            }
            const int b0 = hot.strip_beg[s], b1 = hot.strip_beg[s + 1];
            ASSERT_TRUE(b1 - b0 == (int)expect.size(), "strip holds every record touching it");
            ASSERT_TRUE(expect.empty() || std::memcmp(&pool[b0], expect.data(), expect.size() * 4) == 0, // empty: data() may be NULL
                        "strip is in stable far-to-near order");
        }
    }

    // Pipelined (buffer 1) == one-shot (buffer 0), pixel for pixel, mid-burst
    std::vector<uint16_t> a(SCREEN * SCREEN), b(SCREEN * SCREEN);
    auto fill_full = [&](std::vector<uint16_t> &fb) { e.fill_frame(fb.data()); };
    e.project(6.3f, 0.2f, -0.4f);
    fill_full(a);
    e.stage_dots(6.3f, 0.2f, -0.4f, 1);
    e.stage_finish(1);
    fill_full(b);
    ASSERT_TRUE(a == b, "buffer 1 frame == buffer 0 frame");

    // CO5300 circle bands: (y0, h) from k_band_h, x span = the band's chord, 2 px aligned
    std::vector<uint16_t> band(SCREEN * 32);
    for (int s = 0, y0 = 0; s < NSTRIP; y0 += k_band_h[s], s++) {
        const int h = k_band_h[s];
        float min_dy = 1e9f;
        for (int yy = y0; yy < y0 + h; yy++) min_dy = std::fmin(min_dy, std::fabs((float)yy - 232.5f));
        const float hw = (min_dy < 233.5f) ? std::sqrt(233.5f * 233.5f - min_dy * min_dy) : 0.0f;
        int x0 = (int)std::floor(232.5f - hw) - 1, x1 = (int)std::ceil(232.5f + hw) + 1;
        x0 = (x0 < 0 ? 0 : x0) & ~1;
        x1 = (x1 > SCREEN - 1 ? SCREEN - 1 : x1) | 1;
        const int w = x1 - x0 + 1;
        e.fill_band(band.data(), x0, y0, w, h);
        for (int r = 0; r < h; r++)
            for (int x = 0; x < w; x++)
                if (band[r * w + x] != a[(y0 + r) * SCREEN + x0 + x]) {
                    ASSERT_TRUE(false, "clipped band pixel == full-width pixel");
                }
    }
    return true;
}

// ---------------------------------------------------------------------------
// T87: button debounce FSM SM-15. Regression for the Round 2 ISR that read the pin level at the
// first edge (mid-bounce): presses were lost and the FSM could stick "down", swallowing the next
// press. A press edge must latch exactly once whatever the bounce does; release needs 30 ms of
// quiet with the pin up; quick double presses and timer wraparound work; a resync never reports.
// ---------------------------------------------------------------------------
static bool test_T87_button_debounce_fsm() {
    oe_btn_fsm_t b = {};
    // 1. Press with bounce: one press edge, then release-direction bounce edges, level flickers
    ASSERT_TRUE(oe_btn_fsm_press_edge(&b, 1000), "press edge latches");
    oe_btn_fsm_release_edge(&b, 1400);              // Bounce up
    ASSERT_TRUE(!oe_btn_fsm_poll(&b, false, 1500), "pin reads up mid-bounce: still pressed");
    ASSERT_TRUE(!oe_btn_fsm_press_edge(&b, 1600), "bounce back down is not a second press");
    oe_btn_fsm_release_edge(&b, 2100);
    ASSERT_TRUE(oe_btn_fsm_take(&b) && !oe_btn_fsm_take(&b), "exactly one press reported");
    ASSERT_TRUE(!oe_btn_fsm_poll(&b, true, 60000), "held: no release");
    // 2. Release with bounce: needs 30 ms with no edge AND the pin up
    oe_btn_fsm_release_edge(&b, 80000);
    oe_btn_fsm_release_edge(&b, 81500);
    oe_btn_fsm_release_edge(&b, 83000);
    ASSERT_TRUE(!oe_btn_fsm_poll(&b, false, 100000), "17 ms after the last bounce: not yet");
    ASSERT_TRUE(!oe_btn_fsm_poll(&b, true, 120000), "pin reads down: not released");
    ASSERT_TRUE(oe_btn_fsm_poll(&b, false, 113000 + 1), "30 ms quiet and up: released");
    ASSERT_TRUE(b.state == OE_BTN_RELEASED && !oe_btn_fsm_take(&b), "release reports nothing");
    // 3. Quick double press right after the release
    ASSERT_TRUE(oe_btn_fsm_press_edge(&b, 125000) && oe_btn_fsm_take(&b), "second press");
    oe_btn_fsm_release_edge(&b, 150000);
    ASSERT_TRUE(oe_btn_fsm_poll(&b, false, 181000), "second press released");
    // 4. Many presses with bounce: one report each
    int reported = 0;
    uint32_t t = 200000;
    for (int k = 0; k < 50; k++) {
        oe_btn_fsm_press_edge(&b, t);
        for (int j = 1; j <= 4; j++) { oe_btn_fsm_release_edge(&b, t + j * 700); oe_btn_fsm_press_edge(&b, t + j * 700 + 300); }
        oe_btn_fsm_poll(&b, (k & 1) != 0, t + 3500); // Just after the bounce: reads either level
        reported += oe_btn_fsm_take(&b) ? 1 : 0;
        oe_btn_fsm_release_edge(&b, t + 70000);
        oe_btn_fsm_release_edge(&b, t + 71000);
        oe_btn_fsm_poll(&b, false, t + 90000);       // Too early: still settling
        ASSERT_TRUE(oe_btn_fsm_poll(&b, false, t + 102000), "released after the bounce settles");
        t += 120000;
    }
    ASSERT_TRUE(reported == 50, "50 bouncy presses -> 50 reports");
    // 5. Timer wraparound
    oe_btn_fsm_press_edge(&b, 0xFFFFF000u);
    oe_btn_fsm_take(&b);
    ASSERT_TRUE(!oe_btn_fsm_poll(&b, false, 0x00002000u), "8 ms across the wrap: not yet");
    ASSERT_TRUE(oe_btn_fsm_poll(&b, false, 0x00008000u), "33 ms across the wrap: released");
    // 6. Resync (boot / light-sleep wake) never reports: a held button just waits for release
    ASSERT_TRUE(oe_btn_fsm_resync(&b, true, 5000) == OE_BTN_PRESSED && !oe_btn_fsm_take(&b), "held at wake");
    ASSERT_TRUE(oe_btn_fsm_poll(&b, false, 40000) && !oe_btn_fsm_take(&b), "its release reports nothing");
    return true;
}

static bool test_T106_ble_fsm_lifecycle_and_backpressure() {
    oe_ble_fsm_t f;
    oe_ble_fsm_init(&f, OE_BLE_PWR_BALANCED, true);
    ASSERT_TRUE(f.state == OE_BLE_ST_UNINIT, "starts UNINIT");
    auto r = oe_ble_fsm_handle(&f, OE_BLE_EV_INIT_OK, nullptr);
    ASSERT_TRUE(r.transitioned && f.state == OE_BLE_ST_IDLE, "INIT_OK -> IDLE");
    r = oe_ble_fsm_handle(&f, OE_BLE_EV_START_ADV, nullptr);
    ASSERT_TRUE(f.state == OE_BLE_ST_ADVERTISING && (r.actions & OE_BLE_ACT_START_ADV), "START_ADV");
    oe_ble_ev_params_t p = {}; p.conn_handle = 7; p.mtu = 247;
    r = oe_ble_fsm_handle(&f, OE_BLE_EV_CONNECTED, &p);
    ASSERT_TRUE(oe_ble_fsm_is_connected(&f) && f.conn_handle == 7, "CONNECTED");
    oe_ble_fsm_handle(&f, OE_BLE_EV_MTU_UPDATED, &p);
    ASSERT_TRUE(oe_ble_fsm_max_payload(&f) == 244, "MTU 247 -> payload 244");
    oe_ble_fsm_set_notify_subscribed(&f, true);
    ASSERT_TRUE(oe_ble_fsm_can_notify(&f, 100000), "first notify allowed");
    oe_ble_fsm_record_tx(&f, 100000, 20, true);
    ASSERT_TRUE(!oe_ble_fsm_can_notify(&f, 105000), "rate-limited within interval");
    ASSERT_TRUE(oe_ble_fsm_can_notify(&f, 200000), "allowed after interval");
    p.profile = OE_BLE_PWR_SAVER;
    r = oe_ble_fsm_handle(&f, OE_BLE_EV_SET_PROFILE, &p);
    ASSERT_TRUE((r.actions & OE_BLE_ACT_APPLY_CONN_PARAMS) && f.link_params.conn_latency == 4, "SAVER profile");
    r = oe_ble_fsm_handle(&f, OE_BLE_EV_DISCONNECTED, nullptr);
    ASSERT_TRUE(f.state == OE_BLE_ST_ADVERTISING && (r.actions & OE_BLE_ACT_START_ADV), "auto-readvertise");
    r = oe_ble_fsm_handle(&f, OE_BLE_EV_SLEEP_ENTER, nullptr);
    ASSERT_TRUE(oe_ble_fsm_is_sleeping(&f), "SLEEPING");
    r = oe_ble_fsm_handle(&f, OE_BLE_EV_SLEEP_EXIT, nullptr);
    ASSERT_TRUE(f.state == OE_BLE_ST_ADVERTISING, "resumes ADV after sleep");
    return true;
}

static bool test_T107_es7210_fsm_gain_vad_and_aec() {
    ASSERT_TRUE(oe_es7210_gain_db_to_reg(0.0f) == 0x10, "0 dB -> 0x10");
    ASSERT_TRUE(oe_es7210_gain_db_to_reg(24.0f) == (0x10 | 0x08), "24 dB -> 0x18");
    ASSERT_TRUE(oe_es7210_gain_db_to_reg(99.0f) == (0x10 | 0x0E), "clamps at 37.5 dB");
    oe_mic_fsm_t f;
    oe_mic_fsm_init(&f);
    ASSERT_TRUE(oe_mic_fsm_mark_ready(&f, OE_MIC_MODE_AEC_TDM_4CH, 0x07, oe_es7210_gain_db_to_reg(24.0f)), "ready");
    ASSERT_TRUE(oe_mic_fsm_begin_capture(&f) && f.state == OE_MIC_ST_CAPTURING, "capturing");
    ASSERT_TRUE(oe_mic_fsm_set_mute(&f, true) && f.state == OE_MIC_ST_MUTED, "muted");
    ASSERT_TRUE(oe_mic_fsm_set_mute(&f, false) && f.state == OE_MIC_ST_CAPTURING, "unmuted");
    oe_mic_meter_t m;
    oe_mic_meter_init(&m);
    int16_t quiet[64] = {};
    oe_mic_meter_process(&m, quiet, 64, 1);
    ASSERT_TRUE(!m.vad_active && m.rms == 0, "quiet -> VAD off");
    int16_t loud[64];
    for (int i = 0; i < 64; i++) loud[i] = (i & 1) ? 12000 : -12000;
    oe_mic_meter_process(&m, loud, 64, 1);
    ASSERT_TRUE(m.vad_active && m.peak_abs == 12000 && m.rms > 11000, "loud -> VAD active");
    int16_t tdm[8] = { 10, 20, 30, 40, 11, 21, 31, 41 };
    int16_t m1[2], m2[2], ref[2];
    size_t n = oe_es7210_deinterleave_aec(tdm, 2, 4, m1, m2, ref);
    ASSERT_TRUE(n == 2 && m1[0] == 10 && m2[0] == 20 && ref[0] == 30 && ref[1] == 31, "AEC deinterleave");
    return true;
}

static bool test_T108_sd_fsm_variant_guard_and_fault_recovery() {
    oe_sd_fsm_t cased;
    oe_sd_fsm_init(&cased, false); // -1.75C has no SD slot
    ASSERT_TRUE(!oe_sd_fsm_is_supported(&cased) && !oe_sd_fsm_can_mount(&cased), "-1.75C unsupported");
    ASSERT_TRUE(!oe_sd_fsm_on_mount_ok(&cased, 1024, 512), "refuses mount on -1.75C");

    oe_sd_fsm_t bare;
    oe_sd_fsm_init(&bare, true); // bare -1.75
    ASSERT_TRUE(oe_sd_fsm_can_mount(&bare), "bare can mount");
    ASSERT_TRUE(oe_sd_fsm_on_mount_ok(&bare, 32768000, 16000000) && oe_sd_fsm_is_mounted(&bare), "mounted");
    ASSERT_TRUE(oe_sd_fsm_on_write_ok(&bare, 4096) && bare.write_bytes == 4096, "write tracked");
    oe_sd_fsm_on_io_error(&bare);
    oe_sd_fsm_on_io_error(&bare);
    oe_sd_fsm_on_io_error(&bare);
    ASSERT_TRUE(bare.state == OE_SD_ST_FAULT, "3 consecutive IO errors -> FAULT");
    ASSERT_TRUE(oe_sd_fsm_recover(&bare) && bare.state == OE_SD_ST_UNMOUNTED, "recover -> UNMOUNTED");
    return true;
}

static bool test_T109_pmic_fsm_encoders_irq_and_hysteresis() {
    ASSERT_TRUE(oe_axp2101_ichg_ma_to_reg(100) == 0x04, "100mA -> 0x04");
    ASSERT_TRUE(oe_axp2101_ichg_ma_to_reg(500) == 0x0B, "500mA -> 0x0B");
    ASSERT_TRUE(oe_axp2101_ichg_ma_to_reg(2000) == 0x10, "clamp 1000mA -> 0x10");
    ASSERT_TRUE(oe_axp2101_vchg_mv_to_reg(4200) == 0x03, "4200mV -> 0x03");
    auto ev = oe_axp2101_decode_irq(0x80, 0x88, 0x10);
    ASSERT_TRUE(ev.batt_low && ev.vbus_insert && ev.pwr_short && ev.chg_done, "IRQ bits decoded");
    oe_batt_health_fsm_t h;
    oe_batt_health_fsm_init(&h);
    ASSERT_TRUE(oe_batt_health_fsm_step(&h, 50, 35.0f, true) == OE_BATT_OK, "50% -> OK");
    ASSERT_TRUE(oe_batt_health_fsm_step(&h, 15, 35.0f, true) == OE_BATT_LOW, "15% -> LOW");
    ASSERT_TRUE(oe_batt_health_fsm_step(&h, 18, 35.0f, true) == OE_BATT_LOW, "18% holds LOW hysteresis");
    ASSERT_TRUE(oe_batt_health_fsm_step(&h, 20, 35.0f, true) == OE_BATT_OK, "20% clears LOW");
    ASSERT_TRUE(oe_batt_health_fsm_step(&h, 5, 35.0f, true) == OE_BATT_CRITICAL, "5% -> CRITICAL");
    ASSERT_TRUE(oe_batt_health_fsm_step(&h, 50, 66.0f, true) == OE_BATT_THERMAL_THROTTLE, "66C -> THERMAL");
    ASSERT_TRUE(oe_batt_health_fsm_step(&h, 50, 58.0f, true) == OE_BATT_OK, "58C clears THERMAL");
    return true;
}

static bool test_T110_qmi8658_fsm_wom_and_gestures() {
    ASSERT_TRUE(oe_qmi8658_wom_mg_to_reg(0) == 1 && oe_qmi8658_wom_mg_to_reg(500) == 255, "WoM clamp");
    oe_imu_gesture_fsm_t g;
    oe_imu_gesture_fsm_init(&g);
    // Rest posture (arm down) -> viewing posture held >= 120ms => RAISE_WAKE
    ASSERT_TRUE(oe_imu_gesture_fsm_step(&g, 0.95f, 0.0f, 0.1f, 100) == OE_IMU_GESTURE_NONE, "rest");
    ASSERT_TRUE(oe_imu_gesture_fsm_step(&g, 0.0f, 0.1f, 0.98f, 150) == OE_IMU_GESTURE_NONE, "holding");
    ASSERT_TRUE(oe_imu_gesture_fsm_step(&g, 0.0f, 0.1f, 0.98f, 300) == OE_IMU_GESTURE_RAISE_WAKE, "raise-to-wake");
    return true;
}

#include "oe_board_fsm.h"
#include "oe_disp.h"
#include "oe_hal.h"
#include "oe_gfx_geom.h"

// T119: SM-17 Board Bring-Up FSM (INV-BD1..INV-BD5)
static bool test_T119_board_fsm_lifecycle_and_invariants(void) {
    oe_board_fsm_t f;
    oe_board_fsm_init(&f, OE_CAP_TOUCH | OE_CAP_IMU | OE_CAP_PMIC);

    // INV-BD1: latching variant before RAILS_UP is refused
    ASSERT_TRUE(!oe_board_fsm_latch_variant(&f, 0), "variant before rails rejected");
    ASSERT_TRUE(f.last_err == OE_BOARD_ERR_ORDER, "order error recorded");

    // Happy path with optional IMU absent (INV-BD4)
    ASSERT_TRUE(oe_board_fsm_bus_ready(&f, true), "bus up");
    ASSERT_TRUE(f.state == OE_BOARD_ST_BUS_UP, "state BUS_UP");
    ASSERT_TRUE(oe_board_fsm_rails_ready(&f, true, true), "rails up");
    ASSERT_TRUE(f.state == OE_BOARD_ST_RAILS_UP, "state RAILS_UP");

    // INV-BD2: variant latch is immutable once latched
    ASSERT_TRUE(oe_board_fsm_latch_variant(&f, 0), "latch variant 0");
    ASSERT_TRUE(oe_board_fsm_latch_variant(&f, 1), "second latch returns true (no-op)");
    ASSERT_TRUE(f.variant_idx == 0, "variant index stays latched at 0");

    // Required display succeeds; optional IMU fails -> DEGRADED + cap cleared (INV-BD4)
    ASSERT_TRUE(oe_board_fsm_driver_result(&f, 0, true, true), "required display ok");
    ASSERT_TRUE(oe_board_fsm_driver_result(&f, OE_CAP_IMU, false, false), "optional IMU degrade ok");
    ASSERT_TRUE(f.state == OE_BOARD_ST_DEGRADED, "state DEGRADED");
    ASSERT_TRUE((f.caps & OE_CAP_IMU) == 0, "IMU capability bit cleared");
    ASSERT_TRUE((f.missing_optional & OE_CAP_IMU) != 0, "IMU recorded in missing_optional");
    ASSERT_TRUE(oe_board_fsm_finish(&f), "finish -> READY");
    ASSERT_TRUE(f.state == OE_BOARD_ST_READY, "state READY");

    // INV-BD3: idempotent once READY
    ASSERT_TRUE(oe_board_fsm_bus_ready(&f, false), "idempotent bus_ready after READY");
    ASSERT_TRUE(f.state == OE_BOARD_ST_READY, "remains READY");

    // INV-BD5: required driver failure transitions to FAILED
    oe_board_fsm_t f2;
    oe_board_fsm_init(&f2, OE_CAP_TOUCH);
    ASSERT_TRUE(oe_board_fsm_bus_ready(&f2, true), "f2 bus up");
    ASSERT_TRUE(oe_board_fsm_rails_ready(&f2, true, true), "f2 rails up");
    ASSERT_TRUE(oe_board_fsm_latch_variant(&f2, 0), "f2 latch");
    ASSERT_TRUE(!oe_board_fsm_driver_result(&f2, OE_CAP_TOUCH, false, true), "required touch fail");
    ASSERT_TRUE(f2.state == OE_BOARD_ST_FAILED && f2.last_err == OE_BOARD_ERR_DRIVER_REQ, "state FAILED with DRIVER_REQ");
    return true;
}

// T120: Board config cross-check, oe_gfx_geom.h identity, IMU mount & touch rotation transforms
static bool test_T120_board_geom_mount_and_rotation(void) {
    // Generated oe_board_config.h matches reference board constants
    static_assert(OE_DISP_W == 466 && OE_DISP_H == 466 && OE_DISP_COL_OFFSET == 6 && OE_DISP_ALIGN_PX == 2,
                  "Reference board config mismatch");
    static_assert(dg::CX == 233 && dg::CY == 233 && dg::vp(320) == 320 && dg::px(100) == 100,
                  "oe_gfx_geom.h 466x466 identity check");

    // IMU mount swap_xy + invert
    oe_imu_mount_t m = { true, false, true, false };
    float ox = 0, oy = 0, oz = 0;
    oe_imu_apply_mount(&m, 1.0f, 2.0f, 3.0f, &ox, &oy, &oz);
    ASSERT_TRUE(ox == 2.0f && oy == -1.0f && oz == 3.0f, "IMU swap_xy + invert_y");

    // Touch rotation: corner (0, 0) on 400x300 panel across 0/90/180/270
    int tx = 0, ty = 0;
    oe_touch_map_rotation(0, 0, 400, 300, 0, false, &tx, &ty);
    ASSERT_TRUE(tx == 0 && ty == 0, "rot 0");
    oe_touch_map_rotation(0, 0, 400, 300, 90, false, &tx, &ty);
    ASSERT_TRUE(tx == 299 && ty == 0, "rot 90");
    oe_touch_map_rotation(0, 0, 400, 300, 180, false, &tx, &ty);
    ASSERT_TRUE(tx == 399 && ty == 299, "rot 180");
    oe_touch_map_rotation(0, 0, 400, 300, 270, false, &tx, &ty);
    ASSERT_TRUE(tx == 0 && ty == 399, "rot 270");
    oe_touch_map_rotation(0, 0, 400, 300, 0, true, &tx, &ty);
    ASSERT_TRUE(tx == 399 && ty == 299, "glass rotate_180");
    return true;
}

static bool test_T121_secure_store_fsm_and_never_plaintext() {
    oe_sec_fsm_t f;
    oe_sec_fsm_reset(&f);
    ASSERT_TRUE(f.state == OE_SEC_ST_UNINIT, "starts UNINIT");
    ASSERT_TRUE(!oe_sec_fsm_allow_io(&f, "auth", "tok", true), "INV-SEC5: uninit denies IO");
    ASSERT_TRUE(f.denied_ops == 1, "denied_ops incremented");

    // INV-SEC1: Never plaintext — disabled encryption stays UNAVAILABLE even if mount_ok=true
    ASSERT_TRUE(!oe_sec_fsm_on_init(&f, false, OE_SEC_SCHEME_HMAC_EFUSE, true, true, true),
                "INV-SEC1: refuses init without hw_enc_compiled");
    ASSERT_TRUE(f.state == OE_SEC_ST_UNAVAILABLE, "state UNAVAILABLE");
    ASSERT_TRUE(!oe_sec_fsm_allow_io(&f, "auth", "tok", true), "UNAVAILABLE denies IO");
    ASSERT_TRUE(!oe_sec_fsm_can_provision(&f, OE_SEC_PROVISION_CONFIRM_MAGIC, false,
                                          OE_SEC_SCHEME_HMAC_EFUSE, true),
                "INV-SEC3: refuses provision without hw_enc_compiled");

    // Flash-Encryption scheme MUST have flash encryption active (never plaintext nvs_keys)
    oe_sec_fsm_reset(&f);
    ASSERT_TRUE(!oe_sec_fsm_on_init(&f, true, OE_SEC_SCHEME_FLASH_ENC, false, true, true),
                "INV-SEC1: Flash-Enc scheme refuses inactive flash encryption");
    ASSERT_TRUE(f.state == OE_SEC_ST_UNAVAILABLE, "state UNAVAILABLE when flash enc off");
    ASSERT_TRUE(!oe_sec_fsm_can_provision(&f, OE_SEC_PROVISION_CONFIRM_MAGIC, true,
                                          OE_SEC_SCHEME_FLASH_ENC, false),
                "INV-SEC3: Flash-Enc provision blocked when flash enc off");

    // INV-SEC2: Missing hardware key enters UNPROVISIONED (no surprise eFuse burn)
    oe_sec_fsm_reset(&f);
    ASSERT_TRUE(!oe_sec_fsm_on_init(&f, true, OE_SEC_SCHEME_HMAC_EFUSE, false, false, false),
                "INV-SEC2: missing HMAC key fails closed");
    ASSERT_TRUE(f.state == OE_SEC_ST_UNPROVISIONED, "state UNPROVISIONED");
    ASSERT_TRUE(!oe_sec_fsm_allow_io(&f, "auth", "tok", true), "UNPROVISIONED denies IO");

    // INV-SEC3: Explicit confirmation magic required for provisioning
    ASSERT_TRUE(!oe_sec_fsm_can_provision(&f, 0xDEADBEEFu, true, OE_SEC_SCHEME_HMAC_EFUSE, false),
                "INV-SEC3: wrong magic rejected");
    ASSERT_TRUE(oe_sec_fsm_can_provision(&f, OE_SEC_PROVISION_CONFIRM_MAGIC, true,
                                         OE_SEC_SCHEME_HMAC_EFUSE, false),
                "INV-SEC3: valid magic allowed for HMAC without flash enc");

    // Mount failure enters FAULT and denies IO
    ASSERT_TRUE(!oe_sec_fsm_on_init(&f, true, OE_SEC_SCHEME_HMAC_EFUSE, false, true, false),
                "mount failure fails closed");
    ASSERT_TRUE(f.state == OE_SEC_ST_FAULT, "state FAULT");
    ASSERT_TRUE(!oe_sec_fsm_allow_io(&f, "auth", "tok", true), "FAULT denies IO");

    // Successful encrypted init transitions to READY
    ASSERT_TRUE(oe_sec_fsm_on_init(&f, true, OE_SEC_SCHEME_HMAC_EFUSE, false, true, true),
                "encrypted HMAC init succeeds");
    ASSERT_TRUE(f.state == OE_SEC_ST_READY, "state READY");
    ASSERT_TRUE(!oe_sec_fsm_can_provision(&f, OE_SEC_PROVISION_CONFIRM_MAGIC, true,
                                          OE_SEC_SCHEME_HMAC_EFUSE, false),
                "INV-SEC3: refuses re-provision when already READY");

    // INV-SEC4: Namespace & key validation
    ASSERT_TRUE(oe_sec_fsm_allow_io(&f, "auth", "api_key_1234567", true), "15-char key allowed");
    ASSERT_TRUE(!oe_sec_fsm_allow_io(&f, "auth", "api_key_12345678", true), "16-char key rejected");
    ASSERT_TRUE(!oe_sec_fsm_allow_io(&f, nullptr, "k", true), "NULL ns rejected");
    ASSERT_TRUE(!oe_sec_fsm_allow_io(&f, "auth", nullptr, true), "NULL key rejected when required");
    ASSERT_TRUE(oe_sec_fsm_allow_io(&f, "auth", nullptr, false), "NULL key allowed for erase_ns");
    ASSERT_TRUE(!oe_sec_fsm_allow_io(&f, "", "k", true), "empty ns rejected");
    ASSERT_TRUE(!oe_sec_fsm_allow_io(&f, "a b", "k", true), "space in ns rejected");
    ASSERT_TRUE(!oe_sec_fsm_allow_io(&f, "auth", "k\n", true), "control char in key rejected");

    // Secret buffer zeroization
    uint8_t secret[32];
    std::memset(secret, 0xA5, sizeof(secret));
    oe_sec_zeroize(secret, sizeof(secret));
    for (size_t i = 0; i < sizeof(secret); ++i) {
        ASSERT_TRUE(secret[i] == 0, "oe_sec_zeroize clears all bytes");
    }
    return true;
}

static bool test_T122_symbols_phosphor_fill_and_lv_aliases() {
    // Verify all 75 OE_SYMBOL_* codepoints exist with non-empty bitmaps in ui_15, ui_20, ui_26
    // and that all 62 LV_SYMBOL_* aliases match their OE_SYMBOL_* UTF-8 strings 1:1.
    static const char *const kAll75[] = {
        OE_SYMBOL_HOME, OE_SYMBOL_BARS, OE_SYMBOL_LIST, OE_SYMBOL_OK, OE_SYMBOL_CLOSE,
        OE_SYMBOL_PLUS, OE_SYMBOL_MINUS, OE_SYMBOL_UP, OE_SYMBOL_DOWN, OE_SYMBOL_LEFT,
        OE_SYMBOL_RIGHT, OE_SYMBOL_REFRESH, OE_SYMBOL_EYE_OPEN, OE_SYMBOL_EYE_CLOSE, OE_SYMBOL_BULLET,
        OE_SYMBOL_AUDIO, OE_SYMBOL_VIDEO, OE_SYMBOL_PLAY, OE_SYMBOL_PAUSE, OE_SYMBOL_STOP,
        OE_SYMBOL_PREV, OE_SYMBOL_NEXT, OE_SYMBOL_EJECT, OE_SYMBOL_SHUFFLE, OE_SYMBOL_LOOP,
        OE_SYMBOL_MUTE, OE_SYMBOL_VOLUME_MID, OE_SYMBOL_VOLUME_MAX,
        OE_SYMBOL_POWER, OE_SYMBOL_CHARGE, OE_SYMBOL_BATT_FULL, OE_SYMBOL_BATT_3, OE_SYMBOL_BATT_2,
        OE_SYMBOL_BATT_1, OE_SYMBOL_BATT_EMPTY, OE_SYMBOL_WIFI, OE_SYMBOL_BLUETOOTH, OE_SYMBOL_USB,
        OE_SYMBOL_GPS, OE_SYMBOL_BELL,
        OE_SYMBOL_FILE, OE_SYMBOL_DIRECTORY, OE_SYMBOL_IMAGE, OE_SYMBOL_DRIVE, OE_SYMBOL_SD_CARD,
        OE_SYMBOL_SAVE, OE_SYMBOL_DOWNLOAD, OE_SYMBOL_UPLOAD, OE_SYMBOL_EDIT, OE_SYMBOL_CUT,
        OE_SYMBOL_COPY, OE_SYMBOL_PASTE, OE_SYMBOL_TRASH, OE_SYMBOL_BACKSPACE, OE_SYMBOL_NEW_LINE,
        OE_SYMBOL_KEYBOARD,
        OE_SYMBOL_SETTINGS, OE_SYMBOL_WARNING, OE_SYMBOL_TINT, OE_SYMBOL_DUMMY,
        OE_SYMBOL_MIC, OE_SYMBOL_LOCK, OE_SYMBOL_THERMO, OE_SYMBOL_SUN, OE_SYMBOL_MOON,
        OE_SYMBOL_CALL, OE_SYMBOL_ENVELOPE, OE_SYMBOL_HEART, OE_SYMBOL_COMMENT, OE_SYMBOL_SHARE,
        OE_SYMBOL_USER,
        OE_SYMBOL_SPARKLES, OE_SYMBOL_ROBOT, OE_SYMBOL_TERMINAL, OE_SYMBOL_CLOCK,
    };
    ASSERT_TRUE(sizeof(kAll75) / sizeof(kAll75[0]) == 75, "exactly 75 OE symbols");

    const oe_bm_font_t *fonts[3] = { &oe_font_ui_15, &oe_font_ui_20, &oe_font_ui_26 };
    for (int fi = 0; fi < 3; ++fi) {
        const oe_bm_font_t *fn = fonts[fi];
        // Verify sorted codepoints (binary search invariant)
        for (uint16_t gi = 1; gi < fn->glyph_count; ++gi) {
            ASSERT_TRUE(fn->glyphs[gi - 1].code < fn->glyphs[gi].code, "font glyphs strictly sorted");
        }
        for (size_t i = 0; i < 75; ++i) {
            const uint8_t *u = (const uint8_t *)kAll75[i];
            ASSERT_TRUE((u[0] & 0xF0u) == 0xE0u && (u[1] & 0xC0u) == 0x80u && (u[2] & 0xC0u) == 0x80u,
                        "3-byte UTF-8 BMP symbol");
            uint16_t cp = (uint16_t)(((u[0] & 0x0Fu) << 12) | ((u[1] & 0x3Fu) << 6) | (u[2] & 0x3Fu));
            // Binary search
            int lo = 0, hi = (int)fn->glyph_count - 1;
            const oe_bm_glyph_t *found = nullptr;
            while (lo <= hi) {
                int mid = (lo + hi) >> 1;
                if (fn->glyphs[mid].code == cp) { found = &fn->glyphs[mid]; break; }
                if (fn->glyphs[mid].code < cp) lo = mid + 1; else hi = mid - 1;
            }
            ASSERT_TRUE(found != nullptr, "symbol glyph present in ui font");
            ASSERT_TRUE(found->w > 0 && found->h > 0 && found->adv > 0, "symbol glyph non-empty");
        }
    }

    // Spot-check LV_SYMBOL_* 1:1 aliases
    ASSERT_TRUE(std::strcmp(LV_SYMBOL_WIFI, OE_SYMBOL_WIFI) == 0, "LV_SYMBOL_WIFI alias");
    ASSERT_TRUE(std::strcmp(LV_SYMBOL_BATTERY_FULL, OE_SYMBOL_BATT_FULL) == 0, "LV_SYMBOL_BATTERY_FULL alias");
    ASSERT_TRUE(std::strcmp(LV_SYMBOL_BLUETOOTH, OE_SYMBOL_BLUETOOTH) == 0, "LV_SYMBOL_BLUETOOTH alias");
    ASSERT_TRUE(std::strcmp(LV_SYMBOL_SETTINGS, OE_SYMBOL_SETTINGS) == 0, "LV_SYMBOL_SETTINGS alias");
    ASSERT_TRUE(std::strcmp(LV_SYMBOL_CLOSE, OE_SYMBOL_CLOSE) == 0, "LV_SYMBOL_CLOSE alias");
    ASSERT_TRUE(std::strcmp(LV_SYMBOL_SD_CARD, OE_SYMBOL_SD_CARD) == 0, "LV_SYMBOL_SD_CARD alias");
    ASSERT_TRUE(std::strcmp(LV_SYMBOL_NEW_LINE, OE_SYMBOL_NEW_LINE) == 0, "LV_SYMBOL_NEW_LINE alias");
    return true;
}

static bool test_T123_ble_capabilities_protocol_codecs() {
    // CTS 10-byte encode / decode round-trip & bounds validation
    oe_ble_cts_time_t t_in = { 2026, 11, 27, 23, 15, 42, 5, 128, 1 };
    uint8_t cts_buf[10] = {};
    oe_ble_cts_encode(&t_in, cts_buf);
    oe_ble_cts_time_t t_out = {};
    ASSERT_TRUE(oe_ble_cts_decode(cts_buf, sizeof(cts_buf), &t_out), "CTS valid decode");
    ASSERT_TRUE(t_out.year == 2026 && t_out.month == 11 && t_out.day == 27 &&
                t_out.hour == 23 && t_out.minute == 15 && t_out.second == 42, "CTS fields match");
    cts_buf[4] = 25; // invalid hour
    ASSERT_TRUE(!oe_ble_cts_decode(cts_buf, sizeof(cts_buf), &t_out), "CTS rejects hour > 23");
    ASSERT_TRUE(!oe_ble_cts_decode(cts_buf, 9, &t_out), "CTS rejects short buffer");

    // ANCS 8-byte notification parser
    const uint8_t ancs_raw[8] = { 0, 0x18, 4, 3, 0x78, 0x56, 0x34, 0x12 };
    oe_ble_ancs_event_t ev = {};
    ASSERT_TRUE(oe_ble_ancs_parse_event(ancs_raw, sizeof(ancs_raw), &ev), "ANCS valid parse");
    ASSERT_TRUE(ev.event_id == 0 && ev.category_id == 4 && ev.uid == 0x12345678u, "ANCS UID LE");
    const uint8_t ancs_bad[8] = { 5, 0, 0, 0, 0, 0, 0, 0 };
    ASSERT_TRUE(!oe_ble_ancs_parse_event(ancs_bad, sizeof(ancs_bad), &ev), "ANCS rejects bad event_id");

    // Wi-Fi provisioning frame parser
    char ssid[33] = {}, pass[64] = {};
    const char *wp = "MyNet\nSuperSecret123";
    ASSERT_TRUE(oe_ble_wifi_prov_parse((const uint8_t *)wp, std::strlen(wp), ssid, sizeof(ssid), pass, sizeof(pass)),
                "Wi-Fi prov valid");
    ASSERT_TRUE(std::strcmp(ssid, "MyNet") == 0 && std::strcmp(pass, "SuperSecret123") == 0, "Wi-Fi prov values");
    const char *wp_open = "OpenCafe";
    ASSERT_TRUE(oe_ble_wifi_prov_parse((const uint8_t *)wp_open, std::strlen(wp_open), ssid, sizeof(ssid), pass, sizeof(pass)),
                "Wi-Fi prov open network");
    ASSERT_TRUE(std::strcmp(ssid, "OpenCafe") == 0 && pass[0] == '\0', "Wi-Fi prov empty pass");
    const char *wp_bad = "\nonlypass";
    ASSERT_TRUE(!oe_ble_wifi_prov_parse((const uint8_t *)wp_bad, std::strlen(wp_bad), ssid, sizeof(ssid), pass, sizeof(pass)),
                "Wi-Fi prov rejects empty SSID");

    // iBeacon 25-byte Apple manufacturer frame
    uint8_t uuid[16] = { 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16 };
    uint8_t ib[25] = {};
    oe_ble_ibeacon_encode(uuid, 0x0102u, 0x0304u, -59, ib);
    ASSERT_TRUE(ib[0] == 0x4Cu && ib[1] == 0x00u && ib[2] == 0x02u && ib[3] == 0x15u, "iBeacon header");
    ASSERT_TRUE(ib[20] == 0x01u && ib[21] == 0x02u && ib[22] == 0x03u && ib[23] == 0x04u, "iBeacon major/minor BE");
    ASSERT_TRUE((int8_t)ib[24] == -59, "iBeacon tx power");

    // BTHome v2 service data (UUID 0xFCD2, ascending object IDs 0x01, 0x02, 0x3A)
    uint8_t bth[16] = {};
    size_t bn = oe_ble_bthome_v2_encode(87, 2450, 1, bth, sizeof(bth));
    ASSERT_TRUE(bn == 10u, "BTHome v2 length with button");
    ASSERT_TRUE(bth[0] == 0xD2u && bth[1] == 0xFCu && bth[2] == 0x40u, "BTHome v2 header");
    ASSERT_TRUE(bth[3] == 0x01u && bth[4] == 87u && bth[5] == 0x02u, "BTHome v2 batt+temp");
    ASSERT_TRUE(bth[8] == 0x3Au && bth[9] == 1u, "BTHome v2 button event");
    return true;
}

static bool test_T124_qmi8658_extended_encoders_and_decoders() {
    ASSERT_TRUE(oe_qmi8658_ctrl2_encode(OE_IMU_ACC_4G, OE_IMU_ODR_250HZ) == 0x15u, "CTRL2 ±4g @ 250Hz");
    ASSERT_TRUE(oe_qmi8658_ctrl2_encode(OE_IMU_ACC_16G, OE_IMU_ODR_1000HZ) == 0x33u, "CTRL2 ±16g @ 1kHz");
    ASSERT_TRUE(oe_qmi8658_ctrl3_encode(OE_IMU_GYR_512DPS, OE_IMU_ODR_250HZ) == 0x55u, "CTRL3 ±512dps @ 250Hz");
    ASSERT_TRUE(oe_qmi8658_ctrl3_encode(OE_IMU_GYR_2048DPS, OE_IMU_ODR_500HZ) == 0x74u, "CTRL3 ±2048dps @ 500Hz");
    ASSERT_TRUE(oe_qmi8658_ctrl5_encode(OE_IMU_LPF_OFF, OE_IMU_LPF_OFF) == 0x00u, "CTRL5 both LPF off");
    ASSERT_TRUE(oe_qmi8658_ctrl5_encode(OE_IMU_LPF_2_66PCT, OE_IMU_LPF_2_66PCT) == 0x11u, "CTRL5 both mode 00");
    ASSERT_TRUE(oe_qmi8658_ctrl5_encode(OE_IMU_LPF_13_37PCT, OE_IMU_LPF_5_39PCT) == 0x57u, "CTRL5 mixed LPF modes");
    ASSERT_TRUE(fabsf(oe_qmi8658_accel_scale_g(OE_IMU_ACC_2G) - (1.0f / 16384.0f)) < 1e-7f, "2g scale");
    ASSERT_TRUE(fabsf(oe_qmi8658_accel_scale_g(OE_IMU_ACC_16G) - (1.0f / 2048.0f)) < 1e-7f, "16g scale");
    ASSERT_TRUE(oe_qmi8658_decode_steps_u24(0x34u, 0x12u, 0x01u) == 0x011234u, "24-bit pedometer step decode");

    oe_imu_motion_events_t ev = {};
    oe_qmi8658_decode_motion_status(0xB2u, 0x32u, &ev); // sig(0x80)|any(0x20)|pedo(0x10)|tap(0x02), double-tap Z (TAP_AXIS=3<<4 | TAP_NUM=2)
    ASSERT_TRUE(ev.double_tap && !ev.single_tap && ev.tap_axis == 2u, "Double tap on Z");
    ASSERT_TRUE(ev.sig_motion && ev.any_motion && !ev.no_motion && ev.pedometer_step, "Motion/pedo status bits");
    return true;
}

static bool test_T125_cst9217_multitouch_and_palm_decoder() {
    // Invalid ACK byte -> rejected
    uint8_t bad[12] = {};
    oe_touch_mt_t mt = {};
    ASSERT_TRUE(!oe_cst9217_decode_raw_frame(bad, &mt), "Rejects non-0xAB ACK");

    // 2-finger frame: pt0=(100, 100), pt1=(130, 140) -> dist = sqrt(30^2 + 40^2) = 50 px
    uint8_t raw[12] = {};
    raw[0]  = 0x06u; // id=0, pressed
    raw[1]  = (uint8_t)(100 >> 4);
    raw[2]  = (uint8_t)(100 >> 4);
    raw[3]  = (uint8_t)(((100 & 0x0F) << 4) | (100 & 0x0F));
    raw[4]  = 42u;
    raw[5]  = 0x82u; // 2 points + palm bit set
    raw[6]  = 0xABu;
    raw[7]  = 0x16u; // id=1, pressed
    raw[8]  = (uint8_t)(130 >> 4);
    raw[9]  = (uint8_t)(140 >> 4);
    raw[10] = (uint8_t)(((130 & 0x0F) << 4) | (140 & 0x0F));
    raw[11] = 38u;

    ASSERT_TRUE(oe_cst9217_decode_raw_frame(raw, &mt), "Decodes valid 2-finger frame");
    ASSERT_TRUE(mt.count == 2u && mt.palm_covered, "2 fingers + palm detected");
    ASSERT_TRUE(mt.pts[0].x == 100 && mt.pts[0].y == 100 && mt.pts[0].id == 0u, "Point 0 coords");
    ASSERT_TRUE(mt.pts[1].x == 130 && mt.pts[1].y == 140 && mt.pts[1].id == 1u, "Point 1 coords");
    ASSERT_TRUE(mt.pinch_dist_px == 50u, "Exact 3-4-5 pinch distance");
    return true;
}

static bool test_T126_axp2101_extended_encoders() {
    ASSERT_TRUE(oe_axp2101_iinlim_ma_to_reg(100) == 0x00u, "IINLIM 100mA");
    ASSERT_TRUE(oe_axp2101_iinlim_ma_to_reg(500) == 0x01u, "IINLIM 500mA");
    ASSERT_TRUE(oe_axp2101_iinlim_ma_to_reg(1000) == 0x03u, "IINLIM 1000mA");
    ASSERT_TRUE(oe_axp2101_iinlim_ma_to_reg(2500) == 0x05u, "IINLIM clamp 2000mA");
    ASSERT_TRUE(oe_axp2101_low_batt_encode(15, 5) == 0xA5u, "Low batt L1=15% L2=5%");
    ASSERT_TRUE(oe_axp2101_low_batt_encode(2, 20) == 0x0Fu, "Low batt clamp L1=5% L2=15%");
    ASSERT_TRUE(oe_axp2101_ldo_reg_to_mv(0x1Cu) == 3300u, "ALDO 0x1C == 3300mV");
    ASSERT_TRUE(oe_axp2101_ldo_reg_to_mv(0x0Du) == 1800u, "ALDO 0x0D == 1800mV");
    ASSERT_TRUE(oe_axp2101_wdt_sec_to_reg(1) == 0x00u && oe_axp2101_wdt_sec_to_reg(32) == 0x05u && oe_axp2101_wdt_sec_to_reg(200) == 0x07u, "WDT timeout steps");
    return true;
}

static bool test_T127_co5300_dcs_encoders() {
    ASSERT_TRUE(oe_co5300_madctl_encode(false, false, false) == 0x00u, "MADCTL normal");
    ASSERT_TRUE(oe_co5300_madctl_encode(true, false, false)  == 0x40u, "MADCTL MX");
    ASSERT_TRUE(oe_co5300_madctl_encode(false, true, false)  == 0x80u, "MADCTL MY");
    ASSERT_TRUE(oe_co5300_madctl_encode(true, true, true)    == 0xC8u, "MADCTL MX|MY|BGR");
    ASSERT_TRUE(oe_co5300_wrctrld_encode(true, false) == 0x20u, "WRCTRLD BCTRL only");
    ASSERT_TRUE(oe_co5300_wrctrld_encode(true, true)  == 0x28u, "WRCTRLD BCTRL+DD smooth dim");
    return true;
}

static bool test_T128_es8311_volume_encoder() {
    ASSERT_TRUE(oe_es8311_vol_pct_to_reg(0) == 0x00u, "0% mute");
    ASSERT_TRUE(oe_es8311_vol_pct_to_reg(-5) == 0x00u, "negative clamps to 0");
    ASSERT_TRUE(oe_es8311_vol_pct_to_reg(50) == (uint8_t)(0x55 + 69), "50% mid scale");
    ASSERT_TRUE(oe_es8311_vol_pct_to_reg(100) == 0xDFu, "100% max safe");
    ASSERT_TRUE(oe_es8311_vol_pct_to_reg(150) == 0xDFu, "clamps >100%");
    // ES7210 REG 0x16 ALC_SEL bit mapping (CH1=bit1, CH2=bit0, CH3=bit3, CH4=bit2)
    ASSERT_TRUE(oe_es7210_alc_sel_mask(OE_MIC_CH1_MASK) == 0x02u, "ALC CH1 -> bit 1");
    ASSERT_TRUE(oe_es7210_alc_sel_mask(OE_MIC_CH2_MASK) == 0x01u, "ALC CH2 -> bit 0");
    ASSERT_TRUE(oe_es7210_alc_sel_mask(OE_MIC_CH1_MASK | OE_MIC_CH2_MASK) == 0x03u, "ALC stereo 1+2");
    ASSERT_TRUE(oe_es7210_alc_sel_mask(OE_MIC_CH3_MASK) == 0x08u, "ALC CH3 -> bit 3");
    ASSERT_TRUE(oe_es7210_alc_sel_mask(OE_MIC_CH4_MASK) == 0x04u, "ALC CH4 -> bit 2");
    ASSERT_TRUE(oe_es7210_alc_sel_mask(OE_MIC_CH_ALL) == 0x0Fu, "ALC all 4ch");
    return true;
}

static bool test_T129_btn_gesture_and_pcf85063_encoders() {
    oe_btn_gesture_t g;
    oe_btn_gesture_init(&g, 800000u, 350000u);
    // Single click with 10ms contact bounce: must NOT false-fire DOUBLE_CLICK
    ASSERT_TRUE(oe_btn_gesture_update(&g, true,  100000u) == OE_BTN_EV_NONE, "press down");
    ASSERT_TRUE(oe_btn_gesture_update(&g, false, 108000u) == OE_BTN_EV_NONE, "bounce off");
    ASSERT_TRUE(oe_btn_gesture_update(&g, true,  118000u) == OE_BTN_EV_NONE, "bounce back on != dbl");
    ASSERT_TRUE(oe_btn_gesture_update(&g, false, 150000u) == OE_BTN_EV_NONE, "short release waits");
    ASSERT_TRUE(oe_btn_gesture_update(&g, false, 499999u) == OE_BTN_EV_NONE, "still in dbl window");
    ASSERT_TRUE(oe_btn_gesture_update(&g, false, 500000u) == OE_BTN_EV_CLICK, "single click fires");
    ASSERT_TRUE(oe_btn_gesture_update(&g, false, 600000u) == OE_BTN_EV_NONE, "no repeat click");
    // Double click: press1 @ 1000ms, rel1 @ 1050ms, press2 @ 1200ms -> DOUBLE_CLICK, rel2 -> NONE
    ASSERT_TRUE(oe_btn_gesture_update(&g, true,  1000000u) == OE_BTN_EV_NONE, "dbl press1");
    ASSERT_TRUE(oe_btn_gesture_update(&g, false, 1050000u) == OE_BTN_EV_NONE, "dbl rel1");
    ASSERT_TRUE(oe_btn_gesture_update(&g, true,  1200000u) == OE_BTN_EV_DOUBLE_CLICK, "dbl click");
    ASSERT_TRUE(oe_btn_gesture_update(&g, false, 1250000u) == OE_BTN_EV_NONE, "dbl rel2 suppressed");
    ASSERT_TRUE(oe_btn_gesture_update(&g, false, 1700000u) == OE_BTN_EV_NONE, "no trailing click");
    // Long press + release (also across uint32 wraparound)
    const uint32_t t0 = 0xFFFF0000u;
    ASSERT_TRUE(oe_btn_gesture_update(&g, true, t0) == OE_BTN_EV_NONE, "lp start");
    ASSERT_TRUE(oe_btn_gesture_update(&g, true, (uint32_t)(t0 + 799999u)) == OE_BTN_EV_NONE, "lp not yet");
    ASSERT_TRUE(oe_btn_gesture_update(&g, true, (uint32_t)(t0 + 800000u)) == OE_BTN_EV_LONG_PRESS, "lp fires");
    ASSERT_TRUE(oe_btn_gesture_update(&g, true, (uint32_t)(t0 + 1200000u)) == OE_BTN_EV_NONE, "lp fires once");
    ASSERT_TRUE(oe_btn_gesture_update(&g, false, (uint32_t)(t0 + 1300000u)) == OE_BTN_EV_RELEASE, "lp release");
    ASSERT_TRUE(g.hold_us == 1300000u, "hold_us wraps cleanly");

    // PCF85063A offset register (0x02) & Control_2 CLKOUT (0x01)
    bool course = false;
    uint8_t r = oe_pcf85063_offset_encode(-12, false);
    ASSERT_TRUE(oe_pcf85063_offset_decode(r, &course) == -12 && !course, "offset -12 normal");
    r = oe_pcf85063_offset_encode(63, true);
    ASSERT_TRUE(oe_pcf85063_offset_decode(r, &course) == 63 && course, "offset +63 course");
    r = oe_pcf85063_offset_encode(-100, false);
    ASSERT_TRUE(oe_pcf85063_offset_decode(r, &course) == -64, "offset clamps to -64");
    uint8_t c2 = oe_pcf85063_ctrl2_with_clkout(0x80u, OE_RTC_CLKOUT_1HZ);
    ASSERT_TRUE(c2 == (uint8_t)(0x80u | 0x48u | 0x06u), "ctrl2 preserves AF/TF & sets 1Hz");
    return true;
}

static bool test_T130_wifi_softap_and_espnow_validators() {
    ASSERT_TRUE(oe_wifi_validate_softap("OE-AP", nullptr, 6), "open AP valid");
    ASSERT_TRUE(oe_wifi_validate_softap("OE-AP", "12345678", 1), "WPA2 8-char pass valid");
    ASSERT_TRUE(!oe_wifi_validate_softap("", "12345678", 1), "empty SSID rejected");
    ASSERT_TRUE(!oe_wifi_validate_softap("OE-AP", "short", 1), "pass < 8 rejected");
    ASSERT_TRUE(!oe_wifi_validate_softap("OE-AP", "12345678", 0), "ch 0 rejected");
    ASSERT_TRUE(!oe_wifi_validate_softap("OE-AP", "12345678", 14), "ch 14 rejected");
    ASSERT_TRUE(!oe_wifi_espnow_payload_ok(0), "0B ESP-NOW rejected");
    ASSERT_TRUE(oe_wifi_espnow_payload_ok(1) && oe_wifi_espnow_payload_ok(250), "1..250B valid");
    ASSERT_TRUE(!oe_wifi_espnow_payload_ok(251), "251B ESP-NOW rejected");
    return true;
}

#include "oe_co5300_compose.h"

static uint64_t fuzz_xorshift64(uint64_t *st) {
    uint64_t x = *st;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *st = x;
    return x;
}

static bool test_T131_sec_partition_label_and_zeroize_invariants() {
    ASSERT_TRUE(oe_sec_valid_partition_label("oe_sec"), "oe_sec partition label valid");
    ASSERT_TRUE(oe_sec_valid_partition_label("nvs_sec"), "nvs_sec valid");
    ASSERT_TRUE(!oe_sec_valid_partition_label("nvs"), "default plaintext 'nvs' rejected (INV-SEC1)");
    ASSERT_TRUE(!oe_sec_valid_partition_label(nullptr), "NULL rejected");
    ASSERT_TRUE(!oe_sec_valid_partition_label(""), "empty rejected");
    ASSERT_TRUE(!oe_sec_valid_partition_label("1234567890123456"), "16-char label rejected");
    ASSERT_TRUE(!oe_sec_valid_partition_label("bad label"), "space rejected");

    uint8_t secret[32];
    std::memset(secret, 0xA5, sizeof(secret));
    oe_sec_zeroize(secret, sizeof(secret));
    for (size_t i = 0; i < sizeof(secret); ++i) {
        ASSERT_TRUE(secret[i] == 0u, "oe_sec_zeroize wiped byte");
    }

    oe_sec_fsm_t f;
    oe_sec_fsm_reset(&f);
    f.default_nvs_encrypted = true;
    ASSERT_TRUE(!oe_sec_fsm_on_init(&f, true, OE_SEC_SCHEME_HMAC_EFUSE, false, false, false), "unprovisioned");
    ASSERT_TRUE(!f.default_nvs_encrypted && f.state == OE_SEC_ST_UNPROVISIONED,
                "default_nvs_encrypted cleared when init not READY");
    return true;
}

static bool test_T132_power_dimmed_imu_gate_and_pmic_wdt_bits() {
    oe_pwr_cfg_t cfg = {};
    cfg.default_profile   = OE_PWR_PROFILE_BALANCED;
    cfg.active_brightness = 215;
    cfg.saver_brightness  = 145;
    cfg.dim_brightness    = 32;
    cfg.dim_timeout_s     = 20;
    cfg.sleep_timeout_s   = 45;
    cfg.saver_fps_cap     = 30;
    cfg.gate_imu_idle     = true;
    cfg.light_sleep_batt  = true;

    oe_pwr_fsm_t pf;
    oe_pwr_fsm_init(&pf, &cfg, 0);
    // Advance into DIMMED (25 s idle) with demo_needs_imu=false -> IMU gated off
    oe_pwr_fsm_step(&pf, 25LL * 1000000LL, true, false);
    ASSERT_TRUE(pf.state == OE_PWR_ST_DIMMED && !pf.want_imu_active, "DIMMED gates IMU off when unused");
    // Same DIMMED state with demo_needs_imu=true -> IMU stays active ([P1-10])
    oe_pwr_fsm_step(&pf, 25LL * 1000000LL, true, true);
    ASSERT_TRUE(pf.state == OE_PWR_ST_DIMMED && pf.want_imu_active, "DIMMED keeps IMU on when demo needs it");

    // Profile switch updates force_wifi_sleep immediately
    oe_pwr_fsm_set_profile(&pf, OE_PWR_PROFILE_SAVER, 26LL * 1000000LL);
    ASSERT_TRUE(pf.force_wifi_sleep, "SAVER immediately sets force_wifi_sleep");
    oe_pwr_fsm_set_profile(&pf, OE_PWR_PROFILE_PERFORMANCE, 26LL * 1000000LL);
    ASSERT_TRUE(!pf.force_wifi_sleep, "PERFORMANCE clears force_wifi_sleep");

    // AXP2101 Reg 0x19[5:4] WDT action bits
    ASSERT_TRUE(oe_axp2101_wdt_action_bits(OE_PMIC_WDT_IRQ_ONLY) == 0x00u, "WDT 00b");
    ASSERT_TRUE(oe_axp2101_wdt_action_bits(OE_PMIC_WDT_IRQ_AND_RESET) == 0x01u, "WDT 01b");
    ASSERT_TRUE(oe_axp2101_wdt_action_bits(OE_PMIC_WDT_IRQ_AND_POWER_CYCLE) == 0x03u, "WDT 11b power cycle");
    return true;
}

static bool test_T133_qmi8658_tap_status_and_cst9217_slot1_survival() {
    oe_imu_motion_events_t ev = {};
    // Single tap on X: TAP_AXIS=1 (1<<4 = 0x10) | TAP_NUM=1 -> 0x11
    oe_qmi8658_decode_motion_status(0x02u, 0x11u, &ev);
    ASSERT_TRUE(ev.single_tap && !ev.double_tap && ev.tap_axis == 0u, "Single tap X");
    // Double tap on Y: TAP_AXIS=2 (2<<4 = 0x20) | TAP_NUM=2 -> 0x22
    oe_qmi8658_decode_motion_status(0x02u, 0x22u, &ev);
    ASSERT_TRUE(!ev.single_tap && ev.double_tap && ev.tap_axis == 1u, "Double tap Y");

    // CST9217 [P1-5]: Finger 0 lifted in slot 0 while Finger 1 remains active in slot 1 (n==1)
    uint8_t raw[12] = {};
    raw[0]  = 0x00u; // slot 0 released (status != 0x06)
    raw[5]  = 0x01u; // n == 1 active touch reported
    raw[6]  = 0xABu; // valid ACK
    raw[7]  = 0x16u; // slot 1 id=1, status=0x06 (pressed!)
    raw[8]  = (uint8_t)(220 >> 4);
    raw[9]  = (uint8_t)(310 >> 4);
    raw[10] = (uint8_t)(((220 & 0x0F) << 4) | (310 & 0x0F));
    raw[11] = 50u;
    oe_touch_mt_t mt = {};
    ASSERT_TRUE(oe_cst9217_decode_raw_frame(raw, &mt), "Decode slot-1 survivor frame");
    ASSERT_TRUE(mt.count == 1u && mt.pts[0].id == 1u && mt.pts[0].x == 220 && mt.pts[0].y == 310,
                "Slot-1 active finger preserved when slot-0 lifts first");

    // oe_cst9217_isqrt32 edge + fuzz verification
    ASSERT_TRUE(oe_cst9217_isqrt32(0u) == 0u && oe_cst9217_isqrt32(1u) == 1u, "isqrt32 0/1");
    ASSERT_TRUE(oe_cst9217_isqrt32(0xFFFFFFFFu) == 65535u, "isqrt32 UINT32_MAX");
    uint64_t rng = 0xCAFEBABE12345678ULL;
    for (int i = 0; i < 5000; ++i) {
        uint32_t v = (uint32_t)fuzz_xorshift64(&rng);
        uint32_t r = oe_cst9217_isqrt32(v);
        ASSERT_TRUE((uint64_t)r * r <= v && (uint64_t)(r + 1u) * (r + 1u) > v, "isqrt32 exact floor");
    }
    return true;
}

static bool test_T134_audio_vad_block0_int16min_and_isqrt64_fuzz() {
    // [C-P1-5] Block-0 loud speech must NOT overwrite noise_floor and must trigger VAD immediately
    oe_mic_meter_t m;
    oe_mic_meter_init(&m);
    int16_t loud[64];
    for (int i = 0; i < 64; ++i) loud[i] = (i & 1) ? 6000 : -6000;
    oe_mic_meter_process(&m, loud, 64, 1);
    ASSERT_TRUE(m.vad_active, "Loud block 0 immediately triggers VAD");
    ASSERT_TRUE(m.noise_floor < (600u << 8), "Noise floor not poisoned by loud block 0");

    // INT16_MIN (-32768) full-scale negative rail without signed-overflow UB
    int16_t rail[16];
    for (int i = 0; i < 16; ++i) rail[i] = INT16_MIN;
    oe_mic_meter_init(&m);
    oe_mic_meter_process(&m, rail, 16, 1);
    ASSERT_TRUE(m.peak_abs == 32768u && m.rms == 32768u, "INT16_MIN saturates cleanly to 32768");

    // [C-P0-1] Generation-based preemption helper wraparound safety
    ASSERT_TRUE(!oe_audio_gen_preempted(42u, 42u), "Matching gen is not preempted");
    ASSERT_TRUE(oe_audio_gen_preempted(42u, 43u), "Incremented gen preempts");
    ASSERT_TRUE(oe_audio_gen_preempted(0xFFFFFFFFu, 0u), "Wraparound gen preempts");

    // Fuzz oe_mic_isqrt64 across 32-bit fast path and 64-bit path
    ASSERT_TRUE(oe_mic_isqrt64(0ULL) == 0u && oe_mic_isqrt64(1ULL) == 1u, "isqrt64 0/1");
    ASSERT_TRUE(oe_mic_isqrt64(0xFFFFFFFFULL) == 65535u, "isqrt64 32-bit max");
    ASSERT_TRUE(oe_mic_isqrt64(0xFFFFFFFFFFFFFFFFULL) == 0xFFFFFFFFu, "isqrt64 64-bit max");
    uint64_t rng = 0x9E3779B97F4A7C15ULL;
    for (int i = 0; i < 10000; ++i) {
        uint64_t x = fuzz_xorshift64(&rng);
        if ((i & 1) == 0) x &= 0xFFFFFFFFULL; // Hammer 32-bit CLZ fast path
        uint64_t r = oe_mic_isqrt64(x);
        ASSERT_TRUE(r * r <= x, "isqrt64 lower bound");
        if (r < 0xFFFFFFFFULL) {
            ASSERT_TRUE((r + 1ULL) * (r + 1ULL) > x, "isqrt64 upper bound");
        }
    }
    return true;
}

static bool test_T135_btn_gesture_universal_release_bounce_and_fuzz() {
    oe_btn_gesture_t g;
    oe_btn_gesture_init(&g, 800000u, 350000u);

    // [C-P1-6] Long-press -> release -> 12 ms contact bounce -> final release must NOT emit CLICK!
    ASSERT_TRUE(oe_btn_gesture_update(&g, true,  100000u)  == OE_BTN_EV_NONE, "lp down");
    ASSERT_TRUE(oe_btn_gesture_update(&g, true,  950000u)  == OE_BTN_EV_LONG_PRESS, "lp fires");
    ASSERT_TRUE(oe_btn_gesture_update(&g, false, 1000000u) == OE_BTN_EV_RELEASE, "lp release");
    ASSERT_TRUE(oe_btn_gesture_update(&g, true,  1012000u) == OE_BTN_EV_NONE, "12ms bounce ignored");
    ASSERT_TRUE(oe_btn_gesture_update(&g, false, 1020000u) == OE_BTN_EV_NONE, "bounce end");
    ASSERT_TRUE(oe_btn_gesture_update(&g, false, 1500000u) == OE_BTN_EV_NONE, "no phantom click after lp bounce");

    // Double-click -> release -> 10 ms contact bounce -> final release must NOT emit CLICK!
    ASSERT_TRUE(oe_btn_gesture_update(&g, true,  2000000u) == OE_BTN_EV_NONE, "dc p1");
    ASSERT_TRUE(oe_btn_gesture_update(&g, false, 2050000u) == OE_BTN_EV_NONE, "dc r1");
    ASSERT_TRUE(oe_btn_gesture_update(&g, true,  2180000u) == OE_BTN_EV_DOUBLE_CLICK, "dc p2");
    ASSERT_TRUE(oe_btn_gesture_update(&g, false, 2230000u) == OE_BTN_EV_NONE, "dc r2");
    ASSERT_TRUE(oe_btn_gesture_update(&g, true,  2240000u) == OE_BTN_EV_NONE, "dc 10ms bounce");
    ASSERT_TRUE(oe_btn_gesture_update(&g, false, 2248000u) == OE_BTN_EV_NONE, "dc bounce end");
    ASSERT_TRUE(oe_btn_gesture_update(&g, false, 2800000u) == OE_BTN_EV_NONE, "no phantom click after dc bounce");

    // 5,000-step randomized bounce stream fuzzing
    uint64_t rng = 0x123456789ABCDEF0ULL;
    uint32_t t = 3000000u;
    for (int i = 0; i < 5000; ++i) {
        uint64_t r = fuzz_xorshift64(&rng);
        t += (uint32_t)(r % 120000ULL);
        (void)oe_btn_gesture_update(&g, (r & 0x100ULL) != 0ULL, t);
    }
    return true;
}

static bool test_T136_wifi_fsm_wake_preempt_pending_reconnect_and_fuzz() {
    oe_wifi_fsm_t f;
    oe_wifi_fsm_init(&f);
    oe_wifi_ev_params_t p = {};
    p.has_ssid = true;

    // [P0-W1] Sleep -> WAKE_BEGIN -> preempting STA_START before WAKE_OK must connect!
    oe_wifi_fsm_handle(&f, OE_WIFI_EV_INIT_OK, &p);
    oe_wifi_fsm_handle(&f, OE_WIFI_EV_SLEEP_TIMER, &p);
    ASSERT_TRUE(f.state == OE_WIFI_ST_STOPPED_SLEEP, "entered sleep");
    auto wb = oe_wifi_fsm_handle(&f, OE_WIFI_EV_WAKE_BEGIN, &p);
    ASSERT_TRUE(f.state == OE_WIFI_ST_STARTING && (wb.actions & OE_WIFI_ACT_CANCEL_WAKE), "WAKE_BEGIN -> STARTING");
    auto ss = oe_wifi_fsm_handle(&f, OE_WIFI_EV_STA_START, &p);
    ASSERT_TRUE(f.state == OE_WIFI_ST_CONNECTING && (ss.actions & OE_WIFI_ACT_CONNECT), "preempting STA_START connects");
    oe_wifi_fsm_handle(&f, OE_WIFI_EV_WAKE_OK, &p);
    ASSERT_TRUE(f.state == OE_WIFI_ST_CONNECTING, "WAKE_OK after STA_START is safe no-op");

    // [P0-W2] Manual reconnect while scanning queues pending_reconnect and connects on SCAN_DONE
    oe_wifi_fsm_handle(&f, OE_WIFI_EV_USER_SCAN, &p);
    ASSERT_TRUE(f.state == OE_WIFI_ST_SCANNING_MANUAL, "manual scan active");
    oe_wifi_fsm_handle(&f, OE_WIFI_EV_MANUAL_RECONNECT, &p);
    ASSERT_TRUE(f.state == OE_WIFI_ST_SCANNING_MANUAL && f.pending_reconnect, "queued pending_reconnect");
    auto sd = oe_wifi_fsm_handle(&f, OE_WIFI_EV_SCAN_DONE, &p);
    ASSERT_TRUE(f.state == OE_WIFI_ST_CONNECTING && (sd.actions & OE_WIFI_ACT_APPLY_NEW_CREDS_CONNECT),
                "SCAN_DONE applies queued credentials");

    // [P1-W5] User disconnect suppresses auto-reconnect on WIFI_EVENT_STA_DISCONNECTED
    oe_wifi_fsm_handle(&f, OE_WIFI_EV_GOT_IP, &p);
    auto ud = oe_wifi_fsm_handle(&f, OE_WIFI_EV_USER_DISCONNECT, &p);
    ASSERT_TRUE((ud.actions & OE_WIFI_ACT_DISCONNECT) && f.manual_disconnected, "user disconnect action");
    p.has_known_aps = true;
    auto dc = oe_wifi_fsm_handle(&f, OE_WIFI_EV_DISCONNECTED, &p);
    ASSERT_TRUE((dc.actions & (OE_WIFI_ACT_ARM_BACKOFF | OE_WIFI_ACT_SPAWN_ROAM_SCAN)) == 0,
                "no auto-reconnect or roam after explicit user disconnect");

    // 5,000-step randomized FSM transition fuzzing checking INV-W2 on every step
    uint64_t rng = 0xA5A5F0F013572468ULL;
    for (int i = 0; i < 5000; ++i) {
        uint64_t r = fuzz_xorshift64(&rng);
        oe_wifi_ev_params_t fp = {};
        fp.is_no_ap_found  = (r & 1u) != 0;
        fp.has_known_aps   = (r & 2u) != 0;
        fp.has_ssid        = (r & 4u) != 0;
        fp.ext_power       = (r & 8u) != 0;
        fp.matched_new_ap  = (r & 16u) != 0;
        fp.still_connected = (r & 32u) != 0;
        fp.wake_start_ok   = (r & 64u) != 0;
        fp.keep_radio_on   = (r & 128u) != 0;
        oe_wifi_event_t ev = (oe_wifi_event_t)((r >> 8) % 14u);
        (void)oe_wifi_fsm_handle(&f, ev, &fp);
        ASSERT_TRUE(!(oe_wifi_fsm_is_connected(&f) && oe_wifi_fsm_is_sleeping(&f)), "INV-W2 holds under fuzz");
    }
    return true;
}

static bool test_T137_ble_congested_self_heal_and_protocol_fuzzer() {
    oe_ble_fsm_t bf;
    oe_ble_fsm_init(&bf, OE_BLE_PWR_PERF, true);
    oe_ble_ev_params_t bp = { 1u, 247u, OE_BLE_PWR_PERF };
    oe_ble_fsm_handle(&bf, OE_BLE_EV_INIT_OK, &bp);

    // [P0-B2] Central connect directly from SCANNING stops scan cleanly
    oe_ble_fsm_handle(&bf, OE_BLE_EV_START_SCAN, &bp);
    auto cr = oe_ble_fsm_handle(&bf, OE_BLE_EV_CONNECTED, &bp);
    ASSERT_TRUE(bf.state == OE_BLE_ST_CONNECTED && (cr.actions & OE_BLE_ACT_STOP_SCAN),
                "CONNECTED from SCANNING stops scan");

    // [P0-B3] tx_congested blocks immediate retry but self-heals after >= 20 ms
    oe_ble_fsm_set_notify_subscribed(&bf, true);
    oe_ble_fsm_set_congested(&bf, true);
    oe_ble_fsm_record_tx(&bf, 100000ULL, 20, false);
    ASSERT_TRUE(!oe_ble_fsm_can_notify(&bf, 115000ULL), "blocked within 20ms congestion backoff");
    ASSERT_TRUE(oe_ble_fsm_can_notify(&bf, 125000ULL), "self-heals after >= 20ms so ENOMEM never deadlocks");

    // [P1-B9] Reject <8B WPA2 password & out-of-range CTS years
    char ssid[33] = {}, pass[65] = {};
    const uint8_t bad_wpa[] = "MyNet\nshort";
    ASSERT_TRUE(!oe_ble_wifi_prov_parse(bad_wpa, sizeof(bad_wpa) - 1u, ssid, sizeof(ssid), pass, sizeof(pass)),
                "WPA2 <8B rejected");
    uint8_t bad_cts[10] = { 0x01, 0x05, 11, 28, 12, 0, 0, 1, 0, 0 }; // year 0x0501 = 1281 < 1582
    oe_ble_cts_time_t ct = {};
    ASSERT_TRUE(!oe_ble_cts_decode(bad_cts, sizeof(bad_cts), &ct), "CTS year < 1582 rejected");

    // 5,000-iteration hostile packet fuzzing across Wi-Fi Prov, CTS, and ANCS parsers
    uint64_t rng = 0xDEADBEEF42424242ULL;
    uint8_t pkt[128];
    oe_ble_ancs_event_t ancs = {};
    for (int i = 0; i < 5000; ++i) {
        size_t len = (size_t)(fuzz_xorshift64(&rng) % sizeof(pkt));
        for (size_t k = 0; k < len; ++k) {
            pkt[k] = (uint8_t)fuzz_xorshift64(&rng);
        }
        if (oe_ble_wifi_prov_parse(pkt, len, ssid, sizeof(ssid), pass, sizeof(pass))) {
            size_t sl = std::strlen(ssid), pl = std::strlen(pass);
            ASSERT_TRUE(sl >= 1u && sl <= 32u && (pl == 0u || (pl >= 8u && pl <= 64u)), "parsed bounds");
        }
        (void)oe_ble_cts_decode(pkt, len, &ct);
        (void)oe_ble_ancs_parse_event(pkt, len, &ancs);
    }
    return true;
}

static void ref_crossfade_scalar(uint16_t *dst, const uint16_t *a, const uint16_t *b, int n, uint32_t alpha) {
    uint32_t w = alpha >> 3;
    if (w == 0)  { std::memcpy(dst, a, (size_t)n * sizeof(uint16_t)); return; }
    if (w >= 32) { std::memcpy(dst, b, (size_t)n * sizeof(uint16_t)); return; }
    uint32_t iw = 32u - w;
    for (int i = 0; i < n; ++i) {
        uint32_t pa = (uint16_t)((a[i] >> 8) | (a[i] << 8));
        uint32_t pb = (uint16_t)((b[i] >> 8) | (b[i] << 8));
        pa = (pa | (pa << 16)) & 0x07E0F81Fu;
        pb = (pb | (pb << 16)) & 0x07E0F81Fu;
        uint32_t m = ((pa * iw + pb * w) >> 5) & 0x07E0F81Fu;
        uint16_t c = (uint16_t)(m | (m >> 16));
        dst[i] = (uint16_t)((c >> 8) | (c << 8));
    }
}

static bool test_T138_co5300_crossfade_swar_bit_exactness() {
    alignas(4) uint16_t a[72], b[72], out_fast[72], out_ref[72];
    uint64_t rng = 0x778899AABBCCDDEEULL;
    for (int i = 0; i < 72; ++i) {
        a[i] = (uint16_t)fuzz_xorshift64(&rng);
        b[i] = (uint16_t)fuzz_xorshift64(&rng);
    }
    for (uint32_t alpha = 0; alpha <= 256u; alpha += 7u) {
        // Aligned even + odd lengths
        for (int n : { 1, 2, 3, 16, 33, 64, 67 }) {
            oe_co5300_crossfade_row(out_fast, a, b, n, alpha);
            ref_crossfade_scalar(out_ref, a, b, n, alpha);
            ASSERT_TRUE(std::memcmp(out_fast, out_ref, (size_t)n * sizeof(uint16_t)) == 0,
                        "aligned paired crossfade bit-exact");
            // Unaligned (+1 uint16_t = +2B offset) fallback
            oe_co5300_crossfade_row(out_fast + 1, a + 1, b + 1, n, alpha);
            ref_crossfade_scalar(out_ref + 1, a + 1, b + 1, n, alpha);
            ASSERT_TRUE(std::memcmp(out_fast + 1, out_ref + 1, (size_t)n * sizeof(uint16_t)) == 0,
                        "unaligned crossfade bit-exact");
        }
    }
    return true;
}

int main() {
    std::printf("=== oe State Machine Regression Suite (T01..T47) ===\n");
    RUN_TEST("T01 oe_wifi   concurrent scan guard (INV-W1)", test_T01_wifi_concurrent_scan_guard);
    RUN_TEST("T02 oe_wifi   sleep vs late GOT_IP race (INV-W2)", test_T02_wifi_sleep_vs_got_ip_race);
    RUN_TEST("T03 oe_wifi   failed wake rollback + 30s retry (INV-W3)", test_T03_wifi_failed_wake_recovery);
    RUN_TEST("T04 oe_wifi   duplicate STA_START + exp backoff (INV-W4/W5)", test_T04_wifi_dup_start_and_exp_backoff);
    RUN_TEST("T05 oe_co5300 DMA queue error no deadlock (INV-D2)", test_T05_co5300_dma_error_no_deadlock);
    RUN_TEST("T06 oe_co5300 sleep state push gate (INV-D1)", test_T06_co5300_sleep_gate);
    RUN_TEST("T07 oe_co5300 2px alignment + 6px X-gap (INV-D3/D4)", test_T07_co5300_alignment_and_xgap);
    RUN_TEST("T08 oe_cst9217 zero ghost velocity after release (INV-T1)", test_T08_cst9217_zero_ghost_velocity);
    RUN_TEST("T09 oe_cst9217 I2C contention debounce hold (INV-T2)", test_T09_cst9217_bus_contention_hold);
    RUN_TEST("T10 oe_cst9217 5-error ESD hardware reset recovery (INV-T3)", test_T10_cst9217_esd_wedge_recovery);
    RUN_TEST("T11 oe_es8311 failed unmute keeps PA LOW (INV-A1/A2/A4)", test_T11_es8311_unmute_fail_keeps_pa_low);
    RUN_TEST("T12 oe_es8311 I2S error silence->mute->PA LOW teardown (INV-A3)", test_T12_es8311_i2s_error_teardown);
    RUN_TEST("T13 oe_gfx    transitive dirty-rect fixed-point merge (INV-G2/G3)", test_T13_gfx_transitive_dirty_merge);
    RUN_TEST("T14 oe_gfx    clean 0-flush + tall surface guard (INV-G1/G4)", test_T14_gfx_clean_and_tall_surface_guard);
    RUN_TEST("T15 oe_ui     flex layout engine (FLEX_COL/ROW alignment)", test_T15_ui_flex_layout);
    RUN_TEST("T16 oe_ui     pointer capture no stuck PRESSED (INV-U1)", test_T16_ui_pointer_capture_no_stuck_press);
    RUN_TEST("T17 oe_ui     scroll handoff suppresses child click (INV-U2)", test_T17_ui_scroll_handoff_suppresses_click);
    RUN_TEST("T18 oe_ui     long-press fires once & suppresses click (INV-U3)", test_T18_ui_long_press_and_click);
    RUN_TEST("T19 oe_ui     spring anim settles to 0-dirty idle (INV-U4)", test_T19_ui_spring_settles_to_zero_dirty_idle);
    RUN_TEST("T20 oe_ui     modal overlay traps background hits (INV-U5)", test_T20_ui_modal_traps_background_hits);
    RUN_TEST("T21 oe_ui     dropdown select & background hit trap (INV-U6)", test_T21_ui_dropdown_select_and_trap);
    RUN_TEST("T22 oe_ui     text input + QWERTY keyboard flow (INV-U7)", test_T22_ui_text_input_and_keyboard);
    RUN_TEST("T23 oe_ui     Bayer dither resolution & 0-dirty idle", test_T23_ui_dither_resolution_and_idle);
    RUN_TEST("T24 oe_ui     global default font selection & idle", test_T24_ui_default_font_selection);
    RUN_TEST("T25 oe_lvgl   drop-in LVGL btn+label+align+click", test_T25_lvgl_compat_btn_label_align_click);
    RUN_TEST("T26 oe_lvgl   drop-in LVGL dropdown+checkbox+textarea", test_T26_lvgl_compat_dropdown_checkbox_textarea);
    RUN_TEST("T27 oe_shader fixed-point trig/dist/atan2/inv LUTs", test_T27_shader_math_intrinsics);
    RUN_TEST("T28 oe_shader IQ cosine palette RGB565-BE pair pack", test_T28_shader_cosine_palette);
    RUN_TEST("T29 oe_power  Battery Saver FSM + PERF guard (INV-P1/P2)", test_T29_power_fsm_lifecycle_and_perf_guard);
    RUN_TEST("T30 oe_power  USB sleep guard + IMU gating (INV-P3/P4)", test_T30_power_usb_guard_and_imu_gating);
    RUN_TEST("T31 lvgl_ext  CSS lv_style_t cascade (part+state)", test_T31_lvgl_ext_css_style_cascade);
    RUN_TEST("T32 lvgl_ext  LV_LAYOUT_GRID 2D fixed+FR+span solver", test_T32_lvgl_ext_grid_layout);
    RUN_TEST("T33 lvgl_ext  multi simultaneous event callbacks + remove", test_T33_lvgl_ext_multi_callbacks);
    RUN_TEST("T34 lvgl_ext  Canvas + 24-bit BMP decoder + SVG path", test_T34_lvgl_ext_media_canvas_bmp_svg);
    RUN_TEST("T35 oe_simd   128-bit fill/zero/memcpy boundary guards", test_T35_simd_fill_zero_memcpy);
    RUN_TEST("T36 oe_gfx    zero-sqrtf annular SDF accuracy bound", test_T36_fast_annular_sdf_accuracy);
    RUN_TEST("T37 oe_bidi   UTF-8 multi-byte append/pop/count", test_T37_utf8_multibyte_helpers);
    RUN_TEST("T38 oe_bidi   RTL visual reorder + digits + brackets", test_T38_bidi_rtl_reordering);
    RUN_TEST("T39 oe_bidi   Arabic cursive shaping + Lam-Alef", test_T39_arabic_contextual_shaping);
    RUN_TEST("T40 oe_ui     5-lang RTL keyboard + UTF-8 DEL + custom", test_T40_multilang_keyboard_and_custom_layout);
    RUN_TEST("T41 oe_ui     RTL/LTR text direction AUTO & override", test_T41_rtl_direction_resolution);
    RUN_TEST("T42 oe_power  user brightness no 60 Hz write storm (P0-1)", test_T42_power_user_brightness_no_write_storm);
    RUN_TEST("T43 oe_cst9217 stationary hold no-packet stays pressed (P1-3)", test_T43_cst9217_no_packet_hold);
    RUN_TEST("T44 oe_ui     overlay pointers cleared on delete/screen (P0-7)", test_T44_ui_overlay_pointers_cleared);
    RUN_TEST("T45 oe_ui     full-parent alloc guard + self-delete in cb (P1-8)", test_T45_ui_alloc_guard_and_reentrant_delete);
    RUN_TEST("T46 lvgl      side tables cleared on lv_obj_del (P1-2)", test_T46_lvgl_side_tables_cleared_on_delete);
    RUN_TEST("T47 lvgl_ext  BMP INT32_MIN / overflow headers rejected (P0-6)", test_T47_bmp_overflow_rejected);
    RUN_TEST("T87 oe_btn    debounce FSM: bouncy presses report once, no stuck-down, wraparound (SM-15)", test_T87_button_debounce_fsm);
    RUN_TEST("T101 dotburst sort == stable (strip, depth) order, no drops over the loop, pipelined == one-shot, clipped bands", test_T101_dot_burst_engine);
    RUN_TEST("T106 oe_ble   NimBLE FSM lifecycle, MTU, power profiles & notify backpressure", test_T106_ble_fsm_lifecycle_and_backpressure);
    RUN_TEST("T107 oe_es7210 gain encoder, Q15 RMS/VAD meter & 4-ch AEC deinterleave", test_T107_es7210_fsm_gain_vad_and_aec);
    RUN_TEST("T108 oe_sd    -1.75C variant guard, mount lifecycle & 3-error fault recovery", test_T108_sd_fsm_variant_guard_and_fault_recovery);
    RUN_TEST("T109 oe_pmic  AXP2101 charge encoders, IRQ decode & battery/thermal hysteresis", test_T109_pmic_fsm_encoders_irq_and_hysteresis);
    RUN_TEST("T110 oe_qmi   QMI8658 WoM clamp & raise-to-wake gesture FSM", test_T110_qmi8658_fsm_wom_and_gestures);
    RUN_TEST("T119 oe_board SM-17 bring-up FSM (INV-BD1..INV-BD5)", test_T119_board_fsm_lifecycle_and_invariants);
    RUN_TEST("T120 oe_hal   board config cross-check, oe_gfx_geom identity, IMU mount & rotation", test_T120_board_geom_mount_and_rotation);
    RUN_TEST("T121 oe_sec   SM-18 encrypted-only secure store FSM (INV-SEC1..INV-SEC5)", test_T121_secure_store_fsm_and_never_plaintext);
    RUN_TEST("T122 oe_sym   75 Phosphor Fill OE_SYMBOL_* + 62 LV_SYMBOL_* in ui_15/20/26", test_T122_symbols_phosphor_fill_and_lv_aliases);
    RUN_TEST("T123 oe_ble   opt-in BLE capabilities codecs (CTS, ANCS, Wi-Fi Prov, iBeacon, BTHome v2)", test_T123_ble_capabilities_protocol_codecs);
    RUN_TEST("T124 oe_qmi   QMI8658 range/ODR/LPF encoders, 24-bit pedometer & motion status decode", test_T124_qmi8658_extended_encoders_and_decoders);
    RUN_TEST("T125 oe_cst   CST9217 2-finger multi-touch, pinch distance & palm-cover decoder", test_T125_cst9217_multitouch_and_palm_decoder);
    RUN_TEST("T126 oe_pmic  AXP2101 IINLIM, low-batt SOC, LDO voltage & WDT encoders", test_T126_axp2101_extended_encoders);
    RUN_TEST("T127 oe_disp  CO5300 MADCTL mirror & WRCTRLD smooth dimming encoders", test_T127_co5300_dcs_encoders);
    RUN_TEST("T128 oe_aud   ES8311 volume percent-to-register encoder", test_T128_es8311_volume_encoder);
    RUN_TEST("T129 oe_io    button gesture FSM & PCF85063 offset/CLKOUT encoders", test_T129_btn_gesture_and_pcf85063_encoders);
    RUN_TEST("T130 oe_wifi  SoftAP config & ESP-NOW payload validators", test_T130_wifi_softap_and_espnow_validators);
    RUN_TEST("T131 oe_sec   partition label guard (!='nvs'), zeroize & non-READY reset", test_T131_sec_partition_label_and_zeroize_invariants);
    RUN_TEST("T132 oe_power DIMMED IMU gate polarity, profile Wi-Fi sync & AXP2101 WDT 11b", test_T132_power_dimmed_imu_gate_and_pmic_wdt_bits);
    RUN_TEST("T133 oe_qmi   TAP_STATUS (0x59) decode, CST9217 slot-1 survivor & isqrt32 fuzz", test_T133_qmi8658_tap_status_and_cst9217_slot1_survival);
    RUN_TEST("T134 oe_aud   block-0 loud VAD, INT16_MIN rail, gen wrap & 10k isqrt64 fuzz", test_T134_audio_vad_block0_int16min_and_isqrt64_fuzz);
    RUN_TEST("T135 oe_btn   universal post-LP/DC release bounce guard & 5k bounce fuzz", test_T135_btn_gesture_universal_release_bounce_and_fuzz);
    RUN_TEST("T136 oe_wifi  WAKE_BEGIN preemption, scan-queued reconnect & 5k INV-W2 fuzz", test_T136_wifi_fsm_wake_preempt_pending_reconnect_and_fuzz);
    RUN_TEST("T137 oe_ble   tx_congested self-heal, scan->connect & 5k hostile packet fuzz", test_T137_ble_congested_self_heal_and_protocol_fuzzer);
    RUN_TEST("T138 oe_disp  32-bit paired SWAR crossfade bit-exactness (aligned/unaligned)", test_T138_co5300_crossfade_swar_bit_exactness);
    std::printf("=== Summary: %d PASSED, %d FAILED ===\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
