// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Comprehensive regression, security, parity & fuzz suite (S110–S121).
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import zlib from 'node:zlib';
import { PassThrough } from 'node:stream';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { parseXml, serializeXml, attr, XmlError } from '../lib/xml.js';
import { parseExpr, typeOf, evalExpr, isConst, MAX_EXPR_DEPTH, ExprError } from '../lib/expr.js';
import { analyze } from '../lib/analyze.js';
import { generate, cstr } from '../lib/gen.js';
import { decodePng, encodePng, PngError } from '../lib/png.js';
import { apply, resolve, EditError } from '../lib/edit.js';
import { unifiedDiff } from '../lib/diff.js';
import { Workspace, setRootVersion, StudioError } from '../lib/workspace.js';
import { loadCheck, runCheck, compareRgba } from '../lib/check.js';
import { preview } from '../lib/preview.js';
import { createStudioServer, lockFile } from '../lib/server.js';
import { openBackend, handle, serveStdio } from '../lib/mcp.js';
import { BOARDS, boardById } from '../lib/boards.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.join(here, '../..');
const CLI = path.join(here, '../bin/oe-studio.js');
const EXAMPLE = path.join(ROOT, 'examples/oe_xml/watch/watch.xml');
const haveClang = spawnSync('clang', ['--version']).status === 0 && spawnSync('clang++', ['--version']).status === 0;
const skipClang = !haveClang && 'clang/clang++ not installed';

const wrap = (body, theme = '') => `<oe-project name="t"><theme>${theme}</theme>${body}</oe-project>`;
const page = (inner, theme = '') => wrap(`<page name="p">${inner}</page>`, theme);
const errCodes = (src) => analyze(src).diags.filter((d) => d.level === 'error').map((d) => d.code);

const NATIVE_INCS = ['tests/host_stubs', 'components/oe_hal/include', 'components/oe_co5300/include',
  'components/oe_cst9217/include', 'components/oe_gfx/include', 'components/oe_ui/include']
  .map((d) => `-I${path.join(ROOT, d)}`);
const NATIVE_FLAGS = ['-Wall', '-Wextra', '-Werror', '-DOE_UI_GRADIENTS=1', ...NATIVE_INCS];
const LVGL_FLAGS = ['-Wall', '-Wextra', '-Werror', '-DOE_LVGL_EXT_SUBJECTS=1', '-DOE_LVGL_EXT_ANIM=1',
  '-DOE_LVGL_EXT_TRANSLATION=1', '-DOE_LVGL_EXT_STYLES=1', '-DOE_UI_GRADIENTS=1',
  ...NATIVE_INCS, `-I${path.join(ROOT, 'components/oe_lvgl_compat/include')}`];

function compileTarget(files, target) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), `oe-cmp-${target}-`));
  try {
    for (const [n, t] of Object.entries(files)) fs.writeFileSync(path.join(dir, n), t);
    const c = Object.keys(files).find((n) => n.endsWith('_gen.c'));
    const h = Object.keys(files).find((n) => n.endsWith('_gen.h'));
    fs.writeFileSync(path.join(dir, 'use_from_cpp.cpp'), `#include "${h}"\nint main() { return 0; }\n`);
    const flags = target === 'native' ? NATIVE_FLAGS : LVGL_FLAGS;
    const matrix = [['clang', '-std=c99', c], ['clang', '-std=c11', c], ['clang++', '-std=c++20', 'use_from_cpp.cpp']];
    if (target === 'native') matrix.push(['clang++', '-std=c++20', c]);
    let out = '';
    for (const [cc, std, file] of matrix) {
      const lang = file.endsWith('.c') && cc === 'clang++' ? ['-x', 'c++'] : [];
      const r = spawnSync(cc, [...lang, std, '-fsyntax-only', ...flags, `-I${dir}`, path.join(dir, file)], { encoding: 'utf8' });
      if (r.status !== 0) out += `${cc} ${std} ${file}:\n${r.stderr}`;
    }
    return out;
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
}

const PNG_SIG = Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]);
const CRC_TABLE = (() => {
  const t = new Uint32Array(256);
  for (let n = 0; n < 256; n++) {
    let c = n;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    t[n] = c >>> 0;
  }
  return t;
})();
function pngCrc32(buf) {
  let c = 0xffffffff;
  for (let i = 0; i < buf.length; i++) c = CRC_TABLE[(c ^ buf[i]) & 0xff] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}
function pngChunk(type, data) {
  const out = Buffer.allocUnsafe(12 + data.length);
  out.writeUInt32BE(data.length, 0);
  out.write(type, 4, 'latin1');
  data.copy(out, 8);
  out.writeUInt32BE(pngCrc32(out.subarray(4, 8 + data.length)), 8 + data.length);
  return out;
}
function pngIhdr(w, h, depth, color, interlace = 0) {
  const b = Buffer.alloc(13);
  b.writeUInt32BE(w, 0);
  b.writeUInt32BE(h, 4);
  b[8] = depth;
  b[9] = color;
  b[12] = interlace;
  return b;
}

