// Host-compiled regression test suite verifying all 14 state-machine invariants (T01..T14)
// documented in docs/STATE_MACHINES.md. Compiles the EXACT production FSM headers directly.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <vector>
#include <string>

#include "ws_wifi_fsm.h"
#include "ws_co5300_fsm.h"
#include "ws_cst9217_fsm.h"
#include "ws_es8311_fsm.h"
#include "ws_gfx_dirty.h"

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
// SM-1: ws_wifi (Issue #1 — T01..T04)
// ============================================================================

// T01: Concurrent manual scan + roam disconnect cannot spawn two scans (INV-W1)
static bool test_T01_wifi_concurrent_scan_guard() {
    ws_wifi_fsm_t fsm;
    ws_wifi_fsm_init(&fsm);
    ws_wifi_ev_params_t p = {};
    p.has_ssid = true;
    p.has_known_aps = true;

    ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_INIT_OK, &p);
    ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_STA_START, &p);

    // User triggers manual scan -> claims SCANNING_MANUAL atomically
    auto r1 = ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_USER_SCAN, &p);
    ASSERT_TRUE((r1.actions & WS_WIFI_ACT_SPAWN_MANUAL_SCAN) != 0, "first user scan must spawn");
    ASSERT_TRUE(fsm.state == WS_WIFI_ST_SCANNING_MANUAL, "state must be SCANNING_MANUAL");

    // Concurrent second user scan MUST be rejected
    auto r2 = ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_USER_SCAN, &p);
    ASSERT_TRUE((r2.actions & (WS_WIFI_ACT_SPAWN_MANUAL_SCAN | WS_WIFI_ACT_SPAWN_ROAM_SCAN)) == 0,
                "second concurrent user scan must NOT spawn");
    ASSERT_TRUE(fsm.rejected_concurrent_scans == 1, "rejected scan counter must increment");

    // Concurrent NO_AP_FOUND disconnect while manual scan runs MUST NOT spawn roam scan
    p.is_no_ap_found = true;
    auto r3 = ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_DISCONNECTED, &p);
    ASSERT_TRUE((r3.actions & WS_WIFI_ACT_SPAWN_ROAM_SCAN) == 0,
                "disconnect during active scan must NOT spawn roam scan");
    ASSERT_TRUE(fsm.state == WS_WIFI_ST_SCANNING_MANUAL, "must remain SCANNING_MANUAL");
    return true;
}

// T02: enter_sleep vs concurrent GOT_IP cannot reach CONNECTED && SLEEPING (INV-W2)
static bool test_T02_wifi_sleep_vs_got_ip_race() {
    ws_wifi_fsm_t fsm;
    ws_wifi_fsm_init(&fsm);
    ws_wifi_ev_params_t p = {};
    p.has_ssid = true;
    p.ext_power = false;

    ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_INIT_OK, &p);
    ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_STA_START, &p);
    ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_GOT_IP, &p);
    ASSERT_TRUE(ws_wifi_fsm_is_connected(&fsm) && !ws_wifi_fsm_is_sleeping(&fsm), "must be connected only");

    // Sleep timer fires on battery
    auto r_slp = ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_SLEEP_TIMER, &p);
    ASSERT_TRUE((r_slp.actions & WS_WIFI_ACT_STOP_RADIO) != 0, "sleep must stop radio");
    ASSERT_TRUE((r_slp.actions & WS_WIFI_ACT_ARM_WAKE_6H) != 0, "sleep must arm 6h wake timer");
    ASSERT_TRUE(ws_wifi_fsm_is_sleeping(&fsm) && !ws_wifi_fsm_is_connected(&fsm), "must be sleeping only");

    // Late GOT_IP racing from sys_evt task MUST be ignored while STOPPED_SLEEP
    auto r_late = ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_GOT_IP, &p);
    ASSERT_TRUE(r_late.actions == WS_WIFI_ACT_NONE, "late GOT_IP in sleep must do nothing");
    ASSERT_TRUE(ws_wifi_fsm_is_sleeping(&fsm) && !ws_wifi_fsm_is_connected(&fsm),
                "INV-W2 violated: connected && sleeping must be impossible");
    ASSERT_TRUE(fsm.late_got_ip_ignored == 1, "late GOT_IP counter must increment");
    return true;
}

