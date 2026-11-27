#!/usr/bin/env python3
# Copyright (c) 2026 Tom Sella (@tsella)
# SPDX-License-Identifier: MIT
"""
tools/rotoscope_pack.py — Amiga "State of the Art" Rotoscope Polygon Vectorizer
Extracts real dancer silhouettes from the reference MP4 at 25 FPS, detects the exact
palette (HEATWAVE / CYBER ICE / MONO ASH / ACID LIME) and jump cuts, traces closed
2D contours (including interior holes via even-odd rule), simplifies with
Douglas-Peucker, and emits:
  1. oe_demos/demos/sota_roto_data.h  (~40-70 KB compact C polygon stream for ESP32-S3)
  2. Optional visual verification contact sheet PNG
"""

import argparse
import math
import os
import subprocess
import sys
import tempfile
import numpy as np
from PIL import Image
from scipy import ndimage


def classify_frame_union(rgb: np.ndarray):
    """Detect palette (0=HEATWAVE, 1=CYBER_ICE, 2=MONO_ASH, 3=ACID_LIME) and
    return (pal_id, union_mask, core_mask).
    union_mask = ALL non-background pixels (S(t) U S(t-1) U S(t-2) U S(t-3)).
    core_mask  = deepest/brightest pixels (fallback near shot cuts)."""
    r = rgb[:, :, 0].astype(np.int16)
    g = rgb[:, :, 1].astype(np.int16)
    b = rgb[:, :, 2].astype(np.int16)

    acid_frac  = np.mean((g > 175) & ((g - b) > 25))
    white_frac = np.mean((r > 230) & (g > 230) & (b > 230))
    warm_frac  = np.mean((r > 55) & ((r - b) > 35) & (g < r))
    grey_frac  = np.mean((r > 120) & (r < 210) & (np.abs(r - g) < 18) & (np.abs(g - b) < 18))

    if acid_frac > 0.12:
        pal   = 3
        core  = (r < 52) & (g < 52) & (b < 52)
        union = core  # Acid Lime live dancer is pure black; trails are colored & faint
    elif white_frac > 0.02 or warm_frac > 0.08:
        pal   = 0
        # Union = everything that is NOT pure white background (catches ALL orange/rust/espresso trails!)
        union = ~((r > 235) & (g > 235) & (b > 235))
        core  = (r < 120) & (g < 52) & (b < 38)
    elif grey_frac > 0.25:
        pal   = 2
        union = (r < 135) & (g < 135) & (b < 135)
        core  = (r < 45) & (g < 45) & (b < 45)
    else:
        pal   = 1
        # Union = everything that is NOT pure black background (catches ALL cobalt/azure/cyan/white trails!)
        union = (b > 42) | (g > 42)
        core  = (r > 140) & (g > 205) & (b > 218)

    return pal, union, core


