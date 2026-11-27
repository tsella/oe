#!/usr/bin/env python3
# Copyright (c) 2026 Tom Sella (@tsella)
# SPDX-License-Identifier: MIT
"""
tools/record_video.py — Virtual-Clock Stepped 60 FPS Video Recorder for ws-optimi

Drives the ESP32-S3-Touch-AMOLED-1.75C in deterministic stepped-clock capture
mode ('Z') over native USB-Serial/JTAG, optionally injects emulated touch
presses/strokes, receives circular PackBits RGB565-BE RLE frames with Adler-32
verification, and encodes directly to a 60 FPS H.264 MP4 via ffmpeg.

Zero external Python dependencies (uses POSIX termios + stdlib + ffmpeg).
"""
import argparse
import glob
import math
import os
import random
import select
import shutil
import struct
import subprocess
import sys
import termios
import time
import zlib

W = 466
H = 466


def f32(x: float) -> float:
    return struct.unpack("<f", struct.pack("<f", x))[0]


def compute_circle_spans():
    """Exact bit-for-bit replica of demo_helpers_init() in oe_demos/demos/demo_common.cpp."""
    R = f32(233.0)
    R2 = f32(R * R)
    spans = []
    total_px = 0
    for y in range(H):
        dy = f32(f32(float(y)) - f32(232.5))
        rem = f32(R2 - f32(dy * dy))
        if rem <= 0.0:
            spans.append((233, 232))
        else:
            hw = f32(math.sqrt(rem))
            x0 = int(math.floor(f32(f32(232.5) - hw)))
            x1 = int(math.ceil(f32(f32(232.5) + hw)))
            if x0 < 0:
                x0 = 0
            if x1 >= W:
                x1 = W - 1
            spans.append((x0, x1))
            total_px += x1 - x0 + 1
    return spans, total_px


def build_rgb565_lut():
    """65536-entry RGB565-BE -> 3-byte RGB24 lookup table."""
    lut = [b""] * 65536
    for v in range(65536):
        r = ((v >> 11) & 0x1F) * 255 // 31
        g = ((v >> 5) & 0x3F) * 255 // 63
        b = (v & 0x1F) * 255 // 31
        lut[v] = bytes((r, g, b))
    return lut


def find_port(explicit_port=None):
    if explicit_port:
        return explicit_port
    ports = sorted(glob.glob("/dev/cu.usbmodem*"))
    if not ports:
        raise RuntimeError("No /dev/cu.usbmodem* port found")
    return ports[0]


def find_ffmpeg(explicit_ffmpeg=None):
    if explicit_ffmpeg:
        return explicit_ffmpeg
    for cand in (
        shutil.which("ffmpeg"),
        os.path.expanduser("~/.local/bin/ffmpeg"),
        "/opt/homebrew/bin/ffmpeg",
        "/usr/local/bin/ffmpeg",
    ):
        if cand and os.path.isfile(cand):
            return cand
    raise RuntimeError("ffmpeg not found; install ffmpeg or pass --ffmpeg /path/to/ffmpeg")


class PosixSerial:
    def __init__(self, port: str):
        self.fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        attrs = termios.tcgetattr(self.fd)
        attrs[0] = 0  # iflag: raw
        attrs[1] = 0  # oflag: raw
        attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        attrs[3] = 0  # lflag: raw
        attrs[4] = termios.B115200
        attrs[5] = termios.B115200
        termios.tcsetattr(self.fd, termios.TCSANOW, attrs)
        self.buf = bytearray()

    def close(self):
        if self.fd is not None:
            os.close(self.fd)
            self.fd = None

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.close()

    def drain(self, duration=0.2):
        t0 = time.monotonic()
        while time.monotonic() - t0 < duration:
            r, _, _ = select.select([self.fd], [], [], 0.03)
            if r:
                try:
                    chunk = os.read(self.fd, 65536)
                    if chunk == b"":
                        break
                except BlockingIOError:
                    pass
        self.buf.clear()

    def write_all(self, data: bytes):
        view = memoryview(data)
        sent = 0
        while sent < len(data):
            _, w, _ = select.select([], [self.fd], [], 2.0)
            if not w:
                raise TimeoutError("Serial write timeout")
            n = os.write(self.fd, view[sent:])
            sent += n

    def read_until_token(self, token: bytes, timeout: float = 5.0) -> bytes:
        t0 = time.monotonic()
        while time.monotonic() - t0 < timeout:
            idx = self.buf.find(token)
            if idx != -1:
                end = idx + len(token)
                out = bytes(self.buf[:end])
                del self.buf[:end]
                return out
            r, _, _ = select.select([self.fd], [], [], 0.05)
            if r:
                try:
                    chunk = os.read(self.fd, 65536)
                    if chunk == b"":
                        raise EOFError("Serial port disconnected")
                    self.buf.extend(chunk)
                    if len(self.buf) > 1_048_576:
                        raise RuntimeError(f"Serial buffer exceeded 1 MiB while waiting for {token!r}")
                except BlockingIOError:
                    pass
        raise TimeoutError(f"Timed out waiting for {token!r} (buffered {len(self.buf)} B)")

    def read_exact(self, n: int, timeout: float = 8.0) -> bytes:
        last_rx = time.monotonic()
        while len(self.buf) < n:
            if time.monotonic() - last_rx >= timeout:
                raise TimeoutError(f"Timed out reading {n} bytes (got {len(self.buf)})")
            r, _, _ = select.select([self.fd], [], [], 0.05)
            if r:
                try:
                    chunk = os.read(self.fd, max(65536, n - len(self.buf)))
                    if chunk == b"":
                        raise EOFError("Serial port disconnected")
                    self.buf.extend(chunk)
                    last_rx = time.monotonic()
                except BlockingIOError:
                    pass
        out = bytes(self.buf[:n])
        del self.buf[:n]
        return out


