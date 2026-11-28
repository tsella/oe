// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Pieces both generator targets share (lib/gen.js: LVGL 9, lib/gen_native.js: oe_ui): C string
// literals, the expression compiler, the runtime helpers it calls, and the OE_STUDIO_PREVIEW hook
// block. Each target passes how it reads a state var and writes a colour; the rest is identical,
// so an expression compiles to the same C on both.

import { fmtSpecs } from './expr.js';

export const STR_BUF = 64; // Bytes of a string state var and of a computed text (labels hold 63)

export const REVERSE_ANIM = {
  none: 'none', 'move-left': 'move-right', 'move-right': 'move-left', 'move-top': 'move-bottom', 'move-bottom': 'move-top',
  'over-left': 'out-right', 'over-right': 'out-left', 'over-top': 'out-bottom', 'over-bottom': 'out-top',
  'out-left': 'over-right', 'out-right': 'over-left', 'out-top': 'over-bottom', 'out-bottom': 'over-top',
  'fade-in': 'fade-out', 'fade-out': 'fade-in',
};

export const hex6 = (n) => `0x${n.toString(16).toUpperCase().padStart(6, '0')}`;

/** C99-safe 32-bit signed integer literal (-2147483648 avoids unsigned promotion under -Werror). */
export const intLit = (n) => (n === -2147483648 ? '(-2147483647 - 1)' : String(n));

/** C string literal (UTF-8 kept; quotes, backslashes, control/BiDi characters and '?' escaped). */
export function cstr(s) {
  let out = '"';
  for (const ch of String(s)) {
    const c = ch.codePointAt(0);
    if (ch === '"' || ch === '\\') out += `\\${ch}`;
    else if (ch === '?') out += '\\?';
    else if (ch === '\n') out += '\\n';
    else if (ch === '\t') out += '\\t';
    else if (c < 0x20 || c === 0x7f) out += `\\${c.toString(8).padStart(3, '0')}`;
    else if ((c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069)) {
      for (const b of [0xe0 | (c >> 12), 0x80 | ((c >> 6) & 0x3f), 0x80 | (c & 0x3f)]) out += `\\${b.toString(8).padStart(3, '0')}`;
    } else out += ch;
  }
  return `${out}"`;
}

/** Part $input unwrapping helpers shared by both C targets. */
export const isInput = (v) => Boolean(v && typeof v === 'object' && v.k === 'input');
export const inputOrNumC = (v, def = 0) => (v === undefined ? intLit(def) : isInput(v) ? `in_${v.name}` : intLit(v));
export const inputOrBoolC = (v, def = false) => (v === undefined ? (def ? 'true' : 'false') : isInput(v) ? `in_${v.name}` : v ? 'true' : 'false');
export const inputOrStrC = (v, def = '') => (v === undefined ? cstr(def) : isInput(v) ? `in_${v.name}` : cstr(v));

/**
 * Expression compiler for one generated file.
 * t: { P, used (Set of helper names), varC(name) → C, varType(name), colorC(hex) → C,
 *      colorEq(a, b) → C }
 * exprC(ast, pre) returns { t, c }: its type and a C expression; string temporaries are declared
 * into `pre` (C statements run before the expression).
 */