def deconvolve_silhouettes(raw_frames):
    """Exact Amiga 4-bitplane trail deconvolution:
    On the Amiga, U(t) = S(t) U S(t-1) U ... U S(t-K+1).
    Therefore S(t) = U(t) & U(t+1) & ... & U(t+K-1) recovers the COMPLETE,
    UNBROKEN single-frame silhouette including fast-moving arms, hands, and hair!"""
    n = len(raw_frames)
    raw_pals = [f[0] for f in raw_frames]
    # 5-frame temporal majority filter on palette IDs to kill 1..2 frame flickers
    # (e.g., Acid Lime frames 321-322 briefly dipping below green threshold)
    pals = list(raw_pals)
    for t in range(n):
        lo = max(0, t - 2)
        hi = min(n, t + 3)
        win = raw_pals[lo:hi]
        best_p = max(set(win), key=win.count)
        if win.count(best_p) >= 3:
            pals[t] = best_p

    unions = [f[1] for f in raw_frames]
    cores  = [f[2] for f in raw_frames]

    # Identify contiguous shots of the same palette
    out_masks = []
    # Empirically, the Amiga clip runs at 50 Hz with 4 bitplanes -> ~2..3 frames at 25 FPS (K=3)
    K = 3
    for t in range(n):
        pal = pals[t]
        if pal == 3:
            mask = cores[t].copy()
        else:
            # Count how many future frames (within the same shot) we can intersect
            end_t = min(n, t + K)
            valid_end = t + 1
            while valid_end < end_t and pals[valid_end] == pal:
                valid_end += 1
            if valid_end - t >= 2:
                # Intersection of U(t..valid_end-1) recovers S(t) with zero chopped limbs!
                m = unions[t].copy()
                for j in range(t + 1, valid_end):
                    m &= unions[j]
                # Combine with core[t] so even if a limb exits screen next frame, core stays solid
                mask = m | cores[t]
            else:
                # Last frame right before a shot cut: intersect backward with U(t-1) or use core
                mask = cores[t].copy()

        if mask.any():
            # Extend row 2 / row -3 to the very top/bottom edges instead of blanking them:
            # removes any 1px letterbox border artifact WITHOUT cutting 4px off the dancer's legs!
            mask[0, :]  = mask[2, :]
            mask[1, :]  = mask[2, :]
            mask[-1, :] = mask[-3, :]
            mask[-2, :] = mask[-3, :]
            mask = ndimage.binary_closing(mask, iterations=1)
            mask = ndimage.binary_opening(mask, iterations=1)
            # Fill tiny interior pinholes (< 120 px^2) so Douglas-Peucker never produces
            # self-crossing sliver holes (prevents scanline tears in Acid Lime!)
            filled = ndimage.binary_fill_holes(mask)
            holes = filled & ~mask
            if holes.any():
                hlbl, hnum = ndimage.label(holes)
                for hid in range(1, hnum + 1):
                    hcomp = (hlbl == hid)
                    if int(np.sum(hcomp)) < 120:
                        mask |= hcomp
            # Enforce human-form anatomical connectivity:
            # 1) Find largest connected component (main torso/body)
            # 2) Any secondary limb component within 16 px of the main body is smoothly
            #    bridged back to the body (zero broken arms/wrists/hands!)
            # 3) Tiny floating compression/trail specks not touching the screen border are dropped
            lbl, num = ndimage.label(mask)
            if num > 1:
                sizes = [int(np.sum(lbl == cid)) for cid in range(1, num + 1)]
                main_cid = 1 + int(np.argmax(sizes))
                main_mask = (lbl == main_cid)
                dist_to_main, nearest_idx = ndimage.distance_transform_edt(~main_mask, return_indices=True)
                H, W = mask.shape
                for cid in range(1, num + 1):
                    if cid == main_cid:
                        continue
                    comp = (lbl == cid)
                    sz = sizes[cid - 1]
                    ys, xs = np.nonzero(comp)
                    dists = dist_to_main[ys, xs]
                    min_i = int(np.argmin(dists))
                    min_d = float(dists[min_i])
                    touches_edge = bool(
                        (ys.min() <= 2) or (ys.max() >= H - 3) or
                        (xs.min() <= 2) or (xs.max() >= W - 3)
                    )
                    if sz >= 35 and min_d <= 16.0:
                        # Bridge detached limb cleanly back to nearest main-body point
                        y0, x0 = int(ys[min_i]), int(xs[min_i])
                        y1, x1 = int(nearest_idx[0, y0, x0]), int(nearest_idx[1, y0, x0])
                        main_mask |= comp
                        steps = max(2, int(math.ceil(min_d * 2.0)))
                        rad = 3 if sz >= 120 else 2
                        for s in range(steps + 1):
                            t_s = s / steps
                            by = int(round(y0 + (y1 - y0) * t_s))
                            bx = int(round(x0 + (x1 - x0) * t_s))
                            ya, yb = max(0, by - rad), min(H, by + rad + 1)
                            xa, xb = max(0, bx - rad), min(W, bx + rad + 1)
                            main_mask[ya:yb, xa:xb] = True
                    elif sz >= 260 and touches_edge:
                        # Keep large limb entering independently from screen border (e.g., closeup arm)
                        main_mask |= comp
                mask = ndimage.binary_closing(main_mask, iterations=1)
            # Smooth out noisy 1px micro-jags for clean, iconic 1992 Amiga vector-art curves
            mask = ndimage.gaussian_filter(mask.astype(np.float32), sigma=1.15) >= 0.5
            mask[0, :]  = mask[2, :]
            mask[1, :]  = mask[2, :]
            mask[-1, :] = mask[-3, :]
            mask[-2, :] = mask[-3, :]
        out_masks.append((pal, mask))
    return out_masks