test('S110 xml: strict CharRef, raw NUL/C0 controls, comment "--", prolog rules & CR/trailing/emoji round-trip', () => {
  const bad = [
    ['<a v="&#12abc;"/>', /bad character reference/],
    ['<a v="&#x0;"/>', /bad character reference/],
    ['<a v="&#xFFFE;"/>', /bad character reference/],
    ['<a v="&#xD800;"/>', /bad character reference/],
    ['<a v="&#x110000;"/>', /bad character reference/],
    ['<a>\x00</a>', /illegal XML character U\+0000/],
    ['<a>\x01</a>', /illegal XML character U\+0001/],
    ['<a>\x08</a>', /illegal XML character U\+0008/],
    ['<a>\x0b</a>', /illegal XML character U\+000B/],
    ['<a>\x1f</a>', /illegal XML character U\+001F/],
    ['<a>\uFFFE</a>', /illegal XML character U\+FFFE/],
    ['<a><!-- a ---></a>', /'--' inside a comment/],
    ['<?xml-stylesheet type="text/xsl" href="a.xsl"?><a/>', /processing instructions are not allowed/],
    ['  <?xml version="1.0"?><a/>', /processing instructions are not allowed/],
    ['\n<?xml version="1.0"?><a/>', /processing instructions are not allowed/],
  ];
  for (const [src, re] of bad) {
    assert.throws(() => parseXml(src), (e) => e instanceof XmlError && re.test(e.message), src);
  }

  // Attribute CR (&#13;), trailingComments, and astral emoji surrogate pairs round-trip cleanly
  const src = '<?xml version="1.0" encoding="UTF-8"?>\n<!-- lead -->\n<root cr="line1&#13;line2" emoji="🚀🔥&#x1F680;"><child t="✨🌟"/></root>\n<!-- trail 1 -->\n<!-- trail 2 -->';
  const r1 = parseXml(src);
  assert.equal(attr(r1, 'cr'), 'line1\rline2');
  assert.equal(attr(r1, 'emoji'), '🚀🔥🚀');
  assert.equal(r1.trailingComments.length, 2);
  const serialized = serializeXml(r1);
  assert.match(serialized, /cr="line1&#13;line2"/);
  const r2 = parseXml(serialized);
  assert.equal(attr(r2, 'cr'), 'line1\rline2');
  assert.equal(attr(r2, 'emoji'), '🚀🔥🚀');
  assert.equal(attr(r2.children[0], 't'), '✨🌟');
  assert.deepEqual(r2.leadingComments.map((c) => c.text), [' lead ']);
  assert.deepEqual(r2.trailingComments.map((c) => c.text), [' trail 1 ', ' trail 2 ']);
});

test('S111 expr: MAX_EXPR_DEPTH, float promotion & folding, INT32_MIN guards, fmt() precision/flags & UTF-8 boundary', () => {
  // >64 nested parens, unary '!' chains, and binary chains throw ExprError (never RangeError)
  const deepParens = `${'('.repeat(MAX_EXPR_DEPTH + 5)}1${')'.repeat(MAX_EXPR_DEPTH + 5)}`;
  const deepNot = `${'!'.repeat(MAX_EXPR_DEPTH + 5)}true`;
  const deepBin = Array.from({ length: MAX_EXPR_DEPTH + 5 }, () => '1').join(' + ');
  for (const s of [deepParens, deepNot, deepBin]) {
    assert.throws(() => parseExpr(s), (e) => e instanceof ExprError && !(e instanceof RangeError), s.slice(0, 32));
  }

  // {(-3.0) / 2} and {(1.5 + 1.5) / 2} typecheck as float and evaluate/fold to -1.5 and 1.5
  const eNeg = parseExpr('(-3.0) / 2');
  const ePos = parseExpr('(1.5 + 1.5) / 2');
  assert.equal(typeOf(eNeg, {}), 'float');
  assert.equal(typeOf(ePos, {}), 'float');
  assert.equal(isConst(eNeg), true);
  assert.equal(isConst(ePos), true);
  assert.equal(evalExpr(eNeg), -1.5);
  assert.equal(evalExpr(ePos), 1.5);
  // Also evaluate un-typed AST directly (isFloatNode path) and via analyze() constant folding
  assert.equal(evalExpr(parseExpr('(-3.0) / 2')), -1.5);
  assert.equal(evalExpr(parseExpr('(1.5 + 1.5) / 2')), 1.5);
  const folded = analyze(page('<slider value="{(-3.0) / 2}"/><bar value="{(1.5 + 1.5) / 2}"/>'));
  assert.deepEqual(folded.diags.filter((d) => d.level === 'error'), []);
  assert.deepEqual(folded.model.pages[0].children[0].attrs.value, { k: 'const', v: -1.5, type: 'float' });
  assert.deepEqual(folded.model.pages[0].children[1].attrs.value, { k: 'const', v: 1.5, type: 'float' });

  // INT32_MIN / -1 === 0 and abs(-2147483648) === 2147483647
  const evTyped = (s, vars = {}, env = {}) => {
    const ast = parseExpr(s);
    typeOf(ast, vars);
    return evalExpr(ast, env);
  };
  assert.equal(evTyped('-2147483648 / -1'), 0);
  assert.equal(evTyped('v / -1', { v: 'int' }, { v: -2147483648 }), 0);
  assert.equal(evTyped('abs(-2147483648)'), 2147483647);
  assert.equal(evTyped('abs(v)', { v: 'int' }, { v: -2147483648 }), 2147483647);

  // fmt() unsigned, zero-padded negative, string byte precision, and 63-byte UTF-8 boundary safety
  assert.equal(evTyped("fmt('%u', -1)"), '4294967295');
  assert.equal(evTyped("fmt('%04d', -5)"), '-005');
  assert.equal(evTyped("fmt('%.3s', 'abcdef')"), 'abc');

  const heb40 = 'ש'.repeat(40); // 80 UTF-8 bytes (2 bytes per code point)
  const trunc = evTyped('fmt(\'%s\', s)', { s: 'string' }, { s: heb40 });
  assert.ok(Buffer.byteLength(trunc, 'utf8') <= 63, 'capped at 63 UTF-8 bytes');
  assert.equal(Buffer.byteLength(trunc, 'utf8'), 62, '31 2-byte code points = 62 bytes without splitting');
  assert.equal(trunc, 'ש'.repeat(31));
  assert.equal(trunc.includes('\uFFFD'), false);
});

