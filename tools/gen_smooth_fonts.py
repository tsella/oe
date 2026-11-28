#!/usr/bin/env python3
# Copyright (c) 2026 Tom Sella (@tsella)
# SPDX-License-Identifier: MIT
"""
tools/gen_smooth_fonts.py — Generates 4-bit anti-aliased Unicode bitmap fonts
(multiple typefaces + tabular fixed-width digits + Multi-Language Latin-Ext,
Cyrillic, Hebrew RTL, and Connected Arabic RTL Presentation Forms) into
components/oe_gfx/include/oe_fonts.h and components/oe_gfx/src/oe_fonts.c.

All source typefaces are permissively licensed under the SIL Open Font License 1.1
(see THIRD_PARTY_LICENSES.md) and verified by SHA-256 before rasterization:
  - Rubik (Latin, Latin-Ext, Cyrillic, Hebrew)         — SIL OFL 1.1
  - Noto Sans Arabic (Arabic + Presentation Forms-B)   — SIL OFL 1.1
  - JetBrains Mono (Monospace + 1-bit Pixel)           — SIL OFL 1.1
  - Noto Serif (Serif)                                 — SIL OFL 1.1
"""
import hashlib
import os
import tempfile
import urllib.request
from PIL import Image, ImageDraw, ImageFont

OUT_H = "components/oe_gfx/include/oe_fonts.h"
OUT_C = "components/oe_gfx/src/oe_fonts.c"
FONT_CACHE_DIR = os.environ.get(
    "OE_FONT_CACHE",
    os.path.join(tempfile.gettempdir(), "oe-fonts-cache"),
)

FONTS = {
    "rubik": {
        "file": "Rubik.ttf",
        "url": "https://raw.githubusercontent.com/google/fonts/main/ofl/rubik/Rubik%5Bwght%5D.ttf",
        "sha256": "1b3a7437ba2af80e465e773ed60c5036d1ba6ace492d89046dbcf18fb31e4e88",
        "license": "SIL OFL 1.1",
    },
    "noto_arabic": {
        "file": "NotoSansArabic.ttf",
        "url": "https://raw.githubusercontent.com/google/fonts/main/ofl/notosansarabic/NotoSansArabic%5Bwdth%2Cwght%5D.ttf",
        "sha256": "63111b5b2e074dd48cc67692e0a2726d86ee94c1c37fe8598257b7b4e87e869e",
        "license": "SIL OFL 1.1",
    },
    "jetbrains_mono": {
        "file": "JetBrainsMono.ttf",
        "url": "https://raw.githubusercontent.com/google/fonts/main/ofl/jetbrainsmono/JetBrainsMono%5Bwght%5D.ttf",
        "sha256": "48715a42ec242c21e9f02692891e147d022299a52e48d5e413e1a942193ffeda",
        "license": "SIL OFL 1.1",
    },
    "noto_serif": {
        "file": "NotoSerif.ttf",
        "url": "https://raw.githubusercontent.com/google/fonts/main/ofl/notoserif/NotoSerif%5Bwdth%2Cwght%5D.ttf",
        "sha256": "4d8e6761424656867019081a1a01336f3cb086982682698714054fc33f782713",
        "license": "SIL OFL 1.1",
    },
    "phosphor_fill": {
        "file": "Phosphor-Fill.ttf",
        "url": "https://cdn.jsdelivr.net/npm/@phosphor-icons/web@2.1.2/src/fill/Phosphor-Fill.ttf",
        "sha256": "a53f5d2630cab5e3b7536ecb9d69d71519a2190298c22b1f8d770dd37bc2940a",
        "license": "MIT",
    },
}