def generate_random_presses(num_frames: int, fps: int, num_presses: int, seed: int):
    """
    Generate `num_presses` random touch presses/short strokes inside the central
    circular canvas (avoiding top/bottom nav bezel y < 74 and y > 398).
    Returns a per-frame list of (flags, x, y, vx, vy) plus a human summary list.
    """
    rng = random.Random(seed)
    timeline = [(0, 0, 0, 0, 0)] * max(0, num_frames)
    summary = []
    if num_presses <= 0 or num_frames <= 0:
        return timeline, summary

    # Leave small lead-in (12 frames) and tail (40 frames) so final plume blooms
    lead_in = min(14, max(4, num_frames // 20))
    tail = min(44, max(12, num_frames // 7))
    usable = max(0, num_frames - lead_in - tail)
    if usable < 8:
        return timeline, summary
    eff_presses = min(num_presses, usable // 8)
    slot = usable / eff_presses

    for p in range(eff_presses):
        start_f = int(lead_in + p * slot + rng.uniform(0.0, max(0.0, slot * 0.15)))
        if start_f >= num_frames - 1:
            continue
        dur_f = rng.randint(18, 26)
        max_dur = num_frames - start_f - 1
        if dur_f > max_dur:
            dur_f = max_dur
        if dur_f <= 0:
            continue

        # Random starting point inside radius 105 of (233, 233) -> y in [128..338]
        ang = rng.uniform(0.0, 2.0 * math.pi)
        rad = rng.uniform(25.0, 105.0)
        x0 = 233.0 + math.cos(ang) * rad
        y0 = 233.0 + math.sin(ang) * rad

        # Aim roughly inward/tangential so the stroke stays well inside the circle
        inward = math.atan2(233.0 - y0, 233.0 - x0) + rng.uniform(-0.85, 0.85)
        dist = rng.uniform(65.0, 115.0)
        curve = rng.uniform(-0.65, 0.65)
        summary.append(
            f"  Press {p + 1}: frames {start_f:3d}-{start_f + dur_f:3d} "
            f"({start_f / fps:.2f}s-{(start_f + dur_f) / fps:.2f}s) "
            f"start=({int(x0)},{int(y0)}) dist={int(dist)}px"
        )

        prev_x, prev_y = x0, y0
        for k in range(dur_f):
            f = start_f + k
            if f >= num_frames:
                break
            u = k / max(1, dur_f - 1)
            # Smooth ease-in-out along a gentle arc
            s = u * u * (3.0 - 2.0 * u)
            theta = inward + curve * (u - 0.5)
            x = x0 + math.cos(theta) * dist * s
            y = y0 + math.sin(theta) * dist * s
            # Clamp strictly inside central safe canvas (radius <= 145, y in [96..370])
            dx, dy = x - 233.0, y - 233.0
            d = math.hypot(dx, dy)
            if d > 145.0:
                x = 233.0 + dx * (145.0 / d)
                y = 233.0 + dy * (145.0 / d)
            y = max(96.0, min(370.0, y))

            if k == 0:
                # Seed initial velocity along the stroke direction for an instant plume
                vx = math.cos(inward) * 260.0
                vy = math.sin(inward) * 260.0
                flags = 0x01 | 0x02  # pressed | just_pressed
            else:
                vx = (x - prev_x) * fps
                vy = (y - prev_y) * fps
                flags = 0x01  # pressed

            timeline[f] = (
                flags,
                int(round(x)),
                int(round(y)),
                max(-2000, min(2000, int(round(vx)))),
                max(-2000, min(2000, int(round(vy)))),
            )
            prev_x, prev_y = x, y

        rel_f = start_f + dur_f
        if rel_f < num_frames:
            timeline[rel_f] = (0x04, int(round(prev_x)), int(round(prev_y)), 0, 0)  # just_released

    return timeline, summary


def decode_circle_rle_to_rgb24(payload: bytes, spans, lut, total_expected_px: int) -> bytes:
    """Decode PackBits RGB565-BE circular RLE into a 466x466 RGB24 frame."""
    # Fast path: decode flat list of RGB24 chunks for visible circular pixels
    chunks = []
    px_decoded = 0
    i = 0
    n = len(payload)
    while i < n:
        ctrl = payload[i]
        i += 1
        if ctrl < 128:
            if i + 2 > n:
                raise ValueError("Truncated RLE payload")
            count = ctrl + 1
            v = (payload[i] << 8) | payload[i + 1]
            i += 2
            chunks.append(lut[v] * count)
            px_decoded += count
        else:
            count = ctrl - 127
            end = i + count * 2
            if end > n:
                raise ValueError("Truncated RLE payload")
            # Decode literal pixels
            for j in range(i, end, 2):
                chunks.append(lut[(payload[j] << 8) | payload[j + 1]])
            i = end
            px_decoded += count

    if px_decoded != total_expected_px:
        raise ValueError(f"Decoded {px_decoded} px, expected {total_expected_px}")

    circle_rgb = b"".join(chunks)
    frame = bytearray(W * H * 3)  # Black outside circular bezel
    pos = 0
    for y, (x0, x1) in enumerate(spans):
        if x0 > x1:
            continue
        row_bytes = (x1 - x0 + 1) * 3
        dst = (y * W + x0) * 3
        frame[dst : dst + row_bytes] = circle_rgb[pos : pos + row_bytes]
        pos += row_bytes
    return bytes(frame)


def main():
    ap = argparse.ArgumentParser(description="Virtual-clock stepped 60 FPS video recorder for ws-optimi")
    ap.add_argument("--port", default=None, help="Serial port (default: auto /dev/cu.usbmodem*)")
    ap.add_argument("--demo", default="a", help="Demo serial shortcut key to switch to before recording (default: a = neon-fluid; pass '' to skip)")
    ap.add_argument("--frames", type=int, default=None, help="Total frames to capture (default: derived from --length * --fps, or 300)")
    ap.add_argument("-l", "--length", type=float, default=None, help="Video length in seconds (overrides --frames; e.g. --length 30)")
    ap.add_argument("--fps", type=int, default=60, help="Virtual & output MP4 framerate (default: 60)")
    ap.add_argument("--presses", type=int, default=5, help="Number of emulated random touch presses (default: 5)")
    ap.add_argument("--seed", type=int, default=42, help="Random seed for emulated presses (default: 42)")
    ap.add_argument("--out", default="capture_60fps.mp4", help="Output MP4 path")
    ap.add_argument("--ffmpeg", default=None, help="Path to ffmpeg binary")
    ap.add_argument("--codec", choices=("h264", "h265"), default="h264", help="Video codec: h264 (libx264) or h265 (libx265, hvc1 tag for macOS/QuickTime)")
    ap.add_argument("--crf", type=int, default=None, help="CRF quality (default: 16 for h264, 20 for h265)")
    args = ap.parse_args()
    if not (16 <= args.fps <= 1000):
        ap.error("--fps must be between 16 and 1000")
    if args.crf is None:
        args.crf = 20 if args.codec == "h265" else 16
    if args.length is not None:
        if args.length <= 0:
            ap.error("--length must be > 0")
        args.frames = max(1, int(round(args.length * args.fps)))
    elif args.frames is None:
        args.frames = 300
    if args.frames < 1:
        ap.error("--frames must be >= 1")

    port = find_port(args.port)
    ffmpeg_bin = find_ffmpeg(args.ffmpeg)
    spans, total_px = compute_circle_spans()
    lut = build_rgb565_lut()
    dt_us = int(round(1_000_000.0 / args.fps))

    out_path = os.path.abspath(args.out)
    timeline, press_summary = generate_random_presses(args.frames, args.fps, args.presses, args.seed)
    print(f"Port: {port} | Output: {out_path} | {args.frames} frames @ {args.fps} FPS ({args.frames / args.fps:.2f}s)")
    if press_summary:
        print(f"Scheduled {len(press_summary)} emulated random presses (seed={args.seed}, no mode switch):")
        for line in press_summary:
            print(line)

    ff_cmd = [
        ffmpeg_bin,
        "-y",
        "-loglevel", "error",
        "-f", "rawvideo",
        "-pix_fmt", "rgb24",
        "-s", f"{W}x{H}",
        "-r", str(args.fps),
        "-i", "-",
        "-c:v", "libx265" if args.codec == "h265" else "libx264",
        "-preset", "medium",
        "-crf", str(args.crf),
        "-pix_fmt", "yuv420p",
    ]
    if args.codec == "h265":
        ff_cmd += ["-tag:v", "hvc1"]
    ff_cmd += ["-movflags", "+faststart", out_path]

    ff = None
    capture_err = False
    total_rle_bytes = 0
    t_start = time.monotonic()

    try:
        with PosixSerial(port) as ser:
            ser.drain(0.25)

            if args.demo:
                print(f"Switching to demo key '{args.demo}'...")
                ser.write_all(args.demo.encode("ascii"))
                time.sleep(0.55)  # Wait for 220 ms swipe transition to complete
                ser.drain(0.15)

            print("Entering stepped virtual-clock capture mode ('Z')...")
            ser.write_all(b"Z")
            ser.read_until_token(b"<<<VREC_READY>>>", timeout=6.0)
            print("Board ready! Capturing frames...")

            ff = subprocess.Popen(ff_cmd, stdin=subprocess.PIPE)
            t_start = time.monotonic()

            try:
                for f in range(args.frames):
                    flags, tx, ty, vx, vy = timeline[f]
                    cmd = b"S" + struct.pack("<HBhhhh", dt_us, flags, tx, ty, vx, vy)
                    ser.write_all(cmd)

                    ser.read_until_token(b"OEVF", timeout=8.0)
                    hdr = ser.read_exact(12, timeout=5.0)
                    frame_idx, payload_len, csum = struct.unpack("<III", hdr)
                    if payload_len == 0 or payload_len > 400_000:
                        raise RuntimeError(
                            f"Invalid frame payload_len={payload_len} on frame {f} (dev={frame_idx})"
                        )
                    payload = ser.read_exact(payload_len, timeout=8.0)

                    actual_csum = zlib.adler32(payload) & 0xFFFFFFFF
                    if actual_csum != csum:
                        raise RuntimeError(
                            f"Checksum mismatch on frame {f} (dev={frame_idx}): "
                            f"got 0x{actual_csum:08x}, expected 0x{csum:08x}"
                        )

                    rgb24 = decode_circle_rle_to_rgb24(payload, spans, lut, total_px)
                    ff.stdin.write(rgb24)
                    total_rle_bytes += payload_len

                    if (f + 1) % 30 == 0 or f + 1 == args.frames:
                        elapsed = time.monotonic() - t_start
                        avg_kb = (total_rle_bytes / (f + 1)) / 1024.0
                        kbps = (total_rle_bytes / max(0.001, elapsed)) / 1024.0
                        eta = (elapsed / (f + 1)) * (args.frames - f - 1)
                        print(
                            f"  [{f + 1:3d}/{args.frames}] avg={avg_kb:5.1f} KB/f  "
                            f"link={kbps:5.1f} KB/s  elapsed={elapsed:5.1f}s  eta={eta:4.1f}s",
                            flush=True,
                        )
            finally:
                try:
                    ser.write_all(b"Q")
                    ser.read_until_token(b"<<<VREC_DONE>>>", timeout=3.0)
                except (TimeoutError, EOFError, OSError):
                    pass
    except BaseException:
        capture_err = True
        raise
    finally:
        if ff is not None:
            if ff.stdin:
                try:
                    ff.stdin.close()
                except OSError:
                    pass
            rc = ff.wait()
            if rc != 0 and not capture_err:
                print(f"ffmpeg exited with code {rc}", file=sys.stderr)
                sys.exit(rc)

    elapsed = time.monotonic() - t_start
    mp4_kb = os.path.getsize(out_path) / 1024.0
    print(
        f"Done! Saved {out_path} ({mp4_kb:.1f} KB, {args.frames} frames @ {args.fps} FPS) "
        f"in {elapsed:.1f}s (avg RLE {total_rle_bytes / args.frames / 1024.0:.1f} KB/f)."
    )


if __name__ == "__main__":
    main()