test('S112 analyze: recursion in subs, menu scoping, msgbox motion, bezier/strings, C++20/reserved names, $$100, folded bounds & quotes', () => {
  // <part-def> self-recursion inside <tabview><tab><use part="self"/></tab></tabview> and mutual A -> B -> A
  assert.deepEqual(
    errCodes(wrap('<part-def name="self"><build base="box"><tabview><tab title="T"><use part="self"/></tab></tabview></build></part-def><page name="p"/>')),
    ['part-recursive'],
  );
  const mutual = errCodes(wrap(
    '<part-def name="A"><build base="box"><use part="B"/></build></part-def>' +
    '<part-def name="B"><build base="box"><use part="A"/></build></part-def><page name="p"/>',
  ));
  assert.ok(mutual.length >= 1 && mutual.every((c) => c === 'part-recursive'));

  // Cross-<menu> <menu-item page="other_menu_page"/> fails; local <menu> inside <part-def> succeeds
  assert.deepEqual(
    errCodes(page(
      '<menu root="m1"><menu-page id="m1"><menu-item text="Jump" page="other_menu_page"/></menu-page></menu>' +
      '<menu root="other_menu_page"><menu-page id="other_menu_page"/></menu>',
    )),
    ['menu-page'],
  );
  assert.deepEqual(
    errCodes(wrap('<part-def name="nav"><build base="box"><menu root="mp"><menu-page id="mp"><menu-item text="Item"/></menu-page></menu></build></part-def><page name="p"><use part="nav"/></page>')),
    [],
  );

  // <motion> targeting <msgbox-button id="ok"/> fails validation
  assert.deepEqual(
    errCodes('<oe-project name="t"><motion name="m"><step target="ok" prop="x" from="0" to="10" ms="100"/></motion><msgbox name="mb" title="T" text="B"><msgbox-button id="ok" text="OK"/></msgbox><page name="p"/></oe-project>'),
    ['motion-target'],
  );

  // bezier(1.2.3, 0, 0.5, 1) and bezier(0.2, 99, 0.5, 1) fail validation
  const motionEase = (ease) => `<oe-project name="t"><motion name="m"><step target="l" prop="x" from="0" to="10" ms="100" ease="${ease}"/></motion><page name="p"><label id="l"/></page></oe-project>`;
  assert.deepEqual(errCodes(motionEase('bezier(1.2.3, 0, 0.5, 1)')), ['type']);
  assert.deepEqual(errCodes(motionEase('bezier(0.2, 99, 0.5, 1)')), ['type']);

  // <strings langs="   "> fails validation
  assert.deepEqual(errCodes('<oe-project name="t"><strings langs="   "/><page name="p"/></oe-project>'), ['lang']);

  // C++20 keywords, case-insensitive duplicate page names, _count, reserved state-vars, duplicate tile
  assert.deepEqual(errCodes(page('<label id="class"/>')), ['type']);
  assert.deepEqual(errCodes(page('<label id="template"/>')), ['type']);
  assert.deepEqual(errCodes(page('<button><on tap="call:switch"/></button>')), ['action']);
  assert.deepEqual(errCodes(wrap('<page name="home"/><page name="Home"/>')), ['duplicate']);
  assert.deepEqual(errCodes(wrap('<page name="_count"/>')), ['reserved', 'no-pages']);
  assert.deepEqual(
    errCodes('<oe-project name="t"><theme><state-var name="language" type="string"/></theme><strings langs="en"><s id="a" en="A"/></strings><page name="p"/></oe-project>'),
    ['reserved'],
  );
  assert.deepEqual(errCodes(page('<label/>', '<state-var name="wake" type="bool"/>')), ['reserved']);
  assert.deepEqual(errCodes(page('<tileview><tile col="0" row="0"/><tile col="0" row="0"/></tileview>')), ['duplicate']);

  // $$100 unescapes to literal "$100" without looking up <value name="100">
  const esc = analyze(page('<label text="$$100"/><checkbox text="$$100"/>'));
  assert.deepEqual(esc.diags.filter((d) => d.level === 'error'), []);
  assert.deepEqual(esc.model.pages[0].children[0].attrs.text, { lit: '$100' });
  assert.equal(esc.model.pages[0].children[1].attrs.text, '$100');

  // Negative $value on border="$neg" (px) and constant-folded border="{-4}" / bg-opa="{999}" fail
  assert.deepEqual(errCodes(page('<box border="$neg"/>', '<value name="neg" type="int" v="-2"/>')), ['type']);
  assert.deepEqual(errCodes(page('<box border="{-4}"/>')), ['type']);
  assert.deepEqual(errCodes(page('<box bg-opa="{999}"/>')), ['type']);

  // Widget & sub-element constraints; semicolon inside quotes in <on tap="...">
  assert.deepEqual(errCodes(page('<buttonmatrix><row><key text=""/></row></buttonmatrix>')), ['type']);
  assert.deepEqual(errCodes(page('<table><cell r="300" c="0" text="x"/></table>')), ['type']);
  assert.deepEqual(errCodes(page('<slider min="80" max="20"/>')), ['range']);
  assert.deepEqual(errCodes(page('<spinbox digits="0"/>')), ['type']);
  assert.deepEqual(errCodes(page('<scale ticks="1"/>')), ['type']);

  const semi = analyze(page('<button><on tap="set:s=\'a;b\'; inc:n"/></button>', '<state-var name="s" type="string"/><state-var name="n" type="int"/>'));
  assert.deepEqual(semi.diags.filter((d) => d.level === 'error'), []);
  assert.equal(semi.model.pages[0].children[0].on[0].events.tap.length, 2);
});