# 75 OE_SYMBOL_* / LV_SYMBOL_* target BMP codepoints -> Phosphor-Fill.ttf codepoints
PHOSPHOR_SYMBOLS = {
    0x2022: 0xE18A,  # BULLET (circle)
    0xE900: 0xE326,  # MIC (microphone)
    0xE901: 0xE2FA,  # LOCK (lock)
    0xE902: 0xE5C6,  # THERMO (thermometer)
    0xE903: 0xE472,  # SUN (sun)
    0xE904: 0xE330,  # MOON (moon)
    0xE905: 0xE2A8,  # HEART (heart)
    0xE906: 0xE168,  # COMMENT (chat-circle)
    0xE907: 0xE408,  # SHARE (share-network)
    0xE908: 0xE4C2,  # USER (user)
    0xE909: 0xE6A2,  # SPARKLES (sparkle)
    0xE90A: 0xE762,  # ROBOT (robot)
    0xE90B: 0xE47E,  # TERMINAL (terminal)
    0xE90C: 0xE19A,  # CLOCK (clock)
    0xF001: 0xE33C,  # AUDIO (music-note)
    0xF008: 0xE792,  # VIDEO (film-strip)
    0xF00B: 0xE2F2,  # LIST (list-bullets)
    0xF00C: 0xE182,  # OK (check)
    0xF00D: 0xE4F6,  # CLOSE (x)
    0xF011: 0xE3DA,  # POWER (power)
    0xF013: 0xE270,  # SETTINGS (gear)
    0xF015: 0xE2C2,  # HOME (house)
    0xF019: 0xE20C,  # DOWNLOAD (download-simple)
    0xF01C: 0xE29E,  # DRIVE (hard-drive)
    0xF021: 0xE094,  # REFRESH (arrows-clockwise)
    0xF026: 0xE45A,  # MUTE (speaker-slash)
    0xF027: 0xE44C,  # VOLUME_MID (speaker-low)
    0xF028: 0xE44A,  # VOLUME_MAX (speaker-high)
    0xF03E: 0xE2CA,  # IMAGE (image)
    0xF043: 0xE210,  # TINT (drop)
    0xF048: 0xE5A4,  # PREV (skip-back)
    0xF04B: 0xE3D0,  # PLAY (play)
    0xF04C: 0xE39E,  # PAUSE (pause)
    0xF04D: 0xE46C,  # STOP (stop)
    0xF051: 0xE5A6,  # NEXT (skip-forward)
    0xF052: 0xE212,  # EJECT (eject)
    0xF053: 0xE138,  # LEFT (caret-left)
    0xF054: 0xE13A,  # RIGHT (caret-right)
    0xF059: 0xE3E8,  # DUMMY (question)
    0xF067: 0xE3D4,  # PLUS (plus)
    0xF068: 0xE32A,  # MINUS (minus)
    0xF06E: 0xE220,  # EYE_OPEN (eye)
    0xF070: 0xE224,  # EYE_CLOSE (eye-slash)
    0xF071: 0xE4E0,  # WARNING (warning)
    0xF074: 0xE422,  # SHUFFLE (shuffle)
    0xF077: 0xE13C,  # UP (caret-up)
    0xF078: 0xE136,  # DOWN (caret-down)
    0xF079: 0xE3F6,  # LOOP (repeat)
    0xF07B: 0xE24A,  # DIRECTORY (folder)
    0xF093: 0xE4C0,  # UPLOAD (upload-simple)
    0xF095: 0xE3B8,  # CALL (phone)
    0xF0C4: 0xEAE0,  # CUT (scissors)
    0xF0C5: 0xE1CA,  # COPY (copy)
    0xF0C7: 0xE248,  # SAVE (floppy-disk)
    0xF0C9: 0xE2F0,  # BARS (list)
    0xF0E0: 0xE214,  # ENVELOPE (envelope)
    0xF0E7: 0xE2DE,  # CHARGE (lightning)
    0xF0EA: 0xE196,  # PASTE (clipboard)
    0xF0F3: 0xE0CE,  # BELL (bell)
    0xF11C: 0xE2D8,  # KEYBOARD (keyboard)
    0xF124: 0xEADE,  # GPS (navigation-arrow)
    0xF15B: 0xE230,  # FILE (file)
    0xF1EB: 0xE4EA,  # WIFI (wifi-high)
    0xF240: 0xE0C0,  # BATT_FULL (battery-full)
    0xF241: 0xE0C2,  # BATT_3 (battery-high)
    0xF242: 0xE0C6,  # BATT_2 (battery-medium)
    0xF243: 0xE0C4,  # BATT_1 (battery-low)
    0xF244: 0xE0BE,  # BATT_EMPTY (battery-empty)
    0xF287: 0xE956,  # USB (usb)
    0xF293: 0xE0DA,  # BLUETOOTH (bluetooth)
    0xF2ED: 0xE4A6,  # TRASH (trash)
    0xF304: 0xE3B4,  # EDIT (pencil-simple)
    0xF55A: 0xE0AE,  # BACKSPACE (backspace)
    0xF7C2: 0xE664,  # SD_CARD (sim-card)
    0xF8A2: 0xE782,  # NEW_LINE (key-return)
}


