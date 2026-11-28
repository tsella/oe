// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Host preview: build the real oe_ui / oe_gfx / oe_lvgl_compat sources plus a project's generated
// C into a small program, run it, and turn its RGB565 frame into a round-masked PNG.
//
// Runtime TUs are split into size-independent static archive `liboe_common.a` (21 TUs built once
// across all panel sizes) and size-dependent `liboe_size.a` + `preview_main.cpp.o` (11 TUs per
// WxH), protected by cross-process file locks and bounded LRU cache pruning.

import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import crypto from 'node:crypto';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { generate } from './gen.js';
import { encodePng } from './png.js';

const here = path.dirname(fileURLToPath(import.meta.url));
export const ROOT = path.resolve(here, '../..');
const P = (...x) => path.join(ROOT, ...x);

const INCLUDES = [
  'tests/host_stubs', 'components/oe_hal/include', 'components/oe_co5300/include', 'components/oe_cst9217/include',
  'components/oe_gfx/include', 'components/oe_ui/include', 'components/oe_lvgl_compat/include', 'tools/oe_preview',
].map((d) => `-I${P(d)}`);

// The showcase's pool size (sdkconfig.defaults CONFIG_OE_UI_MAX_OBJECTS); the preview reports use against it
export const POOL_MAX = 256;
const DEFINES = [
  `-DOE_UI_MAX_OBJECTS=${POOL_MAX}`,
  '-DOE_LVGL_EXT_SUBJECTS=1',
  '-DOE_LVGL_EXT_ANIM=1',
  '-DOE_LVGL_EXT_TRANSLATION=1',
  '-DOE_LVGL_EXT_STYLES=1',
  '-DOE_UI_GRADIENTS=1',
];

/** Defines for a panel size (size-dependent TUs are built once per WxH). */
const sizeDefines = (w = 466, h = 466) => [`-DOE_DISP_W=${w}`, `-DOE_DISP_H=${h}`];

// Size-independent runtime TUs (verified zero direct or header-inline OE_DISP_W / OE_DISP_H references)
const COMMON_CXX = [
  ...['props', 'widgets', 'scale_pool', 'scale', 'list', 'msgbox', 'menu', 'tabview'].map((n) => `components/oe_ui/src/oe_ui_${n}.cpp`),
  ...['compat', 'display', 'list', 'msgbox', 'menu', 'tabview', 'p3', 'ext_styles', 'ext_grad', 'ext_subjects', 'ext_anim', 'ext_translation'].map((n) => `components/oe_lvgl_compat/src/oe_lvgl_${n}.cpp`),
];
const C_SOURCES = ['components/oe_gfx/src/oe_fonts.c'];

// Size-dependent runtime TUs (reference OE_DISP_W / OE_DISP_H)
const SIZE_LIB_CXX = [
  'components/oe_gfx/src/oe_gfx.cpp',
  ...['core', 'render', 'grad', 'tile', 'image', 'screen', 'p3', 'grid', 'picker'].map((n) => `components/oe_ui/src/oe_ui_${n}.cpp`),
];
const PREVIEW_MAIN_CXX = 'tools/oe_preview/preview_main.cpp';

const HASH_DIRS = [
  'tests/host_stubs', 'components/oe_hal/include', 'components/oe_co5300/include', 'components/oe_cst9217/include',
  'components/oe_gfx/include', 'components/oe_gfx/src', 'components/oe_ui/include', 'components/oe_ui/src',
  'components/oe_lvgl_compat/include', 'components/oe_lvgl_compat/src', 'tools/oe_preview',
];

const OPT = ['-O1', '-w']; // Third-party-style build of our own runtime: warnings are the host suite's job

const cc = () => process.env.CC || 'clang';
const cxx = () => process.env.CXX || 'clang++';
const ar = () => process.env.AR || 'ar';

function run(cmd, args, opts = {}) {
  return new Promise((resolve) => {
    const p = spawn(cmd, args, { stdio: ['ignore', 'pipe', 'pipe'], ...opts });
    let out = '', err = '';
    p.stdout.on('data', (d) => { out += d; });
    p.stderr.on('data', (d) => { err += d; });
    p.on('error', (e) => resolve({ code: -1, out, err: `${err}${e.message}` }));
    p.on('close', (code) => resolve({ code, out, err }));
  });
}

