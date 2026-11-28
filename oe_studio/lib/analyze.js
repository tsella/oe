// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Validator and model builder for `oe` dialect v1.
//
// analyze(src, opts) parses the XML, checks it against the schema, and returns
//   { root, model, diags }
// where diags are { level: 'error'|'warning', line, col, code, msg } and `model` is the
// normalised project the generator consumes (only meaningful when there are no errors).
// Every attribute value is checked for its type, every reference is resolved, every expression
// is parsed and type-checked, and widgets are linted against the round panel's safe area.

import fs from 'node:fs';
import path from 'node:path';
import { parseXml, XmlError, attr, elements } from './xml.js';
import { boardById, PANEL_MIN, PANEL_MAX } from './boards.js';
import { parseExpr, typeOf, exprOf, ExprError, isConst, evalExpr } from './expr.js';
import {
  STUDIO_VERSION, WIDGETS, SUB, COMMON, LOOK_PROPS, PROJECT, EVENTS, SCREEN_ANIMS, EASES, VAR_TYPES, FONT_GLYPHS, MAX_CHILDREN, SYMBOLS, parseLookAttr,
} from './schema.js';

const IDENT = /^[A-Za-z_][A-Za-z0-9_]*$/;
const MAX_FILE = 4 * 1024 * 1024;
const MAX_INCLUDES = 64;
// The generator's default target (docs/OE_NATIVE_TARGET.md)
export const DEFAULT_TARGET = 'native';
const C_KEYWORDS = new Set(('auto break case char const continue default do double else enum extern float for goto if inline int long ' +
  'register restrict return short signed sizeof static struct switch typedef union unsigned void volatile while bool true false NULL').split(' '));

