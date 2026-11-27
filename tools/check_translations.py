#!/usr/bin/env python3
# Copyright (c) 2026 Tom Sella (@tsella)
# SPDX-License-Identifier: MIT
"""Check lv_translation_add_static() packs against the bundled oe_fonts.

For every `lv_translation_add_static(languages, tags, translations)` call in the given C/C++
sources, the three arrays are looked up in the same file and their string literals decoded.
Reported problems (exit status 1 if any):

  * a translation glyph that is missing from one of the checked fonts (default: the fonts
    labels use, oe_font_ui_15 and oe_font_ui_20),
  * a translation longer than the label text buffer (OE_UI_TEXT_MAX - 1 = 63 bytes),
  * a translations[] array whose length is not tags x languages.

Arabic letters are checked in their base form (U+0621..U+064A); the shaper maps them to the
presentation forms (U+FE80..U+FEFC) that the same fonts carry.

Usage: tools/check_translations.py [--fonts ui_15,ui_20] [--max-bytes 63] FILE...
"""
import argparse
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
FONTS_C = ROOT / "components" / "oe_gfx" / "src" / "oe_fonts.c"

CALL_RE = re.compile(r"lv_translation_add_static\s*\(\s*(\w+)\s*,\s*(\w+)\s*,\s*(\w+)\s*\)")
ESCAPES = {"n": "\n", "t": "\t", "r": "\r", "0": "\0", "\\": "\\", '"': '"', "'": "'", "a": "\a",
           "b": "\b", "f": "\f", "v": "\v", "?": "?"}


def font_codepoints(name):
    src = FONTS_C.read_text(encoding="utf-8")
    m = re.search(r"oe_font_%s_glyphs\[\d+\]\s*=\s*\{(.*?)\};" % re.escape(name), src, re.S)
    if not m:
        sys.exit("check_translations: font oe_font_%s not found in %s" % (name, FONTS_C))
    return {int(cp, 16) for cp in re.findall(r"\{\s*0x([0-9A-Fa-f]+)u", m.group(1))}


def decode_c_string(body):
    """Decode the inside of one C string literal to bytes (greedy \\x, \\uXXXX, \\UXXXXXXXX like C)."""
    hex_digits = "0123456789abcdefABCDEF"
    out = bytearray()
    i = 0
    while i < len(body):
        c = body[i]
        if c != "\\":
            out += c.encode("utf-8")
            i += 1
            continue
        i += 1
        if i >= len(body):
            break
        e = body[i]
        if e == "x":
            j = i + 1
            while j < len(body) and body[j] in hex_digits:
                j += 1
            out.append(int(body[i + 1:j], 16) & 0xFF)
            i = j
        elif e == "u" and i + 5 <= len(body) and all(ch in hex_digits for ch in body[i + 1:i + 5]):
            out += chr(int(body[i + 1:i + 5], 16)).encode("utf-8")
            i += 5
        elif e == "U" and i + 9 <= len(body) and all(ch in hex_digits for ch in body[i + 1:i + 9]):
            out += chr(int(body[i + 1:i + 9], 16)).encode("utf-8")
            i += 9
        elif e in "01234567":
            j = i
            while j < len(body) and j < i + 3 and body[j] in "01234567":
                j += 1
            out.append(int(body[i:j], 8) & 0xFF)
            i = j
        else:
            out += ESCAPES.get(e, e).encode("utf-8")
            i += 1
    return bytes(out)


def strip_comments(src):
    # Remove // and /* */ comments outside string and character literals.
    out, i, n = [], 0, len(src)
    while i < n:
        if src[i] == '"' or src[i] == "'":
            q = src[i]
            j = i + 1
            while j < n and src[j] != q:
                j += 2 if src[j] == "\\" else 1
            out.append(src[i:j + 1])
            i = j + 1
        elif src.startswith("//", i):
            j = src.find("\n", i)
            i = n if j < 0 else j
        elif src.startswith("/*", i):
            j = src.find("*/", i + 2)
            i = n if j < 0 else j + 2
        else:
            out.append(src[i])
            i += 1
    return "".join(out)


