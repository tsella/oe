#!/usr/bin/env python3
# Copyright (c) 2026 Tom Sella (@tsella)
# SPDX-License-Identifier: MIT
"""
tools/build_sota_mod.py — Builds 5 distinct standard 4-channel Amiga ProTracker (.MOD "M.K.")
1992 demoscene tracks with authentic 8-bit Paula sampled instruments and emits
oe_demos/demos/sota_mod_data.h:
  1. STATE OF THE ART (134 BPM, B minor  — 1992 Rave Anthem + Breakbeat + Min7 Stabs)
  2. ACID PROPHECY    (138 BPM, D minor  — Squelchy TB-303 Acid + Tone Portamento)
  3. CHIPS & CHORDS   (128 BPM, C minor  — Classic Amiga Cracktro Chip-MOD Arpeggios)
  4. BREAKBEAT 92     (148 BPM, F minor  — Fast UK Hardcore Breakbeat + Sub-808 + Piano)
  5. CYBER TRANCE     (132 BPM, A minor  — Rolling Trance Bass + Soaring Vibrato Lead)
"""

import math
import os
import struct
import numpy as np

PT_PERIODS = [
    856, 808, 762, 720, 678, 640, 604, 570, 538, 508, 480, 453,
    428, 404, 381, 360, 339, 320, 302, 285, 269, 254, 240, 226,
    214, 202, 190, 180, 170, 160, 151, 143, 135, 127, 120, 113,
]

NOTE_MAP = {"C": 0, "C#": 1, "D": 2, "D#": 3, "E": 4, "F": 5,
            "F#": 6, "G": 7, "G#": 8, "A": 9, "A#": 10, "B": 11}


def note_period(name: str) -> int:
    if not name or name == "---":
        return 0
    if len(name) >= 2 and name[1] == "#":
        semi = NOTE_MAP[name[:2]]
        octv = int(name[2])
    else:
        semi = NOTE_MAP[name[0]]
        octv = int(name[1])
    idx = (octv - 1) * 12 + semi
    return PT_PERIODS[max(0, min(35, idx))]


def to_i8_even(x: np.ndarray) -> bytes:
    x = np.clip(x, -1.0, 1.0)
    arr = np.round(x * 126.0).astype(np.int8)
    if len(arr) & 1:
        arr = np.append(arr, np.int8(0))
    return arr.tobytes()


def pack_cell(sample: int, note: str, eff: int = 0, param: int = 0) -> bytes:
    per = note_period(note)
    b0 = (sample & 0xF0) | ((per >> 8) & 0x0F)
    b1 = per & 0xFF
    b2 = ((sample & 0x0F) << 4) | (eff & 0x0F)
    b3 = param & 0xFF
    return bytes((b0, b1, b2, b3))


