// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Strict, dependency-free XML parser and serializer for the `oe` dialect.
//
// Parses the subset XML files actually use (prolog, elements, attributes, text, comments, CDATA,
// the five named entities and numeric character references) and keeps a 1-based line:col for
// every element and attribute, so diagnostics point at the source. DOCTYPE and processing
// instructions other than the <?xml?> prolog are rejected (no entity expansion, no external
// fetches). Comments are kept as nodes so an editor round trip preserves them.

const ENTITIES = Object.assign(Object.create(null), { lt: '<', gt: '>', amp: '&', quot: '"', apos: "'" });
const MAX_DEPTH = 128;
const ILLEGAL_RAW_CHAR = /[\x00-\x08\x0B\x0C\x0E-\x1F\uFFFE\uFFFF]|[\uD800-\uDBFF](?![\uDC00-\uDFFF])|(?<![\uD800-\uDBFF])[\uDC00-\uDFFF]/;

const isWs = (c) => c === 0x20 || c === 0x0a || c === 0x09 || c === 0x0d;
const isNameStart = (c) => (c >= 0x61 && c <= 0x7a) || (c >= 0x41 && c <= 0x5a) || c === 0x5f || (c >= 0xc0 && c <= 0xfffd);
const isNameChar = (c) => (c >= 0x61 && c <= 0x7a) || (c >= 0x41 && c <= 0x5a) || (c >= 0x30 && c <= 0x39)
  || c === 0x5f || c === 0x2d || c === 0x2e || c === 0xb7 || (c >= 0xc0 && c <= 0xfffd);
const isXmlChar = (cp) => cp === 0x9 || cp === 0xa || cp === 0xd
  || (cp >= 0x20 && cp <= 0xd7ff) || (cp >= 0xe000 && cp <= 0xfffd) || (cp >= 0x10000 && cp <= 0x10ffff);

export class XmlError extends Error {
  constructor(msg, line, col) {
    super(`${line}:${col}: ${msg}`);
    this.line = line;
    this.col = col;
    this.bare = msg;
  }
}

/**
 * Parse an XML document.
 * @param {string} src
 * @returns {{type:'element', name:string, attrs:Array<{name,value,line,col}>, children:Array, line:number, col:number}}
 * @throws {XmlError}
 */
