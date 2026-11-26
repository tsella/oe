#!/usr/bin/env node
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

const USAGE = `usage:
  oe-studio validate <project.xml> [--json]
  oe-studio generate <project.xml> [--out <dir>]   (default: <project dir>/gen)
  oe-studio preview <project.xml> [--page <name>] [--lang <code>] [--ms <n>] [--set var=value]... --out <file.png> [--rects <file.json>]
  oe-studio serve [<workspace dir>] [--port <n>]   (default: the current directory, port 4466)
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
  const { diags } = analyze(src, { file: args[0], dir: path.dirname(file) });
  if (flags.has('--json')) process.stdout.write(`${JSON.stringify(diags, null, 2)}\n`);
  else if (diags.length) process.stderr.write(`${formatDiags(diags)}\n`);
  const errs = diags.filter((d) => d.level === 'error').length;
  const warns = diags.length - errs;
  if (!flags.has('--json')) process.stderr.write(`${args[0]}: ${errs} error(s), ${warns} warning(s)\n`);
  process.exit(hasErrors(diags) ? 1 : 0);
} else if (cmd === 'generate') {
  const outIdx = rest.indexOf('--out');
  const pos = rest.filter((x, i) => !x.startsWith('--') && rest[i - 1] !== '--out');
  if (pos.length !== 1 || (outIdx >= 0 && !rest[outIdx + 1])) die(USAGE);
  const file = path.resolve(pos[0]);
  let src;
  try { src = fs.readFileSync(file, 'utf8'); } catch (e) { die(`cannot read ${pos[0]}: ${e.message}`); }
  const { model, diags } = analyze(src, { file: pos[0], dir: path.dirname(file) });
  if (diags.length) process.stderr.write(`${formatDiags(diags)}\n`);
  if (hasErrors(diags)) process.exit(1);
  const out = path.resolve(outIdx >= 0 ? rest[outIdx + 1] : path.join(path.dirname(file), 'gen'));
  fs.mkdirSync(out, { recursive: true });
  const r = generate(model);
  for (const [name, text] of Object.entries(r.files)) fs.writeFileSync(path.join(out, name), text);
  const ev = path.join(out, `${model.name}_events.c`);
  const existing = fs.existsSync(ev) ? fs.readFileSync(ev, 'utf8') : null;
  if (r.stubs.length || existing !== null) {
    const next = eventsStubs(model.name, r.stubs, existing);
    if (next !== existing) fs.writeFileSync(ev, next);
  }
  const s = r.stats;
  process.stderr.write(`${pos[0]} -> ${path.relative(process.cwd(), out) || '.'}: ${Object.keys(r.files).join(', ')}${r.stubs.length ? `, ${model.name}_events.c` : ''} (${s.objects} objects, ${s.styles} styles, ${s.observers} observers, ${s.handlers} handlers)\n`);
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
    else if (a.startsWith('--')) die(`unknown option ${a}\n${USAGE}`);
    else pos.push(a);
  }
  if (pos.length !== 1 || !out) die(USAGE);
  const file = path.resolve(pos[0]);
  let src;
  try { src = fs.readFileSync(file, 'utf8'); } catch (e) { die(`cannot read ${pos[0]}: ${e.message}`); }
  const { model, diags } = analyze(src, { file: pos[0], dir: path.dirname(file) });
  if (diags.length) process.stderr.write(`${formatDiags(diags)}\n`);
  if (hasErrors(diags)) process.exit(1);
  const t0 = Date.now();
  preview(model, opt).then((r) => {
    fs.writeFileSync(out, r.png);
    if (rects) fs.writeFileSync(rects, `${JSON.stringify(r.rects, null, 1)}\n`);
    process.stderr.write(`${out}: page ${r.page}, ${r.w}×${r.h}, ${r.rects.length} objects, pool ${r.pool.used}/${r.pool.max} (${Date.now() - t0} ms)\n`);
    if (r.pool.full) process.stderr.write(`warning: the object pool is full; some widgets were not created (raise CONFIG_OE_UI_MAX_OBJECTS)\n`);
  }).catch((e) => die(e.message, 3));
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
