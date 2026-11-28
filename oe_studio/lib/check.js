// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// `oe` UI tests: check files (*.check.xml) run against the real renderer and input path.
//
// A check names its project, optionally a start page, language and state, then lists steps:
// actions (tap, hold, drag, wait, put, lang, go) and assertions (expect var / text / value /
// shown / page) and snapshots compared with golden PNGs. Widgets are addressed by XML id; the
// runner finds them by the source position the generated code tags objects with.

import fs from 'node:fs';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { parseXml, XmlError, elements } from './xml.js';
import { analyze } from './analyze.js';
import { buildApp, rgb565ToRgba } from './preview.js';
import { encodePng, decodePng } from './png.js';

const ANCHORS = ['center', 'left', 'right', 'top', 'bottom'];
const MAX_FILE = 512 * 1024;
const STEP_ATTRS = {
  tap: ['on', 'at'], hold: ['on', 'at', 'ms'], drag: ['from', 'to', 'ms'], wait: ['ms'], put: ['var', 'value'],
  lang: ['id'], go: ['page'], expect: ['var', 'on', 'page', 'value', 'text', 'shown'], snapshot: ['name', 'tolerance', 'threshold'],
};

/**
 * Parse and validate a check file. Returns { check, diags }. opts.project = { file, text } runs the
 * check against that text instead of the file on disk (the studio's unsaved working copy).
 */