function isProcessAlive(pid) {
  if (!Number.isInteger(pid) || pid <= 0) return false;
  try {
    process.kill(pid, 0);
    return true;
  } catch (e) {
    return e && e.code === 'EPERM';
  }
}

/**
 * Cross-process file lock with stale-PID recovery. Polls every 35 ms up to 45 s when contended.
 */
export async function withFileLock(lockPath, fn, { pollMs = 35, timeoutMs = 45000 } = {}) {
  fs.mkdirSync(path.dirname(lockPath), { recursive: true });
  const start = Date.now();
  for (;;) {
    let fd = -1;
    try {
      fd = fs.openSync(lockPath, 'wx', 0o600);
      fs.writeFileSync(fd, `${process.pid}\n`);
      fs.closeSync(fd);
      fd = -1;
    } catch (e) {
      if (fd >= 0) { try { fs.closeSync(fd); } catch { /* ignore */ } }
      if (!e || e.code !== 'EEXIST') throw e;
      try {
        const st = fs.statSync(lockPath);
        const raw = fs.readFileSync(lockPath, 'utf8').trim();
        const pid = parseInt(raw, 10);
        const staleEmpty = !raw && (Date.now() - st.mtimeMs > 2000);
        if (staleEmpty || (Number.isInteger(pid) && pid > 0 && !isProcessAlive(pid))) {
          try { fs.unlinkSync(lockPath); } catch { /* another waiter broke it */ }
          continue;
        }
      } catch {
        continue; // Lock disappeared right as we checked
      }
      if (Date.now() - start >= timeoutMs) {
        throw new Error(`timed out waiting for lock ${lockPath}`);
      }
      await new Promise((r) => setTimeout(r, pollMs));
      continue;
    }

    try {
      return await fn();
    } finally {
      try {
        const cur = parseInt(fs.readFileSync(lockPath, 'utf8').trim(), 10);
        if (cur === process.pid) fs.unlinkSync(lockPath);
      } catch { /* ignore */ }
    }
  }
}

let memoRuntime = null; // { fingerprint: string, baseHash: string }

function baseRuntimeHash() {
  const cfgKey = JSON.stringify([cc(), cxx(), OPT, DEFINES, COMMON_CXX, SIZE_LIB_CXX, PREVIEW_MAIN_CXX, C_SOURCES, process.platform, process.arch]);
  const files = [];
  const fpParts = [cfgKey];
  for (const d of HASH_DIRS) {
    const walk = (dir) => {
      const ents = fs.readdirSync(dir, { withFileTypes: true }).sort((a, b) => a.name.localeCompare(b.name));
      for (const e of ents) {
        const f = path.join(dir, e.name);
        if (e.isDirectory()) walk(f);
        else if (/\.(c|cpp|h|hpp)$/.test(e.name)) {
          const st = fs.statSync(f);
          const rel = path.relative(ROOT, f);
          files.push({ f, rel });
          fpParts.push(`${rel}:${st.mtimeMs}:${st.size}`);
        }
      }
    };
    walk(P(d));
  }
  const fingerprint = fpParts.join('|');
  if (memoRuntime && memoRuntime.fingerprint === fingerprint) return memoRuntime.baseHash;

  const h = crypto.createHash('sha256');
  h.update(cfgKey);
  for (const { f, rel } of files) {
    h.update(rel);
    h.update(fs.readFileSync(f));
  }
  const baseHash = h.digest('hex').slice(0, 16);
  memoRuntime = { fingerprint, baseHash };
  return baseHash;
}

let privateCacheDir = null;

export function cacheDir() {
  const base = process.env.OE_STUDIO_CACHE || path.join(os.tmpdir(), `oe-studio-${os.userInfo().uid ?? 'u'}`);
  try {
    fs.mkdirSync(base, { recursive: true, mode: 0o700 });
    const st = fs.lstatSync(base);
    const uidOk = typeof process.getuid !== 'function' || st.uid === process.getuid();
    if (st.isDirectory() && !st.isSymbolicLink() && uidOk && (st.mode & 0o077) === 0) {
      return base;
    }
  } catch { /* fall back to process-private cache dir */ }
  if (!privateCacheDir) {
    privateCacheDir = fs.mkdtempSync(path.join(os.tmpdir(), 'oe-studio-'));
  }
  return privateCacheDir;
}

function touchDir(dir) {
  const now = new Date();
  try { fs.utimesSync(dir, now, now); } catch { /* ignore */ }
}