export function analyze(src, opts = {}) {
  const diags = [];
  const file = opts.file || 'project.xml';
  const dir = opts.dir || (opts.file ? path.dirname(opts.file) : null);
  const diag = (level, node, code, msg) => diags.push({ level, file: node?.inc || file, line: node?.line || 0, col: node?.col || 0, code, msg });
  const error = (n, code, msg) => diag('error', n, code, msg);
  const warn = (n, code, msg) => diag('warning', n, code, msg);

  let root;
  try {
    root = parseXml(src);
  } catch (e) {
    if (e instanceof XmlError) {
      diags.push({ level: 'error', file, line: e.line, col: e.col, code: 'xml', msg: e.bare });
      return { root: null, model: null, diags };
    }
    throw e;
  }

  const model = {
    name: 'ui', version: 0, start: null, panel: { w: 466, h: 466, shape: 'round' },
    values: Object.create(null), looks: Object.create(null), fades: Object.create(null),
    vars: Object.create(null), assets: Object.create(null), strings: null,
    motions: Object.create(null), msgboxes: Object.create(null), pages: [],
    parts: Object.create(null), ids: Object.create(null),
  };
  if (root.name !== 'oe-project') {
    error(root, 'root', `root element must be <oe-project>, not <${root.name}>`);
    return { root, model: null, diags };
  }

  // ---------- attribute checking ----------
  const varTypes = () => Object.fromEntries(Object.entries(model.vars).map(([k, v]) => [k, v.type]));
  const refs = []; // Deferred id references: { node, attr, id, kinds }

  const checkExpr = (node, a, text, want) => {
    let ast;
    try {
      ast = parseExpr(text);
    } catch (e) {
      if (e instanceof ExprError) { error(a, 'expr', `${a.name}: ${e.message} (at column ${e.pos + 1} of the expression)`); return null; }
      throw e;
    }
    const used = new Set();
    let t;
    try {
      t = typeOf(ast, varTypes(), used);
    } catch (e) {
      if (e instanceof ExprError) { error(a, 'expr', `${a.name}: ${e.message}`); return null; }
      throw e;
    }
    const okNum = t === 'int' || t === 'float';
    if (want === 'num' && !okNum && t !== 'bool') { error(a, 'expr-type', `${a.name}: expression is ${t}, a number is needed`); return null; }
    if (want === 'bool' && t !== 'bool' && t !== 'int') { error(a, 'expr-type', `${a.name}: expression is ${t}, a condition is needed`); return null; }
    if (want === 'string' && t === 'color') { error(a, 'expr-type', `${a.name}: a colour cannot be shown as text`); return null; }
    if (want === 'color' && t !== 'color') { error(a, 'expr-type', `${a.name}: expression is ${t}, a colour is needed`); return null; }
    if (want !== 'color' && want !== 'string' && t === 'color') { error(a, 'expr-type', `${a.name}: expression is a colour`); return null; }
    if (isConst(ast)) {
      try { return { k: 'const', v: evalExpr(ast), type: t }; } catch (e) {
        error(a, 'expr', `${a.name}: ${e.message}`);
        return null;
      }
    }
    return { k: 'expr', ast, type: t, src: text, used: [...used] };
  };

  const dollar = (a, v, wantTypes, inputs) => {
    const name = v.slice(1);
    if (inputs && Object.hasOwn(inputs, name)) {
      const t = inputs[name].type;
      if (!wantTypes.includes(t)) { error(a, 'input-type', `${a.name}: input '${name}' is ${t}, not ${wantTypes.join('/')}`); return undefined; }
      return { k: 'input', name, type: t };
    }
    const val = Object.hasOwn(model.values, name) ? model.values[name] : null;
    if (!val) { error(a, 'undefined-value', `${a.name}: no <value name="${name}">`); return undefined; }
    if (!wantTypes.includes(val.type)) { error(a, 'value-type', `${a.name}: value '${name}' is ${val.type}, not ${wantTypes.join('/')}`); return undefined; }
    return val.v;
  };

  const parseInt10 = (s) => (/^-?\d+$/.test(s) ? Number(s) : NaN);

  /** Check one attribute against a spec; returns the normalised value or undefined (after reporting). */
  const checkValue = (node, a, spec, ctx = {}) => {
    const v = a.value;
    const t = spec.type;
    const bad = (what) => { error(a, 'type', `${a.name}="${v}": ${what}`); return undefined; };
    if (v.startsWith('$') && ['int', 'uint', 'num', 'px', 'color', 'string', 'text', 'bool', 'size'].includes(t)) {
      const want = t === 'color' ? ['color'] : ['string', 'text'].includes(t) ? ['string'] : t === 'bool' ? ['bool'] : ['int'];
      const r = dollar(a, v, want, ctx.inputs);
      if (r === undefined || typeof r === 'object') return r;
      if (t === 'size' || t === 'px') return t === 'size' ? { px: r } : r;
      if (t === 'text') return { lit: String(r) };
      return r;
    }
    switch (t) {
      case 'int': case 'uint': case 'px': {
        const n = parseInt10(v);
        if (Number.isNaN(n)) return bad('expected an integer');
        if ((t === 'uint' || t === 'px') && n < 0) return bad('must not be negative');
        if (spec.max !== undefined && n > spec.max) return bad(`must be at most ${spec.max}`);
        if (Math.abs(n) > 0x7fffffff) return bad('out of range');
        return n;
      }
      case 'num': {
        const ex = exprOf(v);
        if (ex !== null) return checkExpr(node, a, ex, 'num');
        const n = Number(v);
        if (!/^-?\d+(\.\d+)?$/.test(v)) return bad('expected a number or {expression}');
        return n;
      }
      case 'bool':
        if (v === 'true' || v === 'false') return v === 'true';
        return bad('expected true or false');
      case 'cond': {
        if (v === 'true' || v === 'false') return v === 'true';
        const ex = exprOf(v);
        if (ex === null) return bad('expected true, false or {expression}');
        return checkExpr(node, a, ex, 'bool');
      }
      case 'size': {
        if (v === 'content') return 'content';
        if (/^\d+%$/.test(v)) { const p = Number(v.slice(0, -1)); if (p > 1000) return bad('percentage too large'); return { pct: p }; }
        const n = parseInt10(v);
        if (Number.isNaN(n) || n < 0) return bad('expected px, N% or content');
        if (n > 4096) return bad('larger than any panel');
        return { px: n };
      }
      case 'pos': {
        if (v === 'center') return 'center';
        if (/%$/.test(v)) return bad('positions take px or center (use align for edges)');
        const n = parseInt10(v);
        if (Number.isNaN(n) || Math.abs(n) > 4096) return bad('expected px or center');
        return { px: n };
      }
      case 'color': {
        const m = /^#([0-9a-fA-F]{3}|[0-9a-fA-F]{6})$/.exec(v);
        if (!m) return bad('expected #RGB, #RRGGBB or $value');
        const h = m[1].length === 3 ? m[1].split('').map((c) => c + c).join('') : m[1];
        return parseInt(h, 16);
      }
      case 'opa': {
        if (/^\d+%$/.test(v)) { const p = Number(v.slice(0, -1)); if (p > 100) return bad('at most 100%'); return Math.round(p * 255 / 100); }
        const n = parseInt10(v);
        if (Number.isNaN(n) || n < 0 || n > 255) return bad('expected 0–255 or N%');
        return n;
      }
      case 'string': return v;
      case 'text': {
        const ex = exprOf(v);
        if (ex !== null) {
          const r = checkExpr(node, a, ex, 'string');
          if (r && r.k === 'const') return { lit: String(typeof r.v === 'boolean' ? Number(r.v) : r.v) };
          return r;
        }
        if (v.startsWith('@@')) return { lit: v.slice(1) };
        if (v.startsWith('@')) {
          if (spec.notag) return bad('@strings are not translated here; write the text or an {expression}');
          const id = v.slice(1);
          refs.push({ node, a, kind: 'string', id });
          return { tag: id };
        }
        return { lit: v };
      }
      case 'ident':
        if (!IDENT.test(v)) return bad('expected a C identifier (letters, digits, _)');
        if (C_KEYWORDS.has(v)) return bad('is a C keyword');
        return v;
      case 'enum':
        if (!spec.values.includes(v)) return bad(`expected one of: ${spec.values.join(', ')}`);
        return v;
      case 'flags': {
        const fl = v.split(/[\s,]+/).filter(Boolean);
        for (const f of fl) if (!spec.values.includes(f)) return bad(`unknown flag '${f}' (${spec.values.join(', ')})`);
        return fl;
      }
      case 'options': {
        const out = [];
        let cur = '';
        for (let k = 0; k < v.length; k++) {
          if (v[k] === '\\' && v[k + 1] === '|') { cur += '|'; k++; } else if (v[k] === '|') { out.push(cur); cur = ''; } else cur += v[k];
        }
        out.push(cur);
        if (out.length === 1 && out[0] === '') return bad('needs at least one option');
        if (out.length > 64) return bad('at most 64 options');
        return out;
      }
      case 'points': {
        const pts = v.trim().split(/\s+/).map((p) => p.split(',').map(Number));
        if (pts.length < 2 || pts.some((p) => p.length !== 2 || p.some((x) => !Number.isInteger(x)))) return bad("expected 'x,y x,y …' (at least two integer points)");
        if (pts.length > 64) return bad('at most 64 points');
        return pts;
      }
      case 'list': {
        const xs = v.split(',').map((x) => x.trim());
        if (xs.some((x) => !/^-?\d+$/.test(x))) return bad('expected comma-separated integers');
        if (xs.length > 256) return bad('at most 256 entries');
        return xs.map(Number);
      }
      case 'look': {
        const names = v.split(/\s+/).filter(Boolean);
        for (const n of names) if (!Object.hasOwn(model.looks, n)) { error(a, 'undefined-look', `no <look name="${n}">`); return undefined; }
        return names;
      }
      case 'fade': {
        if (!Object.hasOwn(model.fades, v)) { error(a, 'undefined-fade', `no <fade name="${v}">`); return undefined; }
        return v;
      }
      case 'asset':
        if (!Object.hasOwn(model.assets, v)) return bad(`no <asset name="${v}">`);
        return v;
      case 'ease': {
        if (Object.hasOwn(EASES, v)) return v;
        const m = /^bezier\(\s*(-?[\d.]+)\s*,\s*(-?[\d.]+)\s*,\s*(-?[\d.]+)\s*,\s*(-?[\d.]+)\s*\)$/.exec(v);
        if (!m) return bad(`expected ${Object.keys(EASES).join(', ')} or bezier(x1,y1,x2,y2)`);
        const b = m.slice(1).map(Number);
        if (b[0] < 0 || b[0] > 1 || b[2] < 0 || b[2] > 1) return bad('bezier x values must be in 0..1');
        return { bezier: b };
      }
      case 'actions': return parseActions(node, a);
      default:
        if (t.startsWith('ref:')) {
          if (!IDENT.test(v)) return bad('expected an id');
          refs.push({ node, a, kind: 'id', id: v, kinds: t.slice(4).split('|') });
          return v;
        }
    }
    return bad(`unknown type ${t}`);
  };

  /** Check an element's attributes against a spec table (+ look props when allowed). */
  const checkAttrs = (node, specs, { look = false, ctx = {} } = {}) => {
    const out = {};
    const lookOut = [];
    for (const a of node.attrs) {
      if (a.name.startsWith('xmlns')) continue;
      const spec = Object.hasOwn(specs, a.name) ? specs[a.name] : null;
      if (spec) {
        const r = checkValue(node, a, spec, ctx);
        if (r !== undefined) out[a.name] = r;
        continue;
      }
      if (look) {
        const lp = parseLookAttr(a.name);
        if (lp) {
          const lspec = LOOK_PROPS[lp.prop];
          const ex = exprOf(a.value);
          if (ex !== null) {
            if (ctx.noExpr) { error(a, 'look-expr', `${a.name}: a shared <look> is fixed; bind {expressions} on the widget`); continue; }
            if (!['color', 'opa', 'px', 'uint'].includes(lspec.type)) { error(a, 'look-expr', `${a.name}: '${lp.prop}' takes a fixed value`); continue; }
            const r = checkExpr(node, a, ex, lspec.type === 'color' ? 'color' : 'num');
            if (r) lookOut.push({ ...lp, value: r.k === 'const' ? r.v : r, line: a.line, col: a.col });
            continue;
          }
          const r = checkValue(node, a, lspec, ctx);
          if (r !== undefined) lookOut.push({ ...lp, value: r, line: a.line, col: a.col });
          continue;
        }
      }
      const known = [...Object.keys(specs), ...(look ? Object.keys(LOOK_PROPS) : [])];
      const near = known.find((k) => k.replace(/-/g, '') === a.name.replace(/[-_]/g, '').toLowerCase());
      const own = Object.hasOwn(WIDGETS, node.name) ? Object.keys(specs).filter((k) => !Object.hasOwn(COMMON, k)) : Object.keys(specs);
      const validList = own.length ? own : Object.keys(specs).length ? Object.keys(specs) : (look ? Object.keys(LOOK_PROPS) : []);
      const validHint = validList.length ? `valid: ${validList.slice(0, 8).join(', ')}${validList.length > 8 ? ', …' : ''}` : '';
      const hint = near
        ? ` (did you mean '${near}'?${validHint ? `; ${validHint}` : ''})`
        : validHint ? ` (${validHint})` : '';
      error(a, 'unknown-attr', `<${node.name}> has no attribute '${a.name}'${hint}`);
    }
    for (const [k, s] of Object.entries(specs)) if (s.required && !Object.hasOwn(out, k) && !node.attrs.some((x) => x.name === k)) error(node, 'missing-attr', `<${node.name}> needs '${k}'`);
    return { a: out, look: lookOut };
  };

  // ---------- actions ----------
  const parseActions = (node, a) => {
    const out = [];
    for (const raw of a.value.split(';').map((x) => x.trim()).filter(Boolean)) {
      const bad = (m) => error(a, 'action', `${a.name}="${raw}": ${m}`);
      let m;
      if ((m = /^call:([A-Za-z_][A-Za-z0-9_]*)$/.exec(raw))) { out.push({ k: 'call', fn: m[1] }); continue; }
      if ((m = /^go:([A-Za-z_][A-Za-z0-9_]*)(?:\s+([a-z-]+))?(?:\s+(\d+))?$/.exec(raw))) {
        const anim = m[2] || 'none';
        if (!Object.hasOwn(SCREEN_ANIMS, anim)) { bad(`unknown animation '${anim}' (${Object.keys(SCREEN_ANIMS).join(', ')})`); continue; }
        const ms = m[3] ? Number(m[3]) : anim === 'none' ? 0 : 300;
        if (ms > 10000) { bad('at most 10000 ms'); continue; }
        refs.push({ node, a, kind: 'page', id: m[1] });
        out.push({ k: 'go', page: m[1], anim, ms });
        continue;
      }
      if (raw === 'back') { out.push({ k: 'back' }); continue; }
      if ((m = /^(set):([A-Za-z_][A-Za-z0-9_]*)=(.+)$/.exec(raw))) {
        const v = model.vars[m[2]];
        if (!v) { bad(`no <state-var name="${m[2]}">`); continue; }
        let rhs = m[3].trim();
        if (rhs.startsWith('{') && rhs.endsWith('}')) rhs = rhs.slice(1, -1);
        const r = checkExpr(node, { ...a, name: a.name }, rhs, v.type === 'string' ? 'string' : v.type === 'bool' ? 'bool' : v.type === 'color' ? 'color' : 'num');
        if (!r) continue;
        if (v.type === 'int' && r.type === 'float') { bad('assigning a float to an int var (use an int expression)'); continue; }
        if (v.type === 'string' && r.type !== 'string') { bad('a string var needs text (join with . to convert)'); continue; }
        out.push({ k: 'set', var: m[2], value: r });
        continue;
      }
      if ((m = /^(inc|dec):([A-Za-z_][A-Za-z0-9_]*)(?:=(-?\d+(?:\.\d+)?))?$/.exec(raw))) {
        const v = model.vars[m[2]];
        if (!v) { bad(`no <state-var name="${m[2]}">`); continue; }
        if (v.type !== 'int' && v.type !== 'float') { bad(`${m[1]} needs an int or float var`); continue; }
        const step = m[3] ? Number(m[3]) : 1;
        if (v.type === 'int' && !Number.isInteger(step)) { bad('an int var steps by an integer'); continue; }
        out.push({ k: m[1], var: m[2], step });
        continue;
      }
      if ((m = /^toggle:([A-Za-z_][A-Za-z0-9_]*)$/.exec(raw))) {
        const v = model.vars[m[1]];
        if (!v) { bad(`no <state-var name="${m[1]}">`); continue; }
        if (v.type !== 'bool' && v.type !== 'int') { bad('toggle needs a bool or int var'); continue; }
        out.push({ k: 'toggle', var: m[1] });
        continue;
      }
      if ((m = /^(show|close):([A-Za-z_][A-Za-z0-9_]*)$/.exec(raw))) {
        refs.push({ node, a, kind: 'msgbox', id: m[2] });
        out.push({ k: m[1], msgbox: m[2] });
        continue;
      }
      if ((m = /^(play|stop):([A-Za-z_][A-Za-z0-9_]*)$/.exec(raw))) {
        refs.push({ node, a, kind: 'motion', id: m[2] });
        out.push({ k: m[1], motion: m[2] });
        continue;
      }
      if ((m = /^lang:([A-Za-z][A-Za-z0-9-]*)$/.exec(raw))) {
        refs.push({ node, a, kind: 'lang', id: m[1] });
        out.push({ k: 'lang', lang: m[1] });
        continue;
      }
      bad('expected call:fn, go:page [anim] [ms], back, set:var=expr, inc:var[=n], dec:var[=n], toggle:var, play:motion, stop:motion, show:msgbox, close:msgbox or lang:code');
    }
    return out;
  };

  // ---------- top level ----------
  // Includes and every later step work on a copy: the returned tree stays exactly the file, so
  // the studio's outline paths and line:col references match what an edit will see
  const fileRoot = root;
  root = structuredClone(root);

  // <include file>: merge <oe-include> files (theme, strings, motions, parts, message boxes).
  // Paths are relative, resolve inside opts.root (default: the project's folder), and may nest.
  model.includes = [];
  let base = null;
  if (dir) {
    // Includes resolve inside opts.root (the workspace, or the CLI's working folder) when the
    // project is inside it
    const pdir = fs.realpathSync(dir);
    const rootReal = opts.root && fs.existsSync(opts.root) ? fs.realpathSync(opts.root) : null;
    // ...otherwise inside the repository the project lives in (nearest .git), else its folder
    let repo = pdir;
    while (repo !== path.dirname(repo) && !fs.existsSync(path.join(repo, '.git'))) repo = path.dirname(repo);
    if (!fs.existsSync(path.join(repo, '.git'))) repo = pdir;
    base = rootReal && (pdir === rootReal || pdir.startsWith(rootReal + path.sep)) ? rootReal : repo;
    let totalIncludes = 0;
    const expand = (parent, depth, seen) => {
      for (let i = 0; i < parent.children.length; i++) {
        const inc = parent.children[i];
        if (inc.type !== 'element' || inc.name !== 'include') continue;
        const f = attr(inc, 'file');
        const fromDir = inc.inc ? path.dirname(inc.inc) : dir;
        const drop = (msg) => { error(inc, 'include', msg); parent.children.splice(i, 1); i--; };
        if (!f) { drop('<include> needs file'); continue; }
        if (path.isAbsolute(f)) { drop('include paths are relative'); continue; }
        const full = path.resolve(fromDir, f);
        if (!fs.existsSync(full)) { drop(`'${f}' not found`); continue; }
        const real = fs.realpathSync(full);
        if (real !== base && !real.startsWith(base + path.sep)) { drop(`'${f}' is outside ${base === pdir ? "the project's folder" : base === repo && base !== rootReal ? 'the repository' : base}`); continue; }
        if (seen.has(real)) { drop(`'${f}' includes itself`); continue; }
        if (depth > 4) { drop('includes nest at most 4 deep'); continue; }
        if (++totalIncludes > MAX_INCLUDES) { drop(`too many includes (at most ${MAX_INCLUDES})`); continue; }
        let st;
        try { st = fs.statSync(real); } catch { drop(`'${f}' not found`); continue; }
        if (!st.isFile() || st.size > MAX_FILE) { drop(`'${f}' is not a regular file or exceeds 4 MB`); continue; }
        let sub;
        try { sub = parseXml(fs.readFileSync(real, 'utf8')); } catch (e) {
          if (e instanceof XmlError) { diags.push({ level: 'error', file: real, line: e.line, col: e.col, code: 'xml', msg: e.bare }); parent.children.splice(i, 1); i--; continue; }
          throw e;
        }
        if (sub.name !== 'oe-include') { drop(`'${f}' must have an <oe-include> root`); continue; }
        const mark = (n) => { n.inc = real; for (const c of n.children) if (c.type === 'element') mark(c); for (const a of n.attrs) a.inc = real; };
        mark(sub);
        model.includes.push(real);
        expand(sub, depth + 1, new Set([...seen, real]));
        const allowed = ['theme', 'strings', 'motion', 'part-def', 'msgbox'];
        const kidsIn = sub.children.filter((c) => c.type === 'element');
        for (const k of kidsIn) if (!allowed.includes(k.name)) error(k, 'unknown-element', `<${k.name}> is not allowed in <oe-include> (${allowed.join(', ')})`);
        parent.children.splice(i, 1, ...kidsIn.filter((k) => allowed.includes(k.name)));
        i += kidsIn.length - 1;
      }
    };
    expand(root, 0, new Set([fs.existsSync(path.resolve(file)) ? fs.realpathSync(path.resolve(file)) : file]));
  } else if (elements(root).some((k) => k.name === 'include')) {
    for (const k of elements(root).filter((x) => x.name === 'include')) error(k, 'include', 'includes need the project folder (validate the file from disk)');
    root.children = root.children.filter((c) => !(c.type === 'element' && c.name === 'include'));
  }

  const top = checkAttrs(root, PROJECT['oe-project'].attrs);
  if (top.a.name) model.name = top.a.name;
  model.version = top.a.version ?? 0;
  model.studioVersion = top.a['studio-version'] ?? null;
  model.author = top.a.author ?? null;
  model.updatedBy = top.a['updated-by'] ?? null;
  model.updatedAt = top.a['updated-at'] ?? null;
  if (model.studioVersion) {
    const parseVer = (s) => /^(\d+)\.(\d+)\.(\d+)/.exec(String(s).trim());
    const fm = parseVer(model.studioVersion);
    const sm = parseVer(STUDIO_VERSION);
    if (!fm) {
      warn(root, 'studio-version', `studio-version '${model.studioVersion}' is not valid semver (expected e.g. '${STUDIO_VERSION}')`);
    } else if (sm) {
      const fNums = [Number(fm[1]), Number(fm[2]), Number(fm[3])];
      const sNums = [Number(sm[1]), Number(sm[2]), Number(sm[3])];
      const newer = fNums[0] > sNums[0] || (fNums[0] === sNums[0] && fNums[1] > sNums[1]) || (fNums[0] === sNums[0] && fNums[1] === sNums[1] && fNums[2] > sNums[2]);
      if (newer) {
        warn(root, 'studio-version', `project was saved with oe-studio ${model.studioVersion}, which is newer than this oe-studio ${STUDIO_VERSION}; some features may not be supported`);
      }
    }
  }
  model.start = top.a.start ?? null;
  model.target = top.a.target ?? DEFAULT_TARGET;
  if (root.children.some((c) => c.type === 'text')) error(root, 'text', 'text is not allowed directly in <oe-project>');

  const kids = elements(root);
  const order = ['panel', 'theme', 'strings', 'motion', 'part-def', 'msgbox', 'page'];
  for (const k of kids) if (!order.includes(k.name)) error(k, 'unknown-element', `<${k.name}> is not allowed in <oe-project> (expected ${order.join(', ')})`);
  const panels = kids.filter((k) => k.name === 'panel');
  if (panels.length > 1) error(panels[1], 'duplicate', 'only one <panel>');
  if (panels[0]) {
    const p = checkAttrs(panels[0], PROJECT.panel.attrs).a;
    const b = p.board ? boardById(p.board) : null;
    model.panel = {
      w: p.w ?? (b ? b.w : 466),
      h: p.h ?? (b ? b.h : 466),
      shape: p.shape ?? (b ? b.shape : 'round'),
      board: p.board ?? null,
    };
    if (model.panel.w < PANEL_MIN || model.panel.h < PANEL_MIN) error(panels[0], 'panel', `panel is too small (at least ${PANEL_MIN} px)`);
    else if (model.panel.w > PANEL_MAX || model.panel.h > PANEL_MAX) error(panels[0], 'panel', `panel is too large (at most ${PANEL_MAX} px)`);
    else if (model.panel.w % 2 || model.panel.h % 2) error(panels[0], 'panel', 'panel sizes are even (the display pushes 2-px aligned windows)');
    if (p.board) {
      if (!b) warn(panels[0], 'board', `unknown board '${p.board}' (oe-studio boards lists them)`);
      else if (b.w !== model.panel.w || b.h !== model.panel.h || b.shape !== model.panel.shape) error(panels[0], 'board', `board '${b.id}' is ${b.w}×${b.h} ${b.shape}; the panel says ${model.panel.w}×${model.panel.h} ${model.panel.shape}`);
    }
  }

  const defineOnce = (table, name, node, what) => {
    if (Object.hasOwn(table, name)) { error(node, 'duplicate', `${what} '${name}' is defined twice`); return false; }
    return true;
  };

  // Theme: values first (looks and vars may use them), then everything else in order
  for (const th of kids.filter((k) => k.name === 'theme')) {
    checkAttrs(th, {});
    const tk = elements(th);
    for (const n of tk) if (!['value', 'look', 'fade', 'state-var', 'asset'].includes(n.name)) error(n, 'unknown-element', `<${n.name}> is not allowed in <theme>`);
    for (const n of tk.filter((x) => x.name === 'value')) {
      const { a } = checkAttrs(n, PROJECT.value.attrs);
      if (!a.name || !a.type || a.v === undefined || !defineOnce(model.values, a.name, n, 'value')) continue;
      const spec = a.type === 'color' ? { type: 'color' } : a.type === 'int' ? { type: 'int' } : { type: 'string' };
      const v = checkValue(n, { ...n.attrs.find((x) => x.name === 'v') }, spec);
      if (v !== undefined) model.values[a.name] = { type: a.type, v };
    }
    for (const n of tk.filter((x) => x.name === 'fade')) {
      const { a } = checkAttrs(n, PROJECT.fade.attrs);
      if (!a.name || a.from === undefined || a.to === undefined || !defineOnce(model.fades, a.name, n, 'fade')) continue;
      model.fades[a.name] = { dir: a.dir || 'ver', from: a.from, to: a.to, line: n.line };
    }
    for (const n of tk.filter((x) => x.name === 'asset')) {
      const { a } = checkAttrs(n, PROJECT.asset.attrs);
      if (!a.name || !a.file || !defineOnce(model.assets, a.name, n, 'asset')) continue;
      if (path.isAbsolute(a.file) || a.file.split(/[\\/]/).includes('..')) { error(n, 'asset-path', 'asset files must be relative paths inside the project'); continue; }
      const asset = { kind: a.kind || 'image', file: a.file, line: n.line };
      if (dir) {
        const full = path.join(dir, a.file);
        if (!fs.existsSync(full)) error(n, 'asset-missing', `asset file '${a.file}' not found`);
        else {
          const real = fs.realpathSync(full);
          if (real !== base && !real.startsWith(base + path.sep)) { error(n, 'asset-path', `asset file '${a.file}' is outside the project`); continue; }
          let st;
          try { st = fs.statSync(real); } catch { st = null; }
          if (!st || !st.isFile()) { error(n, 'asset-format', `'${a.file}' is not a regular file`); continue; }
          const head = Buffer.alloc(8);
          let nread = 0;
          const fd = fs.openSync(real, 'r');
          try { nread = fs.readSync(fd, head, 0, 8, 0); } finally { fs.closeSync(fd); }
          if (nread < 8 || !head.equals(Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]))) error(n, 'asset-format', `'${a.file}' is not a PNG file`);
          asset.path = real;
        }
      }
      model.assets[a.name] = asset;
    }
    for (const n of tk.filter((x) => x.name === 'state-var')) {
      const { a } = checkAttrs(n, PROJECT['state-var'].attrs);
      if (!a.name || !a.type || !defineOnce(model.vars, a.name, n, 'state var')) continue;
      if (Object.hasOwn(model.values, a.name)) error(n, 'duplicate', `'${a.name}' is already a <value>`);
      const raw = attr(n, 'v');
      let init;
      const rec = n.attrs.find((x) => x.name === 'v');
      if (a.type === 'int') init = raw === undefined ? 0 : checkValue(n, rec, { type: 'int' });
      else if (a.type === 'float') { init = raw === undefined ? 0 : Number(raw); if (raw !== undefined && !/^-?\d+(\.\d+)?$/.test(raw)) { error(rec, 'type', 'expected a number'); init = 0; } }
      else if (a.type === 'bool') init = raw === undefined ? false : checkValue(n, rec, { type: 'bool' });
      else if (a.type === 'color') init = raw === undefined ? 0 : checkValue(n, rec, { type: 'color' });
      else { init = raw ?? ''; if (Buffer.byteLength(init) > 63) error(rec, 'string-length', 'string vars hold at most 63 bytes'); }
      if ((a.min !== undefined || a.max !== undefined) && a.type !== 'int') error(n, 'range', 'min / max apply to int vars');
      if (a.min !== undefined && a.max !== undefined && a.min > a.max) error(n, 'range', 'min is greater than max');
      if (a.type === 'int' && typeof init === 'number' && ((a.min !== undefined && init < a.min) || (a.max !== undefined && init > a.max))) error(n, 'range', 'initial value is outside min..max');
      model.vars[a.name] = { type: a.type, init: init ?? 0, min: a.min, max: a.max, line: n.line };
    }
    for (const n of tk.filter((x) => x.name === 'look')) {
      const name = attr(n, 'name');
      if (!name || !IDENT.test(name)) { error(n, 'missing-attr', '<look> needs a name (C identifier)'); continue; }
      if (!defineOnce(model.looks, name, n, 'look')) continue;
      const { look } = checkAttrs(n, { name: PROJECT.look.attrs.name }, { look: true, ctx: { noExpr: true } });
      for (const lp of look) if (!LOOK_PROPS[lp.prop].shared) error(lp, 'look-inline', `'${lp.prop}' cannot be in a shared <look>; set it on the widget`);
      model.looks[name] = { props: look, line: n.line };
    }
  }

  // Strings (several blocks, e.g. from includes, merge when they list the same languages)
  const strs = kids.filter((k) => k.name === 'strings');
  let langs = null;
  const table = Object.create(null);
  for (const sn of strs) {
    const { a } = checkAttrs(sn, PROJECT.strings.attrs);
    const ls = (a.langs || '').split(/\s+/).filter(Boolean);
    for (const l of ls) if (!/^[a-z]{2,3}(-[A-Za-z0-9]{2,8})?$/.test(l)) error(sn, 'lang', `'${l}' is not a language code (en, he, pt-BR …)`);
    if (new Set(ls).size !== ls.length) error(sn, 'lang', 'a language is listed twice');
    if (langs && ls.join(' ') !== langs.join(' ')) { error(sn, 'lang', `every <strings> block lists the same languages ("${langs.join(' ')}")`); continue; }
    langs = langs || ls;
    for (const s of elements(sn)) {
      if (s.name !== 's') { error(s, 'unknown-element', `<${s.name}> is not allowed in <strings>`); continue; }
      const id = attr(s, 'id');
      if (!id) { error(s, 'missing-attr', '<s> needs an id'); continue; }
      if (!/^[A-Za-z0-9_.-]+$/.test(id)) error(s, 'type', `string id '${id}' may use letters, digits, _ . -`);
      if (Object.hasOwn(table, id)) { error(s, 'duplicate', `string '${id}' is defined twice`); continue; }
      const tr = Object.create(null);
      for (const at of s.attrs) {
        if (at.name === 'id') continue;
        if (!langs.includes(at.name)) { error(at, 'lang', `'${at.name}' is not in langs="${langs.join(' ')}"`); continue; }
        if (Buffer.byteLength(at.value) > 255) error(at, 'string-length', 'translations are at most 255 bytes');
        tr[at.name] = at.value;
      }
      for (const l of langs) if (!Object.hasOwn(tr, l)) warn(s, 'translation-missing', `string '${id}' has no '${l}' text (falls back to the id)`);
      table[id] = tr;
    }
  }
  if (langs) model.strings = { langs, table };

  // Motions (targets resolved after pages)
  for (const mn of kids.filter((k) => k.name === 'motion')) {
    const { a } = checkAttrs(mn, PROJECT.motion.attrs);
    if (!a.name || !defineOnce(model.motions, a.name, mn, 'motion')) continue;
    let repeat = 1;
    if (a.repeat !== undefined) {
      if (a.repeat === 'forever') repeat = -1;
      else if (/^\d+$/.test(a.repeat) && Number(a.repeat) >= 1 && Number(a.repeat) <= 1000) repeat = Number(a.repeat);
      else error(mn.attrs.find((x) => x.name === 'repeat'), 'type', "repeat is a count (1–1000) or 'forever'");
    }
    const steps = [];
    for (const st of elements(mn)) {
      if (st.name !== 'step') { error(st, 'unknown-element', `<${st.name}> is not allowed in <motion>`); continue; }
      const s = checkAttrs(st, PROJECT.step.attrs).a;
      if (s.target && s.prop) steps.push({ ...s, delay: s.delay ?? 0, ease: s.ease ?? 'linear', line: st.line, col: st.col, node: st });
    }
    if (!steps.length) error(mn, 'empty', `motion '${a.name}' has no <step>`);
    if (steps.length > 8) error(mn, 'motion-size', 'a motion has at most 8 steps');
    model.motions[a.name] = { repeat, reverse: a.reverse ?? false, steps, line: mn.line };
  }
  if (Object.keys(model.motions).length > 4) error(root, 'motion-count', 'at most 4 motions (CONFIG_OE_LVGL_TIMELINE_MAX)');

  // ---------- widget trees ----------
  const ids = model.ids;
  const widgetNames = Object.keys(WIDGETS);

  const checkWidget = (node, parentKind, scope) => {
    const isUse = node.name === 'use';
    const spec = Object.hasOwn(WIDGETS, node.name) ? WIDGETS[node.name] : null;
    if (!spec && !isUse) {
      const sub = Object.hasOwn(SUB, node.name) ? SUB[node.name] : null;
      if (sub) error(node, 'misplaced', `<${node.name}> belongs inside ${sub.parents === '*' ? 'a widget' : sub.parents.map((p) => `<${p}>`).join(' or ')}`);
      else error(node, 'unknown-element', `unknown widget <${node.name}> (${widgetNames.join(', ')}, use)`);
      return null;
    }
    const w = { kind: node.name, line: node.line, col: node.col, children: [], subs: [], on: [], node };
    if (isUse) {
      const pname = attr(node, 'part');
      const part = model.parts[pname];
      if (!part) { error(node, 'undefined-part', `no <part-def name="${pname}">`); return null; }
      const specs = { ...COMMON, part: PROJECT.use.attrs.part, flavor: PROJECT.use.attrs.flavor };
      for (const [k, inp] of Object.entries(part.inputs)) specs[k] = { type: inp.type === 'string' ? 'string' : inp.type === 'bool' ? 'bool' : inp.type };
      const { a } = checkAttrs(node, specs, { ctx: scope });
      w.attrs = a;
      w.look = [];
      w.part = pname;
      w.inputs = Object.fromEntries(Object.keys(part.inputs).map((k) => [k, a[k] ?? part.inputs[k].default]));
      if (a.flavor !== undefined && !part.flavors[a.flavor]) error(node.attrs.find((x) => x.name === 'flavor'), 'undefined-flavor', `part '${pname}' has no <flavor name="${a.flavor}">`);
      w.flavor = a.flavor;
      w.slot = !!part.hole;
    } else {
      const specs = { ...COMMON, ...spec.attrs };
      if (spec.link) specs.link = { type: 'string', desc: 'Two-way bound state var' };
      const r = checkAttrs(node, specs, { look: true, ctx: scope });
      w.attrs = r.a;
      w.look = r.look;
    }
    if (w.attrs.id) {
      if (scope.local) {
        if (scope.local[w.attrs.id]) error(node, 'duplicate-id', `id '${w.attrs.id}' is used twice in this part`);
        scope.local[w.attrs.id] = w;
      } else if (ids[w.attrs.id]) error(node, 'duplicate-id', `id '${w.attrs.id}' is already used at line ${ids[w.attrs.id].line}`);
      else ids[w.attrs.id] = w;
      w.page = scope.page;
    }
    // link
    const la = node.attrs.find((x) => x.name === 'link');
    if (la) {
      if (spec?.link) {
        const v = model.vars[la.value];
        if (!v) error(la, 'undefined-var', `no <state-var name="${la.value}">`);
        else if (spec.link === 'bool' ? !['bool', 'int'].includes(v.type) : v.type !== 'int') error(la, 'link-type', `<${node.name}> links to ${spec.link === 'bool' ? 'a bool or int' : 'an int'} var; '${la.value}' is ${v.type}`);
        else w.link = la.value;
      }
    }
    const subs = spec?.children || [];
    for (const ch of node.children) {
      if (ch.type === 'text') { error(ch, 'text', `text inside <${node.name}>: use the text attribute`); continue; }
      if (ch.type !== 'element') continue;
      if (ch.name === 'on') { w.on.push(checkOn(ch, scope)); continue; }
      if (subs.includes(ch.name)) { w.subs.push(checkSub(ch, node.name, scope)); continue; }
      if (ch.name === 'hole') { markHole(w, ch, scope, !!spec?.container); continue; }
      if (spec?.container || (isUse && w.slot)) { const c = checkWidget(ch, node.name, scope); if (c) w.children.push(c); continue; }
      if (isUse) { error(ch, 'misplaced', `part '${w.part}' has no <hole/> for children`); continue; }
      error(ch, 'misplaced', `<${ch.name}> is not allowed inside <${node.name}>${subs.length ? ` (expected ${subs.map((x) => `<${x}>`).join(', ')}, <on>)` : ''}`);
    }
    if (node.name === 'keyboard' && !w.attrs.target) warn(node, 'keyboard-target', 'keyboard has no target textarea');
    if (node.name === 'chart' && w.subs.length > 1) error(w.subs[1].node, 'chart-series', 'a chart has one <series> (the oe_ui chart draws a single line)');
    return w;
  };

  const checkSub = (node, parentName, scope) => {
    const spec = SUB[node.name];
    const s = { kind: node.name, line: node.line, col: node.col, children: [], subs: [], on: [], node };
    const sr = checkAttrs(node, spec.attrs, { look: !!spec.container, ctx: scope });
    s.attrs = sr.a;
    s.look = sr.look;
    if (s.attrs.id) {
      if (ids[s.attrs.id]) error(node, 'duplicate-id', `id '${s.attrs.id}' is already used at line ${ids[s.attrs.id].line}`);
      else if (!scope.local) { ids[s.attrs.id] = s; s.page = scope.page; }
    }
    for (const ch of node.children) {
      if (ch.type === 'text') { error(ch, 'text', `text inside <${node.name}>`); continue; }
      if (ch.type !== 'element') continue;
      if (ch.name === 'on' && (spec.events || spec.container)) { s.on.push(checkOn(ch, scope)); continue; }
      if (spec.children?.includes(ch.name)) { s.subs.push(checkSub(ch, node.name, scope)); continue; }
      if (ch.name === 'hole') { markHole(s, ch, scope, !!spec.container); continue; }
      if (spec.container) { const c = checkWidget(ch, node.name, scope); if (c) s.children.push(c); continue; }
      error(ch, 'misplaced', `<${ch.name}> is not allowed inside <${node.name}>`);
    }
    return s;
  };

  // <hole/>: where a <use>'s children go (one per part, in a container of its build)
  const markHole = (w, node, scope, container) => {
    checkAttrs(node, {});
    if (!scope.partRec) { error(node, 'misplaced', '<hole/> belongs in a <part-def> build'); return; }
    if (!container) { error(node, 'misplaced', `<hole/> must be inside a container (<${w.kind}> holds no children)`); return; }
    if (scope.partRec.hole) { error(node, 'duplicate', 'a part has one <hole/>'); return; }
    scope.partRec.hole = true;
    w.hole = true;
  };

  const checkOn = (node, scope) => {
    const { a } = checkAttrs(node, SUB.on.attrs, { ctx: scope });
    if (!Object.keys(a).length && !node.attrs.length) error(node, 'empty', '<on> needs an event attribute (tap, change, …)');
    for (const ch of elements(node)) error(ch, 'misplaced', '<on> has no children');
    return { events: a, line: node.line, col: node.col };
  };

  // Message boxes (shown by show:name, closed by close:name)
  for (const mb of kids.filter((k) => k.name === 'msgbox')) {
    const { a } = checkAttrs(mb, PROJECT.msgbox.attrs);
    if (!a.name || !defineOnce(model.msgboxes, a.name, mb, 'msgbox')) continue;
    const box = { name: a.name, title: a.title, text: a.text, buttons: [], line: mb.line, col: mb.col, inc: mb.inc };
    for (const ch of elements(mb)) {
      if (ch.name !== 'msgbox-button') { error(ch, 'unknown-element', `<${ch.name}> is not allowed in <msgbox> (msgbox-button)`); continue; }
      const b = checkAttrs(ch, PROJECT['msgbox-button'].attrs).a;
      const on = [];
      for (const o of elements(ch)) {
        if (o.name !== 'on') { error(o, 'misplaced', `<${o.name}> is not allowed in <msgbox-button>`); continue; }
        on.push(checkOn(o, {}));
      }
      const btn = { kind: 'msgbox-button', text: b.text, on, line: ch.line, col: ch.col, attrs: { id: b.id }, children: [], subs: [], inc: ch.inc };
      if (b.id) { if (ids[b.id]) error(ch, 'duplicate-id', `id '${b.id}' is already used at line ${ids[b.id].line}`); else ids[b.id] = btn; }
      box.buttons.push(btn);
    }
    if (box.buttons.length > 4) error(mb, 'msgbox', 'a message box has at most 4 buttons');
    model.msgboxes[a.name] = box;
  }

  // Parts: before pages (pages use them)
  for (const pd of kids.filter((k) => k.name === 'part-def')) {
    const { a } = checkAttrs(pd, PROJECT['part-def'].attrs);
    if (!a.name || !defineOnce(model.parts, a.name, pd, 'part')) continue;
    if (Object.hasOwn(WIDGETS, a.name)) error(pd, 'duplicate', `'${a.name}' is a built-in widget`);
    const part = { name: a.name, inputs: Object.create(null), flavors: Object.create(null), build: null, hole: false, line: pd.line };
    const builds = [];
    for (const ch of elements(pd)) {
      if (ch.name === 'input') {
        const inp = checkAttrs(ch, PROJECT.input.attrs).a;
        if (!inp.name || !inp.type) continue;
        if (Object.hasOwn(part.inputs, inp.name)) { error(ch, 'duplicate', `input '${inp.name}' twice`); continue; }
        if (Object.hasOwn(COMMON, inp.name) || inp.name === 'part') { error(ch, 'reserved', `'${inp.name}' is a common attribute name`); continue; }
        let def = inp.default;
        if (def !== undefined) {
          const spec = { type: inp.type === 'string' ? 'string' : inp.type };
          def = checkValue(ch, ch.attrs.find((x) => x.name === 'default'), spec);
        } else def = inp.type === 'int' ? 0 : inp.type === 'bool' ? false : inp.type === 'color' ? 0xffffff : '';
        part.inputs[inp.name] = { type: inp.type, default: def };
      } else if (ch.name === 'build') builds.push(ch);
      else if (ch.name === 'flavor') {
        const fl = checkAttrs(ch, PROJECT.flavor.attrs, { look: true, ctx: { noExpr: true } });
        if (!fl.a.name) continue;
        if (Object.hasOwn(part.flavors, fl.a.name)) { error(ch, 'duplicate', `flavor '${fl.a.name}' twice`); continue; }
        part.flavors[fl.a.name] = fl.look;
      } else error(ch, 'unknown-element', `<${ch.name}> is not allowed in <part-def> (input, flavor, build)`);
    }
    if (builds.length !== 1) { error(pd, 'part-build', 'a <part-def> has exactly one <build>'); model.parts[a.name] = part; continue; }
    const b = builds[0];
    const base = attr(b, 'base');
    if (!Object.hasOwn(WIDGETS, base)) { error(b, 'unknown-element', `base '${base}' is not a widget`); model.parts[a.name] = part; continue; }
    model.parts[a.name] = part; // Registered first so a part cannot use itself (checked below)
    const fake = { ...b, name: base, attrs: b.attrs.filter((x) => x.name !== 'base') };
    const scope = { inputs: part.inputs, local: Object.create(null), part: a.name, partRec: part };
    part.build = checkWidget(fake, null, scope);
    const selfUse = (w) => w && (w.part === a.name || w.children.some(selfUse));
    if (selfUse(part.build)) error(b, 'part-recursive', `part '${a.name}' uses itself`);
  }

  // Pages
  const pageNames = Object.create(null);
  for (const pn of kids.filter((k) => k.name === 'page')) {
    const r = checkAttrs(pn, PROJECT.page.attrs, { look: true });
    const name = r.a.name;
    if (!name) continue;
    if (pageNames[name]) { error(pn, 'duplicate', `page '${name}' is defined twice`); continue; }
    const page = { name, keep: r.a.keep ?? false, attrs: r.a, look: r.look, children: [], on: [], line: pn.line, col: pn.col };
    pageNames[name] = page;
    const scope = { page: name };
    for (const ch of pn.children) {
      if (ch.type === 'text') { error(ch, 'text', 'text inside <page>: use a <label>'); continue; }
      if (ch.type !== 'element') continue;
      if (ch.name === 'on') { page.on.push(checkOn(ch, scope)); continue; }
      const w = checkWidget(ch, 'page', scope);
      if (w) page.children.push(w);
    }
    model.pages.push(page);
  }
  if (!model.pages.length) error(root, 'no-pages', 'the project has no <page>');
  if (model.start && !pageNames[model.start]) error(root, 'undefined-page', `start page '${model.start}' does not exist`);
  if (!model.start && model.pages.length) model.start = model.pages[0].name;
  if (model.start && pageNames[model.start]) pageNames[model.start].keep = true; // The start page always exists

  // Deferred references
  for (const r of refs) {
    if (r.kind === 'page' && !Object.hasOwn(pageNames, r.id)) error(r.a, 'undefined-page', `no <page name="${r.id}">`);
    if (r.kind === 'motion' && !Object.hasOwn(model.motions, r.id)) error(r.a, 'undefined-motion', `no <motion name="${r.id}">`);
    if (r.kind === 'msgbox' && !Object.hasOwn(model.msgboxes, r.id)) error(r.a, 'undefined-msgbox', `no <msgbox name="${r.id}">`);
    if (r.kind === 'string' && !(model.strings && Object.hasOwn(model.strings.table, r.id))) error(r.a, 'undefined-string', `no <s id="${r.id}"> in <strings>`);
    if (r.kind === 'lang' && !(model.strings && model.strings.langs.includes(r.id))) error(r.a, 'undefined-lang', `'${r.id}' is not in <strings langs>`);
    if (r.kind === 'id') {
      const t = Object.hasOwn(ids, r.id) ? ids[r.id] : null;
      if (!t) error(r.a, 'undefined-id', `no element with id '${r.id}'`);
      else if (!r.kinds.includes('*') && !r.kinds.includes(t.kind)) error(r.a, 'ref-kind', `'${r.id}' is a <${t.kind}>, not ${r.kinds.map((k) => `<${k}>`).join(' or ')}`);
    }
  }
  // Motion targets must live on a page (not in a part); a 'value' step needs a valued widget
  for (const [mname, m] of Object.entries(model.motions)) {
    for (const s of m.steps) {
      const t = ids[s.target];
      if (!t) continue;
      if (s.prop === 'value' && !['slider', 'arc', 'bar'].includes(t.kind)) error(s.node, 'motion-prop', `'value' animates sliders, arcs and bars; '${s.target}' is a <${t.kind}>`);
      if (s.ms + s.delay > 60000) error(s.node, 'motion-time', 'a step ends after at most 60 s');
      void mname;
    }
  }

  // Child limit: oe_ui parents hold OE_UI_MAX_CHILDREN objects; extra widgets would be missing
  const objChildren = (w) => {
    let n = w.children.length;
    if (w.kind === 'button' && w.attrs.text !== undefined) n++;
    if (['list', 'tileview', 'tabview'].includes(w.kind)) n += w.subs.length;
    if (w.kind === 'scale') n += w.subs.filter((s) => s.kind === 'needle').length;
    return n;
  };
  const checkKids = (w) => {
    const n = objChildren(w);
    if (n > MAX_CHILDREN) error(w, 'too-many-children', `<${w.kind}> has ${n} child objects; a parent holds at most ${MAX_CHILDREN} (OE_UI_MAX_CHILDREN): group them in <box>es`);
    w.children.forEach(checkKids);
    w.subs.forEach((s) => {
      if (s.children.length > MAX_CHILDREN) error(s, 'too-many-children', `<${s.kind}> has ${s.children.length} child objects; at most ${MAX_CHILDREN}`);
      s.children.forEach(checkKids);
    });
  };
  for (const p of model.pages) {
    if (p.children.length > MAX_CHILDREN) error(p, 'too-many-children', `page '${p.name}' has ${p.children.length} widgets; a screen holds at most ${MAX_CHILDREN} (OE_UI_MAX_CHILDREN): group them in <box>es`);
    p.children.forEach(checkKids);
  }
  for (const part of Object.values(model.parts)) if (part.build) checkKids(part.build);

  // Round-panel safe-area lint
  if (model.panel.shape === 'round') lintRound(model, warn);
  lintGlyphs(model, warn);

  return { root: fileRoot, model, diags };
}