def trace_contours(mask: np.ndarray):
    """Trace exact closed boundary loops (outer boundaries + interior holes) from a
    2D boolean mask using directed pixel-crack edge following. Every loop is closed
    and suitable for even-odd scanline polygon fill."""
    H, W = mask.shape
    # Pad by 1 pixel of False so all loops close cleanly inside [0..W, 0..H]
    m = np.zeros((H + 2, W + 2), dtype=np.bool_)
    m[1:-1, 1:-1] = mask

    # Collect all directed boundary unit edges (with interior on the right):
    # Horizontal edges between row y-1 and y:
    #   m[y, x] & ~m[y-1, x] -> edge (x, y) -> (x+1, y)   (top of solid pixel)
    #   ~m[y, x] & m[y-1, x] -> edge (x+1, y) -> (x, y)   (bottom of solid pixel)
    # Vertical edges between col x-1 and x:
    #   m[y, x] & ~m[y, x-1] -> edge (x, y+1) -> (x, y)   (left of solid pixel)
    #   ~m[y, x] & m[y, x-1] -> edge (x, y) -> (x, y+1)   (right of solid pixel)
    adj = {}

    def add_edge(u, v):
        if u in adj:
            adj[u].append(v)
        else:
            adj[u] = [v]

    # Top edges (solid below, empty above)
    ys, xs = np.nonzero(m[1:, :] & ~m[:-1, :])
    for y, x in zip(ys + 1, xs):
        add_edge((int(x), int(y)), (int(x + 1), int(y)))

    # Bottom edges (solid above, empty below)
    ys, xs = np.nonzero(~m[1:, :] & m[:-1, :])
    for y, x in zip(ys + 1, xs):
        add_edge((int(x + 1), int(y)), (int(x), int(y)))

    # Left edges (solid right, empty left)
    ys, xs = np.nonzero(m[:, 1:] & ~m[:, :-1])
    for y, x in zip(ys, xs + 1):
        add_edge((int(x), int(y + 1)), (int(x), int(y)))

    # Right edges (solid left, empty right)
    ys, xs = np.nonzero(~m[:, 1:] & m[:, :-1])
    for y, x in zip(ys, xs + 1):
        add_edge((int(x), int(y)), (int(x), int(y + 1)))

    # Walk directed cycles (prefer right-turn at saddle vertices for clean simple loops)
    loops = []
    while adj:
        start = next(iter(adj))
        pts = [start]
        cur = start
        prev = None
        while True:
            nbrs = adj.get(cur)
            if not nbrs:
                break
            if len(nbrs) == 1 or prev is None:
                nxt = nbrs.pop()
            else:
                # Choose sharpest right turn to avoid figure-8 self-intersections
                dx0, dy0 = cur[0] - prev[0], cur[1] - prev[1]
                best_i = 0
                best_score = -999
                for i, cand in enumerate(nbrs):
                    dx1, dy1 = cand[0] - cur[0], cand[1] - cur[1]
                    cross = dx0 * dy1 - dy0 * dx1
                    dot   = dx0 * dx1 + dy0 * dy1
                    score = 2 if cross > 0 else (1 if dot > 0 else 0)
                    if score > best_score:
                        best_score = score
                        best_i = i
                nxt = nbrs.pop(best_i)
            if not nbrs:
                del adj[cur]
            prev = cur
            cur = nxt
            if cur == start:
                break
            pts.append(cur)

        # Remove collinear intermediate vertices and shift back by -1 (unpad)
        if len(pts) >= 4:
            clean = []
            n = len(pts)
            for i in range(n):
                p0 = pts[(i - 1) % n]
                p1 = pts[i]
                p2 = pts[(i + 1) % n]
                if (p1[0] - p0[0]) * (p2[1] - p1[1]) != (p1[1] - p0[1]) * (p2[0] - p1[0]):
                    clean.append((p1[0] - 1, p1[1] - 1))
            if len(clean) >= 3:
                # Filter out tiny noise specks (area < 12 px^2)
                area = 0.0
                nc = len(clean)
                for i in range(nc):
                    x0, y0 = clean[i]
                    x1, y1 = clean[(i + 1) % nc]
                    area += x0 * y1 - x1 * y0
                if abs(area) * 0.5 >= 12.0:
                    loops.append(clean)
    return loops


def dp_simplify_closed(pts, eps: float):
    """Douglas-Peucker simplification for a closed 2D polygon."""
    n = len(pts)
    if n <= 4:
        return pts

    # Split closed polygon at the two farthest vertices for symmetric simplification
    p0 = pts[0]
    far_i = max(range(1, n), key=lambda i: (pts[i][0] - p0[0]) ** 2 + (pts[i][1] - p0[1]) ** 2)

    def dp_open(seq):
        if len(seq) <= 2:
            return seq
        ax, ay = seq[0]
        bx, by = seq[-1]
        dx, dy = bx - ax, by - ay
        l2 = dx * dx + dy * dy
        max_d2 = -1.0
        idx = 0
        for i in range(1, len(seq) - 1):
            px, py = seq[i]
            if l2 == 0:
                d2 = (px - ax) ** 2 + (py - ay) ** 2
            else:
                t = ((px - ax) * dx + (py - ay) * dy) / l2
                t = max(0.0, min(1.0, t))
                cx, cy = ax + t * dx, ay + t * dy
                d2 = (px - cx) ** 2 + (py - cy) ** 2
            if d2 > max_d2:
                max_d2 = d2
                idx = i
        if max_d2 > eps * eps:
            left = dp_open(seq[: idx + 1])
            right = dp_open(seq[idx:])
            return left[:-1] + right
        return [seq[0], seq[-1]]

    s1 = dp_open(pts[: far_i + 1])
    s2 = dp_open(pts[far_i:] + [pts[0]])
    out = s1[:-1] + s2[:-1]
    return out if len(out) >= 3 else pts[:3]


