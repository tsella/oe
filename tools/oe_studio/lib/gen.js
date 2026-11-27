// `oe` XML → C generator.
//
// generate(model) turns an analysed project (lib/analyze.js, no errors) into plain LVGL 9 C:
//   <name>_gen.h   public API: page enum, state vars (lv_subject_t), widget handles, init / go / back / play
//   <name>_gen.c   everything else (always regenerated, never edited)
// plus the list of `call:` callbacks the app must define (eventsStubs() writes them once).
// The output is deterministic (same model → same bytes) and compiles with -Wall -Wextra
// -Werror as C99 or C++.

import fs from 'node:fs';
import { decodePng } from './png.js';
import { FONTS, PARTS, STATES, LOOK_PROPS, EVENTS, SCREEN_ANIMS, EASES, WIDGETS } from './schema.js';
import { fmtSpecs } from './expr.js';

const REVERSE_ANIM = {
  none: 'none', 'move-left': 'move-right', 'move-right': 'move-left', 'move-top': 'move-bottom', 'move-bottom': 'move-top',
  'over-left': 'out-right', 'over-right': 'out-left', 'over-top': 'out-bottom', 'over-bottom': 'out-top',
  'out-left': 'over-right', 'out-right': 'over-left', 'out-top': 'over-bottom', 'out-bottom': 'over-top',
  'fade-in': 'fade-out', 'fade-out': 'fade-in',
};
const ALIGN = { 'top-left': 'LV_ALIGN_TOP_LEFT', 'top-mid': 'LV_ALIGN_TOP_MID', 'top-right': 'LV_ALIGN_TOP_RIGHT', 'left-mid': 'LV_ALIGN_LEFT_MID',
  center: 'LV_ALIGN_CENTER', 'right-mid': 'LV_ALIGN_RIGHT_MID', 'bottom-left': 'LV_ALIGN_BOTTOM_LEFT', 'bottom-mid': 'LV_ALIGN_BOTTOM_MID', 'bottom-right': 'LV_ALIGN_BOTTOM_RIGHT' };
const FLEX_MAIN = { start: 'LV_FLEX_ALIGN_START', center: 'LV_FLEX_ALIGN_CENTER', end: 'LV_FLEX_ALIGN_END', between: 'LV_FLEX_ALIGN_SPACE_BETWEEN', around: 'LV_FLEX_ALIGN_SPACE_AROUND', evenly: 'LV_FLEX_ALIGN_SPACE_EVENLY' };
const DIRS = { all: 'LV_DIR_ALL', hor: 'LV_DIR_HOR', ver: 'LV_DIR_VER', left: 'LV_DIR_LEFT', right: 'LV_DIR_RIGHT', top: 'LV_DIR_TOP', bottom: 'LV_DIR_BOTTOM', none: 'LV_DIR_NONE' };
const SCALE_MODES = { 'round-inner': 'LV_SCALE_MODE_ROUND_INNER', 'round-outer': 'LV_SCALE_MODE_ROUND_OUTER', 'horizontal-top': 'LV_SCALE_MODE_HORIZONTAL_TOP',
  'horizontal-bottom': 'LV_SCALE_MODE_HORIZONTAL_BOTTOM', 'vertical-left': 'LV_SCALE_MODE_VERTICAL_LEFT', 'vertical-right': 'LV_SCALE_MODE_VERTICAL_RIGHT' };
const BM_CTRL = { hidden: 'LV_BUTTONMATRIX_CTRL_HIDDEN', disabled: 'LV_BUTTONMATRIX_CTRL_DISABLED', checkable: 'LV_BUTTONMATRIX_CTRL_CHECKABLE',
  checked: 'LV_BUTTONMATRIX_CTRL_CHECKED', 'click-trig': 'LV_BUTTONMATRIX_CTRL_CLICK_TRIG', 'no-repeat': 'LV_BUTTONMATRIX_CTRL_NO_REPEAT' };
const GRAD = { none: 'LV_GRAD_DIR_NONE', ver: 'LV_GRAD_DIR_VER', hor: 'LV_GRAD_DIR_HOR', linear: 'LV_GRAD_DIR_LINEAR', radial: 'LV_GRAD_DIR_RADIAL', conical: 'LV_GRAD_DIR_CONICAL' };
const TALIGN = { auto: 'LV_TEXT_ALIGN_AUTO', left: 'LV_TEXT_ALIGN_LEFT', center: 'LV_TEXT_ALIGN_CENTER', right: 'LV_TEXT_ALIGN_RIGHT' };
const TEXT_PROPS = new Set(['text-color', 'font', 'text-align', 'line-space']);
const STR_BUF = 64; // Bytes of a string state var and of a computed text (labels hold 63)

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
  const gets = varEntries.map(([k, v]) => {
    if (v.type === 'string') return `    if (strcmp(name, ${cstr(k)}) == 0) { snprintf(buf, n, "\\"%s\\"", ${P}_get_${k}()); return true; }`;
    if (v.type === 'float') return `    if (strcmp(name, ${cstr(k)}) == 0) { snprintf(buf, n, "%g", (double)${P}_get_${k}()); return true; }`;
    if (v.type === 'bool') return `    if (strcmp(name, ${cstr(k)}) == 0) { snprintf(buf, n, "%s", ${P}_get_${k}() ? "true" : "false"); return true; }`;
    if (v.type === 'color') return `    if (strcmp(name, ${cstr(k)}) == 0) { snprintf(buf, n, "\\"#%06lX\\"", (unsigned long)(${hooks.color(`${P}_get_${k}()`)} & 0xFFFFFFu)); return true; }`;
    return `    if (strcmp(name, ${cstr(k)}) == 0) { snprintf(buf, n, "%ld", (long)${P}_get_${k}()); return true; }`;
  });
  return ['#ifdef OE_STUDIO_PREVIEW',
    `#include <stdlib.h>`,
    `static void ${P}_studio_go(int page) { ${P}_go((${P}_page_t)page, ${hooks.noAnim || 'LV_SCREEN_LOAD_ANIM_NONE'}, 0); }`,
    `static const char *const ${P}_studio_pages[] = { ${[...pages.map(cstr), 'NULL'].join(', ')} };`,
    `static int ${P}_studio_current(void) { return (int)${P}_current(); }`,
    `static bool ${P}_studio_set(const char *name, const char *value)\n{\n${sets.join('\n')}${sets.length ? '\n' : ''}    (void)name; (void)value;\n    return false;\n}`,
    `static bool ${P}_studio_get(const char *name, char *buf, size_t n)\n{\n${gets.join('\n')}${gets.length ? '\n' : ''}    (void)name; (void)buf; (void)n;\n    return false;\n}`,
    hooks.setup, hooks.frame, hooks.lang, hooks.watch,
    `const oe_studio_app_t oe_studio_app = { ${cstr(P)}, ${P}_studio_setup, ${P}_studio_frame, ${P}_studio_go, ${P}_studio_current, ${P}_studio_pages, ${P}_studio_set, ${P}_studio_get, ${P}_studio_lang, ${P}_studio_watch };`,
    '#endif', ''];
}

/** C string literal (UTF-8 kept; quotes, backslashes, control characters and '?' escaped). */
export function cstr(s) {
  let out = '"';
  for (const ch of String(s)) {
    const c = ch.codePointAt(0);
    if (ch === '"' || ch === '\\') out += `\\${ch}`;
    else if (ch === '?') out += '\\?';
    else if (ch === '\n') out += '\\n';
    else if (ch === '\t') out += '\\t';
    else if (c < 0x20 || c === 0x7f) out += `\\${c.toString(8).padStart(3, '0')}`;
    else out += ch;
  }
  return `${out}"`;
}

const hex6 = (n) => `0x${n.toString(16).toUpperCase().padStart(6, '0')}`;

/** Generate C for the model's target (or opts.target): 'native' (oe_ui) or 'lvgl' (LVGL 9). */
export function generate(model, opts = {}) {
  const target = opts.target || model.target || 'lvgl';
  if (target === 'native') return generateNative(model);
  if (target !== 'lvgl') throw new Error(`unknown target '${target}' (native, lvgl)`);
  return generateLvgl(model);
}

let generateNative = () => { throw new Error('the native target is not available yet (docs/OE_NATIVE_TARGET.md)'); };
export function setNativeGenerator(fn) { generateNative = fn; }