let lastPruneMs = 0;
function pruneCache(base, { maxApps = 64, maxRuntimes = 8 } = {}) {
  const now = Date.now();
  if (now - lastPruneMs < 5000) return;
  lastPruneMs = now;
  let ents;
  try { ents = fs.readdirSync(base, { withFileTypes: true }); } catch { return; }
  const lockNames = new Set(ents.filter((e) => e.name.endsWith('.lock')).map((e) => e.name.slice(0, -5)));
  const apps = [];
  const runtimes = [];
  for (const e of ents) {
    if (!e.isDirectory() || e.name.includes('.tmp-') || lockNames.has(e.name)) continue;
    const full = path.join(base, e.name);
    let mtimeMs = 0;
    try { mtimeMs = fs.statSync(full).mtimeMs; } catch { continue; }
    if (/^app-[0-9a-f]+$/.test(e.name)) apps.push({ full, mtimeMs });
    else if (/^(runtime|common)-/.test(e.name)) runtimes.push({ full, mtimeMs });
  }
  const evict = (list, limit) => {
    if (list.length <= limit) return;
    list.sort((a, b) => b.mtimeMs - a.mtimeMs);
    for (let i = limit; i < list.length; i++) {
      try { fs.rmSync(list[i].full, { recursive: true, force: true }); } catch { /* ignore */ }
    }
  };
  evict(apps, maxApps);
  evict(runtimes, maxRuntimes);
}

function readValidStamp(dir) {
  const stamp = path.join(dir, 'objects.json');
  if (!fs.existsSync(stamp)) return null;
  try {
    const rels = JSON.parse(fs.readFileSync(stamp, 'utf8'));
    if (!Array.isArray(rels) || !rels.length) return null;
    const files = rels.map((r) => (path.isAbsolute(r) ? r : path.join(dir, r)));
    if (!files.every((f) => fs.existsSync(f))) return null;
    touchDir(dir);
    return files;
  } catch {
    return null;
  }
}

async function runBatched(jobs) {
  const width = Math.max(2, os.cpus().length);
  const results = [];
  for (let i = 0; i < jobs.length; i += width) {
    results.push(...await Promise.all(jobs.slice(i, i + width).map(([c, a]) => run(c, a))));
  }
  return results;
}

const commonPromises = new Map();

function buildCommonRuntime(base, bHash) {
  const existing = commonPromises.get(bHash);
  if (existing) return existing;
  const p = (async () => {
    const dir = path.join(base, `common-${bHash}`);
    const hit = readValidStamp(dir);
    if (hit) return hit;
    return withFileLock(`${dir}.lock`, async () => {
      const hitAfterLock = readValidStamp(dir);
      if (hitAfterLock) return hitAfterLock;
      fs.rmSync(dir, { recursive: true, force: true });
      const tmp = fs.mkdtempSync(path.join(base, `common-${bHash}.tmp-`));
      try {
        const jobs = [
          ...COMMON_CXX.map((s) => [cxx(), ['-std=c++20', ...OPT, ...DEFINES, ...INCLUDES, '-c', P(s), '-o', path.join(tmp, `${path.basename(s)}.o`)]]),
          ...C_SOURCES.map((s) => [cc(), ['-std=c11', ...OPT, ...INCLUDES, '-c', P(s), '-o', path.join(tmp, `${path.basename(s)}.o`)]]),
        ];
        const results = await runBatched(jobs);
        const bad = results.find((r) => r.code !== 0);
        if (bad) throw new Error(`building the preview runtime failed:\n${bad.err}`);
        const objNames = jobs.map(([, a]) => path.basename(a[a.length - 1]));
        const objPaths = objNames.map((n) => path.join(tmp, n));
        const arName = 'liboe_common.a';
        const arRes = await run(ar(), ['rcs', path.join(tmp, arName), ...objPaths]);
        let stored;
        if (arRes.code === 0 && fs.existsSync(path.join(tmp, arName))) {
          for (const o of objPaths) { try { fs.unlinkSync(o); } catch { /* ignore */ } }
          stored = [arName];
        } else {
          stored = objNames;
        }
        fs.writeFileSync(path.join(tmp, 'objects.json'), JSON.stringify(stored));
        try { fs.renameSync(tmp, dir); } catch { /* another process moved into place */ }
      } finally {
        fs.rmSync(tmp, { recursive: true, force: true });
      }
      const finalFiles = readValidStamp(dir);
      if (!finalFiles) throw new Error('building common preview runtime did not produce artifacts');
      return finalFiles;
    });
  })();
  commonPromises.set(bHash, p);
  p.catch(() => { commonPromises.delete(bHash); });
  return p;
}