// T03: Failed esp_wifi_start() during wake rolls back to STOPPED_SLEEP with 30s retry timer (INV-W3)
static bool test_T03_wifi_failed_wake_recovery() {
    ws_wifi_fsm_t fsm;
    ws_wifi_fsm_init(&fsm);
    ws_wifi_ev_params_t p = {};
    p.has_ssid = true;
    p.ext_power = false;

    ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_INIT_OK, &p);
    ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_STA_START, &p);
    ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_GOT_IP, &p);
    ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_SLEEP_TIMER, &p);
    ASSERT_TRUE(fsm.state == WS_WIFI_ST_STOPPED_SLEEP, "expected STOPPED_SLEEP");

    // Wake fails (esp_wifi_start() != ESP_OK)
    auto r_fail = ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_WAKE_FAIL, &p);
    ASSERT_TRUE(fsm.state == WS_WIFI_ST_STOPPED_SLEEP, "must roll back to STOPPED_SLEEP");
    ASSERT_TRUE((r_fail.actions & WS_WIFI_ACT_ARM_WAKE_RETRY_30S) != 0,
                "must arm 30s retry timer so radio is never permanently dead");

    // Subsequent retry succeeds
    auto r_ok = ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_WAKE_OK, &p);
    ASSERT_TRUE(fsm.state == WS_WIFI_ST_STARTING, "wake ok must enter STARTING");
    ASSERT_TRUE((r_ok.actions & WS_WIFI_ACT_CANCEL_WAKE) != 0, "wake ok must cancel wake timer");
    return true;
}

// T04: Duplicate STA_START ignores second connect() + exponential backoff caps at 60s (INV-W4, INV-W5)
static bool test_T04_wifi_dup_start_and_exp_backoff() {
    ws_wifi_fsm_t fsm;
    ws_wifi_fsm_init(&fsm);
    ws_wifi_ev_params_t p = {};
    p.has_ssid = true;
    p.has_known_aps = false;

    ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_INIT_OK, &p);
    auto r1 = ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_STA_START, &p);
    ASSERT_TRUE((r1.actions & WS_WIFI_ACT_CONNECT) != 0, "first STA_START must connect");
    ASSERT_TRUE(fsm.state == WS_WIFI_ST_CONNECTING, "state must be CONNECTING");

    // Duplicate STA_START while already CONNECTING must be ignored (prevents `sta is connecting` error)
    auto r2 = ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_STA_START, &p);
    ASSERT_TRUE((r2.actions & WS_WIFI_ACT_CONNECT) == 0, "duplicate STA_START must NOT call connect");
    ASSERT_TRUE(fsm.duplicate_sta_starts_ignored == 1, "duplicate counter must increment");

    // Verify exponential backoff sequence: 1500, 3000, 6000, 12000, 30000, 60000, 60000
    const uint32_t expected[7] = { 1500, 3000, 6000, 12000, 30000, 60000, 60000 };
    for (int i = 0; i < 7; i++) {
        auto rd = ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_DISCONNECTED, &p);
        ASSERT_TRUE((rd.actions & WS_WIFI_ACT_ARM_BACKOFF) != 0, "disconnect must arm backoff");
        ASSERT_TRUE(rd.backoff_ms == expected[i], "backoff schedule mismatch");
        auto rt = ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_BACKOFF_TIMER, &p);
        ASSERT_TRUE((rt.actions & WS_WIFI_ACT_CONNECT) != 0, "backoff timer must reconnect");
    }

    // GOT_IP resets backoff back to 1500 ms
    ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_GOT_IP, &p);
    auto rd_after = ws_wifi_fsm_handle(&fsm, WS_WIFI_EV_DISCONNECTED, &p);
    ASSERT_TRUE(rd_after.backoff_ms == 1500, "GOT_IP must reset exponential backoff to 1500 ms");
    return true;
}