/** Static geometry of a widget inside a parent box, or null when it depends on layout. */
function rectOf(w, parent, lookFlow) {
  const a = w.attrs;
  const size = (s, ref) => (s === undefined || s === 'content' ? null : typeof s === 'object' && 'px' in s ? s.px : typeof s === 'object' && 'pct' in s ? Math.round(ref * s.pct / 100) : null);
  const ww = size(a.w, parent.w), hh = size(a.h, parent.h);
  if (ww === null || hh === null || lookFlow) return null;
  const off = (p) => (p === undefined || p === 'center' ? 0 : p.px);
  let align = a.align;
  if (!align) align = a.x === 'center' && a.y === 'center' ? 'center' : a.x === 'center' ? 'top-mid' : a.y === 'center' ? 'left-mid' : 'top-left';
  const [vy, vx] = { 'top-left': [0, 0], 'top-mid': [0, 1], 'top-right': [0, 2], 'left-mid': [1, 0], center: [1, 1], 'right-mid': [1, 2], 'bottom-left': [2, 0], 'bottom-mid': [2, 1], 'bottom-right': [2, 2] }[align];
  const x = parent.x + [0, (parent.w - ww) / 2, parent.w - ww][vx] + off(a.x);
  const y = parent.y + [0, (parent.h - hh) / 2, parent.h - hh][vy] + off(a.y);
  return { x, y, w: ww, h: hh };
}