export function loadCheck(file, opts = {}) {
  const diags = [];
  const err = (n, msg) => diags.push({ level: 'error', file, line: n?.line || 0, col: n?.col || 0, code: 'check', msg });
  let root;
  try { root = parseXml(fs.readFileSync(file, 'utf8')); } catch (e) {
    if (e instanceof XmlError) { diags.push({ level: 'error', file, line: e.line, col: e.col, code: 'xml', msg: e.bare }); return { check: null, diags }; }
    throw e;
  }
  if (root.name !== 'oe-check') { err(root, 'root element must be <oe-check>'); return { check: null, diags }; }
  const a = Object.fromEntries(root.attrs.map((x) => [x.name, x.value]));
  for (const k of Object.keys(a)) if (!['project', 'name', 'page', 'lang'].includes(k)) err(root, `<oe-check> has no attribute '${k}'`);
  if (!a.project) { err(root, '<oe-check> needs project="path/to/project.xml"'); return { check: null, diags }; }
  const projFile = path.resolve(path.dirname(file), a.project);
  if (!fs.existsSync(projFile)) { err(root, `project '${a.project}' not found`); return { check: null, diags }; }
  let realProj = projFile;
  if (opts.root) {
    const realRoot = fs.realpathSync(opts.root);
    try { realProj = fs.realpathSync(projFile); } catch { err(root, `project '${a.project}' not found`); return { check: null, diags }; }
    if (realProj !== realRoot && !realProj.startsWith(realRoot + path.sep)) {
      err(root, `project '${a.project}' is outside the workspace`);
      return { check: null, diags };
    }
    let st;
    try { st = fs.statSync(realProj); } catch { err(root, `project '${a.project}' not found`); return { check: null, diags }; }
    if (!st.isFile()) { err(root, `project '${a.project}' is not a regular file`); return { check: null, diags }; }
    if (st.size > MAX_FILE) { err(root, `project '${a.project}' is larger than ${MAX_FILE} bytes`); return { check: null, diags }; }
  }
  const optProjReal = opts.project?.file ? (fs.existsSync(opts.project.file) ? fs.realpathSync(opts.project.file) : path.resolve(opts.project.file)) : null;
  const text = opts.project && optProjReal === realProj ? opts.project.text : fs.readFileSync(realProj, 'utf8');
  const an = analyze(text, { file: realProj, dir: path.dirname(realProj), root: opts.root || process.cwd() });
  const projErrors = an.diags.filter((d) => d.level === 'error');
  if (projErrors.length) { diags.push(...projErrors); return { check: null, diags }; }
  const model = an.model;
  const name = a.name || path.basename(file).replace(/\.check\.xml$|\.xml$/, '');
  if (!/^[A-Za-z0-9_.-]+$/.test(name) || name === '.' || name === '..') err(root, 'name may use letters, digits, _ . - (not . or ..)');
  if (a.page && !model.pages.some((p) => p.name === a.page)) err(root, `no page '${a.page}'`);
  if (a.lang && !(model.strings?.langs || []).includes(a.lang)) err(root, `'${a.lang}' is not one of the project's languages`);

  const target = (n, attr, v) => {
    // "id", "id:anchor" or "x,y"
    let m = /^(-?\d+)\s*,\s*(-?\d+)$/.exec(v);
    if (m) return { x: Number(m[1]), y: Number(m[2]) };
    m = /^([A-Za-z_][A-Za-z0-9_]*)(?::([a-z]+))?$/.exec(v);
    if (!m) { err(n, `${attr}="${v}": expected an id, id:anchor (${ANCHORS.join(', ')}) or x,y`); return null; }
    const w = model.ids[m[1]];
    if (!w) { err(n, `${attr}: no element with id '${m[1]}' in the project`); return null; }
    if (m[2] && !ANCHORS.includes(m[2])) { err(n, `${attr}: unknown anchor '${m[2]}'`); return null; }
    return { id: m[1], line: w.line, col: w.col, anchor: m[2] || 'center' };
  };
  const steps = [];
  for (const n of elements(root)) {
    const s = Object.fromEntries(n.attrs.map((x) => [x.name, x.value]));
    const allowed = STEP_ATTRS[n.name];
    if (!allowed) { err(n, `unknown step <${n.name}> (${Object.keys(STEP_ATTRS).join(', ')})`); continue; }
    for (const k of Object.keys(s)) if (!allowed.includes(k)) err(n, `<${n.name}> has no attribute '${k}'`);
    const st = { op: n.name, line: n.line, col: n.col };
    const ms = (v, dflt) => { if (v === undefined) return dflt; if (!/^\d+$/.test(v) || Number(v) > 60000) { err(n, `ms="${v}": 0..60000`); return dflt; } return Number(v); };
    switch (n.name) {
      case 'tap': case 'hold':
        if (!!s.on === !!s.at) { err(n, `<${n.name}> needs on="id" or at="x,y"`); continue; }
        st.target = target(n, s.on ? 'on' : 'at', s.on || s.at);
        st.ms = ms(s.ms, 700);
        break;
      case 'drag':
        if (!s.from || !s.to) { err(n, '<drag> needs from and to'); continue; }
        st.from = target(n, 'from', s.from); st.to = target(n, 'to', s.to); st.ms = ms(s.ms, 300);
        break;
      case 'wait': st.ms = ms(s.ms, 0); if (s.ms === undefined) err(n, '<wait> needs ms'); break;
      case 'put':
        if (!s.var || s.value === undefined) { err(n, '<put> needs var and value'); continue; }
        if (/[\r\n]/.test(s.value)) { err(n, '<put> value cannot contain newlines'); continue; }
        if (!model.vars[s.var]) err(n, `no state var '${s.var}'`);
        st.var = s.var; st.value = s.value;
        break;
      case 'lang':
        if (!(model.strings?.langs || []).includes(s.id)) err(n, `'${s.id}' is not one of the project's languages`);
        st.lang = s.id;
        break;
      case 'go': {
        const i = model.pages.findIndex((p) => p.name === s.page);
        if (i < 0) err(n, `no page '${s.page}'`);
        st.page = i;
        break;
      }
      case 'expect': {
        const kinds = ['var', 'on', 'page'].filter((k) => s[k] !== undefined);
        if (kinds.length !== 1) { err(n, '<expect> checks one of var, on or page'); continue; }
        if (s.var !== undefined) {
          if (!model.vars[s.var]) err(n, `no state var '${s.var}'`);
          if (s.value === undefined) err(n, '<expect var> needs value');
          st.kind = 'var'; st.var = s.var; st.value = s.value;
        } else if (s.page !== undefined) {
          if (!model.pages.some((p) => p.name === s.page)) err(n, `no page '${s.page}'`);
          st.kind = 'page'; st.page = s.page;
        } else {
          st.kind = 'on';
          st.target = target(n, 'on', s.on);
          const checks = ['text', 'value', 'shown'].filter((k) => s[k] !== undefined);
          if (!checks.length) err(n, '<expect on> checks text, value or shown');
          if (s.shown !== undefined && !['true', 'false'].includes(s.shown)) err(n, 'shown is true or false');
          Object.assign(st, { text: s.text, value: s.value, shown: s.shown });
        }
        break;
      }
      case 'snapshot': {
        if (!s.name || !/^[A-Za-z0-9_.-]+$/.test(s.name) || s.name === '.' || s.name === '..') { err(n, '<snapshot> needs a name (letters, digits, _ . -, not . or ..)'); continue; }
        let tol = 0.001;
        if (s.tolerance !== undefined) {
          const m = /^(\d+(?:\.\d+)?)%$/.exec(s.tolerance);
          if (!m || Number(m[1]) > 100) err(n, 'tolerance is a percentage of pixels, e.g. 0.2%'); else tol = Number(m[1]) / 100;
        }
        let thr = 8;
        if (s.threshold !== undefined) { if (!/^\d+$/.test(s.threshold) || Number(s.threshold) > 255) err(n, 'threshold is 0..255 per channel'); else thr = Number(s.threshold); }
        st.name = s.name; st.tolerance = tol; st.threshold = thr;
        break;
      }
    }
    steps.push(st);
  }
  if (!steps.length) err(root, 'a check has at least one step');
  if (new Set(steps.filter((s) => s.op === 'snapshot').map((s) => s.name)).size !== steps.filter((s) => s.op === 'snapshot').length) err(root, 'snapshot names must be unique in a check');
  if (diags.some((d) => d.level === 'error')) return { check: null, diags };
  return { check: { file, name, projectFile: realProj, model, page: a.page, lang: a.lang, steps }, diags };
}