def _find_brace_body(src, start):
    """Return the substring inside `{ ... };` starting at `start` (right after `{`), ignoring
    braces inside string/char literals, or None if no matching `};` is found."""
    i, n, depth = start, len(src), 1
    while i < n and depth > 0:
        c = src[i]
        if c == '"' or c == "'":
            q = c
            i += 1
            while i < n and src[i] != q:
                i += 2 if src[i] == "\\" else 1
            i += 1
        elif c == "{":
            depth += 1
            i += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                body = src[start:i]
                j = i + 1
                while j < n and src[j].isspace():
                    j += 1
                if j < n and src[j] == ";":
                    return body
                return None
            i += 1
        else:
            i += 1
    return None


def array_entries(src, name, before):
    """Entries of the last `name[] = { ... };` defined before offset `before`, as bytes (None for
    NULL), or None if not found. Taking the nearest preceding definition handles function-local
    arrays that reuse a name."""
    body = None
    for cand in re.finditer(r"\b%s\s*\[[^\]]*\]\s*=\s*\{" % re.escape(name), src):
        if cand.start() >= before:
            break
        found = _find_brace_body(src, cand.end())
        if found is not None:
            body = found
    if body is None:
        return None
    entries, cur, seen = [], bytearray(), False
    for tok in re.finditer(r'"((?:[^"\\]|\\.)*)"|(NULL|nullptr|0)\b|(,)', body, re.S):
        if tok.group(1) is not None:
            cur += decode_c_string(tok.group(1))
            seen = True
        elif tok.group(2):
            entries.append(None)
            seen = False
        elif tok.group(3):
            if seen:
                entries.append(bytes(cur))
            cur, seen = bytearray(), False
    if seen:
        entries.append(bytes(cur))
    return entries


def check_file(path, fonts, max_bytes):
    src = strip_comments(path.read_text(encoding="utf-8"))
    problems, packs = [], 0
    for call in CALL_RE.finditer(src):
        names = call.groups()
        arrays = [array_entries(src, n, call.start()) for n in names]
        if any(a is None for a in arrays):
            print("%s: skipped pack (%s): arrays not initialised in this file" % (path, ", ".join(names)))
            continue
        packs += 1
        langs = [a.decode() for a in arrays[0] if a is not None]
        tags = [a.decode() for a in arrays[1] if a is not None]
        trs = arrays[2]
        if len(trs) != len(tags) * len(langs):
            problems.append("%s: %s has %d entries, expected %d tags x %d languages"
                            % (path, names[2], len(trs), len(tags), len(langs)))
        for idx, raw in enumerate(trs):
            if raw is None:
                continue
            tag = tags[idx // len(langs)] if len(langs) and idx // len(langs) < len(tags) else "?"
            lang = langs[idx % len(langs)] if langs else "?"
            where = "%s: %s[%s]" % (path, tag, lang)
            try:
                text = raw.decode("utf-8")
            except UnicodeDecodeError:
                problems.append("%s: not valid UTF-8" % where)
                continue
            if len(raw) > max_bytes:
                problems.append("%s: %d bytes, label text holds %d" % (where, len(raw), max_bytes))
            for font, cps in fonts.items():
                missing = sorted({ch for ch in text if ord(ch) not in cps})
                if missing:
                    shown = " ".join("U+%04X(%s)" % (ord(ch), ch) for ch in missing)
                    problems.append("%s: missing from oe_font_%s: %s" % (where, font, shown))
    return packs, problems


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("files", nargs="+", type=pathlib.Path)
    ap.add_argument("--fonts", default="ui_15,ui_20", help="comma-separated oe_font_* names to check")
    ap.add_argument("--max-bytes", type=int, default=63)
    args = ap.parse_args()

    fonts = {f: font_codepoints(f) for f in args.fonts.split(",") if f}
    total_packs, problems = 0, []
    for f in args.files:
        packs, p = check_file(f, fonts, args.max_bytes)
        total_packs += packs
        problems += p
    for p in problems:
        print(p)
    print("check_translations: %d pack(s), %d problem(s)" % (total_packs, len(problems)))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
