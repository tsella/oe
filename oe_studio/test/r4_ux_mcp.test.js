// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Round 4 UX & MCP upgrade tests (S85–S92).
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn, spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { analyze } from '../lib/analyze.js';
import { Workspace } from '../lib/workspace.js';
import { createStudioServer, lockFile } from '../lib/server.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const CLI = path.join(here, '../bin/oe-studio.js');
const haveClang = spawnSync('clang++', ['--version']).status === 0;

const RICH_XML = `<?xml version="1.0" encoding="UTF-8"?>
<oe-project name="demo" version="1" start="home">
  <panel w="466" h="466" shape="round"/>
  <theme>
    <value name="accent" type="color" v="#36d1dc"/>
    <value name="pad" type="int" v="12"/>
    <state-var name="vol" type="int" v="40" min="0" max="100"/>
    <state-var name="dnd" type="bool" v="false"/>
    <look name="pill" bg="#1E293B" bg.pressed="$accent" radius="20"/>
    <look name="unused" bg="#111111"/>
  </theme>
  <strings langs="en he">
    <s id="title" en="Home" he="בית"/>
    <s id="settings" en="Settings" he="הגדרות"/>
  </strings>
  <motion name="intro" repeat="1" reverse="false">
    <step target="title_lbl" prop="y" from="20" to="60" ms="300" delay="50" ease="ease-out"/>
    <step target="go_btn" prop="y" from="300" to="240" ms="400" delay="100" ease="ease-in-out"/>
  </motion>
  <part-def name="card">
    <input name="tint" type="color" default="#223344"/>
    <input name="label" type="string" default="Card"/>
    <flavor name="highlight" bg="#36D1DC"/>
    <build base="box" w="160" h="80" bg="$tint">
      <hole/>
    </build>
  </part-def>
  <msgbox name="ask" title="Confirm" text="Proceed?">
    <msgbox-button text="OK"><on tap="close:ask"/></msgbox-button>
  </msgbox>
  <page name="home" keep="true">
    <label id="title_lbl" x="center" y="60" text="@title" text-color="$accent" font="28"/>
    <button id="go_btn" x="center" y="240" w="180" h="64" look="pill" text="@settings">
      <on tap="go:settings"/>
    </button>
    <switch id="dnd_sw" x="center" y="150" w="80" h="44" link="dnd"/>
    <use part="card" flavor="highlight" x="center" y="330">
      <label text="Inside"/>
    </use>
  </page>
  <page name="settings">
    <label id="set_lbl" x="center" y="80" text="@settings" font="28"/>
    <button id="back_btn" x="center" y="220" w="160" h="60" look="pill" text="Back">
      <on tap="back"/>
    </button>
  </page>
</oe-project>
`;

function makeWorkspace() {
  const dir = fs.mkdtempSync(path.join(fs.realpathSync(os.tmpdir()), 'oe-r4-'));
  fs.mkdirSync(path.join(dir, 'demo'));
  fs.writeFileSync(path.join(dir, 'demo', 'demo.xml'), RICH_XML);
  return dir;
}

function mcpClient(dir) {
  const p = spawn(process.execPath, [CLI, 'mcp', dir], { stdio: ['pipe', 'pipe', 'pipe'] });
  let buf = '';
  const waiting = new Map();
  p.stdout.setEncoding('utf8');
  p.stdout.on('data', (d) => {
    buf += d;
    let nl;
    while ((nl = buf.indexOf('\n')) >= 0) {
      const m = JSON.parse(buf.slice(0, nl));
      buf = buf.slice(nl + 1);
      if (waiting.has(m.id)) { waiting.get(m.id)(m); waiting.delete(m.id); }
    }
  });
  let id = 0;
  return {
    request(method, params) {
      const mid = ++id;
      p.stdin.write(`${JSON.stringify({ jsonrpc: '2.0', id: mid, method, params })}\n`);
      return new Promise((resolve, reject) => {
        const t = setTimeout(() => reject(new Error(`timeout: ${method}`)), 120000);
        waiting.set(mid, (m) => { clearTimeout(t); resolve(m); });
      });
    },
    async call(name, args) {
      const m = await this.request('tools/call', { name, arguments: args });
      return m.result;
    },
    close: () => p.kill(),
  };
}