def render_preview(frames, out_path):
    """Render 16 evenly-spaced frames using exact even-odd scanline polygon fill + 5 trails."""
    PALS = [
        ((255, 255, 255), [(246, 152, 56), (216, 92, 24), (142, 36, 12), (72, 12, 6), (36, 4, 2)]),
        ((0, 0, 0),       [(22, 68, 196), (56, 140, 244), (124, 212, 255), (182, 240, 255), (216, 252, 255)]),
        ((152, 156, 152), [(116, 120, 116), (86, 90, 86), (56, 58, 56), (28, 30, 28), (0, 0, 0)]),
        ((180, 252, 140), [(232, 232, 48), (136, 150, 236), (78, 88, 138), (26, 30, 44), (0, 0, 0)]),
    ]
    W = 233
    sheet = Image.new("RGB", (W * 4, W * 4), (0, 0, 0))
    idxs = [int(i * (len(frames) - 1) / 15) for i in range(16)]
    for k, fi in enumerate(idxs):
        pal_id = frames[fi]["pal"]
        bg, trails = PALS[pal_id]
        img = np.zeros((W, W, 3), dtype=np.uint8)
        img[:, :] = bg
        # Draw up to 5 trailing frames (stride 2 frames @ 25 FPS = 80ms/echo)
        for t_idx, lag in enumerate([8, 6, 4, 2, 0]):
            src_i = fi - lag
            if src_i < 0:
                continue
            # Stop trail at palette cut boundary
            if any(frames[j]["pal"] != pal_id for j in range(src_i, fi + 1)):
                continue
            contours = frames[src_i]["contours"]
            if not contours:
                continue
            col = trails[t_idx]
            for y in range(W):
                xs = []
                for poly in contours:
                    n = len(poly)
                    for i in range(n):
                        x0, y0 = poly[i]
                        x1, y1 = poly[(i + 1) % n]
                        if (y0 <= y < y1) or (y1 <= y < y0):
                            x = x0 + (y - y0) * (x1 - x0) / (y1 - y0)
                            xs.append(x)
                xs.sort()
                for i in range(0, len(xs) - 1, 2):
                    xa = max(0, int(math.ceil(xs[i])))
                    xb = min(W - 1, int(math.floor(xs[i + 1])))
                    if xa <= xb:
                        img[y, xa : xb + 1] = col
        tile = Image.fromarray(img)
        sheet.paste(tile, ((k % 4) * W, (k // 4) * W))
    sheet.save(out_path)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("input_mp4")
    ap.add_argument("-o", "--out", required=True)
    ap.add_argument("--fps", type=int, default=25)
    ap.add_argument("--eps", type=float, default=1.25)
    ap.add_argument("--preview", default=None)
    args = ap.parse_args()

    input_mp4 = os.path.abspath(args.input_mp4)
    with tempfile.TemporaryDirectory() as tmp:
        # Extract frames at target FPS cropped to the 4:3 Amiga viewport (center 912x720 -> 233x233)
        # Note: Amiga 4:3 inside 1280x720 has active X in ~[184..1096]. Crop 720x720 square centered
        # (or 840x720 squeezed slightly) so full dancer fills the 466x466 round AMOLED!
        cmd = [
            "ffmpeg", "-y", "-i", input_mp4,
            "-vf", f"fps={args.fps},crop=848:710:216:5,scale=233:233:flags=area",
            os.path.join(tmp, "f_%04d.png"),
        ]
        res = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        if res.returncode != 0:
            sys.stderr.write(f"ffmpeg failed (exit {res.returncode}):\n{res.stderr}\n")
            sys.exit(res.returncode)
        pngs = sorted(f for f in os.listdir(tmp) if f.endswith(".png"))
        if not pngs:
            raise RuntimeError(f"ffmpeg extracted 0 frames from {args.input_mp4!r}")
        print(f"Extracted {len(pngs)} frames @ {args.fps} FPS (233x233 -> 2x native 466x466)")

        raw_frames = []
        for fn in pngs:
            rgb = np.asarray(Image.open(os.path.join(tmp, fn)).convert("RGB"))
            raw_frames.append(classify_frame_union(rgb))

        deconv = deconvolve_silhouettes(raw_frames)

        frames = []
        total_verts = 0
        total_contours = 0
        prev_pal = -1
        for pal, mask in deconv:
            raw_loops = trace_contours(mask)
            simp_loops = []
            for loop in raw_loops:
                s = dp_simplify_closed(loop, args.eps)
                # Clamp to [0..233]
                s = [(max(0, min(233, int(round(x)))), max(0, min(233, int(round(y))))) for x, y in s]
                # Remove consecutive duplicates
                dedup = []
                for pt in s:
                    if not dedup or dedup[-1] != pt:
                        dedup.append(pt)
                if len(dedup) > 1 and dedup[0] == dedup[-1]:
                    dedup.pop()
                if len(dedup) >= 3:
                    # Cap individual contour at 250 vertices (fits in uint8) by increasing eps
                    cur_eps = args.eps
                    while len(dedup) > 250:
                        cur_eps *= 1.35
                        dedup = dp_simplify_closed(dedup, cur_eps)
                        clean_dedup = []
                        for pt in dedup:
                            if not clean_dedup or clean_dedup[-1] != pt:
                                clean_dedup.append(pt)
                        if len(clean_dedup) > 1 and clean_dedup[0] == clean_dedup[-1]:
                            clean_dedup.pop()
                        dedup = clean_dedup
                    if len(dedup) >= 3:
                        simp_loops.append(dedup)
            cut = 1 if (prev_pal != -1 and pal != prev_pal) else 0
            prev_pal = pal
            frames.append({"pal": pal, "cut": cut, "contours": simp_loops})
            total_contours += len(simp_loops)
            total_verts += sum(len(c) for c in simp_loops)

        if args.preview:
            render_preview(frames, args.preview)
            print(f"Saved preview contact sheet -> {args.preview}")

        # Pack compact binary stream:
        #   s_roto_frames[N] = { uint32_t offset; uint8_t pal; uint8_t cut; uint8_t n_contours; uint8_t _pad; }
        #   s_roto_blob[]    = for each contour: uint8_t n_verts, then n_verts * (uint8_t x, uint8_t y)
        blob = bytearray()
        meta = []
        for fr in frames:
            off = len(blob)
            cs = fr["contours"][:15]
            meta.append((off, fr["pal"], fr["cut"], len(cs)))
            for poly in cs:
                blob.append(len(poly))
                for x, y in poly:
                    blob.append(x)
                    blob.append(y)

        out_dir = os.path.dirname(args.out)
        if out_dir:
            os.makedirs(out_dir, exist_ok=True)
        with open(args.out, "w") as f:
            f.write("// AUTO-GENERATED by tools/rotoscope_pack.py — DO NOT EDIT\n")
            f.write("// Authentic Spaceballs 'State of the Art' (1992) rotoscoped 2D polygon stream\n")
            f.write("#pragma once\n#include <stdint.h>\n\n")
            f.write(f"#define SOTA_ROTO_FPS    {args.fps}\n")
            f.write(f"#define SOTA_ROTO_FRAMES {len(frames)}\n\n")
            f.write("typedef struct {\n")
            f.write("    uint32_t offset;\n")
            f.write("    uint8_t  pal;\n")
            f.write("    uint8_t  cut;\n")
            f.write("    uint8_t  n_contours;\n")
            f.write("    uint8_t  _pad;\n")
            f.write("} sota_roto_frame_t;\n\n")
            f.write(f"static const sota_roto_frame_t k_sota_roto_frames[{len(frames)}] = {{\n")
            for off, pal, cut, nc in meta:
                f.write(f"    {{{off}u, {pal}u, {cut}u, {nc}u, 0u}},\n")
            f.write("};\n\n")
            f.write(f"static const uint8_t k_sota_roto_blob[{len(blob)}] = {{\n")
            for i in range(0, len(blob), 16):
                chunk = ", ".join(f"{b}" for b in blob[i : i + 16])
                f.write(f"    {chunk},\n")
            f.write("};\n")

        total_bytes = len(blob) + len(meta) * 8
        print(f"Wrote {args.out}: {len(frames)} frames, {total_contours} contours, "
              f"{total_verts} verts ({total_verts/len(frames):.1f} verts/frame), "
              f"total Flash = {total_bytes/1024:.1f} KB")


if __name__ == "__main__":
    main()