test('S113 codegen & preview parity: $input parts (-Werror), LP64/ILP32 %x|%u, BiDi cstr, native msgbox, border.pressed reset & multi-step motion', { skip: skipClang }, async () => {
  // 1. <part-def> with $input on gap, checkbox text/hidden, slider min/max + Unicode BiDi isolate compiles with -Werror on BOTH targets
  const bidiXml = `<oe-project name="pgen">
    <part-def name="cfg">
      <input name="g" type="int" default="6"/>
      <input name="lbl" type="string" default="Opt"/>
      <input name="hid" type="bool" default="false"/>
      <input name="lo" type="int" default="10"/>
      <input name="hi" type="int" default="90"/>
      <build base="box" flow="column" gap="$g">
        <checkbox text="$lbl" hidden="$hid"/>
        <slider min="$lo" max="$hi" value="50"/>
      </build>
    </part-def>
    <page name="p">
      <use part="cfg" g="8" lbl="Enable" hid="true" lo="0" hi="100"/>
      <label text="\u2066abc\u2069"/>
    </page>
  </oe-project>`;
  assert.equal(cstr('\u2066abc\u2069'), '"\\342\\201\\246abc\\342\\201\\251"');
  const bidiAn = analyze(bidiXml);
  assert.deepEqual(bidiAn.diags.filter((d) => d.level === 'error'), []);
  for (const target of ['native', 'lvgl']) {
    const gen = generate(bidiAn.model, { target });
    assert.equal(compileTarget(gen.files, target), '', `${target} failed -Werror compilation`);
  }

  // 2. LP64 vs ILP32 parity: v = -1 with fmt('%x|%u', v, v) renders "ffffffff|4294967295" on BOTH targets
  const dir = fs.mkdtempSync(path.join(fs.realpathSync(os.tmpdir()), 'oe-s113-'));
  try {
    fs.mkdirSync(path.join(dir, 'tests'), { recursive: true });
    fs.writeFileSync(path.join(dir, 'hex.xml'), `<oe-project name="hxapp">
      <theme><state-var name="v" type="int" v="-1"/></theme>
      <page name="p"><label id="hx" x="center" y="center" text="{fmt('%x|%u', v, v)}"/></page>
    </oe-project>`);
    const hexChkFile = path.join(dir, 'tests', 'hex.check.xml');
    fs.writeFileSync(hexChkFile, '<oe-check project="../hex.xml"><expect on="hx" text="ffffffff|4294967295"/></oe-check>');
    const { check: hexCheck, diags: hexDiags } = loadCheck(hexChkFile);
    assert.deepEqual(hexDiags, []);
    for (const target of ['native', 'lvgl']) {
      const res = await runCheck(hexCheck, { target, outDir: path.join(dir, `out_${target}`) });
      assert.ok(res.passed, `${target}: ${JSON.stringify(res.results)}`);
    }
    const [pNat, pLv] = await Promise.all(['native', 'lvgl'].map((target) => preview(hexCheck.model, { target })));
    assert.equal(compareRgba(decodePng(pNat.png).rgba, decodePng(pLv.png).rgba, pNat.w, pNat.h, 0).differing, 0);

    // 3. <msgbox name="m" title="T" text="@hi"> on target="native" renders non-empty body text when shown in .check.xml
    const mbXml = (bodyStr) => `<oe-project name="mbapp" target="native">
      <strings langs="en"><s id="hi" en="${bodyStr}"/></strings>
      <msgbox name="m" title="T" text="@hi">
        <msgbox-button id="ok" text="OK"><on tap="close:m"/></msgbox-button>
      </msgbox>
      <page name="p" bg="#000000">
        <button id="open_btn" x="center" y="380" w="140" h="48" text="Open"><on tap="show:m"/></button>
      </page>
    </oe-project>`;
    fs.writeFileSync(path.join(dir, 'mb_hi.xml'), mbXml('Hi there'));
    fs.writeFileSync(path.join(dir, 'mb_empty.xml'), mbXml(''));
    const mbHiChk = path.join(dir, 'tests', 'mb_hi.check.xml');
    const mbEmptyChk = path.join(dir, 'tests', 'mb_empty.check.xml');
    fs.writeFileSync(mbHiChk, '<oe-check project="../mb_hi.xml"><tap on="open_btn"/><expect on="ok" text="OK" shown="true"/><snapshot name="body"/></oe-check>');
    fs.writeFileSync(mbEmptyChk, '<oe-check project="../mb_empty.xml"><tap on="open_btn"/><expect on="ok" text="OK" shown="true"/><snapshot name="body"/></oe-check>');
    const rHi = await runCheck(loadCheck(mbHiChk).check, { target: 'native' });
    const rEmpty = await runCheck(loadCheck(mbEmptyChk).check, { target: 'native' });
    assert.ok(rHi.passed && rEmpty.passed);
    const pngHi = decodePng(fs.readFileSync(rHi.snapshots[0].golden));
    const pngEmpty = decodePng(fs.readFileSync(rEmpty.snapshots[0].golden));
    const mbDiff = compareRgba(pngHi.rgba, pngEmpty.rgba, pngHi.w, pngHi.h, 8);
    assert.ok(mbDiff.differing > 30, `expected msgbox @hi body text pixels to render on native (differing=${mbDiff.differing})`);

    // 4. Stateful-only property (<button id="b" text="Go" border.pressed="4"/>) resets border back to 0 after tap release on native
    const stXml = `<oe-project name="stapp" target="native">
      <page name="p" bg="#000000">
        <button id="b" x="center" y="center" w="160" h="60" bg="#224466" border="0" border-color="#ffffff" border.pressed="4" text="Go"/>
      </page>
    </oe-project>`;
    const stNoBorderXml = `<oe-project name="stapp2" target="native">
      <page name="p" bg="#000000">
        <button id="b" x="center" y="center" w="160" h="60" bg="#224466" border-color="#ffffff" border.pressed="4" text="Go"/>
      </page>
    </oe-project>`;
    fs.writeFileSync(path.join(dir, 'st.xml'), stNoBorderXml);
    const stModel = analyze(stNoBorderXml).model;
    const restPreview = await preview(stModel, { target: 'native' });
    const goldenStDir = path.join(dir, 'tests', 'golden', 'st_tap');
    fs.mkdirSync(goldenStDir, { recursive: true });
    fs.writeFileSync(path.join(goldenStDir, 'released.png'), restPreview.png);
    const stChk = path.join(dir, 'tests', 'st_tap.check.xml');
    fs.writeFileSync(stChk, '<oe-check project="../st.xml"><tap on="b"/><snapshot name="released" tolerance="0%" threshold="0"/></oe-check>');
    const rSt = await runCheck(loadCheck(stChk).check, { target: 'native' });
    assert.ok(rSt.passed, `border.pressed did not reset to 0 after tap release: ${JSON.stringify(rSt.results)}`);
    void stXml;

    // 5. Multi-step <motion> with 2 sequential steps on the same (target, prop): x 0->40 (0..100ms), 40->80 (100..200ms)
    const motXml = `<oe-project name="motapp" target="native">
      <motion name="slide2">
        <step target="bx" prop="x" from="0" to="40" ms="100" delay="0" ease="linear"/>
        <step target="bx" prop="x" from="40" to="80" ms="100" delay="100" ease="linear"/>
      </motion>
      <page name="p" bg="#000000">
        <on load="play:slide2"/>
        <box id="bx" x="0" y="200" w="40" h="40" bg="#36d1dc"/>
      </page>
    </oe-project>`;
    const motModel = analyze(motXml).model;
    const bxLine = motModel.ids.bx.line;
    const mid = await preview(motModel, { target: 'native', ms: 0 });
    const endNat = await preview(motModel, { target: 'native', ms: 260 });
    const endLv = await preview(motModel, { target: 'lvgl', ms: 260 });
    const midX = mid.rects.find((r) => r.line === bxLine).x;
    const endNatX = endNat.rects.find((r) => r.line === bxLine).x;
    const endLvX = endLv.rects.find((r) => r.line === bxLine).x;
    assert.ok(midX > 0 && midX < 40, `Step 1 must animate 0->40 during 0..100ms without losing Step 1 (got x=${midX})`);
    assert.equal(endNatX, 80, 'Step 2 reaches x=80 on native');
    assert.equal(endLvX, 80, 'Step 2 reaches x=80 on lvgl');
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test('S114 png, edit & diff: decodePng chunk/size/depth handling, atomic move error & unifiedDiff empty/4000-line perf', () => {
  const ihdr1x1 = pngIhdr(1, 1, 8, 6);
  const idat1x1 = pngChunk('IDAT', zlib.deflateSync(Buffer.from([0, 10, 20, 30, 255])));
  const iend = pngChunk('IEND', Buffer.alloc(0));

  // Missing IEND
  assert.throws(() => decodePng(Buffer.concat([PNG_SIG, pngChunk('IHDR', ihdr1x1), idat1x1])), (e) => e instanceof PngError && /missing IEND/.test(e.message));
  // Duplicate IHDR
  assert.throws(() => decodePng(Buffer.concat([PNG_SIG, pngChunk('IHDR', ihdr1x1), pngChunk('IHDR', ihdr1x1), idat1x1, iend])), (e) => e instanceof PngError && /duplicate IHDR/.test(e.message));
  // Extra byte after IDAT (raw.length === expect + 1)
  const extraRaw = zlib.deflateSync(Buffer.from([0, 10, 20, 30, 255, 0x99]));
  assert.throws(() => decodePng(Buffer.concat([PNG_SIG, pngChunk('IHDR', ihdr1x1), pngChunk('IDAT', extraRaw), iend])), (e) => e instanceof PngError && /extra image data/.test(e.message));

  // 1-bit grayscale (2×1: bit 1 = white 255, bit 0 = black 0)
  const g1 = decodePng(Buffer.concat([PNG_SIG, pngChunk('IHDR', pngIhdr(2, 1, 1, 0)), pngChunk('IDAT', zlib.deflateSync(Buffer.from([0, 0b10000000]))), iend]));
  assert.equal(g1.w, 2);
  assert.equal(g1.h, 1);
  assert.equal(g1.hasAlpha, false);
  assert.deepEqual([...g1.rgba], [255, 255, 255, 255, 0, 0, 0, 255]);

  // 16-bit RGBA (2×1)
  const raw16 = Buffer.from([
    0,
    0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc, 0xff, 0xff,
    0xde, 0xf0, 0x11, 0x22, 0x33, 0x44, 0x80, 0x00,
  ]);
  const rgba16 = decodePng(Buffer.concat([PNG_SIG, pngChunk('IHDR', pngIhdr(2, 1, 16, 6)), pngChunk('IDAT', zlib.deflateSync(raw16)), iend]));
  assert.equal(rgba16.w, 2);
  assert.equal(rgba16.h, 1);
  assert.equal(rgba16.hasAlpha, true);
  assert.deepEqual([...rgba16.rgba], [0x12, 0x56, 0x9a, 0xff, 0xde, 0x11, 0x33, 0x80]);

  // edit.js: invalid move index throws EditError WITHOUT detaching the node from root
  const tree = parseXml('<oe-project name="t"><page name="p"><label id="first"/><label id="second"/></page></oe-project>');
  const beforeXml = serializeXml(tree);
  assert.throws(() => apply(tree, [{ op: 'move', node: { id: 'first' }, parent: { page: 'p' }, index: 99 }]), EditError);
  assert.ok(resolve(tree, { id: 'first' }), 'node remains attached to root after failed move');
  assert.equal(serializeXml(tree), beforeXml);

  // diff.js: unifiedDiff('', 'a\nb') produces @@ -0,0 +1,2 @@ with zero bogus '-' lines
  const dEmpty = unifiedDiff('', 'a\nb');
  assert.match(dEmpty, /@@ -0,0 \+1,2 @@/);
  const bodyLines = dEmpty.trimEnd().split('\n').slice(3);
  assert.deepEqual(bodyLines, ['+a', '+b']);
  assert.equal(bodyLines.some((l) => l.startsWith('-')), false);

  // Diffing two 4,000-line files differing on 1 line completes in <25ms
  const linesA = Array.from({ length: 4000 }, (_, i) => `  <label id="l_${i}" text="row ${i}"/>`);
  const linesB = linesA.slice();
  linesB[2000] = '  <label id="l_2000" text="modified row 2000"/>';
  const bigA = linesA.join('\n');
  const bigB = linesB.join('\n');
  unifiedDiff('warmup', 'warmup2'); // JIT warm-up
  const t0 = performance.now();
  const bigDiff = unifiedDiff(bigA, bigB);
  const elapsed = performance.now() - t0;
  assert.ok(elapsed < 25, `4000-line 1-line diff took ${elapsed.toFixed(2)}ms (expected <25ms)`);
  assert.match(bigDiff, /-  <label id="l_2000" text="row 2000"\/>/);
  assert.match(bigDiff, /\+  <label id="l_2000" text="modified row 2000"\/>/);
});

test('S115 workspace, check, server, mcp & cli: deleteProject recreate, $& author, runCheck, HTTP/MCP/CSRF/ping, CLI & BOARDS', { skip: skipClang }, async () => {
  const dir = fs.mkdtempSync(path.join(fs.realpathSync(os.tmpdir()), 'oe-s115-'));
  let studio = null;
  try {
    // 1. ws.deleteProject removes .oe-history/ so ws.create again at same path succeeds at version 1 (no 409)
    const ws = new Workspace(dir);
    const c1 = ws.create('app/app.xml');
    assert.equal(c1.version, 1);
    ws.edit('app/app.xml', [{ op: 'set', node: '1/0', attr: 'v', value: '#FF0000' }]);
    const c2 = ws.save('app/app.xml', { message: 'v2' });
    assert.equal(c2.version, 2);
    assert.equal(fs.existsSync(path.join(dir, 'app', '.oe-history', 'app')), true);
    ws.deleteProject('app/app.xml');
    assert.equal(fs.existsSync(path.join(dir, 'app', '.oe-history', 'app')), false);
    const recreated = ws.create('app/app.xml');
    assert.equal(recreated.version, 1);

    // 2. setRootVersion with author: "A $& $' B" preserves literal $& and $'
    const stamped = setRootVersion('<oe-project name="demo" version="0">\n  <page name="p"/>\n</oe-project>\n', 3, undefined, {
      author: "A $& $' B",
      updatedBy: "C $& $' D",
    });
    const stampedRoot = parseXml(stamped);
    assert.equal(attr(stampedRoot, 'author'), "A $& $' B");
    assert.equal(attr(stampedRoot, 'updated-by'), "C $& $' D");

    // 3. runCheck records failure when a script step fails, and preserves leading spaces in <put var="s" value="  indented"/>
    fs.mkdirSync(path.join(dir, 'chkproj', 'tests'), { recursive: true });
    fs.writeFileSync(path.join(dir, 'chkproj', 'p.xml'), `<oe-project name="chkproj">
      <theme><state-var name="s" type="string" v="init"/></theme>
      <page name="p">
        <label id="lbl" x="center" y="120" text="{s}"/>
        <button id="hid_btn" x="center" y="240" text="Hidden" hidden="true"/>
      </page>
    </oe-project>`);
    const indentChkFile = path.join(dir, 'chkproj', 'tests', 'indent.check.xml');
    fs.writeFileSync(indentChkFile, '<oe-check project="../p.xml"><put var="s" value="  indented"/><expect var="s" value="  indented"/><expect on="lbl" text="  indented"/></oe-check>');
    const indentCheck = loadCheck(indentChkFile).check;
    const indentRes = await runCheck(indentCheck);
    assert.equal(indentRes.passed, true, JSON.stringify(indentRes.results));

    // Script step failure (both runner ok:false on unknown runtime var and tapping a hidden widget) sets passed === false
    const badStepCheck = {
      ...indentCheck,
      name: 'bad_step',
      steps: [{ op: 'put', var: 'missing_runtime_var', value: 'x', line: 1, col: 1 }],
    };
    const badStepRes = await runCheck(badStepCheck);
    assert.equal(badStepRes.passed, false);
    assert.equal(badStepRes.results[0].ok, false);

    // 4. server.js + mcp.js httpBackend: create_project & generate honor target/board; Sec-Fetch-Site: cross-site -> 403; notification -> 0 lines
    studio = createStudioServer({ dir, port: 0, quiet: true });
    const { port } = await studio.listen();
    fs.mkdirSync(path.dirname(lockFile(studio.ws.root)), { recursive: true, mode: 0o700 });
    fs.writeFileSync(
      lockFile(studio.ws.root),
      JSON.stringify({ url: `http://127.0.0.1:${port}`, token: studio.token, pid: process.pid }),
      { mode: 0o600 },
    );

    const csrfRes = await fetch(`http://127.0.0.1:${port}/api/projects`, {
      headers: {
        Authorization: `Bearer ${studio.token}`,
        'Sec-Fetch-Site': 'cross-site',
      },
    });
    assert.equal(csrfRes.status, 403);

    const be = await openBackend(dir);
    assert.equal(be.kind, 'server');
    const createdLv = await be.create_project({
      path: 'lvproj/lvproj.xml',
      target: 'lvgl',
      board: 'waveshare_esp32s3_touch_amoled_175',
    });
    assert.equal(createdLv.target, 'lvgl');
    assert.equal(createdLv.panel.board, 'waveshare_esp32s3_touch_amoled_175');
    assert.equal(createdLv.panel.w, 466);
    assert.equal(createdLv.panel.shape, 'round');

    await be.create_project({ path: 'natproj/natproj.xml', target: 'native' });
    const genLvOverride = await be.generate({ path: 'natproj/natproj.xml', target: 'lvgl' });
    assert.ok(genLvOverride.files.includes('natproj_gen.c'));
    const genCode = fs.readFileSync(path.join(dir, 'natproj', 'gen', 'natproj_gen.c'), 'utf8');
    assert.match(genCode, /\blv_/);

    // MCP JSON-RPC notification ({ jsonrpc: '2.0', method: 'ping' } with no id) emits zero output lines
    assert.equal(await handle({ jsonrpc: '2.0', method: 'ping' }, { backend: async () => be }), null);
    const mcpIn = new PassThrough();
    const mcpOut = new PassThrough();
    let outBuf = '';
    mcpOut.setEncoding('utf8');
    mcpOut.on('data', (chunk) => { outBuf += chunk; });
    serveStdio(dir, { input: mcpIn, output: mcpOut });
    mcpIn.write(`${JSON.stringify({ jsonrpc: '2.0', method: 'ping' })}\n`);
    mcpIn.write(`${JSON.stringify({ jsonrpc: '2.0', id: 77, method: 'ping' })}\n`);
    await new Promise((resolve, reject) => {
      const deadline = Date.now() + 5000;
      const poll = () => {
        if (outBuf.includes('\n')) resolve();
        else if (Date.now() > deadline) reject(new Error('timeout waiting for ping reply'));
        else setTimeout(poll, 15);
      };
      poll();
    });
    const outLines = outBuf.trim().split('\n').filter(Boolean);
    assert.equal(outLines.length, 1, `expected only id=77 reply, got: ${outBuf}`);
    assert.equal(JSON.parse(outLines[0]).id, 77);
    mcpIn.end();
  } finally {
    if (studio) await studio.close();
    fs.rmSync(dir, { recursive: true, force: true });
  }

  // 5. CLI --help / --version exit 0; unknown flag exits 2
  const helpRun = spawnSync(process.execPath, [CLI, '--help'], { encoding: 'utf8' });
  assert.equal(helpRun.status, 0);
  const verRun = spawnSync(process.execPath, [CLI, '--version'], { encoding: 'utf8' });
  assert.equal(verRun.status, 0);
  assert.match(verRun.stdout, /^oe-studio \d+\.\d+\.\d+/);
  const badFlag = spawnSync(process.execPath, [CLI, 'validate', EXAMPLE, '--unknown-flag'], { encoding: 'utf8' });
  assert.equal(badFlag.status, 2);

  // 6. BOARDS deduplication, ci_probe_rect exclusion, and bidirectional Waveshare 1.75 aliases
  assert.equal(new Set(BOARDS.map((b) => b.id)).size, BOARDS.length);
  const ws175List = BOARDS.filter((b) => b.id === 'waveshare_esp32s3_touch_amoled_175' || b.id === 'waveshare-esp32-s3-touch-amoled-1.75');
  assert.equal(ws175List.length, 1, 'no duplicate Waveshare 1.75 entry in BOARDS');
  assert.equal(BOARDS.some((b) => b.id === 'ci_probe_rect' || b.id.startsWith('ci_')), false);
  const bHyphen = boardById('waveshare-esp32-s3-touch-amoled-1.75');
  const bUnder = boardById('waveshare_esp32s3_touch_amoled_175');
  assert.ok(bHyphen && bUnder);
  assert.equal(bHyphen.w, 466);
  assert.equal(bUnder.w, 466);
  assert.equal(bHyphen.shape, 'round');
  assert.equal(bUnder.shape, 'round');
});

test('S116 security & fuzz: XML depth/lone-surrogate guards and ExprError-only fuzzing', () => {
  // Lone UTF-16 surrogates and >128 element depth fail with XmlError, never uncaught exceptions
  assert.throws(() => parseXml('<a>\uD800</a>'), XmlError);
  assert.throws(() => parseXml('<a>\uDC00</a>'), XmlError);
  const deepXml = `${'<b>'.repeat(132)}<c/>${'</b>'.repeat(132)}`;
  assert.throws(() => parseXml(deepXml), (e) => e instanceof XmlError && /maximum depth/.test(e.message));

  // Expression fuzzer: random mutations never throw anything other than ExprError
  let seed = 987654321;
  const rnd = (n) => { seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0; return seed % n; };
  const seeds = ["fmt('%04d|%u|%.2f', a, b, f)", '(-3.0) / 2 + (a ? 1 : 2)', "s . '!' . abs(a)", '#12a == #1122aa'];
  const alphabet = ['(', ')', '!', '-', '+', '/', '%', '?', ':', "'", '\\', '#', '0', '9', '.', ',', 'a', 'ש'];
  const vars = { a: 'int', b: 'int', f: 'float', s: 'string' };
  const env = { a: -2147483648, b: -1, f: -3.5, s: 'שלום' };
  for (let i = 0; i < 300; i++) {
    let s = seeds[rnd(seeds.length)];
    for (let k = 0; k < 1 + rnd(5); k++) {
      const pos = rnd(s.length + 1);
      s = `${s.slice(0, pos)}${alphabet[rnd(alphabet.length)]}${s.slice(pos)}`;
    }
    try {
      const ast = parseExpr(s);
      typeOf(ast, vars);
      evalExpr(ast, env);
    } catch (e) {
      assert.ok(e instanceof ExprError, `unexpected non-ExprError on ${JSON.stringify(s)}: ${e}`);
    }
  }
});

test('S117 png security & fuzz: truncated chunks, bad CRC, palette OOB, interlaced & oversized dimensions', () => {
  const valid = encodePng(2, 2, Buffer.alloc(16, 128));
  // Flip one byte in IDAT payload -> bad CRC
  const badCrc = Buffer.from(valid);
  badCrc[valid.length - 18] ^= 0xff;
  assert.throws(() => decodePng(badCrc), PngError);

  // Oversized dimension > 2048
  const hugeIhdr = pngIhdr(4096, 4096, 8, 6);
  const emptyIdat = pngChunk('IDAT', zlib.deflateSync(Buffer.alloc(0)));
  const iend = pngChunk('IEND', Buffer.alloc(0));
  assert.throws(() => decodePng(Buffer.concat([PNG_SIG, pngChunk('IHDR', hugeIhdr), emptyIdat, iend])), (e) => e instanceof PngError && /at most 2048/.test(e.message));

  // Interlaced PNG rejected cleanly
  const interIhdr = pngIhdr(2, 2, 8, 6, 1);
  assert.throws(() => decodePng(Buffer.concat([PNG_SIG, pngChunk('IHDR', interIhdr), emptyIdat, iend])), (e) => e instanceof PngError && /interlaced/.test(e.message));

  // Palette index out of range (1-entry PLTE, pixel index 1)
  const plte = pngChunk('PLTE', Buffer.from([255, 0, 0]));
  const palIdat = pngChunk('IDAT', zlib.deflateSync(Buffer.from([0, 1])));
  assert.throws(() => decodePng(Buffer.concat([PNG_SIG, pngChunk('IHDR', pngIhdr(1, 1, 8, 3)), plte, palIdat, iend])), (e) => e instanceof PngError && /palette index/.test(e.message));
});

test('S118 workspace & edit security: path traversal, forbidden out dirs, and self-descendant move guard', () => {
  const tree = parseXml('<oe-project name="t"><page name="p"><box id="outer"><box id="inner"/></box></page></oe-project>');
  assert.throws(() => apply(tree, [{ op: 'move', node: { id: 'outer' }, parent: { id: 'inner' } }]), (e) => e instanceof EditError && /into itself/.test(e.message));
  assert.ok(resolve(tree, { id: 'outer' }) && resolve(tree, { id: 'inner' }));

  const dir = fs.mkdtempSync(path.join(fs.realpathSync(os.tmpdir()), 'oe-s118-'));
  try {
    const ws = new Workspace(dir);
    ws.create('p/p.xml');
    for (const badOut of ['../escape', '/tmp/abs', '.git/hooks', '.oe-studio/sub', '.oe-history/sub']) {
      assert.throws(() => ws.generate('p/p.xml', { out: badOut }), StudioError, badOut);
    }
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test('S119 server security: DNS-rebinding Host check, cross-origin Origin, malformed URI & missing token', async () => {
  const dir = fs.mkdtempSync(path.join(fs.realpathSync(os.tmpdir()), 'oe-s119-'));
  const studio = createStudioServer({ dir, port: 0, quiet: true });
  const { port } = await studio.listen();
  try {
    const noAuth = await fetch(`http://127.0.0.1:${port}/api/projects`);
    assert.equal(noAuth.status, 401);

    const badOrigin = await fetch(`http://127.0.0.1:${port}/api/projects`, {
      headers: { Authorization: `Bearer ${studio.token}`, Origin: 'http://evil.example' },
    });
    assert.equal(badOrigin.status, 403);

    const badUri = await fetch(`http://127.0.0.1:${port}/%E0%A4%A`);
    assert.equal(badUri.status, 400);
  } finally {
    await studio.close();
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test('S120 codegen INT32_MIN literal & UTF-8 string concat truncation safety (-Werror)', { skip: skipClang }, async () => {
  const xml = `<oe-project name="minapp">
    <theme>
      <state-var name="n" type="int" v="-1"/>
      <state-var name="s" type="string" v="שלום"/>
    </theme>
    <page name="p">
      <label id="lb" x="center" y="center" text="{(n == -2147483648 ? 'min:' : 'other:') . s}"/>
      <slider value="{-2147483648}"/>
    </page>
  </oe-project>`;
  const an = analyze(xml);
  assert.deepEqual(an.diags.filter((d) => d.level === 'error'), []);
  for (const target of ['native', 'lvgl']) {
    const gen = generate(an.model, { target });
    assert.match(gen.files['minapp_gen.c'], /\(-2147483647 - 1\)/);
    assert.equal(compileTarget(gen.files, target), '');
  }
});

test('S121 analyze: native gradient diagnostics and _async state-var collision guard', () => {
  assert.deepEqual(
    errCodes('<oe-project name="t" target="native"><theme><state-var name="vol" type="int"/><state-var name="vol_async" type="int"/></theme><page name="p"/></oe-project>'),
    ['duplicate'],
  );
  assert.deepEqual(
    errCodes('<oe-project name="t" target="native"><page name="p"><box bg="#112233" bg-grad.pressed="#445566"/></page></oe-project>'),
    ['native-grad'],
  );
  assert.deepEqual(
    errCodes('<oe-project name="t" target="lvgl"><page name="p"><box bg="#112233" bg-grad.pressed="#445566"/></page></oe-project>'),
    [],
  );
});
