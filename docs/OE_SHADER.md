# `oe_shader` — Stripe-Streamed Fixed-Point Fragment Shader Engine

`components/oe_shader/` brings **Shadertoy-style full-screen `466×466` fragment shaders** to the **ESP32-S3-Touch-AMOLED-1.75C** at a locked **60 FPS (`< 16.00 ms`, `0` slow frames)** — with **zero GPU** and **zero PSRAM framebuffer writes**.

---

## 1. Why Desktop Shaders Fail on ESP32-S3 — and Why `oe_shader` Works

| Constraint | Naive Per-Pixel Float Shader | `oe_shader` Architecture |
| :--- | :--- | :--- |
| **Pixel budget (`466×466` circle)** | `170,554 px` × `float` trig/sqrt (`80–250 ms`, ~5 FPS) | `2×2` grid (`42,600` evals) + L1 integer LUTs (`~1.5–2.5 ms` CPU) |
| **PSRAM bandwidth wall** | `341 KB` PSRAM write + `341 KB` PSRAM read (`~18 ms`) | **Zero PSRAM traffic**: synthesizes directly into `oe_co5300`'s `2×32 KB` Internal SRAM ping-pong DMA buffers while the previous band transmits over 80 MHz QSPI! |
| **Function-call overhead** | `42,600` virtual/callback calls/frame | **Scanline Fragment Kernel** (`eval_row`): only `233` calls/frame; compiler inlines all `oe_sh_*` intrinsics |
| **Palette & Dithering** | Per-pixel `float` → RGB565 math | Pre-packed **Inigo Quilez cosine palettes** (`uint32_t pal32[256]`, 2 RGB565-BE pixels per store) + `oe_sh_bayer4()` |

---

## 2. Writing a Custom Shader (`~25 lines`)

```cpp
#include "oe_shader.h"

static void my_wave_row(uint32_t *dst, int gx0, int count, int gy, const oe_shader_uniforms_t *u) {
    const uint32_t *pal = u->u_pal32;
    int t = u->u_time_i;
    int dy = gy - 116;
    for (int i = 0; i < count; i++) {
        int gx = gx0 + i;
        int r  = oe_sh_dist(gx - 116, dy);
        uint8_t ang = oe_sh_atan2(dy, gx - 116);
        int v = ((oe_sh_sin(ang * 4 + t) + oe_sh_sin(r * 3 - t * 2)) >> 1) + 128;
        dst[i] = pal[(uint8_t)v];
    }
}

static const oe_shader_t MY_SHADER = { .name = "my-wave", .eval_row = my_wave_row };

// Inside your 60 FPS loop:
oe_shader_render_stream(&MY_SHADER, &uniforms, chrome_overlay_fb);
```

### Choosing `.scale` (shading block size)
| `.scale` | Grid | Evaluations / frame | Use when |
| :---: | :---: | :---: | :--- |
| `2` | `233 × 233` | `54,289` (4×) | Very cheap kernels only. Tunnel/metaballs measured `21.3 ms` → over budget. |
| `3` | `156 × 156` | `24,336` (2.25×) | Best detail that keeps moderate kernels under `16 ms` (tunnel `12.64 / 15.22 ms`, metaballs `12.86 / 15.47 ms`). |
| `4` | `117 × 117` | `13,689` (1×) | Heavy kernels such as the 6-site Voronoi search (`18.6 ms` at `3` → stays at `4`). |

Grid coordinates passed to `eval_row` are in cells, so constants tuned for one scale have to be rescaled for another. The built-in demos keep their 4×4-tuned constants and convert them with `KF = 4 / SH_SCALE` for positions and `* SH_SCALE >> 1` for LUT distances.

---

## 3. Built-In Full-Screen 466×466 Shader Demos
1. **Demo 13 — `SHADER: TUNNEL`** ([demo_shader_tunnel.cpp](../oe_demos/demos/demo_shader_tunnel.cpp), 3×3 cells): 3D polar warp tunnel, Tron cyber grid, logarithmic galaxy vortex, and Bayer warp — IMU tilt steers the vanishing point live.
2. **Demo 14 — `SHADER: METABALLS`** ([demo_shader_metaballs.cpp](../oe_demos/demos/demo_shader_metaballs.cpp), 3×3 cells): 5 liquid SDF blobs (`g_oe_sh_inv_r2[]`, zero division) with iridescent oil-slick, lava lamp, liquid mercury, and Bayer blob palettes — pulled by IMU gravity & finger attraction.
3. **Demo 15 — `SHADER: VORONOI`** ([demo_shader_voronoi.cpp](../oe_demos/demos/demo_shader_voronoi.cpp), 4×4 cells): 6-site animated Voronoi/Worley cellular distance field (`d2 - d1`) — ocean caustics, bio-forcefield, stained glass, and Bayer cells.

Verified by host tests **`T27`–`T28`** (`./tests/run_tests.sh`), IRAM-pinned (`782 B` IRAM `shader_fill_band`), and live **17-demo** ESP32-S3 silicon benchmark (`11.09–12.16 ms`, `0` slow frames).