// ============================================================================
// SM-2: ws_co5300 (Issue #2 — T05..T07)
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
    auto res = ws_co5300_run_pingpong_dma(6, mock_dma_queue, mock_dma_wait, &ctx);
    ASSERT_TRUE(res.aborted_on_error, "must report abort on error");
    ASSERT_TRUE(res.chunks_queued == 3, "must record exactly 3 queued chunks before chunk 3 failed");
    ASSERT_TRUE(res.chunks_drained == 3, "must drain exactly 3 queued chunks");
    ASSERT_TRUE(ctx.active_in_flight == 0, "zero transactions left in flight");
    ASSERT_TRUE(ctx.underflow_deadlocks == 0, "must never call wait_fn when in_flight == 0");
    ASSERT_TRUE(ctx.max_in_flight == 2, "ping-pong must achieve depth 2 prior to error");

    // Failing on chunk 0 must drain 0 chunks
    MockDmaCtx ctx0 = { .fail_on_chunk = 0, .active_in_flight = 0, .max_in_flight = 0, .underflow_deadlocks = 0 };
    auto res0 = ws_co5300_run_pingpong_dma(4, mock_dma_queue, mock_dma_wait, &ctx0);
    ASSERT_TRUE(res0.aborted_on_error && res0.chunks_queued == 0 && res0.chunks_drained == 0,
                "chunk-0 failure must drain 0 chunks");
    ASSERT_TRUE(ctx0.underflow_deadlocks == 0, "no deadlock on chunk-0 failure");
    return true;
}

// T06: push_rect / push_circle_full while SLEEPING or UNINIT sends 0 SPI transactions (INV-D1)
static bool test_T06_co5300_sleep_gate() {
    ASSERT_TRUE(!ws_co5300_can_push(WS_DISP_ST_UNINIT), "UNINIT must reject pixel push");
    ASSERT_TRUE(!ws_co5300_can_push(WS_DISP_ST_SLEEPING), "SLEEPING must reject pixel push");
    ASSERT_TRUE(ws_co5300_can_push(WS_DISP_ST_ACTIVE), "ACTIVE must allow pixel push");
    return true;
}

// T07: Even-boundary alignment + +6 X-gap + OOB clamping (INV-D3, INV-D4)
static bool test_T07_co5300_alignment_and_xgap() {
    // Odd inputs must expand to even start / odd end
    auto r = ws_co5300_align_rect(11, 13, 20, 22);
    ASSERT_TRUE(r.valid, "valid rect expected");
    ASSERT_TRUE(r.x0 == 10 && r.y0 == 12 && r.x1 == 21 && r.y1 == 23, "must 2px even/odd align");
    ASSERT_TRUE((r.w & 1) == 0 && (r.h & 1) == 0, "width & height must be even");
    ASSERT_TRUE((r.x0 + WS_DISP_X_GAP) == 16 && (r.x1 + WS_DISP_X_GAP) == 27, "CASET +6 X-gap verified");

    // Out-of-bounds clamping
    auto r_oob = ws_co5300_align_rect(-10, -5, 500, 500);
    ASSERT_TRUE(r_oob.valid && r_oob.x0 == 0 && r_oob.y0 == 0 && r_oob.x1 == 465 && r_oob.y1 == 465,
                "must clamp cleanly to [0..465]");

    // Inverted / completely offscreen rects rejected
    ASSERT_TRUE(!ws_co5300_align_rect(50, 50, 40, 60).valid, "inverted X must be invalid");
    ASSERT_TRUE(!ws_co5300_align_rect(466, 0, 500, 10).valid, "offscreen X must be invalid");
    return true;
}

// ============================================================================
// SM-3: ws_cst9217 (Issue #3 — T08..T10)
// ============================================================================

// T08: Release emits final flick velocity ONCE, then zeroes stored velocity on subsequent IDLE frames (INV-T1)
static bool test_T08_cst9217_zero_ghost_velocity() {
    ws_touch_fsm_t fsm;
    ws_touch_fsm_init(&fsm);
    ws_touch_sample_t out;
    bool reset = false;

    ws_touch_fsm_step(&fsm, WS_TP_READ_PRESSED, 100, 200, 100000, &out, &reset);
    ASSERT_TRUE(out.just_pressed && out.pressed && !out.just_released, "initial press");
    ws_touch_fsm_step(&fsm, WS_TP_READ_PRESSED, 160, 200, 116000, &out, &reset);
    ASSERT_TRUE(out.pressed && out.vx > 1000.0f, "fast swipe must accumulate positive vx");

    // Finger lifts within 10 ms -> final flick velocity reported ONCE on just_released
    ws_touch_fsm_step(&fsm, WS_TP_READ_RELEASED, 160, 200, 126000, &out, &reset);
    ASSERT_TRUE(out.just_released && !out.pressed && !out.just_pressed, "release edge");
    ASSERT_TRUE(out.vx > 1000.0f, "release frame must report final flick velocity");

    // Next idle frame (fast path AND polled path) MUST report vx == 0, vy == 0!
    ws_touch_fsm_idle_frame(&fsm, &out);
    ASSERT_TRUE(!out.pressed && !out.just_released && out.vx == 0.0f && out.vy == 0.0f,
                "INV-T1 violated: ghost velocity leaked into idle frame");

    ws_touch_fsm_step(&fsm, WS_TP_READ_RELEASED, 160, 200, 142000, &out, &reset);
    ASSERT_TRUE(!out.pressed && !out.just_released && out.vx == 0.0f && out.vy == 0.0f,
                "subsequent released poll must have 0 velocity and no duplicate edge");
    return true;
}