const runtimePromises = new Map();

/** Compile the runtime once per source hash and panel size; returns the ordered link inputs. */
export async function buildRuntime(w = 466, h = 466) {
  const base = cacheDir();
  const bHash = baseRuntimeHash();
  const SZ = sizeDefines(w, h);
  const szHash = crypto.createHash('sha256').update(`${bHash}:${SZ.join(',')}`).digest('hex').slice(0, 16);
  const memKey = `${base}:${w}x${h}:${szHash}`;

  if (runtimePromises.has(memKey)) {
    const cached = await runtimePromises.get(memKey);
    if (cached.every((f) => fs.existsSync(f))) return cached;
    runtimePromises.delete(memKey);
    commonPromises.delete(bHash);
  }

  const runtimePromise = (async () => {
    const commonPromise = buildCommonRuntime(base, bHash);
    const dir = path.join(base, `runtime-${w}x${h}-${szHash}`);
    let sizeFiles = readValidStamp(dir);
    if (!sizeFiles) {
      sizeFiles = await withFileLock(`${dir}.lock`, async () => {
        const hitAfterLock = readValidStamp(dir);
        if (hitAfterLock) return hitAfterLock;
        fs.rmSync(dir, { recursive: true, force: true });
        const tmp = fs.mkdtempSync(path.join(base, `rt-${w}x${h}-${szHash}.tmp-`));
        try {
          const allSizeSrcs = [...SIZE_LIB_CXX, PREVIEW_MAIN_CXX];
          const jobs = allSizeSrcs.map((s) => [
            cxx(),
            ['-std=c++20', ...OPT, ...DEFINES, ...SZ, ...INCLUDES, '-c', P(s), '-o', path.join(tmp, `${path.basename(s)}.o`)],
          ]);
          const results = await runBatched(jobs);
          const bad = results.find((r) => r.code !== 0);
          if (bad) throw new Error(`building the preview runtime failed:\n${bad.err}`);
          const mainObjName = `${path.basename(PREVIEW_MAIN_CXX)}.o`;
          const libObjNames = SIZE_LIB_CXX.map((s) => `${path.basename(s)}.o`);
          const libObjPaths = libObjNames.map((n) => path.join(tmp, n));
          const arName = 'liboe_size.a';
          const arRes = await run(ar(), ['rcs', path.join(tmp, arName), ...libObjPaths]);
          let stored;
          if (arRes.code === 0 && fs.existsSync(path.join(tmp, arName))) {
            for (const o of libObjPaths) { try { fs.unlinkSync(o); } catch { /* ignore */ } }
            stored = [mainObjName, arName];
          } else {
            stored = [mainObjName, ...libObjNames];
          }
          fs.writeFileSync(path.join(tmp, 'objects.json'), JSON.stringify(stored));
          try { fs.renameSync(tmp, dir); } catch { /* another process moved into place */ }
        } finally {
          fs.rmSync(tmp, { recursive: true, force: true });
        }
        const built = readValidStamp(dir);
        if (!built) throw new Error('building size preview runtime did not produce artifacts');
        return built;
      });
    }
    const commonFiles = await commonPromise;
    pruneCache(base);
    const [mainObj, ...sizeArchiveOrObjs] = sizeFiles;
    // Put preview_main.cpp.o first so main() + panel stubs are always pulled in; repeat size archive
    // after common archive so single-pass linkers (GNU ld) resolve mutual common <-> size symbols.
    const repeatSize = sizeArchiveOrObjs.length === 1 && sizeArchiveOrObjs[0].endsWith('.a') ? sizeArchiveOrObjs : [];
    return [mainObj, ...sizeArchiveOrObjs, ...commonFiles, ...repeatSize];
  })();

  runtimePromises.set(memKey, runtimePromise);
  runtimePromise.catch(() => { runtimePromises.delete(memKey); });
  return runtimePromise;
}