function generateLvgl(model) {
  const P = model.name;
  const PU = P.toUpperCase();
  const V = `${P}_vars`;
  const U = `${P}_ui`;
  const used = new Set(); // Runtime helpers that are referenced
  const stubs = new Set();
  const c = []; // .c body sections
  const fwd = new Set();
  const stats = { observers: 0, objects: 0, styles: 0, handlers: 0 };
  let uid = 0;
  const nid = (p) => `${P}_${p}${uid++}`;

  // ---------------- values ----------------
  const colorC = (v) => (typeof v === 'object' && v.k === 'input' ? `in_${v.name}` : `lv_color_hex(${hex6(v)})`);
  const lookValueC = (prop, v) => {
    const spec = LOOK_PROPS[prop];
    if (typeof v === 'object' && v && v.k === 'input') return `in_${v.name}`;
    switch (spec.type) {
      case 'color': return colorC(v);
      case 'opa': return `(lv_opa_t)${v}`;
      case 'bool': return v ? 'true' : 'false';
      case 'enum':
        if (prop === 'grad-dir') return GRAD[v];
        if (prop === 'text-align') return TALIGN[v];
        if (prop === 'font') return `&${FONTS[v]}`;
        break;
      default: return String(v);
    }
    return String(v);
  };
  const selC = (part, state) => {
    const bits = [];
    if (part && part !== 'main') bits.push(PARTS[part]);
    if (state) bits.push(STATES[state]);
    return bits.length ? bits.join(' | ') : '0';
  };

  // ---------------- expressions ----------------
  const varC = (name) => {
    const t = model.vars[name].type;
    if (t === 'float') return `lv_subject_get_float(&${V}.${name})`;
    if (t === 'string') return `lv_subject_get_string(&${V}.${name})`;
    if (t === 'bool') return `(lv_subject_get_int(&${V}.${name}) != 0)`;
    if (t === 'color') return `lv_subject_get_color(&${V}.${name})`;
    return `lv_subject_get_int(&${V}.${name})`;
  };
  const varType = (name) => model.vars[name].type;

  /**
   * Compile an expression AST. Returns { t, c } where t is its type and c a C expression; string
   * temporaries are declared into `pre` (an array of C statements run before the expression).
   */
  const exprC = (n, pre) => {
    const go = (x) => exprC(x, pre);
    switch (n.k) {
      case 'num': return n.float ? { t: 'float', c: `${Number.isInteger(n.v) ? `${n.v}.0` : n.v}f` } : { t: 'int', c: `(int32_t)${n.v}` };
      case 'str': return { t: 'string', c: cstr(n.v) };
      case 'color': return { t: 'color', c: `lv_color_hex(${hex6(n.v)})` };
      case 'bool': return { t: 'bool', c: n.v ? 'true' : 'false' };
      case 'var': return { t: varType(n.name), c: varC(n.name) };
      case 'un': {
        const a = go(n.a);
        if (n.op === '-') return { t: a.t, c: a.t === 'int' ? `(int32_t)(-(int64_t)${a.c})` : `(-${a.c})` };
        return { t: 'bool', c: `(!${a.c})` };
      }
      case 'tern': {
        const cnd = go(n.c), a = go(n.a), b = go(n.b);
        const t = a.t === b.t ? a.t : 'float';
        return { t, c: `((${cnd.c}) ? ${t === 'float' && a.t === 'int' ? `(float)${a.c}` : a.c} : ${t === 'float' && b.t === 'int' ? `(float)${b.c}` : b.c})` };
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
            if (a.t === 'color') return { t: 'bool', c: `(${n.op === '!=' ? '!' : ''}lv_color_eq(${a.c}, ${b.c}))` };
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
    const t = tmp(pre);
    for (const v of vals) {
      if (v.t === 'string') pre.push(`${P}_sb_s(&${t}_b, ${v.c});`);
      else if (v.t === 'float') { used.add('sbf'); pre.push(`${P}_sb_f(&${t}_b, ${v.c});`); } else { used.add('sbi'); pre.push(`${P}_sb_i(&${t}_b, (int32_t)(${v.c}));`); }
    }
    return t;
  };
  const fmtBuild = (n, pre) => {
    const pattern = n.args[0].v;
    const specs = fmtSpecs(pattern);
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
      return 'uxX'.includes(cv) ? `(unsigned long)(${v.c})` : `(long)(${v.c})`;
    });
    void specs;
    const t = `t${pre.length}`;
    pre.push(`char ${t}[${STR_BUF}]; snprintf(${t}, sizeof ${t}, ${cstr(pat)}${finalArgs.map((a) => `, ${a}`).join('')});`);
    return t;
  };

  // ---------------- styles (named looks) ----------------
  const styleDefs = [];
  const styleInit = [];
  const lookStyles = {}; // look -> [{ name, sel, textOnly, part, list, emitted }]
  const emitStyle = (st) => {
    if (st.emitted) return;
    st.emitted = true;
    styleDefs.push(`static lv_style_t ${st.name};`);
    styleInit.push(`    lv_style_init(&${st.name});`);
    for (const p of st.list) styleInit.push(`    lv_style_set_${LOOK_PROPS[p.prop].fn}(&${st.name}, ${lookValueC(p.prop, p.value)});`);
    stats.styles++;
  };
  for (const [lname, look] of Object.entries(model.looks)) {
    const groups = new Map();
    for (const p of look.props) {
      const key = `${p.part}|${p.state || ''}`;
      if (!groups.has(key)) groups.set(key, []);
      groups.get(key).push(p);
    }
    lookStyles[lname] = [];
    for (const [key, props] of groups) {
      const [part, state] = key.split('|');
      for (const textOnly of [false, true]) {
        const list = textOnly ? props.filter((p) => TEXT_PROPS.has(p.prop)) : props;
        if (!list.length) continue;
        const sname = `${P}_style_${lname}_${part}${state ? `_${state}` : ''}${textOnly ? '_text' : ''}`;
        const st = { name: sname, sel: selC(part, state || null), textOnly, part, list, emitted: false };
        lookStyles[lname].push(st);
        if (!textOnly) emitStyle(st); // Text-only copies (for button labels) are emitted on first use
      }
    }
  }

  // ---------------- assets ----------------
  const assetDefs = [];
  for (const [name, a] of Object.entries(model.assets)) {
    if (!a.path) throw new Error(`asset '${name}' has no resolved file (validate with the project directory)`);
    const img = decodePng(fs.readFileSync(a.path));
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
    const cf = img.hasAlpha ? 'LV_COLOR_FORMAT_RGB565A8' : 'LV_COLOR_FORMAT_RGB565_SWAPPED';
    assetDefs.push(`static const uint8_t ${P}_img_${name}_map[] = {\n${rows.join('\n')}\n};`);
    assetDefs.push(`const lv_image_dsc_t ${P}_img_${name} = {\n    .header = { .magic = LV_IMAGE_HEADER_MAGIC, .cf = ${cf}, .w = ${img.w}, .h = ${img.h}, .stride = ${img.w * 2} },\n    .data_size = sizeof(${P}_img_${name}_map),\n    .data = ${P}_img_${name}_map,\n};`);
  }

  // ---------------- widget code ----------------
  const handlers = []; // Event dispatchers (static functions)
  const observers = []; // Observer callbacks
  const lines = []; // Current function body (set per page / part)
  const post = []; // Statements after all objects of the function exist
  let ctxIds = null; // id -> C lvalue for the current function

  const idLvalue = (id, local) => (local ? `l_${id}` : `${U}.${id}`);
  /** Function body lines → text; an object variable used only by its own declaration loses it. */
  const bodyText = (ls) => {
    const text = ls.join('\n');
    return ls.map((l) => {
      const m = /^lv_obj_t \*(o\d+(?:_\w+)?) = (.*)$/.exec(l);
      if (!m) return l;
      const n = (text.match(new RegExp(`\\b${m[1]}\\b`, 'g')) || []).length;
      return n === 1 ? `(void)${m[2]}` : l;
    });
  };

  /** Emit `apply` for an attribute value: constant now, or an observer for an expression. */
  const bind = (o, value, apply, { userData = 'NULL' } = {}) => {
    if (value && typeof value === 'object' && value.k === 'expr') {
      const name = nid('obs_');
      const pre = [];
      const ex = exprC(value.ast, pre);
      observers.push(`static void ${name}(lv_observer_t *obs, lv_subject_t *subj)\n{\n    (void)subj;\n    lv_obj_t *o = lv_observer_get_target_obj(obs);\n${userData !== 'NULL' ? '    void *ud = lv_observer_get_user_data(obs);\n' : ''}${pre.map((s) => `    ${s}\n`).join('')}    ${apply('o', ex.c, ex.t, 'ud')}\n}`);
      fwd.add(`static void ${name}(lv_observer_t *obs, lv_subject_t *subj);`);
      for (const v of value.used) {
        post.push(`lv_subject_add_observer_obj(&${V}.${v}, ${name}, ${o}, ${userData});`);
        stats.observers++;
      }
      return;
    }
    const cv = value && typeof value === 'object' && value.k === 'input' ? `in_${value.name}` : value && typeof value === 'object' && value.k === 'const' ? constC(value) : typeof value === 'string' ? cstr(value) : typeof value === 'boolean' ? (value ? 'true' : 'false') : String(value);
    lines.push(apply(o, cv, typeof value === 'boolean' ? 'bool' : 'int', userData));
  };
  const constC = (v) => (v.type === 'color' ? `lv_color_hex(${hex6(v.v)})` : typeof v.v === 'string' ? cstr(v.v) : typeof v.v === 'boolean' ? (v.v ? 'true' : 'false') : String(v.v));
  const textArg = (t) => {
    if (t === undefined) return null;
    if (t.k === 'input') return { input: `in_${t.name}` };
    if ('lit' in t) return { lit: t.lit };
    if ('tag' in t) return { tag: t.tag };
    return { expr: t };
  };
  const setText = (o, t, setter, { tagOk = true } = {}) => {
    const a = textArg(t);
    if (!a) return;
    if (a.input) lines.push(`${setter}(${o}, ${a.input});`);
    else if (a.lit !== undefined) lines.push(`${setter}(${o}, ${cstr(a.lit)});`);
    else if (a.tag !== undefined) {
      if (!tagOk) throw new Error('translated text is only supported on labels');
      lines.push(`lv_label_set_translation_tag(${o}, ${cstr(a.tag)});`);
    } else bind(o, a.expr, (oo, v) => `${setter}(${oo}, ${v});`);
  };

  // textOnly: apply only the text properties of the main part (a button's label)
  const applyLooks = (o, w, { textOnly = false } = {}) => {
    for (const ln of w.attrs.look || []) {
      for (const st of lookStyles[ln]) {
        if (!textOnly && !st.textOnly) lines.push(`lv_obj_add_style(${o}, &${st.name}, ${st.sel});`);
        else if (textOnly && st.textOnly && st.part === 'main') { emitStyle(st); lines.push(`lv_obj_add_style(${o}, &${st.name}, ${st.sel});`); }
      }
    }
    for (const p of w.look || []) {
      if (textOnly && !(p.part === 'main' && TEXT_PROPS.has(p.prop))) continue;
      const fn = `lv_obj_set_style_${LOOK_PROPS[p.prop].fn}`;
      const sel = selC(textOnly ? 'main' : p.part, p.state);
      if (p.value && typeof p.value === 'object' && p.value.k === 'expr') {
        // Bound look property: re-applied whenever a variable it reads changes
        const t = LOOK_PROPS[p.prop].type;
        bind(o, p.value, (oo, v) => `${fn}(${oo}, ${t === 'color' ? v : t === 'opa' ? `(lv_opa_t)(${v})` : `(int32_t)(${v})`}, ${sel});`);
        continue;
      }
      if (p.state && LOOK_PROPS[p.prop].shared && !textOnly) {
        // State-specific inline value: LVGL applies lv_obj_set_style_* selectors per state, the
        // shim's inline setters do not, so it becomes a small per-object style (state-correct on both)
        const key = `${o}|${p.part}|${p.state}`;
        let st = stateStyles.get(key);
        if (!st) {
          st = nid('istyle_');
          stateStyles.set(key, st);
          styleDefs.push(`static lv_style_t ${st};`);
          styleInit.push(`    lv_style_init(&${st});`);
          lines.push(`lv_obj_add_style(${o}, &${st}, ${sel});`);
          stats.styles++;
        }
        styleInit.push(`    lv_style_set_${LOOK_PROPS[p.prop].fn}(&${st}, ${lookValueC(p.prop, p.value)});`);
        continue;
      }
      lines.push(`${fn}(${o}, ${lookValueC(p.prop, p.value)}, ${sel});`);
    }
  };
  const stateStyles = new Map();

  const sizeC = (s) => (s && 'pct' in s ? `LV_PCT(${s.pct})` : s && 'px' in s ? String(s.px) : s && s.k === 'input' ? `in_${s.name}` : null);
  const applyGeometry = (o, a) => {
    const w = a.w === 'content' ? null : sizeC(a.w), h = a.h === 'content' ? null : sizeC(a.h);
    if (w && h) lines.push(`lv_obj_set_size(${o}, ${w}, ${h});`);
    else if (w) lines.push(`lv_obj_set_width(${o}, ${w});`);
    else if (h) lines.push(`lv_obj_set_height(${o}, ${h});`);
    const off = (p) => (p === undefined || p === 'center' ? 0 : p.px);
    let align = a.align;
    if (!align && (a.x === 'center' || a.y === 'center')) align = a.x === 'center' && a.y === 'center' ? 'center' : a.x === 'center' ? 'top-mid' : 'left-mid';
    if (align) lines.push(`lv_obj_align(${o}, ${ALIGN[align]}, ${off(a.x)}, ${off(a.y)});`);
    else if (a.x !== undefined || a.y !== undefined) lines.push(`lv_obj_set_pos(${o}, ${off(a.x)}, ${off(a.y)});`);
  };
  const applyFlex = (o, a) => {
    if (!a.flow || a.flow === 'none') return;
    lines.push(`lv_obj_set_flex_flow(${o}, ${a.flow === 'row' ? 'LV_FLEX_FLOW_ROW' : 'LV_FLEX_FLOW_COLUMN'});`);
    if (a.main || a.cross) {
      const cr = FLEX_MAIN[a.cross || 'start'];
      lines.push(`lv_obj_set_flex_align(${o}, ${FLEX_MAIN[a.main || 'start']}, ${cr}, ${cr});`);
    }
    if (a.gap !== undefined) lines.push(`lv_obj_set_style_pad_${a.flow === 'row' ? 'column' : 'row'}(${o}, ${a.gap}, 0);`);
  };
  const applyFlags = (o, a) => {
    if (a.hidden === true) lines.push(`lv_obj_add_flag(${o}, LV_OBJ_FLAG_HIDDEN);`);
    for (const [k, f] of [['clickable', 'CLICKABLE'], ['scrollable', 'SCROLLABLE'], ['checkable', 'CHECKABLE']]) {
      if (a[k] === true) lines.push(`lv_obj_add_flag(${o}, LV_OBJ_FLAG_${f});`);
      else if (a[k] === false) lines.push(`lv_obj_remove_flag(${o}, LV_OBJ_FLAG_${f});`);
    }
    const cond = (val, on, off) => {
      if (val === undefined) return;
      if (typeof val === 'boolean') { lines.push(val ? on(o) : off(o)); return; }
      bind(o, val, (oo, v) => `if (${v}) { ${on(oo)} } else { ${off(oo)} }`);
    };
    cond(a['show-if'], (x) => `lv_obj_remove_flag(${x}, LV_OBJ_FLAG_HIDDEN);`, (x) => `lv_obj_add_flag(${x}, LV_OBJ_FLAG_HIDDEN);`);
    cond(a['checked-if'], (x) => `lv_obj_add_state(${x}, LV_STATE_CHECKED);`, (x) => `lv_obj_remove_state(${x}, LV_STATE_CHECKED);`);
    cond(a['disabled-if'], (x) => `lv_obj_add_state(${x}, LV_STATE_DISABLED);`, (x) => `lv_obj_remove_state(${x}, LV_STATE_DISABLED);`);
  };

  // Event actions → C statements
  const actionC = (act, indent) => {
    const pre = [];
    const out = [];
    switch (act.k) {
      case 'call': stubs.add(act.fn); out.push(`${act.fn}(e);`); break;
      case 'go': out.push(`${P}_go(${P.toUpperCase()}_PAGE_${act.page.toUpperCase()}, ${SCREEN_ANIMS[act.anim]}, ${act.ms});`); break;
      case 'back': out.push(`${P}_back();`); break;
      case 'set': {
        const v = model.vars[act.var];
        const ex = act.value.k === 'const' ? { c: constC(act.value), t: act.value.type } : exprC(act.value.ast, pre);
        if (v.type === 'string') out.push(`lv_subject_copy_string(&${V}.${act.var}, ${ex.c});`);
        else if (v.type === 'float') out.push(`lv_subject_set_float(&${V}.${act.var}, (float)(${ex.c}));`);
        else if (v.type === 'bool') out.push(`lv_subject_set_int(&${V}.${act.var}, (${ex.c}) ? 1 : 0);`);
        else if (v.type === 'color') out.push(`lv_subject_set_color(&${V}.${act.var}, ${ex.c});`);
        else out.push(`lv_subject_set_int(&${V}.${act.var}, ${clampC(act.var, `(int32_t)(${ex.c})`)});`);
        break;
      }
      case 'inc': case 'dec': {
        const v = model.vars[act.var];
        const s = act.k === 'inc' ? act.step : -act.step;
        if (v.type === 'float') out.push(`lv_subject_set_float(&${V}.${act.var}, lv_subject_get_float(&${V}.${act.var}) + ${s}f);`);
        else out.push(`lv_subject_set_int(&${V}.${act.var}, ${clampC(act.var, `(int32_t)((int64_t)lv_subject_get_int(&${V}.${act.var}) + ${s})`)});`);
        break;
      }
      case 'toggle': out.push(`lv_subject_set_int(&${V}.${act.var}, lv_subject_get_int(&${V}.${act.var}) ? 0 : 1);`); break;
      case 'play': out.push(`${P}_play_${act.motion}();`); break;
      case 'stop': out.push(`${P}_stop_${act.motion}();`); break;
      case 'lang': out.push(`lv_translation_set_language(${cstr(act.lang)});`); break;
      case 'raw': out.push(...act.lines); break; // Internal: generated statements
      case 'show': out.push(`${P}_show_${act.msgbox}();`); break;
      case 'close': out.push(`${P}_close_${act.msgbox}();`); break;
      case 'spinbox-write': // Internal: a linked spinbox writes its var on VALUE_CHANGED
        out.push(`lv_subject_set_int(&${V}.${act.var}, ${clampC(act.var, 'lv_spinbox_get_value((lv_obj_t *)lv_event_get_target(e))')});`);
        break;
    }
    if (!pre.length) return out.map((s) => `${indent}${s}`).join('\n');
    return `${indent}{\n${[...pre, ...out].map((s) => `${indent}    ${s}`).join('\n')}\n${indent}}`;
  };
  const clampC = (vname, x) => {
    const v = model.vars[vname];
    if (v.min === undefined && v.max === undefined) return x;
    used.add('clamp');
    return `${P}_clamp(${x}, ${v.min ?? 'INT32_MIN'}, ${v.max ?? 'INT32_MAX'})`;
  };
  const attachEvents = (o, ons) => {
    const evs = {};
    for (const on of ons) for (const [ev, acts] of Object.entries(on.events)) (evs[ev] ||= []).push(...acts);
    if (!Object.keys(evs).length) return;
    const name = nid('ev_');
    const EV = { ...EVENTS, __lang: 'LV_EVENT_TRANSLATION_LANGUAGE_CHANGED' };
    const body = Object.entries(evs).map(([ev, acts]) => `    case ${EV[ev]}:\n${acts.map((a) => actionC(a, '        ')).join('\n')}\n        break;`).join('\n');
    handlers.push(`static void ${name}(lv_event_t *e)\n{\n    switch (lv_event_get_code(e)) {\n${body}\n    default:\n        break;\n    }\n    (void)e;\n}`);
    fwd.add(`static void ${name}(lv_event_t *e);`);
    lines.push(`lv_obj_add_event_cb(${o}, ${name}, LV_EVENT_ALL, NULL);`);
    stats.handlers++;
  };

  let ov = 0;
  let tableTr = [];
  const newObj = () => `o${ov++}`;
  // Source position of an object (no-op outside oe-studio previews; maps pixels back to XML)
  const src = (o, n) => (n.inc || n.node?.inc ? `${PU}_SRC(${o}, 0, 0);` : `${PU}_SRC(${o}, ${n.line}, ${n.col});`);

  /** Emit a widget; returns its C variable. */
  const emitWidget = (w, parent, local) => {
    const o = newObj();
    const a = w.attrs;
    stats.objects++;
    if (w.kind === 'use') {
      const part = model.parts[w.part];
      const args = Object.entries(part.inputs).map(([k, inp]) => {
        const v = w.inputs[k];
        if (v && typeof v === 'object' && v.k === 'input') return `in_${v.name}`;
        if (inp.type === 'string') return cstr(v ?? '');
        if (inp.type === 'color') return colorC(v);
        if (inp.type === 'bool') return v ? 'true' : 'false';
        return String(v ?? 0);
      });
      if (part.hole) {
        lines.push(`lv_obj_t *${o}_h = NULL;`);
        args.push(`&${o}_h`);
      }
      lines.push(`lv_obj_t *${o} = ${P}_part_${w.part}_create(${[parent, ...args].join(', ')});`);
      for (const p of (w.flavor && part.flavors[w.flavor]) || []) lines.push(`lv_obj_set_style_${LOOK_PROPS[p.prop].fn}(${o}, ${lookValueC(p.prop, p.value)}, ${selC(p.part, p.state)});`);
    } else {
      lines.push(`lv_obj_t *${o} = ${WIDGETS[w.kind].c}(${parent});`);
    }
    lines.push(src(o, w));
    if (a.id) {
      lines.push(`${idLvalue(a.id, local)} = ${o};`);
      ctxIds[a.id] = idLvalue(a.id, local);
    }
    applyGeometry(o, a);
    let textChild = null;
    switch (w.kind) {
      case 'label': setText(o, a.text, 'lv_label_set_text'); break;
      case 'button':
        if (a.text !== undefined) {
          // The label is created after the button's looks (below): the shim copies the button's
          // text colour into a new label, as LVGL's inheritance would show it
          textChild = `${o}_l`;
          stats.objects++;
        }
        break;
      case 'checkbox': if (a.text !== undefined) lines.push(`lv_checkbox_set_text(${o}, ${cstr(a.text)});`); break;
      case 'slider': case 'bar': case 'arc': {
        const k = w.kind;
        if (a.min !== undefined || a.max !== undefined) lines.push(`lv_${k}_set_range(${o}, ${a.min ?? 0}, ${a.max ?? 100});`);
        if (k === 'arc' && (a['bg-start'] !== undefined || a['bg-end'] !== undefined)) lines.push(`lv_arc_set_bg_angles(${o}, ${a['bg-start'] ?? 135}, ${a['bg-end'] ?? 45});`);
        if (a.value !== undefined) bind(o, a.value, (oo, v) => (k === 'arc' ? `lv_arc_set_value(${oo}, (int32_t)(${v}));` : `lv_${k}_set_value(${oo}, (int32_t)(${v}), LV_ANIM_OFF);`));
        break;
      }
      case 'dropdown':
        if (a.options) lines.push(`lv_dropdown_set_options(${o}, ${cstr(a.options.join('\n'))});`);
        if (a.selected !== undefined) bind(o, a.selected, (oo, v) => `lv_dropdown_set_selected(${oo}, (uint16_t)(${v}));`);
        break;
      case 'roller':
        if (a.options) lines.push(`lv_roller_set_options(${o}, ${cstr(a.options.join('\n'))}, ${a.infinite ? 'LV_ROLLER_MODE_INFINITE' : 'LV_ROLLER_MODE_NORMAL'});`);
        if (a.rows !== undefined) lines.push(`lv_roller_set_visible_row_count(${o}, ${a.rows});`);
        if (a.selected !== undefined) bind(o, a.selected, (oo, v) => `lv_roller_set_selected(${oo}, (uint32_t)(${v}), LV_ANIM_OFF);`);
        break;
      case 'textarea':
        if (a.text !== undefined) lines.push(`lv_textarea_set_text(${o}, ${cstr(a.text)});`);
        if (a.placeholder !== undefined) lines.push(`lv_textarea_set_placeholder_text(${o}, ${cstr(a.placeholder)});`);
        if (a['one-line'] !== undefined) lines.push(`lv_textarea_set_one_line(${o}, ${a['one-line']});`);
        if (a.password !== undefined) lines.push(`lv_textarea_set_password_mode(${o}, ${a.password});`);
        break;
      case 'keyboard': if (a.target) post.push(`lv_keyboard_set_textarea(${o}, ${ctxRef(a.target)});`); break;
      case 'spinner': if (a.ms !== undefined || a.sweep !== undefined) lines.push(`lv_spinner_set_anim_params(${o}, ${a.ms ?? 1000}, ${a.sweep ?? 60});`); break;
      case 'led':
        if (a.color !== undefined) lines.push(`lv_led_set_color(${o}, ${colorC(a.color)});`);
        if (a.brightness !== undefined) bind(o, a.brightness, (oo, v) => `lv_led_set_brightness(${oo}, (uint8_t)(${v}));`);
        if (a.on !== undefined) bind(o, a.on, (oo, v) => `if (${v}) { lv_led_on(${oo}); } else { lv_led_off(${oo}); }`);
        break;
      case 'line': {
        const arr = nid('pts_');
        handlers.unshift(`static const lv_point_precise_t ${arr}[${a.points.length}] = { ${a.points.map(([x, y]) => `{ ${x}, ${y} }`).join(', ')} };`);
        lines.push(`lv_line_set_points(${o}, ${arr}, ${a.points.length});`);
        break;
      }
      case 'image':
        if (a.src) lines.push(`lv_image_set_src(${o}, &${P}_img_${a.src});`);
        if (a['pivot-x'] !== undefined || a['pivot-y'] !== undefined) lines.push(`lv_image_set_pivot(${o}, ${a['pivot-x'] ?? 0}, ${a['pivot-y'] ?? 0});`);
        if (a.scale !== undefined) bind(o, a.scale, (oo, v) => `lv_image_set_scale(${oo}, (uint32_t)(${v}));`);
        if (a.rotation !== undefined) bind(o, a.rotation, (oo, v) => `lv_image_set_rotation(${oo}, (int32_t)(${v}));`);
        break;
      case 'imagebutton':
        if (a.src) lines.push(`lv_imagebutton_set_src(${o}, LV_IMAGEBUTTON_STATE_RELEASED, NULL, &${P}_img_${a.src}, NULL);`);
        if (a['src-pressed']) lines.push(`lv_imagebutton_set_src(${o}, LV_IMAGEBUTTON_STATE_PRESSED, NULL, &${P}_img_${a['src-pressed']}, NULL);`);
        break;
      case 'scale':
        lines.push(`lv_scale_set_mode(${o}, ${SCALE_MODES[a.mode || 'round-inner']});`);
        if (a.min !== undefined || a.max !== undefined) lines.push(`lv_scale_set_range(${o}, ${a.min ?? 0}, ${a.max ?? 100});`);
        if (a.ticks !== undefined) lines.push(`lv_scale_set_total_tick_count(${o}, ${a.ticks});`);
        if (a['major-every'] !== undefined) lines.push(`lv_scale_set_major_tick_every(${o}, ${a['major-every']});`);
        if (a.labels !== undefined) lines.push(`lv_scale_set_label_show(${o}, ${a.labels});`);
        if (a['angle-range'] !== undefined) lines.push(`lv_scale_set_angle_range(${o}, ${a['angle-range']});`);
        if (a.rotation !== undefined) bind(o, a.rotation, (oo, v) => `lv_scale_set_rotation(${oo}, (int32_t)(${v}));`);
        for (const s of w.subs) {
          if (s.kind === 'section') {
            const sec = `${o}_s${s.line}_${s.col}`;
            lines.push(`lv_scale_section_t *${sec} = lv_scale_add_section(${o});`);
            lines.push(`lv_scale_section_set_range(${sec}, ${s.attrs.from}, ${s.attrs.to});`);
            if (s.attrs.color !== undefined || s.attrs.width !== undefined) {
              const st = nid('secstyle_');
              styleDefs.push(`static lv_style_t ${st};`);
              styleInit.push(`    lv_style_init(&${st});`);
              if (s.attrs.color !== undefined) styleInit.push(`    lv_style_set_line_color(&${st}, ${colorC(s.attrs.color)});`, `    lv_style_set_arc_color(&${st}, ${colorC(s.attrs.color)});`);
              if (s.attrs.width !== undefined) styleInit.push(`    lv_style_set_line_width(&${st}, ${s.attrs.width});`, `    lv_style_set_arc_width(&${st}, ${s.attrs.width});`);
              lines.push(`lv_scale_section_set_style(${sec}, LV_PART_INDICATOR, &${st});`, `lv_scale_section_set_style(${sec}, LV_PART_ITEMS, &${st});`, `lv_scale_section_set_style(${sec}, LV_PART_MAIN, &${st});`);
              stats.styles++;
            }
          } else if (s.kind === 'needle') {
            const nd = `${o}_n${s.line}_${s.col}`;
            lines.push(`lv_obj_t *${nd} = lv_line_create(${o});`, src(nd, s));
            stats.objects++;
            if (s.attrs.id) { lines.push(`${idLvalue(s.attrs.id, local)} = ${nd};`); ctxIds[s.attrs.id] = idLvalue(s.attrs.id, local); }
            if (s.attrs.color !== undefined) lines.push(`lv_obj_set_style_line_color(${nd}, ${colorC(s.attrs.color)}, 0);`);
            if (s.attrs.width !== undefined) lines.push(`lv_obj_set_style_line_width(${nd}, ${s.attrs.width}, 0);`);
            const len = s.attrs.length ?? 80;
            bind(nd, s.attrs.value, (oo, v, t, ud) => `lv_scale_set_line_needle_value(${ud === 'NULL' ? o : `(lv_obj_t *)${ud}`}, ${oo}, ${len}, (int32_t)(${v}));`, { userData: o });
          }
        }
        break;
      case 'list':
        for (const s of w.subs) {
          if (s.kind === 'list-text') { lines.push(`lv_list_add_text(${o}, ${cstr(s.attrs.text)});`); stats.objects++; } else {
            const b = `${o}_b${s.line}_${s.col}`;
            lines.push(`lv_obj_t *${b} = lv_list_add_button(${o}, NULL, ${cstr(s.attrs.text)});`, src(b, s));
            stats.objects += 2;
            if (s.attrs.id) { lines.push(`${idLvalue(s.attrs.id, local)} = ${b};`); ctxIds[s.attrs.id] = idLvalue(s.attrs.id, local); }
            attachEvents(b, s.on);
          }
        }
        break;
      case 'tileview':
        for (const s of w.subs) {
          const t = `${o}_t${s.attrs.col}_${s.attrs.row}`;
          lines.push(`lv_obj_t *${t} = lv_tileview_add_tile(${o}, ${s.attrs.col}, ${s.attrs.row}, ${DIRS[s.attrs.dir || 'all']});`, src(t, s));
          stats.objects++;
          emitContainerBody(t, s, local);
        }
        break;
      case 'tabview':
        if (a.bar === 'bottom') lines.push(`lv_tabview_set_tab_bar_position(${o}, LV_DIR_BOTTOM);`);
        if (a['bar-size'] !== undefined) lines.push(`lv_tabview_set_tab_bar_size(${o}, ${a['bar-size']});`);
        w.subs.forEach((s, i) => {
          const t = `${o}_p${i}`;
          lines.push(`lv_obj_t *${t} = lv_tabview_add_tab(${o}, ${cstr(s.attrs.title)});`, src(t, s));
          stats.objects += 2;
          emitContainerBody(t, s, local);
        });
        break;
      case 'buttonmatrix': {
        const keys = [];
        const map = [];
        w.subs.forEach((row, ri) => {
          if (ri) map.push('"\\n"');
          for (const k of row.subs) { keys.push(k); map.push(cstr(k.attrs.text)); }
        });
        map.push('""');
        const mapName = nid('bmmap_');
        handlers.unshift(`static const char *const ${mapName}[] = { ${map.join(', ')} };`);
        lines.push(`lv_buttonmatrix_set_map(${o}, ${mapName});`);
        keys.forEach((k, i) => {
          if (k.attrs.w !== undefined && k.attrs.w !== 1) lines.push(`lv_buttonmatrix_set_button_width(${o}, ${i}, ${k.attrs.w});`);
          if (k.attrs.ctrl && k.attrs.ctrl.length) lines.push(`lv_buttonmatrix_set_button_ctrl(${o}, ${i}, (lv_buttonmatrix_ctrl_t)(${k.attrs.ctrl.map((f) => BM_CTRL[f]).join(' | ')}));`);
        });
        if (a['one-checked']) lines.push(`lv_buttonmatrix_set_one_checked(${o}, true);`);
        break;
      }
      case 'spinbox':
        lines.push(`lv_spinbox_set_digit_format(${o}, ${a.digits ?? 4}, ${a['dec-at'] ?? 0});`);
        lines.push(`lv_spinbox_set_range(${o}, ${a.min ?? -9999}, ${a.max ?? 9999});`);
        if (a.step !== undefined) lines.push(`lv_spinbox_set_step(${o}, ${a.step});`);
        if (a.rollover !== undefined) lines.push(`lv_spinbox_set_rollover(${o}, ${a.rollover});`);
        if (a.value !== undefined) bind(o, a.value, (oo, v) => `lv_spinbox_set_value(${oo}, (int32_t)(${v}));`);
        break;
      case 'chart': {
        if (a.min !== undefined || a.max !== undefined) lines.push(`lv_chart_set_range(${o}, LV_CHART_AXIS_PRIMARY_Y, ${a.min ?? 0}, ${a.max ?? 100});`);
        for (const s of w.subs) {
          const ser = `${o}_s`;
          lines.push(`lv_chart_series_t *${ser} = lv_chart_add_series(${o}, ${s.attrs.color !== undefined ? colorC(s.attrs.color) : 'lv_color_hex(0x38BDF8)'}, LV_CHART_AXIS_PRIMARY_Y);`);
          for (const v of s.attrs.values || []) lines.push(`lv_chart_set_next_value(${o}, ${ser}, ${v});`);
          if (s.attrs.push !== undefined) bind(o, s.attrs.push, (oo, v, t, ud) => `lv_chart_set_next_value(${oo}, (lv_chart_series_t *)${ud}, (int32_t)(${v}));`, { userData: ser });
        }
        break;
      }
      case 'menu': {
        const pages = {};
        const pageSubs = w.subs.filter((x) => x.kind === 'menu-page');
        pageSubs.forEach((pg, i) => {
          const pv = `${o}_p${i}`;
          pages[pg.attrs.id] = pv;
          lines.push(`lv_obj_t *${pv} = lv_menu_page_create(${o}, ${pg.attrs.title !== undefined ? cstr(pg.attrs.title) : 'NULL'});`, src(pv, pg));
          stats.objects++;
          lines.push(`${idLvalue(pg.attrs.id, local)} = ${pv};`);
          ctxIds[pg.attrs.id] = idLvalue(pg.attrs.id, local);
        });
        let k = 0;
        const items = (parentVar, list) => {
          for (const it of list) {
            if (it.kind === 'menu-separator') { lines.push(`(void)lv_menu_separator_create(${parentVar});`); stats.objects++; continue; }
            const v = `${o}_i${k++}`;
            lines.push(`lv_obj_t *${v} = ${it.kind === 'menu-section' ? 'lv_menu_section_create' : 'lv_menu_cont_create'}(${parentVar});`, src(v, it));
            stats.objects++;
            if (it.attrs.id) { lines.push(`${idLvalue(it.attrs.id, local)} = ${v};`); ctxIds[it.attrs.id] = idLvalue(it.attrs.id, local); }
            if (it.kind === 'menu-item') {
              if (it.attrs.text !== undefined) {
                const l = `${v}_l`;
                lines.push(`lv_obj_t *${l} = lv_label_create(${v});`);
                setText(l, it.attrs.text, 'lv_label_set_text');
                stats.objects++;
              }
              if (it.attrs.page) post.push(`lv_menu_set_load_page_event(${o}, ${v}, ${pages[it.attrs.page]});`);
              else if (it.on.length) lines.push(`lv_obj_add_flag(${v}, LV_OBJ_FLAG_CLICKABLE);`); // A menu container is not clickable by itself
            }
            emitContainerBody(v, it, local);
            items(v, it.subs);
          }
        };
        pageSubs.forEach((pg, i) => { emitContainerBody(pages[pg.attrs.id], pg, local); items(`${o}_p${i}`, pg.subs); });
        if (a['root-back']) lines.push(`lv_menu_set_mode_root_back_button(${o}, LV_MENU_ROOT_BACK_BUTTON_ENABLED);`);
        post.push(`lv_menu_set_page(${o}, ${pages[a.root]});`);
        break;
      }
      case 'table':
        (a.cols || []).forEach((cw, i) => lines.push(`lv_table_set_column_width(${o}, ${i}, ${cw});`));
        tableTr = [];
        for (const s of w.subs) {
          const { r, c: col, text, merge } = s.attrs;
          if (text && 'tag' in text) { // Translated cell: set now and again on every language change
            lines.push(`lv_table_set_cell_value(${o}, ${r}, ${col}, lv_tr(${cstr(text.tag)}));`);
            tableTr.push(`lv_table_set_cell_value((lv_obj_t *)lv_event_get_target(e), ${r}, ${col}, lv_tr(${cstr(text.tag)}));`);
          } else if (text && 'lit' in text) lines.push(`lv_table_set_cell_value(${o}, ${r}, ${col}, ${cstr(text.lit)});`);
          else if (text && text.k === 'input') lines.push(`lv_table_set_cell_value(${o}, ${r}, ${col}, in_${text.name});`);
          else if (text) bind(o, text, (oo, v) => `lv_table_set_cell_value(${oo}, ${r}, ${col}, ${v});`);
          if (merge) lines.push(`lv_table_add_cell_ctrl(${o}, ${r}, ${col}, LV_TABLE_CELL_CTRL_MERGE_RIGHT);`);
        }
        break;
      default: break;
    }
    applyLooks(o, w);
    if (textChild) {
      lines.push(`lv_obj_t *${textChild} = lv_label_create(${o});`); // Not an XML element: untagged, so a click selects the button
      setText(textChild, a.text, 'lv_label_set_text');
      lines.push(`lv_obj_center(${textChild});`);
      applyLooks(textChild, w, { textOnly: true });
    }
    applyFlex(o, a);
    applyFlags(o, a);
    const extra = w.link ? linkC(o, w) : [];
    if (w.kind === 'table' && tableTr.length) extra.push({ events: { __lang: [{ k: 'raw', lines: tableTr }] } });
    attachEvents(o, [...w.on, ...extra]);
    if (w.hole) lines.push(`if (hole) *hole = ${o};`);
    const into = w.kind === 'use' && model.parts[w.part].hole ? `(${o}_h ? ${o}_h : ${o})` : o;
    for (const ch of w.children) emitWidget(ch, into, local);
    return o;
  };
  const emitContainerBody = (t, s, local) => {
    if (s.hole) lines.push(`if (hole) *hole = ${t};`);
    applyLooks(t, { attrs: {}, look: s.look || [] });
    applyFlex(t, s.attrs);
    attachEvents(t, s.on);
    for (const ch of s.children) emitWidget(ch, t, local);
  };
  const ctxRef = (id) => ctxIds[id] || `${U}.${id}`;

  const linkC = (o, w) => {
    const sv = `&${V}.${w.link}`;
    stats.observers++;
    switch (w.kind) {
      case 'slider': case 'arc': case 'bar': case 'dropdown': case 'roller':
        post.push(`lv_${w.kind}_bind_value(${o}, ${sv});`);
        break;
      case 'switch': case 'checkbox':
        post.push(`lv_obj_bind_checked(${o}, ${sv});`);
        break;
      case 'spinbox': {
        // No LVGL binder for spinboxes: an observer writes the widget and VALUE_CHANGED the var
        const obs = nid('obs_');
        observers.push(`static void ${obs}(lv_observer_t *obs, lv_subject_t *subj)\n{\n    lv_obj_t *o = lv_observer_get_target_obj(obs);\n    if (lv_spinbox_get_value(o) != lv_subject_get_int(subj)) lv_spinbox_set_value(o, lv_subject_get_int(subj));\n}`);
        fwd.add(`static void ${obs}(lv_observer_t *obs, lv_subject_t *subj);`);
        post.push(`lv_subject_add_observer_obj(${sv}, ${obs}, ${o}, NULL);`);
        return [{ events: { change: [{ k: 'spinbox-write', var: w.link }] } }];
      }
    }
    return [];
  };

  // ---------------- parts ----------------
  const partFns = [];
  function partParams(part) {
    const ps = Object.entries(part.inputs).map(([k, inp]) => `${{ int: 'int32_t', string: 'const char *', color: 'lv_color_t', bool: 'bool' }[inp.type]} in_${k}`);
    if (part.hole) ps.push('lv_obj_t **hole');
    return ps;
  }
  for (const [pname, part] of Object.entries(model.parts)) {
    if (!part.build) continue;
    lines.length = 0; post.length = 0; ov = 0; ctxIds = {};
    const params = partParams(part);
    const localIds = new Set();
    const collect = (w) => { if (w.attrs.id) localIds.add(w.attrs.id); w.children.forEach(collect); w.subs.forEach(collect); };
    collect(part.build);
    const root = emitWidget(part.build, 'parent', true);
    const sig = `lv_obj_t *${P}_part_${pname}_create(${['lv_obj_t *parent', ...params].join(', ')})`;
    const decls = [...localIds].map((id) => `    lv_obj_t *l_${id} = NULL;`);
    const unusedInputs = Object.keys(part.inputs).map((k) => `    (void)in_${k};`);
    const pbody = bodyText([...lines, ...post, `return ${root};`]);
    pbody.pop();
    partFns.push(`${sig}\n{\n${decls.join('\n')}${decls.length ? '\n' : ''}${unusedInputs.join('\n')}${unusedInputs.length ? '\n' : ''}${pbody.map((l) => `    ${l}`).join('\n')}\n${[...localIds].map((id) => `    (void)l_${id};`).join('\n')}${localIds.size ? '\n' : ''}    return ${root};\n}`);
    fwd.add(`${sig};`);
  }

  // ---------------- pages ----------------
  const pageFns = [];
  const forgetFns = [];
  const pageIds = {};
  const motionPages = {};
  for (const [mname, m] of Object.entries(model.motions)) motionPages[mname] = new Set(m.steps.map((s) => model.ids[s.target]?.page).filter(Boolean));
  for (const pg of model.pages) {
    lines.length = 0; post.length = 0; ov = 0; ctxIds = {};
    const scr = 'scr';
    lines.push(src(scr, pg));
    applyLooks(scr, { attrs: {}, look: pg.look });
    applyFlex(scr, pg.attrs);
    attachEvents(scr, pg.on);
    const ids = [];
    const collect = (w) => { if (w.attrs.id) ids.push(w.attrs.id); w.children.forEach(collect); w.subs.forEach(collect); };
    pg.children.forEach(collect);
    pageIds[pg.name] = ids;
    for (const w of pg.children) emitWidget(w, scr, false);
    pageFns.push(`static lv_obj_t *${P}_page_${pg.name}_create(void)\n{\n    lv_obj_t *scr = lv_obj_create(NULL);\n${bodyText([...lines, ...post]).map((l) => `    ${l}`).join('\n')}\n    return scr;\n}`);
    fwd.add(`static lv_obj_t *${P}_page_${pg.name}_create(void);`);
    const stops = Object.entries(motionPages).filter(([, ps]) => ps.has(pg.name)).map(([m]) => `    ${P}_stop_${m}();`);
    forgetFns.push(`static void ${P}_page_${pg.name}_forget(void)\n{\n${stops.join('\n')}${stops.length ? '\n' : ''}${ids.map((id) => `    ${U}.${id} = NULL;`).join('\n')}${ids.length ? '\n' : ''}}`);
    stats.objects++;
  }

  // ---------------- message boxes ----------------
  const msgboxFns = [];
  const mbNames = Object.keys(model.msgboxes);
  for (const [name, mb] of Object.entries(model.msgboxes)) {
    lines.length = 0; post.length = 0; ov = 0; ctxIds = {};
    const H = `${P}_mb_${name}`;
    lines.push(`lv_obj_t *mb = lv_msgbox_create(NULL);`, 'if (!mb) return;', `${H} = mb;`, src('mb', mb));
    const part = (kind, t) => {
      if (t === undefined) return;
      const a = textArg(t);
      if (a.lit !== undefined) { lines.push(`(void)lv_msgbox_add_${kind}(mb, ${cstr(a.lit)});`); return; }
      const v = `mb_${kind}`;
      lines.push(`lv_obj_t *${v} = lv_msgbox_add_${kind}(mb, "");`);
      setText(v, t, 'lv_label_set_text'); // @string follows the language; {expr} stays bound
    };
    part('title', mb.title);
    part('text', mb.text);
    mb.buttons.forEach((b, i) => {
      const v = `mb_b${i}`;
      const a = textArg(b.text);
      let txt;
      if (a.lit !== undefined) txt = cstr(a.lit);
      else if (a.tag !== undefined) txt = `lv_tr(${cstr(a.tag)})`; // Button text is resolved when the box is shown
      else {
        const pre = [];
        txt = exprC(a.expr.ast, pre).c;
        lines.push(...pre);
      }
      lines.push(`lv_obj_t *${v} = lv_msgbox_add_footer_button(mb, ${txt});`, src(v, b));
      attachEvents(v, b.on);
    });
    msgboxFns.push(`static lv_obj_t *${H};
void ${P}_show_${name}(void)
{
    if (${H}) return;
${bodyText([...lines, ...post]).map((l) => `    ${l}`).join('\n')}
}
void ${P}_close_${name}(void)
{
    if (!${H}) return;
    lv_msgbox_close(${H});
    ${H} = NULL;
}`);
    fwd.add(`void ${P}_show_${name}(void);`);
    fwd.add(`void ${P}_close_${name}(void);`);
  }

  // ---------------- motions ----------------
  const motionFns = [];
  const execFns = new Map();
  const execFor = (kind, prop) => {
    const key = prop === 'value' ? `value_${kind}` : prop;
    if (!execFns.has(key)) {
      const set = { x: 'lv_obj_set_x((lv_obj_t *)o, v)', y: 'lv_obj_set_y((lv_obj_t *)o, v)', w: 'lv_obj_set_width((lv_obj_t *)o, v)', h: 'lv_obj_set_height((lv_obj_t *)o, v)' }[prop]
        || (kind === 'arc' ? 'lv_arc_set_value((lv_obj_t *)o, v)' : `lv_${kind}_set_value((lv_obj_t *)o, v, LV_ANIM_OFF)`);
      execFns.set(key, `static void ${P}_ex_${key}(void *o, int32_t v) { ${set}; }`);
    }
    return `${P}_ex_${key}`;
  };
  for (const [mname, m] of Object.entries(model.motions)) {
    const steps = m.steps.map((s) => {
      const t = model.ids[s.target];
      const ex = execFor(t.kind, s.prop);
      const path = typeof s.ease === 'object' ? 'lv_anim_path_custom_bezier3' : EASES[s.ease];
      const bz = typeof s.ease === 'object' ? `        lv_anim_set_bezier3_param(&a, ${s.ease.bezier.map((x) => `LV_BEZIER_VAL_FLOAT(${x})`).join(', ')});\n` : '';
      return { s, ex, path, bz, tgt: `${U}.${s.target}` };
    });
    const total = Math.max(...m.steps.map((s) => s.delay + s.ms));
    if (m.repeat === 1) {
      motionFns.push(`static lv_anim_timeline_t *${P}_tl_${mname};
void ${P}_play_${mname}(void)
{
    lv_anim_t a;
    ${P}_stop_${mname}();
    ${P}_tl_${mname} = lv_anim_timeline_create();
    if (!${P}_tl_${mname}) return;
${steps.map(({ s, ex, path, bz, tgt }) => `    if (${tgt}) {
        lv_anim_init(&a);
        lv_anim_set_var(&a, ${tgt});
        lv_anim_set_exec_cb(&a, ${ex});
        lv_anim_set_values(&a, ${s.from}, ${s.to});
        lv_anim_set_duration(&a, ${s.ms});
        lv_anim_set_path_cb(&a, ${path});
${bz}        lv_anim_timeline_add(${P}_tl_${mname}, ${s.delay}, &a);
    }`).join('\n')}
${m.reverse ? `    lv_anim_timeline_set_reverse(${P}_tl_${mname}, true);\n` : ''}    lv_anim_timeline_start(${P}_tl_${mname});
}
void ${P}_stop_${mname}(void)
{
    if (${P}_tl_${mname}) {
        lv_anim_timeline_delete(${P}_tl_${mname});
        ${P}_tl_${mname} = NULL;
    }
}`);
    } else {
      motionFns.push(`void ${P}_play_${mname}(void)
{
    lv_anim_t a;
    ${P}_stop_${mname}();
${steps.map(({ s, ex, path, bz, tgt }) => `    if (${tgt}) {
        lv_anim_init(&a);
        lv_anim_set_var(&a, ${tgt});
        lv_anim_set_exec_cb(&a, ${ex});
        lv_anim_set_values(&a, ${m.reverse ? s.to : s.from}, ${m.reverse ? s.from : s.to});
        lv_anim_set_duration(&a, ${s.ms});
        lv_anim_set_delay(&a, ${m.reverse ? total - s.delay - s.ms : s.delay});
        lv_anim_set_repeat_count(&a, ${m.repeat < 0 ? 'LV_ANIM_REPEAT_INFINITE' : m.repeat});
        lv_anim_set_repeat_delay(&a, ${total - s.ms});
        lv_anim_set_path_cb(&a, ${path});
${bz}        lv_anim_start(&a);
    }`).join('\n')}
}
void ${P}_stop_${mname}(void)
{
${[...new Set(steps.map(({ ex, tgt }) => `    if (${tgt}) lv_anim_delete(${tgt}, ${ex});`))].join('\n')}
}`);
    }
  }

  // ---------------- assemble ----------------
  const pages = model.pages.map((p) => p.name);
  const allIds = Object.values(pageIds).flat();
  const varEntries = Object.entries(model.vars);


  const h = [];
  h.push(`// Generated by oe-studio from ${P}.xml (oe dialect v1). Do not edit: regenerate instead.`);
  h.push(`// Needs oe_lvgl_compat (or LVGL 9)${varEntries.length ? ' with subjects' : ''}${Object.keys(model.looks).length ? ', styles' : ''}${Object.keys(model.motions).length ? ', animations' : ''}${model.strings ? ', translations' : ''}.`);
  h.push(`#ifndef ${PU}_GEN_H`, `#define ${PU}_GEN_H`, '', '#include "lvgl.h"', '', '#ifdef __cplusplus', 'extern "C" {', '#endif', '');
  h.push('typedef enum {', ...pages.map((p) => `    ${PU}_PAGE_${p.toUpperCase()},`), `    ${PU}_PAGE__COUNT`, `} ${P}_page_t;`, '');
  if (varEntries.length) h.push('typedef struct {', ...varEntries.map(([k]) => `    lv_subject_t ${k};`), `} ${P}_vars_t;`, `extern ${P}_vars_t ${V};`, '');
  h.push('typedef struct {', ...(allIds.length ? allIds.map((id) => `    lv_obj_t *${id};`) : ['    lv_obj_t *unused_;']), `} ${P}_ui_t;`, `extern ${P}_ui_t ${U};`, '');
  for (const [name] of Object.entries(model.assets)) h.push(`extern const lv_image_dsc_t ${P}_img_${name};`);
  if (Object.keys(model.assets).length) h.push('');
  h.push(`/** Create the state vars, styles and kept pages, and load the start page (${model.start}). Call once, after lv_init / oe_lvgl_init. */`);
  h.push(`void ${P}_init(void);`);
  h.push(`/** The page's screen object (created if needed). */`, `lv_obj_t *${P}_page(${P}_page_t page);`);
  h.push(`/** Go to a page with a screen-load animation; remembered for ${P}_back(). */`, `void ${P}_go(${P}_page_t page, lv_screen_load_anim_t anim, uint32_t ms);`);
  h.push(`/** Return to the previous page with the reverse animation. */`, `void ${P}_back(void);`, `${P}_page_t ${P}_current(void);`);
  if (varEntries.length) h.push('', '/* State vars: set from the UI task; *_async from any task (applied on the next frame). */');
  const ctype = { int: 'int32_t', float: 'float', bool: 'bool', color: 'lv_color_t', string: 'const char *' };
  for (const [k, v] of varEntries) {
    h.push(`void ${P}_set_${k}(${ctype[v.type]} v);`, `${ctype[v.type]} ${P}_get_${k}(void);`);
    if (v.type !== 'string') h.push(`void ${P}_set_${k}_async(${ctype[v.type]} v);`);
  }
  for (const m of Object.keys(model.motions)) h.push(`void ${P}_play_${m}(void);`, `void ${P}_stop_${m}(void);`);
  for (const m of Object.keys(model.msgboxes)) h.push(`/** Show / close the message box ${m} (modal over the current page). */`, `void ${P}_show_${m}(void);`, `void ${P}_close_${m}(void);`);
  for (const [pname, part] of Object.entries(model.parts)) if (part.build) h.push(`${part.hole ? '/** hole (may be NULL) receives the container that holds the children of a <use>. */\n' : ''}lv_obj_t *${P}_part_${pname}_create(${['lv_obj_t *parent', ...partParams(part)].join(', ')});`);
  const hTail = ['', '#ifdef __cplusplus', '}', '#endif', '', `#endif // ${PU}_GEN_H`, ''];

  for (const [, v] of varEntries) if (v.type === 'int' && (v.min !== undefined || v.max !== undefined)) used.add('clamp'); // Accessors clamp
  const helpers = [];
  if (used.has('sb') || used.has('sbi') || used.has('sbf')) {
    helpers.push(`typedef struct {\n    char *p;\n    size_t cap, len;\n} ${P}_sb_t;`);
    helpers.push(`static void ${P}_sb_s(${P}_sb_t *b, const char *s)\n{\n    while (s && *s && b->len + 1 < b->cap) b->p[b->len++] = *s++;\n    b->p[b->len] = 0;\n}`);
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

  // Translations
  const trDefs = [];
  if (model.strings) {
    const { langs, table } = model.strings;
    const tags = Object.keys(table);
    trDefs.push(`static const char *${P}_tr_langs[] = { ${[...langs.map(cstr), 'NULL'].join(', ')} };`);
    trDefs.push(`static const char *${P}_tr_tags[] = { ${[...tags.map(cstr), 'NULL'].join(', ')} };`);
    trDefs.push(`static const char *${P}_tr_text[] = {\n${tags.map((t) => `    ${langs.map((l) => (table[t][l] !== undefined ? cstr(table[t][l]) : cstr(t))).join(', ')},`).join('\n')}\n};`);
  }

  // State var storage
  const varDefs = [];
  const varInit = [];
  for (const [k, v] of varEntries) {
    if (v.type === 'string') {
      varDefs.push(`static char ${P}_sv_${k}[${STR_BUF}], ${P}_sv_${k}_prev[${STR_BUF}];`);
      varInit.push(`    lv_subject_init_string(&${V}.${k}, ${P}_sv_${k}, ${P}_sv_${k}_prev, ${STR_BUF}, ${cstr(v.init)});`);
    } else if (v.type === 'color') varInit.push(`    lv_subject_init_color(&${V}.${k}, lv_color_hex(${hex6(v.init)}));`);
    else if (v.type === 'float') varInit.push(`    lv_subject_init_float(&${V}.${k}, ${Number.isInteger(v.init) ? `${v.init}.0` : v.init}f);`);
    else varInit.push(`    lv_subject_init_int(&${V}.${k}, ${typeof v.init === 'boolean' ? (v.init ? 1 : 0) : v.init});`);
  }

  // Header: callback prototypes (known now that all actions are compiled)
  if (stubs.size) h.push('', '/* Event callbacks named by call: actions. Define them in your code (oe-studio writes stubs once). */', ...[...stubs].sort().map((f) => `void ${f}(lv_event_t *e);`));

  const keep = model.pages.map((p) => (p.keep ? 'true' : 'false'));
  const nav = `static lv_obj_t *(*const ${P}_page_create_fn[${PU}_PAGE__COUNT])(void) = { ${pages.map((p) => `${P}_page_${p}_create`).join(', ')} };
static void (*const ${P}_page_forget_fn[${PU}_PAGE__COUNT])(void) = { ${pages.map((p) => `${P}_page_${p}_forget`).join(', ')} };
static const bool ${P}_page_keep[${PU}_PAGE__COUNT] = { ${keep.join(', ')} };
static lv_obj_t *${P}_page_obj[${PU}_PAGE__COUNT];
static int ${P}_cur = -1;
#define ${PU}_HISTORY 8
static struct {
    uint8_t page;
    uint8_t anim;
    uint16_t ms;
} ${P}_hist[${PU}_HISTORY];
static uint8_t ${P}_hist_n;

static lv_screen_load_anim_t ${P}_reverse(lv_screen_load_anim_t a)
{
    switch (a) {
${Object.entries(REVERSE_ANIM).filter(([k, v]) => k !== v).map(([k, v]) => `    case ${SCREEN_ANIMS[k]}: return ${SCREEN_ANIMS[v]};`).join('\n')}
    default: return a;
    }
}

lv_obj_t *${P}_page(${P}_page_t page)
{
    if ((int)page < 0 || page >= ${PU}_PAGE__COUNT) return NULL;
    if (!${P}_page_obj[page]) ${P}_page_obj[page] = ${P}_page_create_fn[page]();
    return ${P}_page_obj[page];
}

static void ${P}_load(${P}_page_t page, lv_screen_load_anim_t anim, uint32_t ms)
{
    const int from = ${P}_cur;
${mbNames.map((n) => `    ${P}_close_${n}(); // A message box belongs to the page it was shown on`).join('\n')}${mbNames.length ? '\n' : ''}    lv_obj_t *scr = ${P}_page(page);
    bool del = false;
    if (!scr) return;
    if (from >= 0 && from != (int)page && !${P}_page_keep[from]) {
        ${P}_page_forget_fn[from]();   // Handles to the old page go stale; the screen is deleted after the load
        ${P}_page_obj[from] = NULL;
        del = true;
    }
    ${P}_cur = (int)page;
    lv_screen_load_anim(scr, anim, ms, 0, del);
}

void ${P}_go(${P}_page_t page, lv_screen_load_anim_t anim, uint32_t ms)
{
    if ((int)page < 0 || page >= ${PU}_PAGE__COUNT || (int)page == ${P}_cur) return;
    if (${P}_cur >= 0) {
        if (${P}_hist_n == ${PU}_HISTORY) {
            memmove(&${P}_hist[0], &${P}_hist[1], sizeof ${P}_hist[0] * (${PU}_HISTORY - 1));
            ${P}_hist_n--;
        }
        ${P}_hist[${P}_hist_n].page = (uint8_t)${P}_cur;
        ${P}_hist[${P}_hist_n].anim = (uint8_t)${P}_reverse(anim);
        ${P}_hist[${P}_hist_n].ms = (uint16_t)(ms > 65535u ? 65535u : ms);
        ${P}_hist_n++;
    }
    ${P}_load(page, anim, ms);
}

void ${P}_back(void)
{
    if (!${P}_hist_n) return;
    ${P}_hist_n--;
    ${P}_load((${P}_page_t)${P}_hist[${P}_hist_n].page, (lv_screen_load_anim_t)${P}_hist[${P}_hist_n].anim, ${P}_hist[${P}_hist_n].ms);
}

${P}_page_t ${P}_current(void) { return (${P}_page_t)${P}_cur; }`;

  const init = `void ${P}_init(void)
{
${varInit.join('\n')}${varInit.length ? '\n' : ''}${styleInit.length ? `    ${P}_styles_init();\n` : ''}${model.strings ? `    lv_translation_add_static(${P}_tr_langs, ${P}_tr_tags, ${P}_tr_text);\n    lv_translation_set_language(${cstr(model.strings.langs[0])});\n` : ''}${model.pages.filter((p) => p.keep).map((p) => `    (void)${P}_page(${PU}_PAGE_${p.name.toUpperCase()});`).join('\n')}
    ${P}_cur = -1;
    ${P}_hist_n = 0;
    ${P}_load(${PU}_PAGE_${model.start.toUpperCase()}, LV_SCREEN_LOAD_ANIM_NONE, 0);
}`;

  const body = [];
  body.push(`// Generated by oe-studio from ${P}.xml (oe dialect v1). Do not edit: regenerate instead.`);
  body.push(`// ${model.pages.length} page(s), ${stats.objects} object(s), ${stats.styles} style(s), ${stats.observers} observer(s), ${stats.handlers} event handler(s).`);
  body.push(`#include "${P}_gen.h"`, '#include <stdint.h>', '#include <stdio.h>', '#include <string.h>', '');
  body.push('#ifdef OE_STUDIO_PREVIEW', '#include "oe_studio_preview.h"', `#define ${PU}_SRC(o, line, col) oe_studio_tag((o), (line), (col))`, '#else',
    `#define ${PU}_SRC(o, line, col) ((void)(o))`, '#endif', '');
  if (varEntries.length) body.push(`${P}_vars_t ${V};`);
  body.push(`${P}_ui_t ${U};`, '');
  if (varDefs.length) body.push(...varDefs, '');
  if (styleDefs.length) body.push(...styleDefs, '');
  if (assetDefs.length) body.push(...assetDefs, '');
  if (trDefs.length) body.push(...trDefs, '');
  if (helpers.length) body.push(...helpers, '');
  body.push(...[...fwd].sort(), '');
  if (styleInit.length) body.push(`static void ${P}_styles_init(void)\n{\n${styleInit.join('\n')}\n}`, '');
  if (execFns.size) body.push(...execFns.values(), '');
  body.push(...motionFns.map((s) => `${s}\n`));
  body.push(...msgboxFns.map((s) => `${s}\n`));
  body.push(...handlers.map((s) => `${s}\n`));
  body.push(...observers.map((s) => `${s}\n`));
  body.push(...partFns.map((s) => `${s}\n`));
  body.push(...pageFns.map((s) => `${s}\n`));
  body.push(...forgetFns.map((s) => `${s}\n`));
  body.push(nav, '', init, '');
  // Accessors (the same API as the native target)
  for (const [k, v] of varEntries) {
    const S_ = `&${V}.${k}`;
    if (v.type === 'string') body.push(`void ${P}_set_${k}(const char *v) { lv_subject_copy_string(${S_}, v ? v : ""); }`, `const char *${P}_get_${k}(void) { return lv_subject_get_string(${S_}); }`);
    else if (v.type === 'float') body.push(`void ${P}_set_${k}(float v) { lv_subject_set_float(${S_}, v); }`, `float ${P}_get_${k}(void) { return lv_subject_get_float(${S_}); }`, `void ${P}_set_${k}_async(float v) { lv_subject_set_float_async(${S_}, v); }`);
    else if (v.type === 'color') body.push(`void ${P}_set_${k}(lv_color_t v) { lv_subject_set_color(${S_}, v); }`, `lv_color_t ${P}_get_${k}(void) { return lv_subject_get_color(${S_}); }`, `void ${P}_set_${k}_async(lv_color_t v) { lv_subject_set_color_async(${S_}, v); }`);
    else {
      const ty = v.type === 'bool' ? 'bool' : 'int32_t';
      const val = v.type === 'bool' ? '(v ? 1 : 0)' : clampC(k, 'v');
      body.push(`void ${P}_set_${k}(${ty} v) { lv_subject_set_int(${S_}, ${val}); }`, `${ty} ${P}_get_${k}(void) { return ${v.type === 'bool' ? `lv_subject_get_int(${S_}) != 0` : `lv_subject_get_int(${S_})`}; }`, `void ${P}_set_${k}_async(${ty} v) { lv_subject_set_int_async(${S_}, ${val}); }`);
    }
  }
  body.push('');
  body.push(...studioBlock(P, pages, varEntries, {
    setup: `static void ${P}_studio_setup(oe_ui_ctx_t *ctx, oe_gfx_surface_t *front, oe_gfx_surface_t *back) { oe_lvgl_bind_ctx(ctx); oe_lvgl_bind_display(front, back); ${P}_init(); }`,
    frame: `static void ${P}_studio_frame(const oe_touch_sample_t *tp) { if (tp) oe_lvgl_feed_touch(tp); lv_tick_inc(16); (void)lv_timer_handler(); }`,
    lang: model.strings ? `static void ${P}_studio_lang(const char *l) { lv_translation_set_language(l); }` : `static void ${P}_studio_lang(const char *l) { (void)l; }`,
    watch: `static void ${P}_studio_watch(void (*fn)(oe_ui_obj_t *)) { (void)oe_lvgl_add_delete_listener(fn); }`,
    color: (x) => `lv_color_to_u32(${x})`,
    mkcolor: (x) => `lv_color_hex(${x})`,
  }));

  return {
    files: { [`${P}_gen.h`]: [...h, ...hTail].join('\n'), [`${P}_gen.c`]: body.join('\n') },
    stubs: [...stubs].sort(),
    stats,
  };
}

/** Text of <name>_events.c: existing content plus stubs for callbacks it does not define yet. */
export function eventsStubs(name, stubs, existing = null) {
  const have = new Set();
  if (existing) for (const m of existing.matchAll(/\bvoid\s+([A-Za-z_][A-Za-z0-9_]*)\s*\(\s*lv_event_t\s*\*/g)) have.add(m[1]);
  const missing = stubs.filter((s) => !have.has(s));
  if (existing !== null && !missing.length) return existing;
  const head = existing ?? `// Event callbacks for ${name}_gen.c (call: actions). oe-studio writes this file once and only\n// appends stubs for new callbacks, so edit it freely.\n#include "${name}_gen.h"\n`;
  return `${head}${missing.map((f) => `\nvoid ${f}(lv_event_t *e)\n{\n    (void)e;\n}\n`).join('')}`;
}