def ensure_font(key):
    meta = FONTS[key]
    os.makedirs(FONT_CACHE_DIR, exist_ok=True)
    path = os.path.join(FONT_CACHE_DIR, meta["file"])
    if not os.path.exists(path):
        tmp = f"{path}.tmp.{os.getpid()}"
        urllib.request.urlretrieve(meta["url"], tmp)
        os.replace(tmp, path)
    with open(path, "rb") as f:
        digest = hashlib.sha256(f.read()).hexdigest()
    if digest != meta["sha256"]:
        raise RuntimeError(
            f"SHA-256 mismatch for {meta['file']}: got {digest}, expected {meta['sha256']}"
        )
    return path


def load_font(key, size, weight=None):
    path = ensure_font(key)
    f = ImageFont.truetype(path, size)
    if weight is not None:
        try:
            axes = f.get_variation_axes()
            if axes:
                vals = []
                for ax in axes:
                    ax_name = ax["name"].decode("ascii", errors="ignore").lower()
                    if "weight" in ax_name:
                        vals.append(max(ax["minimum"], min(ax["maximum"], weight)))
                    else:
                        vals.append(ax["default"])
                f.set_variation_by_axes(vals)
        except Exception:
            pass
    return f


def build_multilang_chars():
    """Return sorted list of (codepoint, char) for ASCII + Latin-Ext + Cyrillic + Hebrew + Arabic."""
    cps = set(range(32, 127))
    # Legacy degree 0x7F and Unicode degree 0x00B0
    extra = {0x007F: "°", 0x00B0: "°"}

    # European Latin-Extended (Spanish, French, German, Portuguese)
    for ch in "¡¿ÀÁÂÄÇÈÉÊËÌÍÎÏÑÒÓÔÖÙÚÛÜßàáâäçèéêëìíîïñòóôöùúûü":
        cps.add(ord(ch))

    # Russian Cyrillic uppercase (matches uppercase keyboard style)
    cps.add(0x0401)  # Ё
    for c in range(0x0410, 0x0430):  # А..Я
        cps.add(c)

    # Hebrew (27 standard letters including 5 final sofit forms)
    for c in range(0x05D0, 0x05EB):
        cps.add(c)

    # Arabic base letters (used on keycaps and isolated fallback)
    for c in range(0x0621, 0x063B):
        cps.add(c)
    for c in range(0x0641, 0x064B):
        cps.add(c)

    # Arabic Presentation Forms-B (isolated, final, initial, medial + Lam-Alef ligatures)
    for c in range(0xFE80, 0xFEFD):
        cps.add(c)

    out = []
    for c in sorted(cps | set(extra.keys())):
        out.append((c, extra.get(c, chr(c))))
    return out