/** Spawned runner in script mode with a request/response helper. */
function runner(exe, { timeoutMs = 30000 } = {}) {
  const p = spawn(exe, ['--script'], { stdio: ['pipe', 'pipe', 'pipe'] });
  let buf = '';
  const queue = [];
  let err = '';
  let closed = false;
  let closeErr = null;
  const failAll = (e) => {
    if (!closed) { closed = true; closeErr = e; }
    for (const q of queue.splice(0)) { clearTimeout(q.timer); q.reject(e); }
  };
  p.stderr.on('data', (d) => { err += d; });
  p.stdout.setEncoding('utf8');
  p.stdout.on('data', (d) => {
    buf += d;
    let nl;
    while ((nl = buf.indexOf('\n')) >= 0) {
      const line = buf.slice(0, nl);
      buf = buf.slice(nl + 1);
      const q = queue.shift();
      if (q) {
        clearTimeout(q.timer);
        try { q.resolve(JSON.parse(line)); } catch { q.reject(new Error(`bad runner output: ${line}`)); }
      }
    }
  });
  p.on('error', (e) => failAll(new Error(`the runner failed to start: ${e.message}`)));
  p.on('close', (code) => failAll(new Error(`the runner stopped (${code}) ${err.trim()}`)));
  return {
    cmd(line) {
      if (/[\r\n]/.test(line)) return Promise.reject(new Error('runner command cannot contain newlines'));
      if (closed) return Promise.reject(closeErr || new Error('the runner is closed'));
      return new Promise((resolve, reject) => {
        const entry = { resolve, reject, timer: null };
        entry.timer = setTimeout(() => {
          const i = queue.indexOf(entry);
          if (i >= 0) queue.splice(i, 1);
          p.kill();
          reject(new Error(`runner command timed out after ${timeoutMs} ms`));
        }, timeoutMs);
        queue.push(entry);
        p.stdin.write(`${line}\n`);
      });
    },
    close() {
      failAll(new Error('the runner was closed'));
      p.stdin.end();
      p.kill();
    },
  };
}

const pointOf = (r, anchor) => {
  const inset = (n) => Math.max(2, Math.min(8, Math.floor(n / 4)));
  switch (anchor) {
    case 'left': return [r.x + inset(r.w), r.y + (r.h >> 1)];
    case 'right': return [r.x + r.w - 1 - inset(r.w), r.y + (r.h >> 1)];
    case 'top': return [r.x + (r.w >> 1), r.y + inset(r.h)];
    case 'bottom': return [r.x + (r.w >> 1), r.y + r.h - 1 - inset(r.h)];
    default: return [r.x + (r.w >> 1), r.y + (r.h >> 1)];
  }
};