test('S85 analyze: smart unknown-attr hints list valid attributes and suggestions', () => {
  const arc = analyze('<oe-project name="t"><page name="p"><arc start="0"/></page></oe-project>').diags[0];
  assert.equal(arc.code, 'unknown-attr');
  assert.match(arc.msg, /<arc> has no attribute 'start'/);
  assert.match(arc.msg, /valid:.*min.*max.*value.*bg-start.*bg-end/);

  const near = analyze('<oe-project name="t"><page name="p"><label textalign="center"/></page></oe-project>').diags[0];
  assert.equal(near.code, 'unknown-attr');
  assert.match(near.msg, /did you mean 'text-align'/);
  assert.match(near.msg, /valid:.*text/);

  const sub = analyze('<oe-project name="t"><page name="p"><scale><needle foo="1"/></scale></page></oe-project>').diags[0];
  assert.equal(sub.code, 'unknown-attr');
  assert.match(sub.msg, /<needle> has no attribute 'foo'/);
  assert.match(sub.msg, /valid:/);
});

test('S86 workspace: rich state() metadata for tokens, looks, parts, motions, strings, tests', () => {
  const dir = makeWorkspace();
  try {
    const ws = new Workspace(dir);
    ws.writeTest('demo/demo.xml', {
      name: 'smoke',
      xml: '<oe-check project="../demo.xml" name="smoke"><expect page="home"/></oe-check>',
    });
    const st = ws.get('demo/demo.xml');

    assert.deepEqual(st.tokens, [
      { name: 'accent', type: 'color', value: '#36D1DC', path: '1/0' },
      { name: 'pad', type: 'int', value: 12, path: '1/1' },
    ]);

    const pill = st.looks.find((l) => l.name === 'pill');
    const unused = st.looks.find((l) => l.name === 'unused');
    assert.ok(pill && unused);
    assert.equal(pill.uses, 2);
    assert.equal(pill.path, '1/4');
    assert.equal(unused.uses, 0);
    assert.ok(pill.props.some((p) => p.prop === 'bg' && p.value === '#1E293B'));

    assert.equal(st.parts.length, 1);
    assert.deepEqual(st.parts[0], {
      name: 'card',
      inputs: [
        { name: 'tint', type: 'color', def: '#223344' },
        { name: 'label', type: 'string', def: 'Card' },
      ],
      flavors: ['highlight'],
      hasHole: true,
      path: '4',
    });

    assert.equal(st.motions.length, 1);
    assert.equal(st.motions[0].name, 'intro');
    assert.equal(st.motions[0].totalMs, 500);
    assert.equal(st.motions[0].steps.length, 2);
    assert.equal(st.motions[0].path, '3');

    assert.deepEqual(st.strings, {
      langs: ['en', 'he'],
      rows: [
        { id: 'title', vals: { en: 'Home', he: 'בית' }, path: '2/0' },
        { id: 'settings', vals: { en: 'Settings', he: 'הגדרות' }, path: '2/1' },
      ],
    });

    assert.deepEqual(st.tests, [{ name: 'smoke', file: 'demo/tests/smoke.check.xml' }]);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test('S87 workspace: undo/redo cleanly resets dirty when returning to savedText', () => {
  const dir = makeWorkspace();
  try {
    const ws = new Workspace(dir);
    const s0 = ws.get('demo/demo.xml');
    assert.equal(s0.dirty, false);

    const s1 = ws.edit('demo/demo.xml', [{ op: 'set', node: '1/0', attr: 'v', value: '#FF00AA' }]);
    assert.equal(s1.dirty, true);

    const s2 = ws.undo('demo/demo.xml');
    assert.equal(s2.dirty, false, 'undoing back to savedText clears dirty');

    const s3 = ws.redo('demo/demo.xml');
    assert.equal(s3.dirty, true, 'redoing away from savedText sets dirty');

    const s4 = ws.save('demo/demo.xml', { message: 'save accent' });
    assert.equal(s4.dirty, false);

    const s5 = ws.undo('demo/demo.xml');
    assert.equal(s5.dirty, true, 'undoing past saved version marks dirty');

    const s6 = ws.redo('demo/demo.xml');
    assert.equal(s6.dirty, false, 'redoing back to saved version clears dirty');
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test('S88 workspace: interact handles tap hit-testing, toggle, inc/dec/set, go/back, lang, play', { skip: !haveClang && 'clang++ not installed' }, async () => {
  const dir = makeWorkspace();
  try {
    const ws = new Workspace(dir);
    // Tap the switch (center is x=233, y=150+22=172)
    const rSw = await ws.interact('demo/demo.xml', { x: 233, y: 172 });
    assert.equal(rSw.hitId, 'dnd_sw');
    assert.equal(rSw.set.dnd, true);
    assert.deepEqual(rSw.triggered, ['toggle:dnd']);
    assert.equal(Buffer.from(rSw.png, 'base64').subarray(1, 4).toString(), 'PNG');

    // Tap the go_btn (x=center, y=240, w=180, h=64 -> center 233, 272)
    const rGo = await ws.interact('demo/demo.xml', { page: 'home', set: rSw.set, x: 233, y: 272 });
    assert.equal(rGo.hitId, 'go_btn');
    assert.equal(rGo.page, 'settings');
    assert.deepEqual(rGo.history, ['home']);
    assert.deepEqual(rGo.triggered, ['go:settings']);

    // Back action pops history
    const rBack = await ws.interact('demo/demo.xml', { page: rGo.page, history: rGo.history, set: rGo.set, action: 'back' });
    assert.equal(rBack.page, 'home');
    assert.deepEqual(rBack.history, []);
    assert.deepEqual(rBack.triggered, ['back']);

    // Chained explicit actions: inc, dec, set, lang, play, show, close
    const rAct = await ws.interact('demo/demo.xml', {
      page: 'home',
      action: 'inc:vol=15; dec:vol=5; set:vol=vol + 2; lang:he; play:intro; show:ask; close:ask',
    });
    assert.equal(rAct.set.vol, 52);
    assert.equal(rAct.lang, 'he');
    assert.equal(rAct.motion, 'intro');
    assert.deepEqual(rAct.triggered, ['inc:vol=15', 'dec:vol=5', 'set:vol=52', 'lang:he', 'play:intro', 'show:ask', 'close:ask']);

    // Slider click & drag updates linked state-var; drag ignores switches/buttons
    ws.setText('demo/demo.xml', `<?xml version="1.0" encoding="UTF-8"?>
<oe-project name="ctrl" version="1" start="main">
  <panel w="466" h="466" shape="round"/>
  <theme>
    <state-var name="vol" type="int" v="20" min="0" max="100"/>
    <state-var name="muted" type="bool" v="false"/>
  </theme>
  <page name="main" bg="#111">
    <slider id="vol_sl" x="133" y="200" w="200" h="26" min="0" max="100" link="vol"/>
    <switch id="mute_sw" x="200" y="280" w="66" h="36" link="muted"/>
  </page>
</oe-project>
`);
    const rSl = await ws.interact('demo/demo.xml', { page: 'main', x: 283, y: 213 });
    assert.equal(rSl.hitId, 'vol_sl');
    assert.equal(rSl.set.vol, 75);
    assert.deepEqual(rSl.triggered, ['set:vol=75']);

    const rSlDrag = await ws.interact('demo/demo.xml', { page: 'main', set: rSl.set, x: 183, y: 213, drag: true });
    assert.equal(rSlDrag.hitId, 'vol_sl');
    assert.equal(rSlDrag.set.vol, 25);

    const rSwDrag = await ws.interact('demo/demo.xml', { page: 'main', set: rSlDrag.set, x: 233, y: 298, drag: true });
    assert.equal(rSwDrag.hitId, null, 'dragging over a switch does not re-toggle it');
    assert.equal(rSwDrag.set.muted, undefined);

    // Dropdown with options array cycles cleanly + studio-version newer warning + jumpHistory
    ws.setText('demo/demo.xml', `<?xml version="1.0" encoding="UTF-8"?>
<oe-project name="ctrl" version="1" studio-version="9.9.0" start="main">
  <panel w="466" h="466" shape="round"/>
  <theme>
    <state-var name="mode" type="int" v="0" min="0" max="2"/>
  </theme>
  <page name="main" bg="#111">
    <dropdown id="mode_dd" x="133" y="200" w="200" h="40" options="Eco|Auto|Turbo" link="mode"/>
  </page>
</oe-project>
`);
    const stWarn = ws.get('demo/demo.xml');
    assert.ok(stWarn.diags.some((d) => d.level === 'warning' && d.code === 'studio-version'), 'newer studio-version emits compatibility warning');
    const rDd = await ws.interact('demo/demo.xml', { page: 'main', x: 233, y: 220 });
    assert.equal(rDd.hitId, 'mode_dd');
    assert.equal(rDd.set.mode, 1);

    // jumpHistory jumps cleanly across action stack
    const stJ = ws.jumpHistory('demo/demo.xml', 0);
    assert.equal(stJ.canUndo, false);
    assert.equal(stJ.canRedo, true);
    assert.equal(stJ.actions[0].current, true);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test('S89 workspace: writeTest validation/confinement, listTests, and deleteProject', () => {
  const dir = makeWorkspace();
  const outside = fs.mkdtempSync(path.join(fs.realpathSync(os.tmpdir()), 'oe-r4-out-'));
  try {
    const ws = new Workspace(dir);
    assert.deepEqual(ws.listTests('demo/demo.xml'), { tests: [] });

    // Reject bad name
    assert.throws(() => ws.writeTest('demo/demo.xml', { name: '../escape', xml: '<oe-check/>' }), /test name/);
    // Reject invalid check XML (missing widget id)
    assert.throws(() => ws.writeTest('demo/demo.xml', {
      name: 'bad',
      xml: '<oe-check project="../demo.xml"><tap on="does_not_exist"/></oe-check>',
    }), /invalid test check/);
    assert.equal(fs.existsSync(path.join(dir, 'demo', 'tests', 'bad.check.xml')), false);

    // Valid writeTest
    const w = ws.writeTest('demo/demo.xml', {
      name: 'nav_check',
      xml: '<oe-check project="../demo.xml" name="nav_check"><tap on="go_btn"/><expect page="settings"/></oe-check>',
    });
    assert.equal(w.file, 'demo/tests/nav_check.check.xml');
    const listed = ws.listTests('demo/demo.xml');
    assert.equal(listed.tests.length, 1);
    assert.equal(listed.tests[0].name, 'nav_check');
    assert.match(listed.tests[0].text, /tap on="go_btn"/);

    // Symlink confinement on tests dir
    fs.mkdirSync(path.join(dir, 'p2'));
    fs.writeFileSync(path.join(dir, 'p2', 'p2.xml'), RICH_XML);
    fs.symlinkSync(outside, path.join(dir, 'p2', 'tests'));
    assert.throws(() => ws.writeTest('p2/p2.xml', {
      name: 'esc',
      xml: '<oe-check project="../p2.xml"><expect page="home"/></oe-check>',
    }), /outside the workspace/);

    // deleteProject
    const events = [];
    ws.on('change', (ev) => events.push(ev));
    const del = ws.deleteProject('p2/p2.xml');
    assert.deepEqual(del, { deleted: 'p2/p2.xml' });
    assert.equal(fs.existsSync(path.join(dir, 'p2', 'p2.xml')), false);
    assert.ok(events.some((e) => e.why === 'delete' && e.path === 'p2/p2.xml'));
    assert.throws(() => ws.deleteProject('../../etc/passwd.xml'));
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
    fs.rmSync(outside, { recursive: true, force: true });
  }
});

test('S90 mcp (local): inspect_tree, write_test, list_tests, export_code, preview ms, interact, delete_project', { skip: !haveClang && 'clang++ not installed' }, async () => {
  const dir = makeWorkspace();
  const c = mcpClient(dir);
  const json = (r) => JSON.parse(r.content[0].text);
  try {
    await c.request('initialize', {});
    const list = await c.request('tools/list');
    const names = list.result.tools.map((t) => t.name);
    for (const n of ['inspect_tree', 'interact', 'list_tests', 'write_test', 'export_code', 'delete_project']) {
      assert.ok(names.includes(n), `missing tool ${n}`);
    }

    const tree = json(await c.call('inspect_tree', { path: 'demo/demo.xml' }));
    assert.equal('text' in tree, false, 'inspect_tree omits raw XML');
    assert.ok(tree.outline && tree.tokens.length === 2 && tree.looks.length === 2 && tree.parts.length === 1 && tree.motions.length === 1);

    const wt = json(await c.call('write_test', {
      path: 'demo/demo.xml',
      name: 'mcp_smoke',
      xml: '<oe-check project="../demo.xml"><expect page="home"/></oe-check>',
    }));
    assert.equal(wt.name, 'mcp_smoke');
    const lt = json(await c.call('list_tests', { path: 'demo/demo.xml' }));
    assert.equal(lt.tests.length, 1);

    const exp = json(await c.call('export_code', { path: 'demo/demo.xml' }));
    assert.ok(exp.files['demo_gen.c'] && exp.files['demo_gen.h']);

    const prev = await c.call('preview', { path: 'demo/demo.xml', page: 'home', ms: 250 });
    assert.equal(prev.content[0].type, 'image');
    assert.equal(Buffer.from(prev.content[0].data, 'base64').subarray(1, 4).toString(), 'PNG');

    const inter = await c.call('interact', { path: 'demo/demo.xml', action: 'toggle:dnd; go:settings' });
    assert.equal(inter.content[0].type, 'image');
    const meta = JSON.parse(inter.content[1].text);
    assert.equal(meta.page, 'settings');
    assert.equal(meta.set.dnd, true);

    const del = json(await c.call('delete_project', { path: 'demo/demo.xml' }));
    assert.deepEqual(del, { deleted: 'demo/demo.xml' });
  } finally {
    c.close();
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test('S91 mcp (httpBackend) & server routes: /api/tests, /api/interact, /api/delete, inspect_tree, export_code', { skip: !haveClang && 'clang++ not installed' }, async () => {
  const dir = makeWorkspace();
  const studio = createStudioServer({ dir, port: 0, quiet: true });
  const { port } = await studio.listen();
  fs.mkdirSync(path.dirname(lockFile(studio.ws.root)), { recursive: true });
  fs.writeFileSync(lockFile(studio.ws.root), JSON.stringify({ url: `http://127.0.0.1:${port}`, token: studio.token, pid: process.pid }), { mode: 0o600 });
  const c = mcpClient(dir);
  const json = (r) => JSON.parse(r.content[0].text);
  try {
    await c.request('initialize', {});
    const tree = json(await c.call('inspect_tree', { path: 'demo/demo.xml' }));
    assert.equal('text' in tree, false);
    assert.ok(tree.outline && tree.tokens.length === 2);

    const wt = json(await c.call('write_test', {
      path: 'demo/demo.xml',
      name: 'http_check',
      xml: '<oe-check project="../demo.xml"><expect page="home"/></oe-check>',
    }));
    assert.equal(wt.file, 'demo/tests/http_check.check.xml');
    assert.equal(json(await c.call('list_tests', { path: 'demo/demo.xml' })).tests.length, 1);

    const exp = json(await c.call('export_code', { path: 'demo/demo.xml' }));
    assert.ok(exp.files['demo_gen.c']);

    const prev = await c.call('preview', { path: 'demo/demo.xml', ms: 100 });
    assert.equal(prev.content[0].type, 'image');

    const inter = await c.call('interact', { path: 'demo/demo.xml', action: 'inc:vol=10' });
    assert.equal(inter.content[0].type, 'image');
    assert.equal(JSON.parse(inter.content[1].text).set.vol, 50);

    const del = json(await c.call('delete_project', { path: 'demo/demo.xml' }));
    assert.deepEqual(del, { deleted: 'demo/demo.xml' });
  } finally {
    c.close();
    await studio.close();
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test('S96 settings: developer identity, XML metadata stamping, revision tracking & /api/settings', async () => {
  const dir = makeWorkspace();
  const studio = createStudioServer({ dir, port: 0, quiet: true });
  const { port } = await studio.listen();
  const req = async (method, p, body) => {
    const res = await fetch(`http://127.0.0.1:${port}${p}`, {
      method,
      headers: { Authorization: `Bearer ${studio.token}`, ...(body ? { 'Content-Type': 'application/json' } : {}) },
      body: body ? JSON.stringify(body) : undefined,
    });
    assert.equal(res.status, 200, `${method} ${p} failed`);
    return res.json();
  };
  try {
    const s0 = await req('GET', '/api/settings');
    assert.equal(s0.settings.authorName, '');
    assert.equal(s0.settings.trackRevisions, true);
    assert.equal(s0.settings.stampXmlMetadata, true);
    assert.equal(s0.revisions.length, 1);
    assert.equal(s0.revisions[0].path, 'demo/demo.xml');

    const s1 = await req('POST', '/api/settings', {
      authorName: 'Ada Lovelace',
      authorEmail: 'ada@example.com',
      trackRevisions: true,
      stampXmlMetadata: true,
    });
    assert.equal(s1.settings.authorName, 'Ada Lovelace');
    assert.equal(s1.settings.authorEmail, 'ada@example.com');

    // Save stamps author, updated-by, updated-at on XML and records author in history
    const saved = await req('POST', '/api/save', { path: 'demo/demo.xml', message: 'initial identity test', baseVersion: 1 });
    assert.equal(saved.version, 2);
    assert.equal(saved.author, 'Ada Lovelace <ada@example.com>');
    assert.equal(saved.updatedBy, 'Ada Lovelace <ada@example.com>');
    assert.ok(saved.updatedAt);
    assert.equal(saved.diags.filter((d) => d.level === 'error').length, 0);

    const hist = await req('GET', '/api/history?path=demo/demo.xml');
    assert.equal(hist.history.length, 1);
    assert.equal(hist.history[0].author, 'Ada Lovelace');
    assert.equal(hist.history[0].email, 'ada@example.com');
    assert.ok(hist.history[0].studioVersion);

    const s2 = await req('GET', '/api/settings');
    assert.equal(s2.revisions[0].version, 2);
    assert.equal(s2.revisions[0].historyCount, 1);
    assert.equal(s2.revisions[0].lastAuthor, 'Ada Lovelace <ada@example.com>');

    // Disabling trackRevisions saves XML without creating a new .oe-history snapshot
    await req('POST', '/api/settings', { trackRevisions: false });
    const savedNoTrack = await req('POST', '/api/save', { path: 'demo/demo.xml', message: 'no track', baseVersion: 2 });
    assert.equal(savedNoTrack.version, 2);
    const hist2 = await req('GET', '/api/history?path=demo/demo.xml');
    assert.equal(hist2.history.length, 1);
  } finally {
    await studio.close();
    fs.rmSync(dir, { recursive: true, force: true });
  }
});