def render_font_spec(name, font_key, size, weight, chars, tabular_digits=False,
                     crisp_1bit=False, multilang=False, symbols=False):
    base_font = load_font(font_key, size, weight)
    ascent, descent = base_font.getmetrics()
    line_height = ascent + descent

    # Rubik natively covers Latin, Latin-Ext, Cyrillic, and Hebrew; Noto Sans Arabic covers Arabic + PFB
    arb_font = load_font("noto_arabic", size, weight) if multilang else None
    arb_asc = arb_font.getmetrics()[0] if arb_font else ascent
    sym_font = load_font("phosphor_fill", size) if symbols else None
    sym_asc = sym_font.getmetrics()[0] if sym_font else ascent

    all_chars = list(chars)
    if symbols:
        existing = {c for c, _ in all_chars}
        for target_cp, ph_cp in PHOSPHOR_SYMBOLS.items():
            if target_cp not in existing:
                all_chars.append((target_cp, chr(ph_cp)))
        all_chars.sort(key=lambda item: item[0])

    digit_adv = 0
    if tabular_digits:
        for d in "0123456789":
            bb = base_font.getbbox(d)
            adv = int(round(base_font.getlength(d)))
            w = (bb[2] - bb[0]) if bb else adv
            digit_adv = max(digit_adv, adv, w + 2)

    glyphs = []
    bitmap_bytes = bytearray()

    for code, ch in all_chars:
        if symbols and code in PHOSPHOR_SYMBOLS and sym_font is not None:
            font = sym_font
            y_baseline_adj = ascent - sym_asc
        elif multilang and ((0x0600 <= code <= 0x06FF) or (0xFE70 <= code <= 0xFEFF)) and arb_font is not None:
            font = arb_font
            y_baseline_adj = ascent - arb_asc
        else:
            font = base_font
            y_baseline_adj = 0

        pad = 16
        cw = max(size * 2, 64)
        ch_h = line_height + pad * 2
        img = Image.new("L", (cw, ch_h), 0)
        draw = ImageDraw.Draw(img)
        draw.text((pad, pad), ch, font=font, fill=255)

        bbox = img.getbbox()
        adv = digit_adv if (tabular_digits and ch in "0123456789") else int(round(font.getlength(ch)))
        if adv < 0:
            adv = 0
        if adv > 255:
            adv = 255

        if bbox is None:
            glyphs.append({
                "code": code, "w": 0, "h": 0, "x_off": 0, "y_off": 0,
                "adv": adv, "offset": len(bitmap_bytes),
            })
            continue

        x0, y0, x1, y1 = bbox
        gw = x1 - x0
        gh = y1 - y0
        crop = img.crop(bbox)
        px = crop.load()

        if tabular_digits and ch in "0123456789":
            x_off = (digit_adv - gw) // 2
        else:
            x_off = x0 - pad
        y_off = (y0 - pad) + y_baseline_adj

        # Clamp offsets to int8_t safely
        x_off = max(-128, min(127, x_off))
        y_off = max(-128, min(127, y_off))

        offset = len(bitmap_bytes)
        for yy in range(gh):
            for xx in range(0, gw, 2):
                v0 = px[xx, yy]
                if crisp_1bit:
                    a0 = 15 if v0 >= 110 else 0
                else:
                    a0 = min(15, (v0 + 8) >> 4)
                if xx + 1 < gw:
                    v1 = px[xx + 1, yy]
                    if crisp_1bit:
                        a1 = 15 if v1 >= 110 else 0
                    else:
                        a1 = min(15, (v1 + 8) >> 4)
                else:
                    a1 = 0
                bitmap_bytes.append((a0 << 4) | a1)

        glyphs.append({
            "code": code, "w": gw, "h": gh, "x_off": x_off, "y_off": y_off,
            "adv": adv, "offset": offset,
        })

    digit_top = line_height
    digit_bot = 0
    for g in glyphs:
        if ord("0") <= g["code"] <= ord("9") and g["h"] > 0:
            digit_top = min(digit_top, g["y_off"])
            digit_bot = max(digit_bot, g["y_off"] + g["h"])

    return {
        "name": name,
        "line_height": line_height,
        "ascent": ascent,
        "digit_adv": digit_adv,
        "digit_top": digit_top if digit_bot > digit_top else 0,
        "digit_bot": digit_bot if digit_bot > digit_top else line_height,
        "glyphs": glyphs,
        "bitmap": bytes(bitmap_bytes),
    }