/** Compare two RGBA frames inside the opaque area: { differing, total, fraction, diffPng }. */
export function compareRgba(a, b, w, h, threshold = 8) {
  let diff = 0, total = 0;
  const out = Buffer.alloc(w * h * 4);
  for (let i = 0; i < w * h; i++) {
    const o = i * 4;
    const visible = a[o + 3] > 0 || b[o + 3] > 0;
    if (!visible) continue;
    total++;
    const d = Math.max(Math.abs(a[o] - b[o]), Math.abs(a[o + 1] - b[o + 1]), Math.abs(a[o + 2] - b[o + 2]), Math.abs(a[o + 3] - b[o + 3]));
    if (d > threshold) { diff++; out[o] = 255; out[o + 1] = 40; out[o + 2] = 40; out[o + 3] = 255; } else {
      const g = Math.round((a[o] + a[o + 1] + a[o + 2]) / 9);
      out[o] = g; out[o + 1] = g; out[o + 2] = g; out[o + 3] = 255;
    }
  }
  return { differing: diff, total, fraction: total ? diff / total : 0, diffPng: encodePng(w, h, out) };
}

/**
 * Run a loaded check. opts: { update (rewrite goldens), outDir (failure artifacts), target (override the project's), root (workspace confinement) }.
 * Returns { name, file, passed, results: [{ line, col, op, ok, msg }], snapshots: [...] }.
 */
