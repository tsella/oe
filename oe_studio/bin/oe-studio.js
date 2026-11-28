#!/usr/bin/env node
// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// oe-studio: command-line entry for the `oe` XML toolchain.
//
//   oe-studio validate <project.xml> [--json]
//   oe-studio schema                         (prints the dialect schema as JSON)
//
// Later milestones add generate, preview, serve and mcp. Exit status: 0 ok, 1 validation
// errors, 2 usage or I/O errors.

import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import { analyze, formatDiags, hasErrors } from '../lib/analyze.js';
import { describe, STUDIO_VERSION } from '../lib/schema.js';
import { schemaMarkdown } from '../lib/docs.js';
import { generate, eventsStubs } from '../lib/gen.js';
import { preview } from '../lib/preview.js';
import { createStudioServer, lockFile } from '../lib/server.js';
import { serveStdio } from '../lib/mcp.js';
import { loadCheck, runCheck, findChecks, compareRgba } from '../lib/check.js';
import { decodePng } from '../lib/png.js';

const USAGE = `usage:
  oe-studio validate <project.xml> [--json]
  oe-studio generate <project.xml> [--out <dir>] [--target native|lvgl]   (default: <project dir>/gen, the project's target)
  oe-studio preview <project.xml> [--page <name>] [--lang <code>] [--ms <n>] [--set var=value]... --out <file.png> [--rects <file.json>] [--watch] [--target native|lvgl]
  oe-studio serve [<workspace dir>] [--port <n>]   (default: the current directory, port 4466)
  oe-studio test <file.check.xml>... | --all <dir>  [--update] [--target native|lvgl]   (UI tests; --update rewrites golden images)
  oe-studio compare <a.png> <b.png> [--tolerance <pct>] [--threshold <0-255>] [--diff <out.png>]
  oe-studio mcp [<workspace dir>]                   (MCP server on stdio; uses a running serve when there is one)
  oe-studio schema [--markdown | --update-doc <docs/OE_XML.md>]
  oe-studio --help | --version`;

function die(msg, code = 2) {
  process.stderr.write(`${msg}\n`);
  process.exit(code);
}

function writeAtomic(dest, content, mode) {
  const abs = path.resolve(dest);
  fs.mkdirSync(path.dirname(abs), { recursive: true });
  const tmp = `${abs}.tmp-${process.pid}-${crypto.randomBytes(6).toString('hex')}`;
  try {
    fs.writeFileSync(tmp, content, mode !== undefined ? { mode } : undefined);
    if (mode !== undefined) fs.chmodSync(tmp, mode);
    fs.renameSync(tmp, abs);
  } catch (e) {
    try { fs.unlinkSync(tmp); } catch { /* ignore */ }
    throw e;
  }
}

const [cmd, ...rest] = process.argv.slice(2);

if (cmd === '--help' || cmd === '-h' || cmd === 'help') {
  process.stdout.write(`${USAGE}\n`);
  process.exit(0);
}
if ((cmd === '--version' || cmd === '-v' || cmd === 'version') && rest.length === 0) {
  process.stdout.write(`oe-studio ${STUDIO_VERSION}\n`);
  process.exit(0);
}
if (rest.includes('--help') || rest.includes('-h')) {
  process.stdout.write(`${USAGE}\n`);
  process.exit(0);
}

const needVal = (arr, idx, flag) => {
  if (idx + 1 >= arr.length || arr[idx + 1] === '' || arr[idx + 1].startsWith('-')) {
    die(`${flag} needs a value\n${USAGE}`, 2);
  }
  return arr[idx + 1];
};