def assemble_mod(title: str, samples: list, patterns: list, order_seq: list) -> bytes:
    assert len(samples) <= 31, f"ProTracker supports at most 31 samples, got {len(samples)}"
    assert len(order_seq) <= 128, f"ProTracker supports at most 128 order entries, got {len(order_seq)}"
    out = bytearray()
    out += title.encode("ascii")[:20].ljust(20, b"\x00")
    for i in range(31):
        if i < len(samples):
            name, pcm, vol, lstart, llen = samples[i]
            nb = name.encode("ascii")[:22].ljust(22, b"\x00")
            len_w = len(pcm) // 2
            ls_w  = lstart // 2
            ll_w  = max(1, llen // 2) if llen > 2 else 1
            assert len_w <= 65535, f"Sample {i} ({name!r}) len_w={len_w} exceeds 65535"
            assert 0 <= vol <= 64, f"Sample {i} ({name!r}) vol={vol} out of 0..64"
            assert ls_w <= 65535, f"Sample {i} ({name!r}) ls_w={ls_w} exceeds 65535"
            assert ll_w <= 65535, f"Sample {i} ({name!r}) ll_w={ll_w} exceeds 65535"
            out += nb + struct.pack(">HBBHH", len_w, 0, vol, ls_w, ll_w)
        else:
            out += b"\x00" * 22 + struct.pack(">HBBHH", 0, 0, 0, 0, 1)
    out.append(len(order_seq))
    out.append(127)
    out += bytes(order_seq) + b"\x00" * (128 - len(order_seq))
    out += b"M.K."
    for p in patterns:
        out += p
    for _, pcm, _, _, _ in samples:
        out += pcm
    return bytes(out)


# ============================================================================
# Shared Authentic 8-Bit Amiga Paula Sample Bank Builders (SR = 8287 Hz @ C-2)
# ============================================================================
SR = 8287.0


def smp_kick(seed=1, f_lo=48.0, f_hi=210.0, decay=9.5, dur=0.25):
    rng = np.random.default_rng(seed)
    n = int(SR * dur)
    t = np.arange(n) / SR
    freq = f_lo + f_hi * np.exp(-t * 36.0)
    ph = 2.0 * math.pi * np.cumsum(freq) / SR
    click = np.exp(-t * 280.0) * rng.uniform(-1, 1, n) * 0.45
    return to_i8_even(np.tanh((np.sin(ph) * 1.45 + click) * np.exp(-t * decay) * 1.35))


def smp_snare(seed=2, pitch=185.0, decay=15.0, dur=0.22):
    rng = np.random.default_rng(seed)
    n = int(SR * dur)
    t = np.arange(n) / SR
    body = np.sin(2.0 * math.pi * (pitch * t - 35.0 * (1.0 - np.exp(-t * 28.0)) / 28.0)) * np.exp(-t * 22.0)
    noise = rng.uniform(-1, 1, n)
    clap_env = np.exp(-t * decay) + 0.45 * np.exp(-np.maximum(0.0, t - 0.014) * 32.0)
    return to_i8_even(np.tanh((body * 0.75 + noise * clap_env * 0.95) * 1.3))


def smp_hat(seed=3, decay=42.0, dur=0.08):
    rng = np.random.default_rng(seed)
    n = int(SR * dur)
    t = np.arange(n) / SR
    nz = rng.uniform(-1, 1, n)
    hp = np.diff(nz, prepend=0.0)
    metal = np.sign(np.sin(2 * math.pi * 2410 * t)) * 0.25 + np.sign(np.sin(2 * math.pi * 3180 * t)) * 0.2
    return to_i8_even(np.tanh((hp * 0.75 + metal * 0.4) * np.exp(-t * decay) * 1.4))


def smp_chord_stab(ratios, root_hz=261.63, dur=0.32, bright=0.45):
    n = int(SR * dur)
    t = np.arange(n) / SR
    stab = np.zeros(n)
    for k, r in enumerate(ratios):
        f = root_hz * r
        stab += (np.sin(2 * math.pi * f * t)
                 + bright * np.sin(2 * math.pi * f * 2.003 * t)
                 + 0.22 * np.sin(2 * math.pi * f * 3.0 * t)) * (0.28 if k < 4 else 0.16)
    env = np.minimum(1.0, t / 0.004) * (0.35 * np.exp(-t * 4.5) + 0.65 * np.exp(-t * 14.0))
    return to_i8_even(np.tanh(stab * env * 1.55))


def smp_loop_reese(L=512):
    t = np.arange(L) / SR
    f0 = SR / 64.0
    saw1 = 2.0 * ((t * f0) % 1.0) - 1.0
    ph_a = 2 * math.pi * (8.0 * np.arange(L) / L)
    ph_b = 2 * math.pi * (7.0 * np.arange(L) / L)
    ph_c = 2 * math.pi * (9.0 * np.arange(L) / L)
    bass = (0.55 * np.sin(ph_a) + 0.35 * saw1
            + 0.22 * np.sin(2 * ph_a + 0.4) + 0.18 * np.sin(3 * ph_a)
            + 0.16 * np.sin(ph_b) + 0.16 * np.sin(ph_c))
    return to_i8_even(np.tanh(bass * 1.35))


def smp_loop_acid303(L=256):
    # Resonant TB-303 squelchy sawtooth harmonic loop (period 64 = 129.5 Hz, 4 cycles)
    k = np.arange(L)
    x = np.zeros(L)
    for h in range(1, 14):
        # Resonant peak around harmonics 4..7
        res = 1.0 + 2.4 * math.exp(-((h - 5.5) ** 2) / 2.2)
        x += (res / h) * np.sin(2 * math.pi * h * 4.0 * k / L + h * 0.35)
    return to_i8_even(np.tanh(x * 0.85))


def smp_loop_chip_pulse(duty=0.25, L=64):
    k = np.arange(L)
    x = np.where((k / L) < duty, 0.85, -0.85)
    return to_i8_even(x)


def smp_loop_chip_tri(L=64):
    k = np.arange(L) / L
    x = 4.0 * np.abs(k - 0.5) - 1.0
    return to_i8_even(x * 0.9)


def smp_loop_lead(L=256):
    k = np.arange(L)
    lead = np.zeros(L)
    for h in range(1, 8):
        lead += np.sin(2 * math.pi * h * 8.0 * k / L) / (h ** 0.72)
    lead += 0.25 * np.sin(2 * math.pi * 15.0 * k / L)
    return to_i8_even(np.tanh(lead * 1.15))


def smp_loop_supersaw(L=512):
    k = np.arange(L)
    x = np.zeros(L)
    for cyc, amp in [(16.0, 0.40), (15.0, 0.25), (17.0, 0.25), (32.0, 0.22), (31.0, 0.14), (33.0, 0.14)]:
        x += amp * np.sin(2 * math.pi * cyc * k / L)
    return to_i8_even(np.tanh(x * 1.25))


def smp_zap(f0=110.0, f1=520.0, dur=0.16):
    n = int(SR * dur)
    t = np.arange(n) / SR
    f = f0 + f1 * np.exp(-t * 26.0)
    ph = 2 * math.pi * np.cumsum(f) / SR
    return to_i8_even(np.tanh((np.sin(ph) + 0.35 * np.sin(2 * ph)) * np.exp(-t * 14.0) * 1.4))


# ============================================================================
# Track 1: STATE OF THE ART (134 BPM, B minor — 1992 Amiga Rave Anthem)
# ============================================================================
def build_track_sota():
    samples = [
        ("909 Rave Kick",     smp_kick(1992), 64, 0, 0),
        ("Break Snare",       smp_snare(1992), 60, 0, 0),
        ("909 HiHat",         smp_hat(1992), 44, 0, 0),
        ("Rave Min7 Stab",    smp_chord_stab([1.0, 1.1892, 1.4983, 1.7818, 2.0]), 58, 0, 0),
        ("Reese Hoover Bass", smp_loop_reese(512), 56, 0, 512),
        ("Amiga Rave Lead",   smp_loop_lead(256), 50, 0, 256),
        ("Rave Zap",          smp_zap(), 52, 0, 0),
    ]
    bass_bars = [
        ["B1", "---", "B2", "---", "B1", "B2", "---", "B2", "B1", "---", "B2", "B1", "F#2", "---", "B2", "A2"],
        ["G1", "---", "G2", "---", "G1", "G2", "---", "G2", "G1", "---", "G2", "G1", "B1",  "---", "D2", "B1"],
        ["A1", "---", "A2", "---", "A1", "A2", "---", "A2", "A1", "---", "A2", "A1", "E2",  "---", "A2", "G2"],
        ["F#1","---", "F#2","---", "F#1","F#2","---", "F#2","F#1","A1",  "B1", "C#2","F#2", "C#2", "B1", "A1"],
    ]
    stab_roots = ["B2", "G2", "A2", "F#2"]
    stab_alt   = ["D3", "B2", "C#3", "A2"]
    lead_mel = [
        "B2","---","D3","---","F#3","---","E3","D3","B2","---","D3","F#3","A3","---","F#3","---",
        "G3","---","D3","---","B2","---","D3","E3","D3","---","B2","---","G2","---","B2","D3",
        "E3","---","C#3","---","A2","---","C#3","E3","A3","---","E3","C#3","E3","F#3","A3","---",
        "F#3","---","C#3","---","F#3","A3","B3","---","A3","F#3","E3","D3","C#3","D3","E3","F#3",
    ]
    patterns = []
    for pat_id in range(2):
        buf = bytearray()
        for row in range(64):
            bar, s16 = row // 16, row % 16
            c0 = (0, "---", 0xF, 134) if (pat_id == 0 and row == 0) else (0, "---", 0, 0)
            if s16 in (0, 10) or (s16 == 8 and bar != 3) or row in (62, 63):
                c0 = (1, "C2", c0[2], c0[3])
            elif s16 in (4, 12) or row >= 60:
                c0 = (2, "C2", 0xE if row >= 60 else 0, 0x92 if row >= 60 else 0)
            elif s16 in (7, 9, 15):
                c0 = (2, "D2", 0xC, 28)

            bn = bass_bars[bar][s16]
            c1 = (5, bn, 0xF, 6) if (pat_id == 0 and row == 0) else ((5, bn, 0xA, 0x04) if bn != "---" else (0, "---", 0xA, 0x04))

            if s16 in (0, 3, 6, 10, 14):
                c2 = (4, stab_alt[bar] if s16 == 14 else stab_roots[bar], 0x0 if (pat_id == 1 and s16 == 6) else 0, 0x37 if (pat_id == 1 and s16 == 6) else 0)
            elif (s16 & 1) == 0 or s16 in (2, 11, 13):
                c2 = (3, "F#2", 0xC, 34 if (s16 & 3) == 2 else 18)
            else:
                c2 = (0, "---", 0, 0)

            if pat_id == 0:
                if s16 in (0, 6, 12): c3 = (6, stab_roots[bar], 0x0, 0x37)
                elif s16 == 14:       c3 = (7, "C2", 0, 0)
                else:                 c3 = (0, "---", 0xA, 0x03)
            else:
                ln = lead_mel[row]
                c3 = (6, ln, 0x4 if s16 in (4, 12) else 0, 0x42 if s16 in (4, 12) else 0) if ln != "---" else (0, "---", 0xA, 0x02)

            for cell in (c0, c1, c2, c3):
                buf += pack_cell(*cell)
        patterns.append(bytes(buf))
    return assemble_mod("STATE OF THE ART", samples, patterns, [0, 1])


# ============================================================================
# Track 2: ACID PROPHECY (138 BPM, D minor — Squelchy TB-303 Acid Techno)
# ============================================================================
def build_track_acid():
    samples = [
        ("Acid 909 Kick",   smp_kick(201, f_lo=44.0, f_hi=240.0, decay=11.0), 64, 0, 0),
        ("Acid Clap",       smp_snare(202, pitch=220.0, decay=18.0), 56, 0, 0),
        ("Acid HiHat",      smp_hat(203, decay=48.0), 46, 0, 0),
        ("TB-303 Squelch",  smp_loop_acid303(256), 60, 0, 256),
        ("Acid Stab",       smp_chord_stab([1.0, 1.1892, 1.4983, 2.0], root_hz=293.66, dur=0.22, bright=0.65), 52, 0, 0),
        ("Acid Zap",        smp_zap(140.0, 680.0, 0.14), 50, 0, 0),
    ]
    # Classic 16-step TB-303 hypnotic acid bassline with slides (3xx) and accents
    acid_line = [
        ("D1", 0, 0), ("D2", 3, 28), ("D1", 0, 0), ("F1", 0, 0),
        ("A1", 0, 0), ("D2", 3, 24), ("C2", 0, 0), ("A1", 0, 0),
        ("D1", 0, 0), ("D1", 0, 0), ("G1", 3, 20), ("A1", 0, 0),
        ("A#1", 0, 0), ("A1", 3, 24), ("F1", 0, 0), ("E1", 0, 0),
    ]
    acid_hi = [
        ("D2", 0, 0), ("F2", 3, 22), ("A2", 0, 0), ("D3", 3, 26),
        ("C3", 0, 0), ("A2", 0, 0), ("G2", 3, 20), ("F2", 0, 0),
        ("D2", 0, 0), ("D3", 0, 0), ("A2", 3, 24), ("G2", 0, 0),
        ("F2", 0, 0), ("E2", 0, 0), ("D2", 0, 0), ("C2", 0, 0),
    ]
    patterns = []
    for pat_id in range(2):
        buf = bytearray()
        for row in range(64):
            bar, s16 = row // 16, row % 16
            # Ch0: relentless 4-on-the-floor 909 kick + clap on 4/12
            if (s16 & 3) == 0:
                c0 = (1, "C2", 0xF if (pat_id == 0 and row == 0) else 0, 138 if (pat_id == 0 and row == 0) else 0)
            elif s16 in (4, 12) or (bar == 3 and s16 >= 12):
                c0 = (2, "C2", 0xE if (bar == 3 and s16 >= 14) else 0, 0x92 if (bar == 3 and s16 >= 14) else 0)
            else:
                c0 = (0, "---", 0, 0)

            # Ch1: Squelchy 303 bassline
            an, ae, ap = acid_line[s16]
            if pat_id == 0 and row == 0:
                c1 = (4, an, 0xF, 6)
            else:
                c1 = (4, an, ae if ae else 0xA, ap if ae else 0x05)

            # Ch2: Driving offbeat hi-hats + acid stab accents
            if s16 in (2, 6, 10, 14):
                c2 = (3, "G2", 0xC, 42)
            elif s16 in (0, 3, 9) and (pat_id == 1 or bar >= 2):
                st_n = ["D2", "A#1", "C2", "A1"][bar]
                c2 = (5, st_n, 0, 0)
            elif (s16 & 1) == 1:
                c2 = (3, "A2", 0xC, 20)
            else:
                c2 = (0, "---", 0, 0)

            # Ch3: High 303 counter-acid melody on pat 1, acid zaps on pat 0
            if pat_id == 1:
                hn, he, hp = acid_hi[s16]
                c3 = (4, hn, he if he else 0xA, hp if he else 0x04)
            else:
                c3 = (6, "C2" if s16 == 14 else "E2", 0, 0) if s16 in (6, 14) else (0, "---", 0, 0)

            for cell in (c0, c1, c2, c3):
                buf += pack_cell(*cell)
        patterns.append(bytes(buf))
    return assemble_mod("ACID PROPHECY", samples, patterns, [0, 1])


# ============================================================================
# Track 3: CHIPS & CHORDS (128 BPM, C minor — Classic Amiga Cracktro Chip-MOD)
# ============================================================================
def build_track_chip():
    samples = [
        ("Chip Kick",     smp_kick(301, f_lo=55.0, f_hi=180.0, decay=14.0, dur=0.16), 62, 0, 0),
        ("Chip Snare",    smp_snare(302, pitch=240.0, decay=22.0, dur=0.14), 56, 0, 0),
        ("Chip Pulse 25", smp_loop_chip_pulse(0.25, 64), 52, 0, 64),
        ("Chip Pulse 50", smp_loop_chip_pulse(0.50, 64), 54, 0, 64),
        ("Chip Tri Bass", smp_loop_chip_tri(64), 62, 0, 64),
    ]
    chords = [
        ("C2", 0x37, ["C1", "C2", "G1", "C2"]),   # Cm
        ("G#1",0x47, ["G#1","G#2","D#2","G#2"]),  # Ab
        ("A#1",0x47, ["A#1","A#2","F2", "A#2"]),  # Bb
        ("G1", 0x47, ["G1", "G2", "D2", "G2"]),   # G
    ]
    mel_0 = [
        "C3","---","D#3","---","G3","---","F3","D#3","D3","---","D#3","---","C3","---","G2","---",
        "G#2","---","C3","---","D#3","---","G3","F3","D#3","---","C3","---","G#2","---","C3","---",
        "A#2","---","D3","---","F3","---","G3","F3","D#3","---","D3","---","A#2","---","D3","---",
        "B2","---","D3","---","G3","---","F3","D3","G3","F3","D#3","D3","C3","D3","D#3","G3",
    ]
    patterns = []
    for pat_id in range(2):
        buf = bytearray()
        for row in range(64):
            bar, s16 = row // 16, row % 16
            root, arp, bseq = chords[bar]
            # Ch0: Tight chip drums
            if s16 in (0, 6, 8, 10):
                c0 = (1, "C2", 0xF if (pat_id == 0 and row == 0) else 0, 128 if (pat_id == 0 and row == 0) else 0)
            elif s16 in (4, 12) or (bar == 3 and s16 == 15):
                c0 = (2, "C2", 0, 0)
            else:
                c0 = (0, "---", 0, 0)

            # Ch1: Bouncy octave triangle bass
            bn = bseq[s16 & 3]
            c1 = (5, bn, 0xF, 6) if (pat_id == 0 and row == 0) else (5, bn, 0xA, 0x05)

            # Ch2: Classic non-stop 50 Hz Amiga chip-chord arpeggio!
            c2 = (3, root, 0x0, arp) if (s16 % 4 == 0) else (0, "---", 0x0, arp)

            # Ch3: Heroic square-wave chip lead melody
            ln = mel_0[row]
            if pat_id == 1 and ln != "---":
                c3 = (4, ln, 0x4, 0x52)  # Vibrato on second pattern
            elif ln != "---":
                c3 = (4, ln, 0, 0)
            else:
                c3 = (0, "---", 0xA, 0x02)

            for cell in (c0, c1, c2, c3):
                buf += pack_cell(*cell)
        patterns.append(bytes(buf))
    return assemble_mod("CHIPS & CHORDS", samples, patterns, [0, 1])


# ============================================================================
# Track 4: BREAKBEAT 92 (148 BPM, F minor — UK Hardcore Breakbeat + Piano)
# ============================================================================
def build_track_breakbeat():
    samples = [
        ("Sub 808 Kick",   smp_kick(401, f_lo=40.0, f_hi=170.0, decay=6.5, dur=0.30), 64, 0, 0),
        ("Jungle Snare",   smp_snare(402, pitch=205.0, decay=13.0, dur=0.22), 62, 0, 0),
        ("Break Hat",      smp_hat(403, decay=36.0, dur=0.09), 48, 0, 0),
        ("Rave Piano",     smp_chord_stab([1.0, 1.1892, 1.4983, 1.7818, 2.2449], root_hz=261.63, dur=0.34, bright=0.55), 60, 0, 0),
        ("Sub Reese",      smp_loop_reese(512), 58, 0, 512),
    ]
    # Syncopated Amen/Think breakbeat pattern (16 steps)
    # K . H . S . H S  . H K . S . H S
    piano_roots = ["F2", "C#2", "D#2", "C2"]
    sub_roots   = ["F1", "C#1", "D#1", "C1"]
    patterns = []
    for pat_id in range(2):
        buf = bytearray()
        for row in range(64):
            bar, s16 = row // 16, row % 16
            # Ch0: Syncopated breakbeat kick + snare
            if s16 in (0, 10):
                c0 = (1, "C2", 0xF if (pat_id == 0 and row == 0) else 0, 148 if (pat_id == 0 and row == 0) else 0)
            elif s16 in (4, 12):
                c0 = (2, "C2", 0, 0)
            elif s16 in (7, 9, 15):
                c0 = (2, "D#2", 0xC, 36)  # Fast ghost snare chops
            elif bar == 3 and s16 >= 13:
                c0 = (2, "C2", 0xE, 0x92)  # Jungle snare roll!
            else:
                c0 = (0, "---", 0, 0)

            # Ch1: Deep sub-bass groove
            if s16 in (0, 6, 10):
                c1 = (5, sub_roots[bar], 0xF if (pat_id == 0 and row == 0) else 0, 6 if (pat_id == 0 and row == 0) else 0)
            elif s16 == 14:
                c1 = (5, sub_roots[(bar + 1) % 4], 0, 0)
            else:
                c1 = (0, "---", 0xA, 0x02)

            # Ch2: Euphoric 1992 UK hardcore piano chord rhythm
            if s16 in (0, 3, 6, 10, 12, 14):
                pn = piano_roots[bar] if s16 != 14 else piano_roots[(bar + 1) % 4]
                c2 = (4, pn, 0, 0)
            else:
                c2 = (0, "---", 0, 0)

            # Ch3: Rolling 16th breakbeat hi-hats + chopped piano octave on pat 1
            if pat_id == 1 and s16 in (0, 6, 12):
                c3 = (4, piano_roots[bar][:-1] + "3", 0xC, 42)
            elif (s16 & 1) == 0:
                c3 = (3, "G2", 0xC, 40)
            else:
                c3 = (3, "A2", 0xC, 22)

            for cell in (c0, c1, c2, c3):
                buf += pack_cell(*cell)
        patterns.append(bytes(buf))
    return assemble_mod("BREAKBEAT 92", samples, patterns, [0, 1])


# ============================================================================
# Track 5: CYBER TRANCE (132 BPM, A minor — Rolling Bass + Supersaw Trance Lead)
# ============================================================================
def build_track_trance():
    samples = [
        ("Trance Kick",    smp_kick(501, f_lo=46.0, f_hi=195.0, decay=10.0), 64, 0, 0),
        ("Trance Clap",    smp_snare(502, pitch=190.0, decay=16.0), 54, 0, 0),
        ("Trance Hat",     smp_hat(503, decay=32.0, dur=0.10), 46, 0, 0),
        ("Rolling Bass",   smp_loop_acid303(256), 54, 0, 256),
        ("Supersaw Pad",   smp_loop_supersaw(512), 54, 0, 512),
    ]
    roots = ["A1", "F1", "C2", "G1"]
    pad_n = ["A2", "F2", "C3", "G2"]
    pad_a = [0x37, 0x47, 0x47, 0x47]
    lead_n = [
        "A3","---","---","---","E3","---","G3","---","A3","---","B3","---","C4" if False else "A3","---","G3","E3",
        "F3","---","---","---","C3","---","E3","---","F3","---","G3","---","A3","---","G3","F3",
        "E3","---","---","---","G3","---","E3","---","C3","---","D3","---","E3","---","G3","---",
        "G3","---","---","---","D3","---","B2","---","G3","---","F#3","---","E3","---","D3","---",
    ]
    patterns = []
    for pat_id in range(2):
        buf = bytearray()
        for row in range(64):
            bar, s16 = row // 16, row % 16
            # Ch0: Four-on-the-floor trance kick + offbeat clap
            if (s16 & 3) == 0:
                c0 = (1, "C2", 0xF if (pat_id == 0 and row == 0) else 0, 132 if (pat_id == 0 and row == 0) else 0)
            elif s16 in (4, 12):
                c0 = (2, "C2", 0, 0)
            else:
                c0 = (0, "---", 0, 0)

            # Ch1: Classic rolling 16th-note trance bassline (x B B B x B B B)
            if pat_id == 0 and row == 0:
                c1 = (4, roots[bar], 0xF, 6)
            elif (s16 & 3) == 0:
                c1 = (0, "---", 0xC, 0)  # Sidechain duck on kick!
            else:
                c1 = (4, roots[bar], 0xC, 50 if (s16 & 3) == 2 else 36)

            # Ch2: Shimmering supersaw arpeggio pad + offbeat open hat
            if s16 == 0:
                c2 = (5, pad_n[bar], 0x0, pad_a[bar])
            elif s16 in (2, 6, 10, 14):
                c2 = (3, "G2", 0xC, 42)
            else:
                c2 = (0, "---", 0x0, pad_a[bar])

            # Ch3: Soaring supersaw vibrato trance lead
            ln = lead_n[row]
            if pat_id == 1 and ln != "---":
                c3 = (5, ln, 0x4, 0x43)
            elif pat_id == 0 and s16 in (0, 6, 12):
                c3 = (5, pad_n[bar], 0x4, 0x32)
            else:
                c3 = (0, "---", 0xA, 0x01)

            for cell in (c0, c1, c2, c3):
                buf += pack_cell(*cell)
        patterns.append(bytes(buf))
    return assemble_mod("CYBER TRANCE", samples, patterns, [0, 1])


def main():
    tracks = [
        ("STATE OF THE ART", "k_mod_sota",      build_track_sota()),
        ("ACID PROPHECY",    "k_mod_acid",      build_track_acid()),
        ("CHIPS & CHORDS",   "k_mod_chip",      build_track_chip()),
        ("BREAKBEAT 92",     "k_mod_breakbeat", build_track_breakbeat()),
        ("CYBER TRANCE",     "k_mod_trance",    build_track_trance()),
    ]
    repo_root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    out_h = os.path.join(repo_root, "oe_demos", "demos", "sota_mod_data.h")
    os.makedirs(os.path.dirname(out_h), exist_ok=True)
    total = 0
    with open(out_h, "w") as f:
        f.write("// AUTO-GENERATED by tools/build_sota_mod.py — 5 Standard 4-channel ProTracker .MOD ('M.K.') tracks\n")
        f.write("#pragma once\n#include <stddef.h>\n#include <stdint.h>\n\n")
        for title, sym, blob in tracks:
            total += len(blob)
            f.write(f"static const uint8_t {sym}[{len(blob)}] = {{\n")
            for i in range(0, len(blob), 16):
                chunk = ", ".join(f"{b}" for b in blob[i : i + 16])
                f.write(f"    {chunk},\n")
            f.write("};\n\n")
        f.write("typedef struct {\n    const char    *name;\n    const uint8_t *data;\n    size_t         size;\n} sota_mod_track_t;\n\n")
        f.write(f"#define SOTA_MOD_TRACK_COUNT {len(tracks)}\n\n")
        f.write(f"static const sota_mod_track_t k_sota_mod_tracks[{len(tracks)}] = {{\n")
        for title, sym, blob in tracks:
            f.write(f'    {{"{title}", {sym}, sizeof({sym})}},\n')
        f.write("};\n")
    print(f"Wrote {out_h}: {len(tracks)} standard M.K. ProTracker .MOD tracks, total Flash = {total/1024:.1f} KB")
    for title, _, blob in tracks:
        print(f"  - {title:18s}: {len(blob):6d} B ({len(blob)/1024:.1f} KB)")


if __name__ == "__main__":
    main()