function lintRound(model, warn) {
  const cx = model.panel.w / 2, cy = model.panel.h / 2, R = Math.min(model.panel.w, model.panel.h) / 2;
  const inside = (x, y) => (x - cx) ** 2 + (y - cy) ** 2 <= R * R + 0.5;
  const walk = (w, parentBox, parentFlow) => {
    const r = rectOf(w, parentBox, parentFlow);
    if (r) {
      const interactive = Object.hasOwn(WIDGETS, w.kind) ? WIDGETS[w.kind].interactive : false;
      // Treat the widget as a pill: test points on each corner's rounding (r = half the short side)
      const k = Math.min(r.w, r.h) / 2 * (1 - Math.SQRT1_2);
      const pts = [[r.x + k, r.y + k], [r.x + r.w - k, r.y + k], [r.x + k, r.y + r.h - k], [r.x + r.w - k, r.y + r.h - k]];
      const out = pts.filter(([x, y]) => !inside(x, y)).length;
      const name = w.attrs.id ? `'${w.attrs.id}'` : `<${w.kind}>`;
      if (out === 4 && !inside(r.x + r.w / 2, r.y + r.h / 2)) warn(w, 'off-panel', `${name} is outside the round panel`);
      else if (out && interactive) warn(w, 'round-safe', `${name} reaches past the round panel's edge (${r.w}×${r.h} at ${Math.round(r.x)},${Math.round(r.y)}); part of it cannot be seen or tapped`);
    }
    const flow = w.attrs.flow && w.attrs.flow !== 'none';
    for (const c of w.children) walk(c, r || { x: NaN, y: NaN, w: NaN, h: NaN }, flow || !r);
    for (const s of w.subs) for (const c of s.children) walk(c, r || { x: NaN, y: NaN, w: NaN, h: NaN }, true);
  };
  for (const p of model.pages) {
    const flow = p.attrs.flow && p.attrs.flow !== 'none';
    for (const w of p.children) walk(w, { x: 0, y: 0, w: model.panel.w, h: model.panel.h }, flow);
  }
}

