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
import { analyze, formatDiags, hasErrors } from '../lib/analyze.js';
import { describe } from '../lib/schema.js';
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
  oe-studio schema [--markdown | --update-doc <docs/OE_XML.md>]`;

function die(msg, code = 2) {
  process.stderr.write(`${msg}\n`);
  process.exit(code);
}

const [cmd, ...rest] = process.argv.slice(2);
const flags = new Set(rest.filter((a) => a.startsWith('--')));
const args = rest.filter((a) => !a.startsWith('--'));

if (cmd === 'validate') {
  if (args.length !== 1) die(USAGE);
  const file = path.resolve(args[0]);
  let src;
  try { src = fs.readFileSync(file, 'utf8'); } catch (e) { die(`cannot read ${args[0]}: ${e.message}`); }
  const { diags } = analyze(src, { file: args[0], dir: path.dirname(file), root: process.cwd() });
  if (flags.has('--json')) process.stdout.write(`${JSON.stringify(diags, null, 2)}\n`);
  else if (diags.length) process.stderr.write(`${formatDiags(diags)}\n`);
  const errs = diags.filter((d) => d.level === 'error').length;
  const warns = diags.length - errs;
  if (!flags.has('--json')) process.stderr.write(`${args[0]}: ${errs} error(s), ${warns} warning(s)\n`);
  process.exit(hasErrors(diags) ? 1 : 0);
} else if (cmd === 'generate') {
  const outIdx = rest.indexOf('--out');
  const pos = rest.filter((x, i) => !x.startsWith('--') && rest[i - 1] !== '--out' && rest[i - 1] !== '--target');
  if (pos.length !== 1 || (outIdx >= 0 && !rest[outIdx + 1])) die(USAGE);
  const file = path.resolve(pos[0]);
  let src;
  try { src = fs.readFileSync(file, 'utf8'); } catch (e) { die(`cannot read ${pos[0]}: ${e.message}`); }
  const { model, diags } = analyze(src, { file: pos[0], dir: path.dirname(file), root: process.cwd() });
  if (diags.length) process.stderr.write(`${formatDiags(diags)}\n`);
  if (hasErrors(diags)) process.exit(1);
  const out = path.resolve(outIdx >= 0 ? rest[outIdx + 1] : path.join(path.dirname(file), 'gen'));
  fs.mkdirSync(out, { recursive: true });
  const tIdx = rest.indexOf('--target');
  let r;
  try { r = generate(model, { target: tIdx >= 0 ? rest[tIdx + 1] : undefined }); } catch (e) { die(e.message, 1); }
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
    const val = () => { if (i + 1 >= rest.length) die(`${a} needs a value`); return rest[++i]; };
    if (a === '--page') opt.page = val();
    else if (a === '--lang') opt.lang = val();
    else if (a === '--ms') opt.ms = Number(val());
    else if (a === '--set') { const kv = val(); const eq = kv.indexOf('='); if (eq < 1) die('--set takes var=value'); opt.set[kv.slice(0, eq)] = kv.slice(eq + 1); }
    else if (a === '--out') out = val();
    else if (a === '--rects') rects = val();
    else if (a === '--watch') opt.watch = true;
    else if (a === '--target') opt.target = val();
    else if (a.startsWith('--')) die(`unknown option ${a}\n${USAGE}`);
    else pos.push(a);
  }
  if (pos.length !== 1 || !out) die(USAGE);
  const file = path.resolve(pos[0]);
  let src;
  try { src = fs.readFileSync(file, 'utf8'); } catch (e) { die(`cannot read ${pos[0]}: ${e.message}`); }
  const render = (text) => {
    const { model, diags } = analyze(text, { file: pos[0], dir: path.dirname(file), root: process.cwd() });
    if (diags.length) process.stderr.write(`${formatDiags(diags)}\n`);
    if (hasErrors(diags)) return Promise.resolve(false);
    const t0 = Date.now();
    return preview(model, opt).then((r) => {
      fs.writeFileSync(out, r.png);
      if (rects) fs.writeFileSync(rects, `${JSON.stringify(r.rects, null, 1)}\n`);
      process.stderr.write(`${out}: page ${r.page}, ${r.w}×${r.h}, ${r.rects.length} objects, pool ${r.pool.used}/${r.pool.max} (${Date.now() - t0} ms)\n`);
      if (r.pool.full) process.stderr.write(`warning: the object pool is full; some widgets were not created (raise CONFIG_OE_UI_MAX_OBJECTS)\n`);
      return true;
    });
  };
  if (!opt.watch) {
    render(src).then((ok) => process.exit(ok ? 0 : 1)).catch((e) => die(e.message, 3));
  } else {
    // Re-render on every save of the project (debounced); errors are reported and the last image kept
    let timer = null, last = src;
    const again = () => {
      let text;
      try { text = fs.readFileSync(file, 'utf8'); } catch { return; }
      if (text === last) return;
      last = text;
      render(text).catch((e) => process.stderr.write(`${e.message}\n`));
    };
    render(src).catch((e) => process.stderr.write(`${e.message}\n`));
    fs.watch(path.dirname(file), (ev, name) => { if (name === path.basename(file)) { clearTimeout(timer); timer = setTimeout(again, 150); } });
    process.stderr.write(`watching ${pos[0]} (Ctrl-C to stop)\n`);
  }
} else if (cmd === 'serve') {
  let port = 4466;
  const pos = [];
  for (let i = 0; i < rest.length; i++) {
    if (rest[i] === '--port') { port = Number(rest[++i]); if (!Number.isInteger(port) || port < 0 || port > 65535) die('--port takes 0..65535'); } else if (rest[i].startsWith('--')) die(USAGE);
    else pos.push(rest[i]);
  }
  if (pos.length > 1) die(USAGE);
  let studio;
  const fixed = process.env.OE_STUDIO_TOKEN; // Scripts and dev setups may pin the token (16+ characters)
  if (fixed !== undefined && fixed.length < 16) die('OE_STUDIO_TOKEN must be at least 16 characters');
  try { studio = createStudioServer({ dir: path.resolve(pos[0] || '.'), port, ...(fixed ? { token: fixed } : {}) }); } catch (e) { die(e.message); }
  studio.listen().then(({ port: p, url }) => {
    const lock = lockFile(studio.ws.root);
    fs.mkdirSync(path.dirname(lock), { recursive: true, mode: 0o700 });
    fs.writeFileSync(lock, `${JSON.stringify({ url: `http://127.0.0.1:${p}`, token: studio.token, pid: process.pid })}\n`, { mode: 0o600 });
    fs.chmodSync(lock, 0o600);
    const cleanup = () => { try { if (JSON.parse(fs.readFileSync(lock, 'utf8')).pid === process.pid) fs.unlinkSync(lock); } catch { /* gone */ } };
    process.on('exit', cleanup);
    for (const sig of ['SIGINT', 'SIGTERM']) process.on(sig, () => { cleanup(); process.exit(0); });
    process.stderr.write(`oe-studio: workspace ${studio.ws.root}\n  open ${url}\n  (agents: oe-studio mcp ${studio.ws.root})\n`);
  }).catch((e) => die(e.code === 'EADDRINUSE' ? `port ${port} is in use (try --port 0)` : e.message));
} else if (cmd === 'mcp') {
  if (args.length > 1) die(USAGE);
  const dir = path.resolve(args[0] || '.');
  if (!fs.existsSync(dir) || !fs.statSync(dir).isDirectory()) die(`${dir} is not a directory`);
  serveStdio(dir);
} else if (cmd === 'test') {
  const update = flags.has('--update');
  let files = [];
  const allIdx = rest.indexOf('--all');
  if (allIdx >= 0) { const d = rest[allIdx + 1]; if (!d || d.startsWith('--')) die(USAGE); files = findChecks(path.resolve(d)); }
  const tgtIdx = rest.indexOf('--target');
  const target = tgtIdx >= 0 ? rest[tgtIdx + 1] : undefined;
  if (tgtIdx >= 0 && !['native', 'lvgl'].includes(target)) die('--target is native or lvgl');
  files.push(...rest.filter((x, i) => !x.startsWith('--') && rest[i - 1] !== '--all' && rest[i - 1] !== '--target').map((x) => path.resolve(x)));
  if (!files.length) die(allIdx >= 0 ? 'no *.check.xml files found' : USAGE);
  (async () => {
    let failed = 0, n = 0;
    for (const f of files) {
      const rel = path.relative(process.cwd(), f);
      const { check, diags } = loadCheck(f);
      if (diags.length) process.stderr.write(`${formatDiags(diags.map((d) => ({ ...d, file: path.relative(process.cwd(), d.file) })))}\n`);
      if (!check) { failed++; process.stdout.write(`✖ ${rel}: invalid\n`); continue; }
      const t0 = Date.now();
      const r = await runCheck(check, { update, target });
      n++;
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
    if (rest[i] === '--tolerance') opt.tolerance = Number(String(rest[++i]).replace('%', '')) / 100;
    else if (rest[i] === '--threshold') opt.threshold = Number(rest[++i]);
    else if (rest[i] === '--diff') opt.diff = rest[++i];
    else if (rest[i].startsWith('--')) die(USAGE);
    else pos.push(rest[i]);
  }
  if (pos.length !== 2 || !(opt.tolerance >= 0) || !(opt.threshold >= 0)) die(USAGE);
  let a, b;
  try { a = decodePng(fs.readFileSync(pos[0])); b = decodePng(fs.readFileSync(pos[1])); } catch (e) { die(e.message); }
  if (a.w !== b.w || a.h !== b.h) { process.stdout.write(`sizes differ: ${a.w}×${a.h} vs ${b.w}×${b.h}\n`); process.exit(1); }
  const c = compareRgba(a.rgba, b.rgba, a.w, a.h, opt.threshold);
  if (opt.diff) fs.writeFileSync(opt.diff, c.diffPng);
  const same = c.fraction <= opt.tolerance;
  process.stdout.write(`${c.differing} of ${c.total} pixels differ (${(c.fraction * 100).toFixed(3)}%)${same ? '' : `, over ${(opt.tolerance * 100).toFixed(3)}%`}\n`);
  process.exit(same ? 0 : 1);
} else if (cmd === 'schema') {
  if (flags.has('--update-doc')) {
    // Rewrite the generated section of docs/OE_XML.md (between the schema markers)
    if (args.length !== 1) die('usage: oe-studio schema --update-doc <docs/OE_XML.md>');
    const doc = fs.readFileSync(args[0], 'utf8');
    const re = /<!-- schema:begin -->[\s\S]*<!-- schema:end -->/;
    if (!re.test(doc)) die(`${args[0]} has no <!-- schema:begin --> / <!-- schema:end --> markers`);
    fs.writeFileSync(args[0], doc.replace(re, () => `<!-- schema:begin -->\n${schemaMarkdown().trimEnd()}\n<!-- schema:end -->`));
  } else if (flags.has('--markdown')) process.stdout.write(`${schemaMarkdown()}\n`);
  else process.stdout.write(`${JSON.stringify(describe(), null, 2)}\n`);
} else {
  die(USAGE);
}