// Precomputed endian-independent RGB565 -> RGBA32 lookup table (100% bit-identical to float formula)
const RGB565_OPAQUE_U32 = (() => {
  const buf = Buffer.allocUnsafeSlow(65536 * 4);
  for (let v = 0; v < 65536; v++) {
    const o = v * 4;
    buf[o] = (((v >> 11) & 31) * 255) / 31;
    buf[o + 1] = (((v >> 5) & 63) * 255) / 63;
    buf[o + 2] = ((v & 31) * 255) / 31;
    buf[o + 3] = 255;
  }
  return new Uint32Array(buf.buffer, 0, 65536);
})();

const ALPHA_ZERO_MASK_U32 = (() => {
  const b = Buffer.from([255, 255, 255, 0]);
  return new Uint32Array(b.buffer, b.byteOffset, 1)[0];
})();

const roundMaskCache = new Map();

function getRoundMaskU32(w, h) {
  const key = `${w}x${h}`;
  let mask = roundMaskCache.get(key);
  if (mask) return mask;
  if (roundMaskCache.size >= 16) roundMaskCache.delete(roundMaskCache.keys().next().value);
  mask = new Uint32Array(w * h);
  const R = Math.min(w, h) / 2;
  const r2 = R * R;
  const halfW = w / 2, halfH = h / 2;
  for (let y = 0; y < h; y++) {
    const dy = y + 0.5 - halfH;
    const dy2 = dy * dy;
    const row = y * w;
    for (let x = 0; x < w; x++) {
      const dx = x + 0.5 - halfW;
      mask[row + x] = (dx * dx + dy2 > r2) ? ALPHA_ZERO_MASK_U32 : 0xffffffff;
    }
  }
  roundMaskCache.set(key, mask);
  return mask;
}

/** Big-endian RGB565 frame → RGBA8888; with round, pixels outside the inscribed circle are transparent. */
export function rgb565ToRgba(raw, w, h, round = true) {
  const total = w * h;
  if (!raw || raw.length < total * 2) {
    throw new Error(`RGB565 buffer is too short (${raw ? raw.length : 0} < ${total * 2})`);
  }
  const rgba = Buffer.allocUnsafeSlow(total * 4);
  const out32 = new Uint32Array(rgba.buffer, 0, total);
  if (round) {
    const mask = getRoundMaskU32(w, h);
    for (let i = 0; i < total; i++) {
      const v = (raw[i * 2] << 8) | raw[i * 2 + 1];
      out32[i] = RGB565_OPAQUE_U32[v] & mask[i];
    }
  } else {
    for (let i = 0; i < total; i++) {
      const v = (raw[i * 2] << 8) | raw[i * 2 + 1];
      out32[i] = RGB565_OPAQUE_U32[v];
    }
  }
  return rgba;
}

const appBuilds = new Map(); // key -> Promise: concurrent requests for one app share a build

/** Build the preview program for an analysed model (opts.target overrides its target); cached by the generated C. */
export async function buildApp(model, { target } = {}) {
  const { w: PW, h: PH } = model.panel;
  const objs = await buildRuntime(PW, PH);
  const g = generate(model, { target });
  const native = g.eventParam !== 'lv_event_t *e';
  const stubs = `#include "${native ? 'oe_ui.h' : 'lvgl.h'}"\n${g.stubs.map((f) => `void ${f}(${g.eventParam}) { (void)e; }`).join('\n')}\n`;
  const h = crypto.createHash('sha256');
  for (const [k, v] of Object.entries(g.files)) { h.update(k); h.update(v); }
  h.update(stubs);
  h.update(objs.join('\n'));
  const key = h.digest('hex').slice(0, 16);
  const base = cacheDir();
  const dir = path.join(base, `app-${key}`);
  const exe = path.join(dir, process.platform === 'win32' ? 'preview.exe' : 'preview');
  if (fs.existsSync(exe)) {
    touchDir(dir);
    return { exe, gen: g };
  }
  if (!appBuilds.has(key)) {
    const job = withFileLock(`${dir}.lock`, async () => {
      if (fs.existsSync(exe)) {
        touchDir(dir);
        return;
      }
      fs.rmSync(dir, { recursive: true, force: true });
      const tmp = fs.mkdtempSync(path.join(base, `app-${key}.tmp-`));
      try {
        const name = model.name;
        const genCName = `${name}_gen.c`;
        for (const [k, v] of Object.entries(g.files)) {
          const content = k === genCName ? `${v}\n/* oe-studio preview stubs */\n${stubs}` : v;
          fs.writeFileSync(path.join(tmp, k), content);
        }
        const genO = path.join(tmp, 'gen.o');
        const comp = await run(cc(), [
          '-std=c11', ...OPT, ...DEFINES, ...sizeDefines(PW, PH), '-DOE_STUDIO_PREVIEW',
          ...INCLUDES, `-I${tmp}`, '-c', path.join(tmp, genCName), '-o', genO,
        ]);
        if (comp.code !== 0) throw new Error(`compiling the generated C failed:\n${comp.err}`);
        const link = await run(cxx(), [genO, ...objs, '-pthread', '-o', path.join(tmp, path.basename(exe))]);
        if (link.code !== 0) throw new Error(`linking the preview failed:\n${link.err}`);
        try { fs.renameSync(tmp, dir); } catch { /* another process finished first */ }
      } finally {
        fs.rmSync(tmp, { recursive: true, force: true });
      }
      if (!fs.existsSync(exe)) throw new Error('the preview build did not produce a program');
      pruneCache(base);
    });
    appBuilds.set(key, job);
    job.finally(() => appBuilds.delete(key)).catch(() => {});
  }
  await appBuilds.get(key);
  return { exe, gen: g };
}