// T09: Transient I2C mutex contention holds PRESSED cleanly without splitting swipe or incrementing fault counter (INV-T2)
static bool test_T09_cst9217_bus_contention_hold() {
    ws_touch_fsm_t fsm;
    ws_touch_fsm_init(&fsm);
    ws_touch_sample_t out;
    bool reset = false;

    ws_touch_fsm_step(&fsm, WS_TP_READ_PRESSED, 200, 200, 100000, &out, &reset);
    ASSERT_TRUE(fsm.state == WS_TP_ST_PRESSED, "pressed");

    // 3 consecutive I2C mutex timeouts spanning 30 ms (< 45 ms) during audio/RTC traffic
    for (int i = 1; i <= 3; i++) {
        ws_touch_fsm_step(&fsm, WS_TP_READ_BUS_BUSY, 0, 0, 100000 + i * 10000, &out, &reset);
        ASSERT_TRUE(fsm.state == WS_TP_ST_DEBOUNCE_HOLD, "must enter DEBOUNCE_HOLD on BUS_BUSY");
        ASSERT_TRUE(out.pressed && !out.just_released && !out.just_pressed, "must not split swipe");
        ASSERT_TRUE(fsm.consec_i2c_errors == 0 && !reset, "BUS_BUSY must NOT increment hardware fault counter");
    }

    // Touch resumes cleanly without emitting a duplicate just_pressed
    ws_touch_fsm_step(&fsm, WS_TP_READ_PRESSED, 240, 200, 138000, &out, &reset);
    ASSERT_TRUE(fsm.state == WS_TP_ST_PRESSED && out.pressed && !out.just_pressed && out.dx == 40,
                "swipe must resume seamlessly from DEBOUNCE_HOLD");
    return true;
}

// T10: 5 consecutive genuine I2C NACKs trigger hardware TP_RST recovery & release stuck touch (INV-T3)
static bool test_T10_cst9217_esd_wedge_recovery() {
    ws_touch_fsm_t fsm;
    ws_touch_fsm_init(&fsm);
    ws_touch_sample_t out;
    bool reset = false;

    // Finger is pressed when ESD glitches CST9217
    ws_touch_fsm_step(&fsm, WS_TP_READ_PRESSED, 180, 180, 100000, &out, &reset);
    ASSERT_TRUE(fsm.state == WS_TP_ST_PRESSED, "pressed before glitch");

    for (int i = 1; i <= 4; i++) {
        ws_touch_fsm_step(&fsm, WS_TP_READ_I2C_ERR, 0, 0, 100000 + i * 8000, &out, &reset);
        ASSERT_TRUE(!reset, "must not reset before 5 consecutive I2C errors");
    }

    // 5th consecutive I2C error triggers TP_RST recovery & cleanly releases stuck finger
    ws_touch_fsm_step(&fsm, WS_TP_READ_I2C_ERR, 0, 0, 140000, &out, &reset);
    ASSERT_TRUE(reset, "5th consecutive I2C error MUST request hardware TP_RST recovery");
    ASSERT_TRUE(fsm.state == WS_TP_ST_IDLE, "must land in IDLE after recovery");
    ASSERT_TRUE(fsm.recovery_count == 1 && fsm.consec_i2c_errors == 0, "recovery counter updated & streak reset");
    ASSERT_TRUE(!out.pressed && out.just_released && out.vx == 0.0f && out.vy == 0.0f,
                "stuck press must be cleanly released with zero velocity");
    return true;
}

// ============================================================================
// SM-4: ws_es8311 (Issue #4 — T11..T12)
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

static const ws_audio_ops_t k_mock_audio_ops = {
    .codec_unmute  = mock_unmute,
    .codec_mute    = mock_mute,
    .set_pa        = mock_set_pa,
    .write_silence = mock_silence,
};