export async function runCheck(check, { update = false, outDir, target, root } = {}) {
  const realRoot = root ? fs.realpathSync(root) : null;
  const ensureInsideRoot = (p, label) => {
    if (!realRoot) return p;
    let anc = path.resolve(p);
    const missing = [];
    while (!fs.existsSync(anc)) {
      const parent = path.dirname(anc);
      if (parent === anc) break;
      missing.unshift(path.basename(anc));
      anc = parent;
    }
    const realAnc = fs.realpathSync(anc);
    if (realAnc !== realRoot && !realAnc.startsWith(realRoot + path.sep)) {
      throw new Error(`${label} is outside the workspace`);
    }
    const resolved = path.join(realAnc, ...missing);
    if (fs.existsSync(resolved)) {
      const st = fs.lstatSync(resolved);
      if (st.isSymbolicLink()) {
        const t = fs.realpathSync(resolved);
        if (t !== realRoot && !t.startsWith(realRoot + path.sep)) {
          throw new Error(`${label} links outside the workspace`);
        }
      }
    }
    return resolved;
  };
  const projDir = path.dirname(check.projectFile);
  const goldenDir = ensureInsideRoot(path.join(projDir, 'tests', 'golden', check.name), 'golden directory');
  const artDir = ensureInsideRoot(outDir || path.join(projDir, 'tests', '.out', check.name), 'artifact directory');
  const { exe } = await buildApp(check.model, { target });
  const r = runner(exe);
  const results = [];
  const snapshots = [];
  const round = check.model.panel.shape === 'round';
  const fail = (s, msg) => results.push({ line: s.line, col: s.col, op: s.op, ok: false, msg });
  const pass = (s, msg = '') => results.push({ line: s.line, col: s.col, op: s.op, ok: true, msg });
  const locate = async (t) => {
    if ('x' in t) return { ok: true, x: t.x, y: t.y, shown: true, onscreen: true, exists: true, w: 1, h: 1 };
    const f = await r.cmd(`find ${t.line} ${t.col}`);
    return f;
  };
  const tmpFrame = ensureInsideRoot(path.join(artDir, '.frame.rgb'), 'temporary frame');
  try {
    fs.mkdirSync(artDir, { recursive: true });
    if (realRoot) {
      const realArt = fs.realpathSync(artDir);
      if (realArt !== realRoot && !realArt.startsWith(realRoot + path.sep)) throw new Error('artifact directory is outside the workspace');
    }
    if (check.lang) {
      const lr = await r.cmd(`lang ${check.lang}`);
      if (lr && lr.ok === false) throw new Error(lr.error || `failed to set language '${check.lang}'`);
    }
    if (check.page) {
      const gr = await r.cmd(`go ${check.model.pages.findIndex((p) => p.name === check.page)}`);
      if (gr && gr.ok === false) throw new Error(gr.error || `failed to navigate to '${check.page}'`);
    }
    const wr0 = await r.cmd('wait 1500'); // Like a preview: load-time motions finish before the first step
    if (wr0 && wr0.ok === false) throw new Error(wr0.error || 'initial wait failed');
    for (const s of check.steps) {
      switch (s.op) {
        case 'wait': {
          const res = await r.cmd(`wait ${s.ms}`);
          if (res && res.ok === false) fail(s, res.error || 'wait failed'); else pass(s);
          break;
        }
        case 'put': {
          const res = await r.cmd(`set ${s.var} ${s.value}`);
          if (res && res.ok === false) fail(s, res.error || 'put failed'); else pass(s);
          break;
        }
        case 'lang': {
          const res = await r.cmd(`lang ${s.lang}`);
          if (res && res.ok === false) fail(s, res.error || 'lang failed'); else pass(s);
          break;
        }
        case 'go': {
          const res = await r.cmd(`go ${s.page}`);
          if (res && res.ok === false) fail(s, res.error || 'go failed'); else pass(s);
          break;
        }
        case 'tap': case 'hold': {
          const f = await locate(s.target);
          if (f && f.ok === false) { fail(s, f.error || 'locate failed'); break; }
          if (!f.exists || !f.shown || f.onscreen === false) { fail(s, `${s.target.id || 'the point'} is not on the screen`); break; }
          const [x, y] = 'x' in s.target ? [s.target.x, s.target.y] : pointOf(f, s.target.anchor);
          const res = await r.cmd(s.op === 'tap' ? `tap ${x} ${y}` : `hold ${x} ${y} ${s.ms}`);
          if (res && res.ok === false) { fail(s, res.error || `${s.op} failed`); break; }
          pass(s, `${s.op} at ${x},${y}`);
          break;
        }
        case 'drag': {
          const a = await locate(s.from), b = await locate(s.to);
          if ((a && a.ok === false) || (b && b.ok === false)) { fail(s, a?.error || b?.error || 'locate failed'); break; }
          if (!a.exists || !a.shown || a.onscreen === false || !b.exists || !b.shown || b.onscreen === false) { fail(s, 'a drag end is not on the screen'); break; }
          const [x0, y0] = 'x' in s.from ? [s.from.x, s.from.y] : pointOf(a, s.from.anchor);
          const [x1, y1] = 'x' in s.to ? [s.to.x, s.to.y] : pointOf(b, s.to.anchor);
          const res = await r.cmd(`drag ${x0} ${y0} ${x1} ${y1} ${s.ms}`);
          if (res && res.ok === false) { fail(s, res.error || 'drag failed'); break; }
          pass(s, `drag ${x0},${y0} → ${x1},${y1}`);
          break;
        }
        case 'expect': {
          if (s.kind === 'var') {
            const g = await r.cmd(`get ${s.var}`);
            if (g && g.ok === false) { fail(s, g.error || 'get failed'); break; }
            const got = String(g.value);
            if (got === s.value) pass(s); else fail(s, `${s.var} is ${got}, expected ${s.value}`);
          } else if (s.kind === 'page') {
            let g;
            for (let i = 0; i < 60; i++) {
              g = await r.cmd('page');
              if (g && g.ok === false) break;
              if (!g.busy) break;
              const wr = await r.cmd('wait 50');
              if (wr && wr.ok === false) { g = wr; break; }
            }
            if (g && g.ok === false) { fail(s, g.error || 'page failed'); break; }
            if (g.page === s.page && !g.busy) pass(s); else fail(s, `page is ${g.page}${g.busy ? ' (still loading)' : ''}, expected ${s.page}`);
          } else {
            const t = s.target;
            const g = await r.cmd(`${s.text !== undefined ? 'text' : 'value'} ${t.line} ${t.col}`);
            if (g && g.ok === false) { fail(s, g.error || 'inspect failed'); break; }
            if (!g.exists) {
              // A widget whose page is gone is not shown
              if (s.shown === 'false' && s.text === undefined && s.value === undefined) pass(s, 'not created (its page is not shown)');
              else fail(s, `'${t.id}' does not exist (is its page shown?)`);
              break;
            }
            const errs = [];
            if (s.text !== undefined && g.text !== s.text) errs.push(`text is "${g.text}", expected "${s.text}"`);
            if (s.value !== undefined) {
              let v = g.value;
              if (s.text !== undefined) {
                const vr = await r.cmd(`value ${t.line} ${t.col}`);
                if (vr && vr.ok === false) { fail(s, vr.error || 'value failed'); break; }
                v = vr.value;
              }
              const want = s.value === 'true' ? 1 : s.value === 'false' ? 0 : Number(s.value);
              if (v === null || v === undefined) errs.push(`'${t.id}' has no value`); else if (v !== want) errs.push(`value is ${v}, expected ${s.value}`);
            }
            if (s.shown !== undefined && String(g.shown && g.onscreen !== false) !== s.shown) errs.push(`shown is ${g.shown && g.onscreen !== false}, expected ${s.shown}`);
            if (errs.length) fail(s, `${t.id}: ${errs.join('; ')}`); else pass(s);
          }
          break;
        }
        case 'snapshot': {
          fs.rmSync(tmpFrame, { force: true });
          const snapRes = await r.cmd(`snap ${tmpFrame}`);
          if (snapRes && snapRes.ok === false) { fail(s, snapRes.error || 'snapshot failed'); break; }
          const raw = fs.readFileSync(tmpFrame);
          const { w: W, h: H } = check.model.panel;
          if (raw.length !== W * H * 2) { fail(s, `snapshot frame is ${raw.length} bytes, expected ${W * H * 2}`); break; }
          const rgba = rgb565ToRgba(raw, W, H, round);
          const png = encodePng(W, H, rgba);
          const gold = ensureInsideRoot(path.join(goldenDir, `${s.name}.png`), 'golden snapshot');
          const rel = path.relative(process.cwd(), gold);
          if (update || !fs.existsSync(gold)) {
            fs.mkdirSync(goldenDir, { recursive: true });
            ensureInsideRoot(goldenDir, 'golden directory');
            ensureInsideRoot(gold, 'golden snapshot');
            fs.writeFileSync(gold, png);
            snapshots.push({ name: s.name, golden: gold, written: true });
            pass(s, `${update ? 'updated' : 'created'} ${rel}`);
            break;
          }
          const g = decodePng(fs.readFileSync(gold));
          if (g.w !== W || g.h !== H) { fail(s, `golden ${rel} is ${g.w}×${g.h}`); break; }
          const c = compareRgba(g.rgba, rgba, W, H, s.threshold);
          const pct = (c.fraction * 100).toFixed(3);
          if (c.fraction <= s.tolerance) {
            snapshots.push({ name: s.name, golden: gold, fraction: c.fraction });
            pass(s, `${pct}% of pixels differ (≤ ${(s.tolerance * 100).toFixed(3)}%)`);
          } else {
            const act = ensureInsideRoot(path.join(artDir, `${s.name}.actual.png`), 'actual snapshot');
            const dif = ensureInsideRoot(path.join(artDir, `${s.name}.diff.png`), 'diff snapshot');
            fs.writeFileSync(act, png);
            fs.writeFileSync(dif, c.diffPng);
            snapshots.push({ name: s.name, golden: gold, fraction: c.fraction, actual: act, diff: dif });
            fail(s, `${pct}% of pixels differ from ${rel} (tolerance ${(s.tolerance * 100).toFixed(3)}%); see ${path.relative(process.cwd(), dif)}`);
          }
          break;
        }
      }
    }
  } finally {
    r.close();
    fs.rmSync(tmpFrame, { force: true });
  }
  return { name: check.name, file: check.file, passed: results.every((x) => x.ok), results, snapshots };
}

/** Every *.check.xml under dir (skipping generated, history and output folders). */
export function findChecks(dir) {
  const out = [];
  const walk = (d, depth) => {
    for (const e of fs.readdirSync(d, { withFileTypes: true }).sort((a, b) => a.name.localeCompare(b.name))) {
      if (e.name.startsWith('.') || ['gen', 'node_modules', 'build', 'golden'].includes(e.name)) continue;
      const f = path.join(d, e.name);
      if (e.isDirectory() && depth < 5) walk(f, depth + 1);
      else if (e.isFile() && e.name.endsWith('.check.xml')) out.push(f);
    }
  };
  walk(dir, 0);
  return out;
}