if (cmd === 'validate') {
  let jsonOut = false;
  const pos = [];
  for (const a of rest) {
    if (a === '--json') jsonOut = true;
    else if (a.startsWith('-')) die(`unknown option ${a}\n${USAGE}`, 2);
    else pos.push(a);
  }
  if (pos.length !== 1) die(USAGE, 2);
  const file = path.resolve(pos[0]);
  let src;
  try { src = fs.readFileSync(file, 'utf8'); } catch (e) { die(`cannot read ${pos[0]}: ${e.message}`, 2); }
  const { diags } = analyze(src, { file: pos[0], dir: path.dirname(file), root: process.cwd() });
  if (jsonOut) process.stdout.write(`${JSON.stringify(diags, null, 2)}\n`);
  else if (diags.length) process.stderr.write(`${formatDiags(diags)}\n`);
  const errs = diags.filter((d) => d.level === 'error').length;
  const warns = diags.length - errs;
  if (!jsonOut) process.stderr.write(`${pos[0]}: ${errs} error(s), ${warns} warning(s)\n`);
  process.exit(hasErrors(diags) ? 1 : 0);
} else if (cmd === 'generate') {
  let outArg = null;
  let target;
  const pos = [];
  for (let i = 0; i < rest.length; i++) {
    const a = rest[i];
    if (a === '--out') outArg = needVal(rest, i++, a);
    else if (a === '--target') {
      target = needVal(rest, i++, a);
      if (target !== 'native' && target !== 'lvgl') die('--target must be native or lvgl', 2);
    } else if (a.startsWith('-')) die(`unknown option ${a}\n${USAGE}`, 2);
    else pos.push(a);
  }
  if (pos.length !== 1) die(USAGE, 2);
  const file = path.resolve(pos[0]);
  let src;
  try { src = fs.readFileSync(file, 'utf8'); } catch (e) { die(`cannot read ${pos[0]}: ${e.message}`, 2); }
  const { model, diags } = analyze(src, { file: pos[0], dir: path.dirname(file), root: process.cwd() });
  if (diags.length) process.stderr.write(`${formatDiags(diags)}\n`);
  if (hasErrors(diags)) process.exit(1);
  const out = path.resolve(outArg !== null ? outArg : path.join(path.dirname(file), 'gen'));
  fs.mkdirSync(out, { recursive: true });
  let r;
  try { r = generate(model, { target }); } catch (e) { die(e.message, 1); }
  for (const [name, text] of Object.entries(r.files)) fs.writeFileSync(path.join(out, name), text);
  const ev = path.join(out, `${model.name}_events.c`);
  const existing = fs.existsSync(ev) ? fs.readFileSync(ev, 'utf8') : null;
  if (r.stubs.length || existing !== null) {
    const next = eventsStubs(model.name, r.stubs, existing, r.eventParam);
    if (next !== existing) fs.writeFileSync(ev, next);
  }
  const s = r.stats;
  process.stderr.write(`${pos[0]} -> ${path.relative(process.cwd(), out) || '.'}: ${Object.keys(r.files).join(', ')}${r.stubs.length ? `, ${model.name}_events.c` : ''} (${s.objects} objects, ${s.styles !== undefined ? `${s.styles} styles, ${s.observers} observers` : `${s.cascades} look cascades, ${s.bindings} bindings`}, ${s.handlers} handlers)\n`);
  if (s.observers > 48) process.stderr.write(`note: ${s.observers} observers; raise CONFIG_OE_LVGL_MAX_OBSERVERS (default 48)\n`);
} else if (cmd === 'preview') {
  const opt = { set: {} };
  const pos = [];
  let out = null, rects = null;
  for (let i = 0; i < rest.length; i++) {
    const a = rest[i];
    if (a === '--page') opt.page = needVal(rest, i++, a);
    else if (a === '--lang') opt.lang = needVal(rest, i++, a);
    else if (a === '--ms') {
      const raw = needVal(rest, i++, a);
      const ms = Number(raw);
      if (raw.trim() === '' || !Number.isFinite(ms) || ms < 0 || ms > 60000) die('--ms takes a number 0..60000', 2);
      opt.ms = ms;
    } else if (a === '--set') {
      if (i + 1 >= rest.length) die('--set needs a value', 2);
      const kv = rest[++i];
      const eq = kv.indexOf('=');
      if (eq < 1) die('--set takes var=value', 2);
      opt.set[kv.slice(0, eq)] = kv.slice(eq + 1);
    } else if (a === '--out') out = needVal(rest, i++, a);
    else if (a === '--rects') rects = needVal(rest, i++, a);
    else if (a === '--watch') opt.watch = true;
    else if (a === '--target') {
      const t = needVal(rest, i++, a);
      if (t !== 'native' && t !== 'lvgl') die('--target must be native or lvgl', 2);
      opt.target = t;
    } else if (a.startsWith('-')) die(`unknown option ${a}\n${USAGE}`, 2);
    else pos.push(a);
  }
  if (pos.length !== 1 || !out) die(USAGE, 2);
  const file = path.resolve(pos[0]);
  let src;
  try { src = fs.readFileSync(file, 'utf8'); } catch (e) { die(`cannot read ${pos[0]}: ${e.message}`, 2); }
  const render = (text) => {
    const { model, diags } = analyze(text, { file: pos[0], dir: path.dirname(file), root: process.cwd() });
    if (diags.length) process.stderr.write(`${formatDiags(diags)}\n`);
    if (hasErrors(diags)) return Promise.resolve(false);
    const t0 = Date.now();
    return preview(model, opt).then((r) => {
      writeAtomic(out, r.png);
      if (rects) writeAtomic(rects, `${JSON.stringify(r.rects, null, 1)}\n`);
      process.stderr.write(`${out}: page ${r.page}, ${r.w}×${r.h}, ${r.rects.length} objects, pool ${r.pool.used}/${r.pool.max} (${Date.now() - t0} ms)\n`);
      if (r.pool.full) process.stderr.write(`warning: the object pool is full; some widgets were not created (raise CONFIG_OE_UI_MAX_OBJECTS)\n`);
      return true;
    });
  };
  if (!opt.watch) {
    render(src).then((ok) => process.exit(ok ? 0 : 1)).catch((e) => die(e.message, 3));
  } else {
    // Re-render on every save of the project (debounced & serialized); errors are reported and the last image kept
    let timer = null, last = src, inFlight = false, queued = null;
    const pump = (text) => {
      if (inFlight) { queued = text; return; }
      inFlight = true;
      render(text)
        .catch((e) => process.stderr.write(`${e.message}\n`))
        .finally(() => {
          inFlight = false;
          if (queued !== null) {
            const next = queued;
            queued = null;
            pump(next);
          }
        });
    };
    const again = () => {
      let text;
      try { text = fs.readFileSync(file, 'utf8'); } catch { return; }
      if (text === last) return;
      last = text;
      pump(text);
    };
    pump(src);
    fs.watch(path.dirname(file), (ev, name) => { if (name === path.basename(file)) { clearTimeout(timer); timer = setTimeout(again, 150); } });
    process.stderr.write(`watching ${pos[0]} (Ctrl-C to stop)\n`);
  }
} else if (cmd === 'serve') {
  let port = 4466;
  const pos = [];
  for (let i = 0; i < rest.length; i++) {
    const a = rest[i];
    if (a === '--port') {
      const raw = needVal(rest, i++, a);
      port = Number(raw);
      if (raw.trim() === '' || !Number.isInteger(port) || port < 0 || port > 65535) die('--port takes 0..65535', 2);
    } else if (a.startsWith('-')) die(`unknown option ${a}\n${USAGE}`, 2);
    else pos.push(a);
  }
  if (pos.length > 1) die(USAGE, 2);
  let studio;
  const fixed = process.env.OE_STUDIO_TOKEN; // Scripts and dev setups may pin the token (16+ characters)
  if (fixed !== undefined && fixed.length < 16) die('OE_STUDIO_TOKEN must be at least 16 characters', 2);
  try { studio = createStudioServer({ dir: path.resolve(pos[0] || '.'), port, ...(fixed ? { token: fixed } : {}) }); } catch (e) { die(e.message, 2); }
  studio.listen().then(async ({ port: p, url }) => {
    const lock = lockFile(studio.ws.root);
    const lockDir = path.dirname(lock);
    fs.mkdirSync(lockDir, { recursive: true, mode: 0o700 });
    const dirStat = fs.lstatSync(lockDir);
    if (!dirStat.isDirectory() || dirStat.isSymbolicLink()) {
      await studio.close();
      die(`${lockDir} is not a regular directory`, 2);
    }
    try { fs.chmodSync(lockDir, 0o700); } catch { /* ignore */ }
    if (fs.existsSync(lock) && fs.lstatSync(lock).isSymbolicLink()) {
      await studio.close();
      die(`${lock} must not be a symlink`, 2);
    }
    writeAtomic(lock, `${JSON.stringify({ url: `http://127.0.0.1:${p}`, token: studio.token, pid: process.pid })}\n`, 0o600);
    const removeLock = () => {
      try {
        if (fs.lstatSync(lock).isFile() && JSON.parse(fs.readFileSync(lock, 'utf8')).pid === process.pid) {
          fs.unlinkSync(lock);
        }
      } catch { /* gone */ }
    };
    process.on('exit', removeLock);
    let closing = false;
    const shutdown = () => {
      if (closing) return;
      closing = true;
      removeLock();
      Promise.resolve(studio.close()).finally(() => process.exit(0));
    };
    for (const sig of ['SIGINT', 'SIGTERM', 'SIGHUP']) process.on(sig, shutdown);
    process.stderr.write(`oe-studio: workspace ${studio.ws.root}\n  open ${url}\n  (agents: oe-studio mcp ${studio.ws.root})\n`);
  }).catch((e) => die(e.code === 'EADDRINUSE' ? `port ${port} is in use (try --port 0)` : e.message, 2));
} else if (cmd === 'mcp') {
  const pos = [];
  for (const a of rest) {
    if (a.startsWith('-')) die(`unknown option ${a}\n${USAGE}`, 2);
    else pos.push(a);
  }
  if (pos.length > 1) die(USAGE, 2);
  const dir = path.resolve(pos[0] || '.');
  if (!fs.existsSync(dir) || !fs.statSync(dir).isDirectory()) die(`${dir} is not a directory`, 2);
  serveStdio(dir);
} else if (cmd === 'test') {
  let update = false;
  let allDir = null;
  let target;
  const pos = [];
  for (let i = 0; i < rest.length; i++) {
    const a = rest[i];
    if (a === '--update') update = true;
    else if (a === '--all') allDir = needVal(rest, i++, a);
    else if (a === '--target') {
      target = needVal(rest, i++, a);
      if (target !== 'native' && target !== 'lvgl') die('--target is native or lvgl', 2);
    } else if (a.startsWith('-')) die(`unknown option ${a}\n${USAGE}`, 2);
    else pos.push(a);
  }
  let files = [];
  if (allDir !== null) {
    try { files = findChecks(path.resolve(allDir)); } catch (e) { die(`cannot read ${allDir}: ${e.message}`, 2); }
  }
  files.push(...pos.map((x) => path.resolve(x)));
  if (!files.length) die(allDir !== null ? 'no *.check.xml files found' : USAGE, 2);
  (async () => {
    let failed = 0;
    for (const f of files) {
      const rel = path.relative(process.cwd(), f);
      const { check, diags } = loadCheck(f);
      if (diags.length) process.stderr.write(`${formatDiags(diags.map((d) => ({ ...d, file: path.relative(process.cwd(), d.file) })))}\n`);
      if (!check) { failed++; process.stdout.write(`✖ ${rel}: invalid\n`); continue; }
      const t0 = Date.now();
      const r = await runCheck(check, { update, target });
      if (!r.passed) failed++;
      process.stdout.write(`${r.passed ? '✔' : '✖'} ${check.name} (${rel}, ${Date.now() - t0} ms)\n`);
      for (const x of r.results) if (!x.ok || (x.op === 'snapshot' && x.msg)) process.stdout.write(`    ${x.ok ? ' ' : '✖'} ${rel}:${x.line}:${x.col} <${x.op}> ${x.msg}\n`);
    }
    process.stdout.write(`${files.length - failed}/${files.length} checks passed\n`);
    process.exit(failed ? 1 : 0);
  })().catch((e) => die(e.message, 3));
} else if (cmd === 'compare') {
  const opt = { tolerance: 0, threshold: 8, diff: null };
  const pos = [];
  for (let i = 0; i < rest.length; i++) {
    const a = rest[i];
    if (a === '--tolerance') {
      const raw = String(needVal(rest, i++, a)).replace(/%$/, '');
      opt.tolerance = Number(raw) / 100;
      if (raw.trim() === '' || !Number.isFinite(opt.tolerance) || opt.tolerance < 0 || opt.tolerance > 1) die('--tolerance takes 0..100%', 2);
    } else if (a === '--threshold') {
      const raw = needVal(rest, i++, a);
      opt.threshold = Number(raw);
      if (raw.trim() === '' || !Number.isFinite(opt.threshold) || opt.threshold < 0 || opt.threshold > 255) die('--threshold takes 0..255', 2);
    } else if (a === '--diff') opt.diff = needVal(rest, i++, a);
    else if (a.startsWith('-')) die(`unknown option ${a}\n${USAGE}`, 2);
    else pos.push(a);
  }
  if (pos.length !== 2) die(USAGE, 2);
  let a, b;
  try { a = decodePng(fs.readFileSync(pos[0])); b = decodePng(fs.readFileSync(pos[1])); } catch (e) { die(e.message, 2); }
  if (a.w !== b.w || a.h !== b.h) { process.stdout.write(`sizes differ: ${a.w}×${a.h} vs ${b.w}×${b.h}\n`); process.exit(1); }
  const c = compareRgba(a.rgba, b.rgba, a.w, a.h, opt.threshold);
  if (opt.diff) fs.writeFileSync(opt.diff, c.diffPng);
  const same = c.fraction <= opt.tolerance;
  process.stdout.write(`${c.differing} of ${c.total} pixels differ (${(c.fraction * 100).toFixed(3)}%)${same ? '' : `, over ${(opt.tolerance * 100).toFixed(3)}%`}\n`);
  process.exit(same ? 0 : 1);
} else if (cmd === 'schema') {
  let markdown = false;
  let updateDoc = null;
  for (let i = 0; i < rest.length; i++) {
    const a = rest[i];
    if (a === '--markdown') markdown = true;
    else if (a === '--update-doc') {
      if (i + 1 >= rest.length || rest[i + 1] === '' || rest[i + 1].startsWith('-')) die('usage: oe-studio schema --update-doc <docs/OE_XML.md>', 2);
      updateDoc = rest[++i];
    } else if (a.startsWith('-')) die(`unknown option ${a}\n${USAGE}`, 2);
    else die(USAGE, 2);
  }
  if (markdown && updateDoc !== null) die(USAGE, 2);
  if (updateDoc !== null) {
    let doc;
    try { doc = fs.readFileSync(updateDoc, 'utf8'); } catch (e) { die(`cannot read ${updateDoc}: ${e.message}`, 2); }
    const re = /<!-- schema:begin -->[\s\S]*<!-- schema:end -->/;
    if (!re.test(doc)) die(`${updateDoc} has no <!-- schema:begin --> / <!-- schema:end --> markers`, 2);
    try {
      fs.writeFileSync(updateDoc, doc.replace(re, () => `<!-- schema:begin -->\n${schemaMarkdown().trimEnd()}\n<!-- schema:end -->`));
    } catch (e) { die(`cannot write ${updateDoc}: ${e.message}`, 2); }
  } else if (markdown) process.stdout.write(`${schemaMarkdown()}\n`);
  else process.stdout.write(`${JSON.stringify(describe(), null, 2)}\n`);
} else {
  die(USAGE, 2);
}