// T11: Failed ES8311 I2C unmute aborts playback and keeps PA_CTRL == LOW (INV-A1, INV-A2, INV-A4)
static bool test_T11_es8311_unmute_fail_keeps_pa_low() {
    ws_audio_fsm_t fsm;
    ws_audio_fsm_init(&fsm);
    ASSERT_TRUE(ws_audio_fsm_mark_ready(&fsm), "first mark_ready succeeds");
    ASSERT_TRUE(!ws_audio_fsm_mark_ready(&fsm), "INV-A4: second mark_ready is idempotent no-op");

    MockAudioCtx ctx = { .unmute_should_succeed = false, .pa_level = false, .pa_high_transitions = 0, .log = {} };
    bool ok = ws_audio_fsm_begin_play(&fsm, 80, &k_mock_audio_ops, &ctx);
    ASSERT_TRUE(!ok, "begin_play MUST fail when codec I2C unmute fails");
    ASSERT_TRUE(fsm.state == WS_AUD_ST_IDLE_MUTED, "must stay IDLE_MUTED");
    ASSERT_TRUE(!fsm.pa_high && !ctx.pa_level && ctx.pa_high_transitions == 0,
                "INV-A1/A2 violated: PA_CTRL was asserted HIGH despite I2C unmute failure!");
    ASSERT_TRUE(fsm.unmute_fail_count == 1, "unmute_fail_count must increment");
    return true;
}