export function parseXml(src) {
  if (typeof src !== 'string') throw new TypeError('parseXml expects a string');
  if (src.charCodeAt(0) === 0xfeff) src = src.slice(1);
  const badMatch = ILLEGAL_RAW_CHAR.exec(src);
  if (badMatch) {
    let bl = 1, lastNl = -1, p = 0;
    while ((p = src.indexOf('\n', p)) !== -1 && p < badMatch.index) { bl++; lastNl = p; p++; }
    const bc = badMatch.index - lastNl;
    const hex = src.charCodeAt(badMatch.index).toString(16).toUpperCase().padStart(4, '0');
    throw new XmlError(`illegal XML character U+${hex}`, bl, bc);
  }
  const len = src.length;
  let i = 0, line = 1, col = 1;

  const err = (msg, l = line, c = col) => { throw new XmlError(msg, l, c); };
  const peek = (s) => src.startsWith(s, i);
  const adv = (n = 1) => {
    for (let k = 0; k < n; k++) {
      if (src.charCodeAt(i) === 0x0a) { line++; col = 1; } else col++;
      i++;
    }
  };
  const advTo = (target) => {
    let nl = src.indexOf('\n', i);
    if (nl === -1 || nl >= target) {
      col += target - i;
      i = target;
      return;
    }
    let lastNl = nl;
    while (nl !== -1 && nl < target) {
      line++;
      lastNl = nl;
      nl = src.indexOf('\n', nl + 1);
    }
    col = target - lastNl;
    i = target;
  };
  const skipWs = () => {
    while (i < len) {
      const c = src.charCodeAt(i);
      if (c === 0x0a) { line++; col = 1; i++; }
      else if (c === 0x20 || c === 0x09 || c === 0x0d) { col++; i++; }
      else break;
    }
  };
  const readName = () => {
    if (i >= len || !isNameStart(src.charCodeAt(i))) err('expected a name');
    const s = i;
    i++;
    while (i < len && isNameChar(src.charCodeAt(i))) i++;
    col += i - s;
    return src.slice(s, i);
  };
  const decode = (raw, l, c) => raw.replace(/&([^;&\s]*);?/g, (m, ent) => {
    if (!m.endsWith(';')) err(`bare '&' (write &amp;)`, l, c);
    if (ent[0] === '#') {
      if (!/^#(?:[0-9]+|x[0-9a-fA-F]+)$/.test(ent)) err(`bad character reference &${ent};`, l, c);
      const hex = ent[1] === 'x';
      const digits = (hex ? ent.slice(2) : ent.slice(1)).replace(/^0+/, '') || '0';
      if (digits.length > (hex ? 6 : 7)) err(`bad character reference &${ent};`, l, c);
      const cp = parseInt(digits, hex ? 16 : 10);
      if (!isXmlChar(cp)) err(`bad character reference &${ent};`, l, c);
      return String.fromCodePoint(cp);
    }
    if (!Object.hasOwn(ENTITIES, ent)) err(`unknown entity &${ent};`, l, c);
    return ENTITIES[ent];
  });

  const parseComment = () => {
    const l = line, c = col;
    adv(4);
    const end = src.indexOf('-->', i);
    if (end < 0) err('unterminated comment', l, c);
    const text = src.slice(i, end);
    if (text.includes('--') || text.endsWith('-')) err("'--' inside a comment", l, c);
    advTo(end + 3);
    return { type: 'comment', text, line: l, col: c };
  };

  const parseElement = (depth = 0) => {
    if (depth > MAX_DEPTH) err(`XML nesting exceeds maximum depth of ${MAX_DEPTH}`);
    const l = line, c = col;
    adv(); // <
    const name = readName();
    const attrs = [];
    const seen = new Set();
    for (;;) {
      const hadWs = i < len && isWs(src.charCodeAt(i));
      skipWs();
      if (i >= len) err(`unterminated <${name}>`, l, c);
      if (peek('/>')) { adv(2); return { type: 'element', name, attrs, children: [], line: l, col: c, selfClosing: true }; }
      if (src.charCodeAt(i) === 0x3e) { adv(); break; }
      if (!hadWs) err('expected whitespace between attributes');
      const al = line, ac = col;
      const an = readName();
      skipWs();
      if (src[i] !== '=') err(`attribute '${an}' needs a value`);
      adv();
      skipWs();
      const q = src[i];
      if (q !== '"' && q !== "'") err(`attribute '${an}' value must be quoted`);
      adv();
      const vs = i, vl = line, vc = col;
      const qCode = q.charCodeAt(0);
      while (i < len && src.charCodeAt(i) !== qCode) {
        const ch = src.charCodeAt(i);
        if (ch === 0x3c) err(`'<' inside attribute '${an}'`);
        if (ch === 0x0a) { line++; col = 1; } else col++;
        i++;
      }
      if (i >= len) err(`unterminated value of '${an}'`, al, ac);
      // Attribute-value normalisation: literal tab / newline become spaces (XML 1.0 §3.3.3)
      const raw = src.slice(vs, i).replace(/\r\n|[\t\n\r]/g, ' ');
      adv();
      if (seen.has(an)) err(`duplicate attribute '${an}'`, al, ac);
      seen.add(an);
      attrs.push({ name: an, value: decode(raw, vl, vc), line: al, col: ac });
    }
    const children = [];
    for (;;) {
      if (i >= len) err(`<${name}> is never closed`, l, c);
      if (peek('</')) {
        const cl = line, cc = col;
        adv(2);
        const close = readName();
        skipWs();
        if (src[i] !== '>') err(`expected '>' after </${close}`);
        adv();
        if (close !== name) err(`</${close}> closes <${name}> (opened at ${l}:${c})`, cl, cc);
        return { type: 'element', name, attrs, children, line: l, col: c };
      }
      if (peek('<!--')) { children.push(parseComment()); continue; }
      if (peek('<![CDATA[')) {
        const tl = line, tc = col;
        adv(9);
        const end = src.indexOf(']]>', i);
        if (end < 0) err('unterminated CDATA', tl, tc);
        const text = src.slice(i, end);
        advTo(end + 3);
        children.push({ type: 'text', text, line: tl, col: tc });
        continue;
      }
      if (peek('<?') || peek('<!')) err('processing instructions and declarations are not allowed here');
      if (src.charCodeAt(i) === 0x3c) { children.push(parseElement(depth + 1)); continue; }
      const tl = line, tc = col, s = i;
      while (i < len && src.charCodeAt(i) !== 0x3c) {
        if (src.charCodeAt(i) === 0x5d && peek(']]>')) err("']]>' in text");
        if (src.charCodeAt(i) === 0x0a) { line++; col = 1; } else col++;
        i++;
      }
      const text = decode(src.slice(s, i), tl, tc);
      if (text.trim()) children.push({ type: 'text', text, line: tl, col: tc });
    }
  };

  // Prolog: XML declaration must appear at byte 0 (after BOM) and be followed by whitespace or '?'
  if (/^<\?xml(?=[\s?])/.test(src)) {
    const end = src.indexOf('?>', i);
    if (end < 0) err('unterminated XML declaration');
    const decl = src.slice(i, end);
    const enc = /encoding\s*=\s*["']([^"']+)["']/.exec(decl);
    if (enc && !/^utf-?8$/i.test(enc[1])) err(`encoding '${enc[1]}' is not supported (use UTF-8)`);
    advTo(end + 2);
  }
  const lead = [];
  for (;;) {
    skipWs();
    if (peek('<!--')) { lead.push(parseComment()); continue; }
    break;
  }
  if (peek('<!DOCTYPE') || peek('<!doctype')) err('DOCTYPE is not allowed');
  if (peek('<?')) err('processing instructions are not allowed');
  if (src[i] !== '<') err(i >= len ? 'empty document' : 'text before the root element');
  const root = parseElement();
  root.leadingComments = lead;
  const trail = [];
  for (;;) {
    skipWs();
    if (i >= len) break;
    if (peek('<!--')) { trail.push(parseComment()); continue; }
    err('content after the root element');
  }
  root.trailingComments = trail;
  return root;
}

/** Attribute value or undefined. */
export function attr(node, name) {
  const a = node.attrs.find((x) => x.name === name);
  return a ? a.value : undefined;
}

/** Attribute record or undefined. */
export function attrRec(node, name) {
  return node.attrs.find((x) => x.name === name);
}

/** Set (or with value === undefined / null, remove) an attribute, keeping its position. */
export function setAttr(node, name, value) {
  const k = node.attrs.findIndex((x) => x.name === name);
  if (value === undefined || value === null) {
    if (k >= 0) node.attrs.splice(k, 1);
    return;
  }
  if (k >= 0) node.attrs[k].value = String(value);
  else node.attrs.push({ name, value: String(value), line: 0, col: 0 });
}

export const elements = (node) => node.children.filter((c) => c.type === 'element');

const escAttr = (v) => v.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/"/g, '&quot;')
  .replace(/\n/g, '&#10;').replace(/\r/g, '&#13;').replace(/\t/g, '&#9;');
const escText = (v) => v.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
const safeComment = (t) => {
  let s = String(t);
  while (s.includes('--')) s = s.replace(/--/g, '- -');
  if (s.endsWith('-')) s += ' ';
  return s;
};

/**
 * Serialize a tree back to XML: two-space indentation, attributes in their stored order, one
 * element per line, comments kept. parse(serialize(t)) equals t (modulo positions).
 */
export function serializeXml(root) {
  const out = ['<?xml version="1.0" encoding="UTF-8"?>\n'];
  for (const c of root.leadingComments || []) out.push(`<!--${safeComment(c.text)}-->\n`);
  const emit = (n, depth) => {
    const pad = '  '.repeat(depth);
    if (n.type === 'comment') { out.push(`${pad}<!--${safeComment(n.text)}-->\n`); return; }
    if (n.type === 'text') { out.push(`${pad}${escText(n.text.trim())}\n`); return; }
    const a = n.attrs.map((x) => ` ${x.name}="${escAttr(x.value)}"`).join('');
    if (!n.children.length) { out.push(`${pad}<${n.name}${a}/>\n`); return; }
    out.push(`${pad}<${n.name}${a}>\n`);
    for (const ch of n.children) emit(ch, depth + 1);
    out.push(`${pad}</${n.name}>\n`);
  };
  emit(root, 0);
  for (const c of root.trailingComments || []) out.push(`<!--${safeComment(c.text)}-->\n`);
  return out.join('');
}

/** Build an element node (for editors and tests). */
export function el(name, attrs = {}, children = []) {
  return {
    type: 'element', name,
    attrs: Object.entries(attrs).map(([k, v]) => ({ name: k, value: String(v), line: 0, col: 0 })),
    children, line: 0, col: 0,
  };
}