export function makeExpr(t) {
  const { P, used } = t;
  const exprC = (n, pre) => {
    const go = (x) => exprC(x, pre);
    switch (n.k) {
      case 'num': return n.float ? { t: 'float', c: `${Number.isInteger(n.v) ? `${n.v}.0` : n.v}f` } : { t: 'int', c: `(int32_t)${intLit(n.v)}` };
      case 'str': return { t: 'string', c: cstr(n.v) };
      case 'color': return { t: 'color', c: t.colorC(n.v) };
      case 'bool': return { t: 'bool', c: n.v ? 'true' : 'false' };
      case 'var': return { t: t.varType(n.name), c: t.varC(n.name) };
      case 'un': {
        const a = go(n.a);
        if (n.op === '-') return { t: a.t, c: a.t === 'int' ? `(int32_t)(-(int64_t)${a.c})` : `(-${a.c})` };
        return { t: 'bool', c: `(!${a.c})` };
      }
      case 'tern': {
        const cnd = go(n.c), a = go(n.a), b = go(n.b);
        const ty = a.t === b.t ? a.t : 'float';
        return { t: ty, c: `((${cnd.c}) ? ${ty === 'float' && a.t === 'int' ? `(float)${a.c}` : a.c} : ${ty === 'float' && b.t === 'int' ? `(float)${b.c}` : b.c})` };
      }
      case 'bin': {
        if (n.op === '.') return { t: 'string', c: strBuild(n, pre) };
        const a = go(n.a), b = go(n.b);
        const fl = a.t === 'float' || b.t === 'float';
        switch (n.op) {
          case '+': case '-': case '*':
            return fl ? { t: 'float', c: `(${a.c} ${n.op} ${b.c})` } : { t: 'int', c: `(int32_t)((int64_t)${a.c} ${n.op} (int64_t)${b.c})` };
          case '/':
            if (fl) { used.add('fdiv'); return { t: 'float', c: `${P}_fdiv((float)${a.c}, (float)${b.c})` }; }
            used.add('div');
            return { t: 'int', c: `${P}_div(${a.c}, ${b.c})` };
          case '%': used.add('mod'); return { t: 'int', c: `${P}_mod(${a.c}, ${b.c})` };
          case '==': case '!=':
            if (a.t === 'string') return { t: 'bool', c: `(strcmp(${a.c}, ${b.c}) ${n.op} 0)` };
            if (a.t === 'color') return { t: 'bool', c: `(${n.op === '!=' ? '!' : ''}${t.colorEq(a.c, b.c)})` };
            return { t: 'bool', c: `(${a.c} ${n.op} ${b.c})` };
          case '<': case '<=': case '>': case '>=': return { t: 'bool', c: `(${a.c} ${n.op} ${b.c})` };
          case '&&': case '||': return { t: 'bool', c: `(${a.c} ${n.op} ${b.c})` };
        }
        break;
      }
      case 'call': {
        if (n.fn === 'fmt') return { t: 'string', c: fmtBuild(n, pre) };
        const args = n.args.map(go);
        const fl = args.some((x) => x.t === 'float');
        const f = `${n.fn}${fl ? 'f' : ''}`;
        used.add(f);
        return { t: fl ? 'float' : 'int', c: `${P}_${f}(${args.map((x) => (fl ? `(float)${x.c}` : x.c)).join(', ')})` };
      }
    }
    throw new Error(`cannot compile expression node ${n.k}`);
  };

  const tmp = (pre) => {
    const name = `t${pre.length}`;
    used.add('sb');
    pre.push(`char ${name}[${STR_BUF}]; ${P}_sb_t ${name}_b = { ${name}, sizeof ${name}, 0 }; ${name}[0] = 0;`);
    return name;
  };
  // Flatten a '.' chain into appends on one buffer
  const strBuild = (n, pre) => {
    const parts = [];
    const flat = (x) => { if (x.k === 'bin' && x.op === '.') { flat(x.a); flat(x.b); } else parts.push(x); };
    flat(n);
    const vals = parts.map((x) => exprC(x, pre));
    const tv = tmp(pre);
    for (const v of vals) {
      if (v.t === 'string') pre.push(`${P}_sb_s(&${tv}_b, ${v.c});`);
      else if (v.t === 'float') { used.add('sbf'); pre.push(`${P}_sb_f(&${tv}_b, ${v.c});`); } else { used.add('sbi'); pre.push(`${P}_sb_i(&${tv}_b, (int32_t)(${v.c}));`); }
    }
    return tv;
  };
  const fmtBuild = (n, pre) => {
    const pattern = n.args[0].v;
    void fmtSpecs(pattern);
    // Integer conversions get the l modifier and a (long) / (unsigned long) cast, floats a
    // (double) cast, so the pattern is portable across int widths
    const convs = [];
    const pat = pattern.replace(/%([-+ 0#]*)(\d+)?(\.\d+)?([a-zA-Z%])/g, (m, fl, wd, pr, cv) => {
      if (cv === '%') return '%%';
      convs.push(cv);
      const mods = `${fl}${wd || ''}${pr || ''}`;
      return 'diuxX'.includes(cv) ? `%${mods}l${cv}` : `%${mods}${cv}`;
    });
    const finalArgs = n.args.slice(1).map((x, i) => {
      const v = exprC(x, pre);
      const cv = convs[i];
      if (cv === 's') return v.c;
      if (cv === 'f') return `(double)(${v.c})`;
      return 'uxX'.includes(cv) ? `(unsigned long)(uint32_t)(int32_t)(${v.c})` : `(long)(${v.c})`;
    });
    const tv = `t${pre.length}`;
    pre.push(`char ${tv}[${STR_BUF}]; snprintf(${tv}, sizeof ${tv}, ${cstr(pat)}${finalArgs.map((a) => `, ${a}`).join('')});`);
    return tv;
  };
  const strExprC = (n, pre) => {
    const v = exprC(n, pre);
    if (v.t === 'string') return v.c;
    const tv = tmp(pre);
    if (v.t === 'float') { used.add('sbf'); pre.push(`${P}_sb_f(&${tv}_b, ${v.c});`); }
    else { used.add('sbi'); pre.push(`${P}_sb_i(&${tv}_b, (int32_t)(${v.c}));`); }
    return tv;
  };
  return { exprC, strExprC };
}

/** The runtime helpers the expressions (and clamped accessors) referenced, in a fixed order. */
export function helpersC(P, used) {
  const helpers = [];
  if (used.has('sb') || used.has('sbi') || used.has('sbf')) {
    helpers.push(`typedef struct {\n    char *p;\n    size_t cap, len;\n} ${P}_sb_t;`);
    helpers.push(`static void ${P}_sb_s(${P}_sb_t *b, const char *s)\n{\n    size_t copied = 0;\n    if (!b || !b->cap) return;\n    while (s && s[copied] && b->len + 1 < b->cap) b->p[b->len++] = s[copied++];\n    if (s && (((unsigned char)s[copied] & 0xC0u) == 0x80u)) {\n        while (copied > 0 && (((unsigned char)b->p[b->len - 1] & 0xC0u) == 0x80u)) { b->len--; copied--; }\n        if (copied > 0 && (unsigned char)b->p[b->len - 1] >= 0xC0u) b->len--;\n    }\n    b->p[b->len] = 0;\n}`);
    if (used.has('sbi')) helpers.push(`static void ${P}_sb_i(${P}_sb_t *b, int32_t v)\n{\n    char t[16];\n    snprintf(t, sizeof t, "%ld", (long)v);\n    ${P}_sb_s(b, t);\n}`);
    if (used.has('sbf')) helpers.push(`static void ${P}_sb_f(${P}_sb_t *b, float v)\n{\n    char t[24];\n    snprintf(t, sizeof t, "%g", (double)v);\n    ${P}_sb_s(b, t);\n}`);
  }
  if (used.has('div')) helpers.push(`static int32_t ${P}_div(int32_t a, int32_t b) { return (b == 0 || (a == INT32_MIN && b == -1)) ? 0 : a / b; }`);
  if (used.has('mod')) helpers.push(`static int32_t ${P}_mod(int32_t a, int32_t b) { return (b == 0 || b == -1) ? 0 : a % b; }`);
  if (used.has('fdiv')) helpers.push(`static float ${P}_fdiv(float a, float b) { return b == 0.0f ? 0.0f : a / b; }`);
  if (used.has('abs')) helpers.push(`static int32_t ${P}_abs(int32_t a) { return a < 0 ? (a == INT32_MIN ? INT32_MAX : -a) : a; }`);
  if (used.has('absf')) helpers.push(`static float ${P}_absf(float a) { return a < 0.0f ? -a : a; }`);
  if (used.has('min')) helpers.push(`static int32_t ${P}_min(int32_t a, int32_t b) { return a < b ? a : b; }`);
  if (used.has('minf')) helpers.push(`static float ${P}_minf(float a, float b) { return a < b ? a : b; }`);
  if (used.has('max')) helpers.push(`static int32_t ${P}_max(int32_t a, int32_t b) { return a > b ? a : b; }`);
  if (used.has('maxf')) helpers.push(`static float ${P}_maxf(float a, float b) { return a > b ? a : b; }`);
  if (used.has('clamp')) helpers.push(`static int32_t ${P}_clamp(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }`);
  return helpers;
}

/**
 * The OE_STUDIO_PREVIEW block: the hook table the host preview runner and the UI checks drive
 * (both targets fill the same oe_studio_app_t). Not compiled into firmware.
 */
export function studioBlock(P, pages, varEntries, hooks) {
  const sets = varEntries.map(([k, v]) => {
    if (v.type === 'string') return `    if (strcmp(name, ${cstr(k)}) == 0) { ${P}_set_${k}(value); return true; }`;
    if (v.type === 'float') return `    if (strcmp(name, ${cstr(k)}) == 0) { ${P}_set_${k}((float)strtod(value, NULL)); return true; }`;
    if (v.type === 'bool') return `    if (strcmp(name, ${cstr(k)}) == 0) { ${P}_set_${k}(strcmp(value, "true") == 0 || strcmp(value, "1") == 0); return true; }`;
    if (v.type === 'color') return `    if (strcmp(name, ${cstr(k)}) == 0) { ${P}_set_${k}(${hooks.mkcolor(`(uint32_t)strtoul(value[0] == '#' ? value + 1 : value, NULL, 16)`)}); return true; }`;
    return `    if (strcmp(name, ${cstr(k)}) == 0) { ${P}_set_${k}((int32_t)strtol(value, NULL, 10)); return true; }`;
  });
  const hasStrVar = varEntries.some(([, v]) => v.type === 'string');
  const jsonStrFn = hasStrVar ? `static void ${P}_studio_json_str(char *buf, size_t n, const char *s)
{
    size_t j = 0;
    if (n < 3) { if (n) buf[0] = 0; return; }
    buf[j++] = '"';
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\\\') {
            if (j + 3 >= n) break;
            buf[j++] = '\\\\'; buf[j++] = (char)c;
        } else if (c < 0x20) {
            if (j + 7 >= n) break;
            j += (size_t)snprintf(buf + j, n - j, "\\\\u%04x", c);
        } else {
            if (j + 2 >= n) break;
            buf[j++] = (char)c;
        }
    }
    buf[j++] = '"';
    buf[j] = 0;
}` : null;
  const gets = varEntries.map(([k, v]) => {
    if (v.type === 'string') return `    if (strcmp(name, ${cstr(k)}) == 0) { ${P}_studio_json_str(buf, n, ${P}_get_${k}()); return true; }`;
    if (v.type === 'float') return `    if (strcmp(name, ${cstr(k)}) == 0) { snprintf(buf, n, "%g", (double)${P}_get_${k}()); return true; }`;
    if (v.type === 'bool') return `    if (strcmp(name, ${cstr(k)}) == 0) { snprintf(buf, n, "%s", ${P}_get_${k}() ? "true" : "false"); return true; }`;
    if (v.type === 'color') return `    if (strcmp(name, ${cstr(k)}) == 0) { snprintf(buf, n, "\\"#%06lX\\"", (unsigned long)(${hooks.color(`${P}_get_${k}()`)} & 0xFFFFFFu)); return true; }`;
    return `    if (strcmp(name, ${cstr(k)}) == 0) { snprintf(buf, n, "%ld", (long)${P}_get_${k}()); return true; }`;
  });
  return ['#ifdef OE_STUDIO_PREVIEW',
    `#include <stdlib.h>`,
    ...(jsonStrFn ? [jsonStrFn] : []),
    `static void ${P}_studio_go(int page) { ${P}_go((${P}_page_t)page, ${hooks.noAnim || 'LV_SCREEN_LOAD_ANIM_NONE'}, 0); }`,
    `static const char *const ${P}_studio_pages[] = { ${[...pages.map(cstr), 'NULL'].join(', ')} };`,
    `static int ${P}_studio_current(void) { return (int)${P}_current(); }`,
    `static bool ${P}_studio_set(const char *name, const char *value)\n{\n${sets.join('\n')}${sets.length ? '\n' : ''}    (void)name; (void)value;\n    return false;\n}`,
    `static bool ${P}_studio_get(const char *name, char *buf, size_t n)\n{\n${gets.join('\n')}${gets.length ? '\n' : ''}    (void)name; (void)buf; (void)n;\n    return false;\n}`,
    hooks.setup, hooks.frame, hooks.lang, hooks.watch,
    `const oe_studio_app_t oe_studio_app = { ${cstr(P)}, ${P}_studio_setup, ${P}_studio_frame, ${P}_studio_go, ${P}_studio_current, ${P}_studio_pages, ${P}_studio_set, ${P}_studio_get, ${P}_studio_lang, ${P}_studio_watch };`,
    '#endif', ''];
}

/** RGB565 pixel data of a decoded PNG: { bytes, alpha } in the layout both targets use. */
export function imageBytes(img) {
  const px = img.w * img.h;
  const bytes = [];
  if (img.hasAlpha) {
    // RGB565A8: little-endian RGB565 plane, then an 8-bit alpha plane (LVGL 9 layout)
    for (let i = 0; i < px; i++) { const r = img.rgba[i * 4], g = img.rgba[i * 4 + 1], b = img.rgba[i * 4 + 2]; const v = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3); bytes.push(v & 0xff, v >> 8); }
    for (let i = 0; i < px; i++) bytes.push(img.rgba[i * 4 + 3]);
  } else {
    // RGB565_SWAPPED (big-endian): the CO5300's native order, drawn without a byte swap
    for (let i = 0; i < px; i++) { const r = img.rgba[i * 4], g = img.rgba[i * 4 + 1], b = img.rgba[i * 4 + 2]; const v = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3); bytes.push(v >> 8, v & 0xff); }
  }
  const rows = [];
  for (let i = 0; i < bytes.length; i += 16) rows.push(`    ${bytes.slice(i, i + 16).map((b) => `0x${b.toString(16).padStart(2, '0')}`).join(', ')},`);
  return { rows, alpha: img.hasAlpha };
}

/** Text of <name>_events.c: existing content plus stubs for callbacks it does not define yet. */
export function eventsStubs(name, stubs, existing = null, param = 'lv_event_t *e') {
  const have = new Set();
  if (existing) for (const m of existing.matchAll(/\bvoid\s+([A-Za-z_][A-Za-z0-9_]*)\s*\(\s*(?:const\s+)?(?:lv_event_t|oe_ui_event_t)\s*\*/g)) have.add(m[1]);
  const missing = stubs.filter((s) => !have.has(s));
  if (existing !== null && !missing.length) return existing;
  const head = existing ?? `// Event callbacks for ${name}_gen.c (call: actions). oe-studio writes this file once and only\n// appends stubs for new callbacks, so edit it freely.\n#include "${name}_gen.h"\n`;
  return `${head}${missing.map((f) => `\nvoid ${f}(${param})\n{\n    (void)e;\n}\n`).join('')}`;
}
