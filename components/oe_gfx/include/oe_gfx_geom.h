// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Shared geometry helpers derived strictly from OE_DISP_W / OE_DISP_H / OE_DISP_SHAPE_ROUND.
// Everything is compile-time constexpr / macros (0 B RAM, 0 runtime overhead).
#pragma once

#ifndef OE_DISP_W
#define OE_DISP_W 466
#endif
#ifndef OE_DISP_H
#define OE_DISP_H 466
#endif
#ifndef OE_DISP_SHAPE_ROUND
#define OE_DISP_SHAPE_ROUND 1
#endif
#ifndef OE_DISP_ALIGN_PX
#define OE_DISP_ALIGN_PX 2
#endif

#define OE_GEOM_W           (OE_DISP_W)
#define OE_GEOM_H           (OE_DISP_H)
#define OE_GEOM_ROUND       (OE_DISP_SHAPE_ROUND)
#define OE_GEOM_MIN_SIDE    ((OE_DISP_W) < (OE_DISP_H) ? (OE_DISP_W) : (OE_DISP_H))
#define OE_GEOM_CX          ((OE_DISP_W) / 2)
#define OE_GEOM_CY          ((OE_DISP_H) / 2)
#define OE_GEOM_R_INSCRIBED (OE_GEOM_MIN_SIDE / 2)
#define OE_GEOM_SAFE_SIDE   (OE_GEOM_ROUND ? (((OE_GEOM_MIN_SIDE * 181) / 256) & ~1) : OE_GEOM_MIN_SIDE)
#define OE_GEOM_SAFE_X0     (OE_GEOM_ROUND ? ((OE_DISP_W - OE_GEOM_SAFE_SIDE) / 2) : 0)
#define OE_GEOM_SAFE_Y0     (OE_GEOM_ROUND ? ((OE_DISP_H - OE_GEOM_SAFE_SIDE) / 2) : 0)
#define OE_GEOM_SAFE_W      (OE_GEOM_ROUND ? OE_GEOM_SAFE_SIDE : OE_DISP_W)
#define OE_GEOM_SAFE_H      (OE_GEOM_ROUND ? OE_GEOM_SAFE_SIDE : OE_DISP_H)
#define OE_GEOM_SCALE_Q8    ((OE_GEOM_MIN_SIDE * 256) / 466)
#define OE_GEOM_PX(n)       (((n) * OE_GEOM_SCALE_Q8 + 128) >> 8)
#define OE_GEOM_EVEN(v)     ((v) & ~1)
#define OE_GEOM_VP(n)       OE_GEOM_EVEN(OE_GEOM_PX(n))

#ifdef __cplusplus
namespace oe {
namespace geom {

constexpr int   W           = OE_DISP_W;
constexpr int   H           = OE_DISP_H;
constexpr bool  ROUND       = (OE_DISP_SHAPE_ROUND != 0);
constexpr int   MIN_SIDE    = (W < H) ? W : H;
constexpr int   CX          = W / 2;
constexpr int   CY          = H / 2;
constexpr float CXF         = (W - 1) * 0.5f;
constexpr float CYF         = (H - 1) * 0.5f;
constexpr int   R_INSCRIBED = MIN_SIDE / 2;
constexpr int   SAFE_SIDE   = ROUND ? (((MIN_SIDE * 181) / 256) & ~1) : MIN_SIDE;
constexpr int   SAFE_X0     = ROUND ? (W - SAFE_SIDE) / 2 : 0;
constexpr int   SAFE_Y0     = ROUND ? (H - SAFE_SIDE) / 2 : 0;
constexpr int   SAFE_W      = ROUND ? SAFE_SIDE : W;
constexpr int   SAFE_H      = ROUND ? SAFE_SIDE : H;
// Resolution scale relative to the 466 px reference design (Q8 fixed-point: 256 = 1.0)
constexpr int   SCALE_Q8    = (MIN_SIDE * 256) / 466;

constexpr int px(int ref_px) { return (ref_px * SCALE_Q8 + 128) >> 8; }
constexpr int even(int v)    { return v & ~1; }
constexpr int vp(int ref_px) { return even(px(ref_px)); }

} // namespace geom
} // namespace oe

namespace dg = oe::geom;
#endif
