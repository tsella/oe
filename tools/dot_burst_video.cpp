// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// tools/dot_burst_video.cpp - render the dot-cube demo's BURST SPHERE mode (oe_demos/demos/dot_burst.h)
// on the host: an exact 60 fps MP4 of the 12 s loop, or single PNG/PPM stills.
//   clang++ -std=c++20 -O2 -Imain/demos tools/dot_burst_video.cpp -o /tmp/dot_burst_video
//   /tmp/dot_burst_video video dot_burst.mp4 [seconds=12]
//   /tmp/dot_burst_video still frame.ppm 6.15        # one frame at loop time 6.15 s
//   /tmp/dot_burst_video sheet sheet.ppm             # 4x3 contact sheet across the loop
// The pixels come from the same fill_band() the board streams (the CO5300 band rows), masked to
// the round panel.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <vector>
#include "dot_burst.h"

using namespace dotburst;

static Engine eng;
static std::vector<Pos> g_pos(3 * ND);
static std::vector<Dir> g_dir(ND);
static std::vector<Aux> g_aux(3 * ND);
static std::vector<uint32_t> g_rec(MAX_REC);
static std::vector<uint8_t> g_key(MAX_REC);
static Hot g_hot;
static constexpr int POOL_CAP = (int)((32768 - sizeof(Hot)) / 4);  // what the board's SRAM arena leaves
static std::vector<uint32_t> g_pool(POOL_CAP);
static std::vector<uint16_t> g_fb(SCREEN * SCREEN);
static double g_proj_us = 0, g_fill_us = 0, g_max_pool = 0;
static int g_max_drop = 0, g_max_rec = 0;

static void render(float t) {
    auto t0 = std::chrono::steady_clock::now();
    eng.project(t, 0.0f, 0.0f);
    auto t1 = std::chrono::steady_clock::now();
    eng.fill_frame(g_fb.data());
    auto t2 = std::chrono::steady_clock::now();
    g_proj_us += std::chrono::duration<double, std::micro>(t1 - t0).count();
    g_fill_us += std::chrono::duration<double, std::micro>(t2 - t1).count();
    if (eng.n_pool > g_max_pool) g_max_pool = eng.n_pool;
    if (eng.fr.drops > g_max_drop) g_max_drop = eng.fr.drops;
    if (eng.fr.nrec > g_max_rec) g_max_rec = eng.fr.nrec;
}

static void to_rgb(uint8_t *out, int stride, int ox, int oy) {
    for (int y = 0; y < SCREEN; y++) {
        for (int x = 0; x < SCREEN; x++) {
            float dx = x - 232.5f, dy = y - 232.5f;
            uint8_t *o = out + ((oy + y) * stride + ox + x) * 3;
            if (dx * dx + dy * dy > 233.5f * 233.5f) { o[0] = o[1] = o[2] = 0; continue; }
            uint16_t be = g_fb[y * SCREEN + x];
            uint16_t v = (uint16_t)((be >> 8) | (be << 8));
            int r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
            o[0] = (uint8_t)((r * 527 + 23) >> 6);
            o[1] = (uint8_t)((g * 259 + 33) >> 6);
            o[2] = (uint8_t)((b * 527 + 23) >> 6);
        }
    }
}

static void write_ppm(const char *path, const uint8_t *rgb, int w, int h) {
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    fwrite(rgb, 1, (size_t)w * h * 3, f);
    fclose(f);
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s video out.mp4 [seconds] | still out.ppm t | sheet out.ppm\n", argv[0]);
        return 1;
    }
    Buffers bufs { g_pos.data(), g_dir.data(), g_aux.data(), { g_rec.data(), g_rec.data() },
                   { g_key.data(), g_key.data() }, &g_hot, g_pool.data(), POOL_CAP };
    eng.bind(bufs);
    eng.build();
    const char *mode = argv[1], *out = argv[2];
    int frames = 0;
    if (!strcmp(mode, "still")) {
        render(argc > 3 ? (float)atof(argv[3]) : 0.0f);
        std::vector<uint8_t> rgb(SCREEN * SCREEN * 3);
        to_rgb(rgb.data(), SCREEN, 0, 0);
        write_ppm(out, rgb.data(), SCREEN, SCREEN);
        frames = 1;
    } else if (!strcmp(mode, "sheet")) {
        const int cols = 4, rows = 3;
        std::vector<uint8_t> rgb((size_t)SCREEN * cols * SCREEN * rows * 3);
        static const float ts[12] = { 0.8f, 2.06f, 2.25f, 2.6f, 3.1f, 4.9f, 6.06f, 6.4f, 7.2f, 9.5f, 10.15f, 11.0f };
        for (int i = 0; i < cols * rows; i++) {
            render(ts[i]);
            to_rgb(rgb.data(), SCREEN * cols, (i % cols) * SCREEN, (i / cols) * SCREEN);
        }
        write_ppm(out, rgb.data(), SCREEN * cols, SCREEN * rows);
        frames = cols * rows;
    } else {
        float secs = argc > 3 ? (float)atof(argv[3]) : LOOP_S;
        frames = (int)(secs * 60.0f + 0.5f);
        char cmd[512];
        snprintf(cmd, sizeof(cmd),
                 "ffmpeg -loglevel error -y -f rawvideo -pix_fmt rgb24 -s 466x466 -r 60 -i - "
                 "-c:v libx264 -pix_fmt yuv420p -crf 16 '%s'", out);
        FILE *ff = popen(cmd, "w");
        if (!ff) { perror("ffmpeg"); return 1; }
        std::vector<uint8_t> rgb(SCREEN * SCREEN * 3);
        for (int f = 0; f < frames; f++) {
            render((float)f / 60.0f);
            to_rgb(rgb.data(), SCREEN, 0, 0);
            fwrite(rgb.data(), 1, rgb.size(), ff);
        }
        if (pclose(ff) != 0) { fprintf(stderr, "ffmpeg failed\n"); return 1; }
    }
    fprintf(stderr, "frames=%d project=%.0f us fill=%.0f us (host avg) max_pool=%.0f/%d max_rec=%d max_dropped=%d\n",
            frames, g_proj_us / frames, g_fill_us / frames, g_max_pool, POOL_CAP, g_max_rec, g_max_drop);
    return 0;
}