let runScratchDir = null;
let runSeq = 0;

function getRunScratchDir() {
  if (runScratchDir && fs.existsSync(runScratchDir)) return runScratchDir;
  runScratchDir = fs.mkdtempSync(path.join(cacheDir(), `run-${process.pid}-`));
  return runScratchDir;
}

process.once('exit', () => {
  if (runScratchDir) {
    try { fs.rmSync(runScratchDir, { recursive: true, force: true }); } catch { /* ignore */ }
  }
});

/**
 * Render one page. opts: { page (name or index), lang, ms, set: { var: value }, mask: true, target, rectsOnly: false }.
 * Returns { png, rgb565 (Buffer, big-endian), w, h, page, pool: { used, max, full }, rects: [{ line, col, type, x, y, w, h, hidden }] }.
 * pool.full means some objects could not be created (the screen is incomplete).
 */
export async function preview(model, opts = {}) {
  const { exe } = await buildApp(model, { target: opts.target });
  const names = model.pages.map((p) => p.name);
  let page = opts.page ?? model.start;
  if (typeof page === 'string') {
    const i = names.indexOf(page);
    if (i < 0) throw new Error(`no page '${page}' (${names.join(', ')})`);
    page = i;
  }
  const scratch = getRunScratchDir();
  const seq = ++runSeq;
  const frameFile = path.join(scratch, `f-${seq}.rgb`);
  const rectsFile = path.join(scratch, `r-${seq}.json`);
  const rectsOnly = Boolean(opts.rectsOnly);
  try {
    const args = ['--page', String(page), ...(rectsOnly ? ['--rects-only'] : ['--out', frameFile]), '--rects', rectsFile];
    if (opts.lang) args.push('--lang', String(opts.lang));
    if (opts.ms !== undefined) args.push('--ms', String(Math.max(0, Math.min(60000, Number(opts.ms) | 0))));
    for (const [k, v] of Object.entries(opts.set || {})) {
      if (!Object.hasOwn(model.vars, k)) throw new Error(`no state var '${k}'`);
      args.push('--set', `${k}=${v}`);
    }
    const r = await run(exe, args, { timeout: 30000 });
    if (r.code !== 0) throw new Error(`preview failed (${r.code}): ${r.err.trim()}`);
    const info = JSON.parse(fs.readFileSync(rectsFile, 'utf8'));
    const { w, h } = info;
    const pool = { used: info.pool_used, max: info.pool_max, full: info.pool_used >= info.pool_max };
    if (rectsOnly) {
      return { png: null, rgb565: null, w, h, page: info.page, pool, rects: info.objects };
    }
    const raw = fs.readFileSync(frameFile);
    const rgba = rgb565ToRgba(raw, w, h, (opts.mask ?? true) && model.panel.shape === 'round');
    return { png: encodePng(w, h, rgba, 4, { level: 1 }), rgb565: raw, w, h, page: info.page, pool, rects: info.objects };
  } finally {
    if (!rectsOnly) { try { fs.unlinkSync(frameFile); } catch { /* ignore */ } }
    try { fs.unlinkSync(rectsFile); } catch { /* ignore */ }
  }
}