/** Warn when text shown in a reduced-glyph font (the 44 / 48 px digit font) has characters it lacks. */
function lintGlyphs(model, warn) {
  const fontOf = (w) => {
    let f = null;
    for (const ln of w.attrs.look || []) for (const p of model.looks[ln]?.props || []) if (p.prop === 'font' && p.part === 'main' && !p.state) f = p.value;
    for (const p of w.look || []) if (p.prop === 'font' && p.part === 'main' && !p.state) f = p.value;
    return f;
  };
  const texts = (t) => {
    if (!t || typeof t !== 'object') return [];
    if ('lit' in t) return [t.lit];
    if ('tag' in t) return Object.values(model.strings?.table[t.tag] || {});
    if (t.k === 'expr') {
      const out = [];
      const walk = (n) => {
        if (!n) return;
        if (n.k === 'str') out.push(n.v);
        if (n.k === 'call' && n.fn === 'fmt') { out.push(n.args[0].v.replace(/%[-+ 0#]*\d*(\.\d+)?[a-zA-Z]/g, '').replace(/%%/g, '%')); n.args.slice(1).forEach(walk); return; }
        for (const k of ['a', 'b', 'c']) walk(n[k]);
        (n.args || []).forEach(walk);
      };
      walk(t.ast);
      return out;
    }
    return [];
  };
  const visit = (w) => {
    const f = fontOf(w);
    if (f && Object.hasOwn(FONT_GLYPHS, f) && (w.kind === 'label' || w.kind === 'button')) {
      const bad = new Set();
      for (const s of texts(w.attrs.text)) for (const ch of s) if (!FONT_GLYPHS[f].includes(ch)) bad.add(ch);
      if (bad.size) warn(w, 'font-glyphs', `the ${f} px font only draws ${FONT_GLYPHS[f]}; ${[...bad].map((c) => (c === ' ' ? 'space' : `'${c}'`)).join(', ')} will not show (use a font up to 28 px for text)`);
    }
    if (w.kind === 'symbol' && f && (f === 12 || Object.hasOwn(FONT_GLYPHS, f))) {
      warn(w, 'font-glyphs', `the ${f} px font has no symbol glyphs; use font 14–28 for <symbol>`);
    }
    if (w.kind === 'symbol' && model.target === 'lvgl' && w.attrs.name && Object.hasOwn(SYMBOLS, w.attrs.name) && !SYMBOLS[w.attrs.name].lv) {
      warn(w, 'symbol-oe-only', `symbol '${w.attrs.name}' (${SYMBOLS[w.attrs.name].oe}) has no standard LV_SYMBOL_* equivalent; works on oe_lvgl_compat, not portable to upstream LVGL`);
    }
    w.children.forEach(visit);
    w.subs.forEach((s) => s.children.forEach(visit));
  };
  for (const p of model.pages) p.children.forEach(visit);
  for (const part of Object.values(model.parts)) if (part.build) visit(part.build);
}

/** Format diagnostics like a compiler: file:line:col: level: msg [code] */
export function formatDiags(diags) {
  return diags.map((d) => `${d.file}:${d.line}:${d.col}: ${d.level}: ${d.msg} [${d.code}]`).join('\n');
}

export const hasErrors = (diags) => diags.some((d) => d.level === 'error');

export { VAR_TYPES, EVENTS };
