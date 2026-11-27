// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// tools/fluid_video.cpp - render the neon-fluid demo (oe_demos/demos/fluid_sim.h) to an MP4 on the host.
// The board cannot record video; this drives the same engine with a scripted finger and pipes
// exact 60 fps frames to ffmpeg.
//   clang++ -std=c++20 -O2 -Ioe_demos/demos tools/fluid_video.cpp -o /tmp/fluid_video
//   /tmp/fluid_video 900 neon_fluid.mp4 -1 tilt  # frames, output, mode (0 neon, 1 metal, 2 ink,
//                                                # -1 cycle), optional 'tilt' gravity sweep
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#include "fluid_sim.h"
using namespace fluid;
static Buffers bf;
static uint16_t col[DCELLS], col2[DCELLS];
static int32_t pres[CELLS];
static int16_t dv[CELLS];
int main(int argc, char **argv) {
    int frames = argc > 1 ? atoi(argv[1]) : 600;
    int mode = argc > 3 ? atoi(argv[3]) : 0;
    const char *out = argc > 2 ? argv[2] : "fluid.mp4";
    if (frames <= 0) {
        fprintf(stderr, "fluid_video: frames must be > 0\n");
        return 1;
    }

    int pfd[2];
    if (pipe(pfd) != 0) {
        perror("pipe");
        return 1;
    }
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        close(pfd[0]);
        close(pfd[1]);
        return 1;
    }
    if (pid == 0) {
        if (dup2(pfd[0], STDIN_FILENO) < 0) _exit(127);
        close(pfd[0]);
        close(pfd[1]);
        char *const ff_argv[] = {
            const_cast<char *>("ffmpeg"),
            const_cast<char *>("-loglevel"), const_cast<char *>("error"),
            const_cast<char *>("-y"),
            const_cast<char *>("-f"), const_cast<char *>("rawvideo"),
            const_cast<char *>("-pix_fmt"), const_cast<char *>("rgb24"),
            const_cast<char *>("-s"), const_cast<char *>("466x466"),
            const_cast<char *>("-r"), const_cast<char *>("60"),
            const_cast<char *>("-i"), const_cast<char *>("-"),
            const_cast<char *>("-c:v"), const_cast<char *>("libx264"),
            const_cast<char *>("-pix_fmt"), const_cast<char *>("yuv420p"),
            const_cast<char *>("-crf"), const_cast<char *>("18"),
            const_cast<char *>(out),
            nullptr,
        };
        execvp("ffmpeg", ff_argv);
        perror("execvp");
        _exit(127);
    }
    close(pfd[0]);
    FILE *ff = fdopen(pfd[1], "wb");
    if (!ff) {
        perror("fdopen");
        close(pfd[1]);
        int st = 0;
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        return 1;
    }

    State s; init(s, &bf, col, col2, pres, dv); s.mode = mode < 0 ? 0 : mode;
    std::vector<uint16_t> fb(466 * 466);
    std::vector<unsigned char> rgb(466 * 466 * 3);
    float px = 0, py = 0;
    bool write_ok = true;
    for (int f = 0; f < frames; f++) {
        float t = f / 60.0f;
        if (mode < 0) s.mode = (f * 3 / frames) % MODE_COUNT; // -1: cycle the three modes
        // Scripted "finger": a figure-eight drag for 2 s every 4 s
        float ph = fmodf(t, 4.0f);
        bool down = ph > 1.0f && ph < 3.0f;
        float tx = 233 + 150 * sinf(t * 2.1f), ty = 233 + 110 * sinf(t * 4.2f);
        if (down && f > 0) {
            float gx = tx * N / 466.0f, gy = ty * N / 466.0f;
            float vx = (tx - px) * N / 466.0f, vy = (ty - py) * N / 466.0f;
            float r, g, b; hsv(s.hue + 0.25f, 0.9f, 1.0f, &r, &g, &b);
            splat(s, gx, gy, vx * 1.2f, vy * 1.2f, r * 0.55f, g * 0.55f, b * 0.55f, 1.9f);
        }
        px = tx; py = ty;
        // Optional 4th argument "tilt": gravity sweeps around the dial (0.8 g) after 2 s
        float gx = 0.0f, gy = 0.0f;
        if (argc > 4 && t > 2.0f) { gx = 0.8f * sinf((t - 2.0f) * 0.6f); gy = 0.8f * cosf((t - 2.0f) * 0.6f); }
        ambient(s, t, down ? 0.4f : 1.0f, gx, gy);
        step_all(s, gx, gy);
        for (int y = 0; y < 466; y += 32) render_band(s, &fb[y * 466], 0, y, 466, y + 32 > 466 ? 466 - y : 32);
        for (int i = 0; i < 466 * 466; i++) {
            int x = i % 466, y = i / 466, dx = x - 233, dy = y - 233;
            uint16_t be = fb[i], v = (uint16_t)((be >> 8) | (be << 8));
            bool in = dx * dx + dy * dy <= 233 * 233;
            rgb[i * 3] = in ? ((v >> 11) & 31) * 255 / 31 : 0;
            rgb[i * 3 + 1] = in ? ((v >> 5) & 63) * 255 / 63 : 0;
            rgb[i * 3 + 2] = in ? (v & 31) * 255 / 31 : 0;
        }
        if (fwrite(rgb.data(), 1, rgb.size(), ff) != rgb.size()) {
            perror("fwrite");
            write_ok = false;
            break;
        }
    }
    if (fclose(ff) != 0) write_ok = false;
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (!write_ok || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        return 1;
    }
    return 0;
}