def main():
    ascii_chars = [(c, chr(c)) for c in range(32, 127)] + [(127, "°")]
    multilang_chars = build_multilang_chars()
    num_chars = [(c, chr(c)) for c in range(43, 59)] + [(127, "°")]

    specs = [
        render_font_spec("oe_font_num_86",   "rubik",          86, 700, num_chars,       tabular_digits=True),
        render_font_spec("oe_font_num_44",   "rubik",          44, 650, num_chars,       tabular_digits=True),
        render_font_spec("oe_font_ui_26",    "rubik",          26, 650, ascii_chars,     tabular_digits=False, symbols=True),
        render_font_spec("oe_font_ui_20",    "rubik",          20, 550, multilang_chars, tabular_digits=False, multilang=True, symbols=True),
        render_font_spec("oe_font_ui_15",    "rubik",          15, 500, multilang_chars, tabular_digits=False, multilang=True, symbols=True),
        render_font_spec("oe_font_mono_15",  "jetbrains_mono", 15, 500, ascii_chars,     tabular_digits=False),
        render_font_spec("oe_font_serif_16", "noto_serif",     16, 400, ascii_chars,     tabular_digits=False),
        render_font_spec("oe_font_pixel_14", "jetbrains_mono", 14, 500, ascii_chars,     tabular_digits=False, crisp_1bit=True),
    ]

    banner = (
        "// Copyright (c) 2026 Tom Sella (@tsella)\n"
        "// SPDX-License-Identifier: MIT\n"
        "// Generated by tools/gen_smooth_fonts.py from SIL OFL 1.1 & MIT fonts:\n"
        "//   Rubik, Noto Sans Arabic, JetBrains Mono, Noto Serif (SIL OFL 1.1),\n"
        "//   Phosphor Fill (MIT) — see THIRD_PARTY_LICENSES.md\n"
    )

    with open(OUT_H, "w") as f:
        f.write(banner)
        f.write("#pragma once\n")
        f.write("#include <stdint.h>\n")
        f.write("#include \"oe_symbols.h\"\n\n")
        f.write("#ifdef __cplusplus\nextern \"C\" {\n#endif\n\n")
        f.write("// Degree symbol '°' is encoded as char code 127 (0x7F) or UTF-8 U+00B0\n")
        f.write("#define OE_GLYPH_DEGREE \"\\x7F\"\n\n")
        f.write("typedef struct {\n")
        f.write("    uint16_t code;   // Unicode BMP codepoint (ASCII 0x20..0x7F + Latin-Ext + Cyrillic + Hebrew + Arabic)\n")
        f.write("    uint8_t  w;\n")
        f.write("    uint8_t  h;\n")
        f.write("    int8_t   x_off;\n")
        f.write("    int8_t   y_off;\n")
        f.write("    uint8_t  adv;\n")
        f.write("    uint32_t offset;\n")
        f.write("} oe_bm_glyph_t;\n\n")
        f.write("typedef struct {\n")
        f.write("    uint8_t              line_height;\n")
        f.write("    uint8_t              ascent;\n")
        f.write("    uint8_t              digit_adv;\n")
        f.write("    int8_t               digit_top;\n")
        f.write("    int8_t               digit_bot;\n")
        f.write("    uint16_t             glyph_count;\n")
        f.write("    const oe_bm_glyph_t *glyphs;\n")
        f.write("    const uint8_t       *bitmap;\n")
        f.write("} oe_bm_font_t;\n\n")
        for sp in specs:
            f.write(f"extern const oe_bm_font_t {sp['name']};\n")
        f.write("\n#ifdef __cplusplus\n}\n#endif\n")

    total_bytes = 0
    total_glyphs = 0
    with open(OUT_C, "w") as f:
        f.write(banner)
        f.write("#include \"oe_fonts.h\"\n\n")
        for sp in specs:
            n = sp["name"]
            bm = sp["bitmap"]
            total_bytes += len(bm)
            total_glyphs += len(sp["glyphs"])
            f.write(f"static const uint8_t {n}_bitmap[{len(bm)}] = {{\n")
            for i in range(0, len(bm), 16):
                chunk = bm[i:i+16]
                f.write("    " + ", ".join(f"0x{b:02X}" for b in chunk) + ",\n")
            f.write("};\n\n")

            f.write(f"static const oe_bm_glyph_t {n}_glyphs[{len(sp['glyphs'])}] = {{\n")
            for g in sp["glyphs"]:
                f.write(f"    {{ 0x{g['code']:04X}u, {g['w']:3d}, {g['h']:3d}, {g['x_off']:4d}, {g['y_off']:4d}, {g['adv']:3d}, {g['offset']:6d} }},\n")
            f.write("};\n\n")

            f.write(f"const oe_bm_font_t {n} = {{\n")
            f.write(f"    .line_height = {sp['line_height']},\n")
            f.write(f"    .ascent      = {sp['ascent']},\n")
            f.write(f"    .digit_adv   = {sp['digit_adv']},\n")
            f.write(f"    .digit_top   = {sp['digit_top']},\n")
            f.write(f"    .digit_bot   = {sp['digit_bot']},\n")
            f.write(f"    .glyph_count = {len(sp['glyphs'])},\n")
            f.write(f"    .glyphs      = {n}_glyphs,\n")
            f.write(f"    .bitmap      = {n}_bitmap,\n")
            f.write("};\n\n")

    print(f"Generated {OUT_H} and {OUT_C}: {len(specs)} fonts, {total_glyphs} glyphs, total 4-bit alpha data = {total_bytes / 1024:.1f} KB")


if __name__ == "__main__":
    main()