// T12: Mid-stream I2S write error still runs exact `silence -> mute -> PA LOW` teardown (INV-A3)
static bool test_T12_es8311_i2s_error_teardown() {
    ws_audio_fsm_t fsm;
    ws_audio_fsm_init(&fsm);
    ws_audio_fsm_mark_ready(&fsm);

    MockAudioCtx ctx = { .unmute_should_succeed = true, .pa_level = false, .pa_high_transitions = 0, .log = {} };
    ASSERT_TRUE(ws_audio_fsm_begin_play(&fsm, 75, &k_mock_audio_ops, &ctx), "begin_play succeeds");
    ASSERT_TRUE(fsm.state == WS_AUD_ST_PLAYING && fsm.pa_high && ctx.pa_level, "PA_CTRL HIGH in PLAYING");

    // Simulate mid-stream I2S error -> end_play must still run silence -> mute -> pa_low
    ws_audio_fsm_end_play(&fsm, true, &k_mock_audio_ops, &ctx);
    ASSERT_TRUE(fsm.state == WS_AUD_ST_IDLE_MUTED && !fsm.pa_high && !ctx.pa_level,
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
// SM-5: ws_gfx (Issue #5 — T13..T14)
// ============================================================================

// T13: Transitive dirty-rect merge eliminates overlapping duplicates (A, B, bridge C -> single rect) (INV-G2, INV-G3)
static bool test_T13_gfx_transitive_dirty_merge() {
    ws_dirty_tracker_t t;
    ws_dirty_init(&t, WS_DISP_W, WS_DISP_H);

    // Add two disjoint rects A and B
    ws_dirty_mark(&t, 20, 20, 60, 60);
    ws_dirty_mark(&t, 120, 20, 160, 60);
    ASSERT_TRUE(ws_dirty_get_state(&t) == WS_DIRTY_RECTS && t.count == 2, "A and B initially disjoint");

    // Add bridge rect C spanning [50..130, 20..60] overlapping BOTH A and B!
    // Old non-transitive implementation merged C into A and left A' overlapping B (2 overlapping rects).
    ws_dirty_mark(&t, 50, 20, 130, 60);
    ASSERT_TRUE(ws_dirty_get_state(&t) == WS_DIRTY_RECTS, "must remain DIRTY_RECTS");
    ASSERT_TRUE(t.count == 1, "INV-G2: A, B, and bridge C MUST transitively collapse into 1 rect");
    ASSERT_TRUE(t.rects[0].x0 == 20 && t.rects[0].y0 == 20 &&
                t.rects[0].x1 == 161 && t.rects[0].y1 == 61,
                "INV-G3: merged bounding box must be exact and 2px even/odd aligned");

    // Stress check: add 6 staggered overlapping rects -> verify ZERO pairwise overlaps remain
    ws_dirty_clear(&t);
    ws_dirty_mark(&t, 10, 10, 40, 40);
    ws_dirty_mark(&t, 100, 100, 140, 140);
    ws_dirty_mark(&t, 200, 200, 240, 240);
    ws_dirty_mark(&t, 35, 35, 110, 110);   // bridges rect 0 and rect 1
    ws_dirty_mark(&t, 130, 130, 210, 210); // bridges into rect 2
    for (int i = 0; i < t.count; i++) {
        for (int j = i + 1; j < t.count; j++) {
            ASSERT_TRUE(!ws_rect_overlaps(&t.rects[i], &t.rects[j]),
                        "INV-G2 violated: overlapping dirty rects remained");
        }
    }
    ASSERT_TRUE(t.count == 1, "all 5 chained rects must collapse into 1 non-overlapping rect");
    return true;
}

// T14: Clean surface flushes 0 bytes; tall surface rejects direct gfx_flush safely (INV-G1, INV-G4)
static bool test_T14_gfx_clean_and_tall_surface_guard() {
    ws_dirty_tracker_t screen;
    ws_dirty_init(&screen, WS_DISP_W, WS_DISP_H);
    ASSERT_TRUE(ws_dirty_get_state(&screen) == WS_DIRTY_CLEAN && !ws_dirty_is_dirty(&screen),
                "INV-G1: freshly initialized surface must be DIRTY_CLEAN");
    ASSERT_TRUE(ws_dirty_can_flush_direct(&screen, WS_DISP_H),
                "466px screen surface must allow direct flush");

    ws_dirty_tracker_t tall;
    ws_dirty_init(&tall, WS_DISP_W, 1680);
    ws_dirty_mark(&tall, 10, 900, 200, 960);
    ASSERT_TRUE(ws_dirty_is_dirty(&tall), "tall surface tracks dirty rects in its own coordinate space");
    ASSERT_TRUE(!ws_dirty_can_flush_direct(&tall, WS_DISP_H),
                "INV-G4: tall 1680px surface MUST reject direct gfx_flush (must use flush_viewport)");
    return true;
}

int main() {
    std::printf("=== ws-optimi State Machine Regression Suite (T01..T14) ===\n");
    RUN_TEST("T01 ws_wifi   concurrent scan guard (INV-W1)", test_T01_wifi_concurrent_scan_guard);
    RUN_TEST("T02 ws_wifi   sleep vs late GOT_IP race (INV-W2)", test_T02_wifi_sleep_vs_got_ip_race);
    RUN_TEST("T03 ws_wifi   failed wake rollback + 30s retry (INV-W3)", test_T03_wifi_failed_wake_recovery);
    RUN_TEST("T04 ws_wifi   duplicate STA_START + exp backoff (INV-W4/W5)", test_T04_wifi_dup_start_and_exp_backoff);
    RUN_TEST("T05 ws_co5300 DMA queue error no deadlock (INV-D2)", test_T05_co5300_dma_error_no_deadlock);
    RUN_TEST("T06 ws_co5300 sleep state push gate (INV-D1)", test_T06_co5300_sleep_gate);
    RUN_TEST("T07 ws_co5300 2px alignment + 6px X-gap (INV-D3/D4)", test_T07_co5300_alignment_and_xgap);
    RUN_TEST("T08 ws_cst9217 zero ghost velocity after release (INV-T1)", test_T08_cst9217_zero_ghost_velocity);
    RUN_TEST("T09 ws_cst9217 I2C contention debounce hold (INV-T2)", test_T09_cst9217_bus_contention_hold);
    RUN_TEST("T10 ws_cst9217 5-error ESD hardware reset recovery (INV-T3)", test_T10_cst9217_esd_wedge_recovery);
    RUN_TEST("T11 ws_es8311 failed unmute keeps PA LOW (INV-A1/A2/A4)", test_T11_es8311_unmute_fail_keeps_pa_low);
    RUN_TEST("T12 ws_es8311 I2S error silence->mute->PA LOW teardown (INV-A3)", test_T12_es8311_i2s_error_teardown);
    RUN_TEST("T13 ws_gfx    transitive dirty-rect fixed-point merge (INV-G2/G3)", test_T13_gfx_transitive_dirty_merge);
    RUN_TEST("T14 ws_gfx    clean 0-flush + tall surface guard (INV-G1/G4)", test_T14_gfx_clean_and_tall_surface_guard);
    std::printf("=== Summary: %d PASSED, %d FAILED ===\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
