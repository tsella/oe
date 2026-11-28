// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// `{expr}` language of the `oe` dialect: a Pratt parser with static types.
//
// Grammar (lowest to highest precedence):
//   c ? a : b      ternary (right-assoc)
//   ||  &&         logical
//   == !=          equality      < <= > >=   relational
//   .              string concatenation (either side is converted to text)
//   + -            additive      * / %       multiplicative
//   ! -            unary
//   literals: 12  -3  1.5  'text' "text"  true false  #RGB #RRGGBB   names: state vars
//   calls:    fmt('%d / %d', a, b)  abs(x)  min(a, b)  max(a, b)
//
// Types are int, float, bool, string and color. Every expression is type-checked against the
// declared variables; anything not covered is an error, never a silent fallback.

export const MAX_EXPR_DEPTH = 64;
export const MAX_EXPR_LEN = 4096;
const FLT_MAX = 3.402823e38;
const INT32_MIN = -2147483648;
const INT32_MAX = 2147483647;
const COLOR_RE = /#([0-9a-fA-F]{6}|[0-9a-fA-F]{3})(?![0-9a-zA-Z_])/y;

export class ExprError extends Error {
  constructor(msg, pos) { super(msg); this.pos = pos; }
}

const FUNCS = Object.assign(Object.create(null), {
  fmt: { min: 1, max: 8 },
  abs: { min: 1, max: 1 },
  min: { min: 2, max: 2 },
  max: { min: 2, max: 2 },
});

function truncateUtf8(s, maxBytes) {
  let bytes = 0;
  let i = 0;
  while (i < s.length) {
    const cp = s.codePointAt(i);
    const len = cp <= 0x7f ? 1 : cp <= 0x7ff ? 2 : cp <= 0xffff ? 3 : 4;
    if (bytes + len > maxBytes) break;
    bytes += len;
    i += cp > 0xffff ? 2 : 1;
  }
  return i === s.length ? s : s.slice(0, i);
}

function lex(src) {
  if (typeof src !== 'string') throw new ExprError('expression must be a string', 0);
  if (src.length > MAX_EXPR_LEN) throw new ExprError(`expression exceeds maximum length of ${MAX_EXPR_LEN}`, MAX_EXPR_LEN);
  const toks = [];
  let i = 0;
  while (i < src.length) {
    const c = src[i];
    if (/\s/.test(c)) { i++; continue; }
    const pos = i;
    if (c >= '0' && c <= '9') {
      let j = i;
      while (j < src.length && src[j] >= '0' && src[j] <= '9') j++;
      let isFloat = false;
      if (src[j] === '.' && src[j + 1] >= '0' && src[j + 1] <= '9') {
        isFloat = true;
        j++;
        while (j < src.length && src[j] >= '0' && src[j] <= '9') j++;
      }
      if (/[A-Za-z_]/.test(src[j] || '')) throw new ExprError(`bad number '${src.slice(i, j + 1)}'`, pos);
      const raw = src.slice(i, j);
      const v = Number(raw);
      if (isFloat) {
        if (!Number.isFinite(v) || v > FLT_MAX) throw new ExprError(`float literal '${raw}' is out of range`, pos);
      } else {
        if (!Number.isSafeInteger(v) || v > 2147483648) throw new ExprError(`integer literal '${raw}' is out of range`, pos);
      }
      toks.push({ k: 'num', v, float: isFloat, pos });
      i = j;
      continue;
    }
    if (/[A-Za-z_]/.test(c)) {
      let j = i;
      while (j < src.length && /[A-Za-z0-9_]/.test(src[j])) j++;
      toks.push({ k: 'id', v: src.slice(i, j), pos });
      i = j;
      continue;
    }
    if (c === '#') { // Colour literal: #RGB or #RRGGBB
      COLOR_RE.lastIndex = i;
      const m = COLOR_RE.exec(src);
      if (!m) throw new ExprError('bad colour (use #RGB or #RRGGBB)', pos);
      const d = m[1];
      const h = d.length === 3 ? d[0] + d[0] + d[1] + d[1] + d[2] + d[2] : d;
      toks.push({ k: 'color', v: parseInt(h, 16), pos });
      i = COLOR_RE.lastIndex;
      continue;
    }
    if (c === "'" || c === '"') {
      let j = i + 1, s = '';
      while (j < src.length && src[j] !== c) {
        if (src[j] === '\\') {
          const n = src[j + 1];
          if (n === 'n') s += '\n'; else if (n === 't') s += '\t'; else if (n === '\\' || n === "'" || n === '"') s += n;
          else throw new ExprError(`unknown escape '\\${n ?? ''}'`, j);
          j += 2;
        } else s += src[j++];
      }
      if (j >= src.length) throw new ExprError('unterminated string', pos);
      toks.push({ k: 'str', v: s, pos });
      i = j + 1;
      continue;
    }
    const two = src.slice(i, i + 2);
    if (['==', '!=', '<=', '>=', '&&', '||'].includes(two)) { toks.push({ k: 'op', v: two, pos }); i += 2; continue; }
    if ('+-*/%<>!?:.(),'.includes(c)) { toks.push({ k: 'op', v: c, pos }); i++; continue; }
    throw new ExprError(`unexpected '${c}'`, pos);
  }
  toks.push({ k: 'end', pos: src.length });
  return toks;
}

const BIN = Object.assign(Object.create(null), {
  '||': 2, '&&': 3, '==': 4, '!=': 4, '<': 5, '<=': 5, '>': 5, '>=': 5,
  '.': 6, '+': 7, '-': 7, '*': 8, '/': 8, '%': 8,
});

/** Parse an expression (without the surrounding braces) into an AST. */
export function parseExpr(src) {
  const toks = lex(src);
  let p = 0;
  const peek = () => toks[p];
  const next = () => toks[p++];
  const expect = (v) => {
    const t = next();
    if (t.k !== 'op' || t.v !== v) throw new ExprError(`expected '${v}'`, t.pos);
  };
  const primary = (depth, allowIntMin = false) => {
    if (depth > MAX_EXPR_DEPTH) throw new ExprError(`expression nesting exceeds maximum depth of ${MAX_EXPR_DEPTH}`, peek().pos);
    const t = next();
    if (t.k === 'num') {
      if (!t.float && t.v > (allowIntMin ? 2147483648 : INT32_MAX)) {
        throw new ExprError(`integer literal '${t.v}' is out of range`, t.pos);
      }
      return { k: 'num', v: t.v, float: t.float, pos: t.pos };
    }
    if (t.k === 'str') return { k: 'str', v: t.v, pos: t.pos };
    if (t.k === 'color') return { k: 'color', v: t.v, pos: t.pos };
    if (t.k === 'id') {
      if (t.v === 'true' || t.v === 'false') return { k: 'bool', v: t.v === 'true', pos: t.pos };
      if (peek().k === 'op' && peek().v === '(') {
        if (!Object.hasOwn(FUNCS, t.v)) throw new ExprError(`unknown function '${t.v}'`, t.pos);
        next();
        const args = [];
        if (!(peek().k === 'op' && peek().v === ')')) {
          for (;;) {
            args.push(expr(0, depth + 1, false));
            if (peek().k === 'op' && peek().v === ',') { next(); continue; }
            break;
          }
        }
        expect(')');
        const f = FUNCS[t.v];
        if (args.length < f.min || args.length > f.max) throw new ExprError(`${t.v}() takes ${f.min === f.max ? f.min : `${f.min}–${f.max}`} argument(s)`, t.pos);
        return { k: 'call', fn: t.v, args, pos: t.pos };
      }
      return { k: 'var', name: t.v, pos: t.pos };
    }
    if (t.k === 'op' && t.v === '(') { const e = expr(0, depth + 1, false); expect(')'); return e; }
    if (t.k === 'op' && (t.v === '-' || t.v === '!')) return { k: 'un', op: t.v, a: expr(9, depth + 1, t.v === '-'), pos: t.pos };
    throw new ExprError(t.k === 'end' ? 'unexpected end of expression' : `unexpected '${t.v}'`, t.pos);
  };
  const expr = (minPrec, depth = 0, allowIntMin = false) => {
    if (depth > MAX_EXPR_DEPTH) throw new ExprError(`expression nesting exceeds maximum depth of ${MAX_EXPR_DEPTH}`, peek().pos);
    let left = primary(depth, allowIntMin);
    let chain = depth;
    for (;;) {
      const t = peek();
      if (t.k !== 'op') break;
      if (t.v === '?' && minPrec <= 1) {
        if (++chain > MAX_EXPR_DEPTH) throw new ExprError(`expression nesting exceeds maximum depth of ${MAX_EXPR_DEPTH}`, t.pos);
        next();
        const a = expr(0, depth + 1, false);
        expect(':');
        const b = expr(1, depth + 1, false);
        left = { k: 'tern', c: left, a, b, pos: t.pos };
        continue;
      }
      const prec = BIN[t.v];
      if (!prec || prec < minPrec) break; // Left-associative: the right side binds tighter
      if (++chain > MAX_EXPR_DEPTH) throw new ExprError(`expression nesting exceeds maximum depth of ${MAX_EXPR_DEPTH}`, t.pos);
      next();
      const right = expr(prec + 1, depth + 1, false);
      left = { k: 'bin', op: t.v, a: left, b: right, pos: t.pos };
    }
    return left;
  };
  const ast = expr(0, 0, false);
  if (peek().k !== 'end') throw new ExprError(`unexpected '${peek().v}'`, peek().pos);
  return ast;
}

const NUM = (t) => t === 'int' || t === 'float';

/**
 * Type-check an AST. `vars` maps a name to its type. Returns the expression type, annotates
 * `n.type` on every AST node, and fills `used` (a Set) with the variable names it reads.
 */
export function typeOf(ast, vars, used = new Set()) {
  const infer = (n) => {
    switch (n.k) {
      case 'num': return n.float ? 'float' : 'int';
      case 'str': return 'string';
      case 'color': return 'color';
      case 'bool': return 'bool';
      case 'var': {
        if (!Object.hasOwn(vars, n.name)) throw new ExprError(`unknown variable '${n.name}'`, n.pos);
        used.add(n.name);
        return vars[n.name];
      }
      case 'un': {
        const t = go(n.a);
        if (n.op === '-') { if (!NUM(t)) throw new ExprError(`'-' needs a number, not ${t}`, n.pos); return t; }
        if (t !== 'bool' && t !== 'int') throw new ExprError(`'!' needs a bool, not ${t}`, n.pos);
        return 'bool';
      }
      case 'bin': {
        const a = go(n.a), b = go(n.b);
        switch (n.op) {
          case '.':
            for (const t of [a, b]) if (t === 'color') throw new ExprError('a color cannot be joined to text', n.pos);
            return 'string';
          case '+': case '-': case '*': case '/':
            if (!NUM(a) || !NUM(b)) throw new ExprError(`'${n.op}' needs numbers (got ${a}, ${b}); join text with '.'`, n.pos);
            return a === 'float' || b === 'float' ? 'float' : 'int';
          case '%':
            if (a !== 'int' || b !== 'int') throw new ExprError(`'%' needs integers (got ${a}, ${b})`, n.pos);
            return 'int';
          case '<': case '<=': case '>': case '>=':
            if (!NUM(a) || !NUM(b)) throw new ExprError(`'${n.op}' compares numbers (got ${a}, ${b})`, n.pos);
            return 'bool';
          case '==': case '!=':
            if (!(NUM(a) && NUM(b)) && a !== b) throw new ExprError(`cannot compare ${a} with ${b}`, n.pos);
            return 'bool';
          case '&&': case '||':
            for (const t of [a, b]) if (t !== 'bool' && t !== 'int') throw new ExprError(`'${n.op}' needs bools (got ${a}, ${b})`, n.pos);
            return 'bool';
        }
        throw new ExprError(`unknown operator '${n.op}'`, n.pos);
      }
      case 'tern': {
        const c = go(n.c);
        if (c !== 'bool' && c !== 'int') throw new ExprError(`condition must be a bool, not ${c}`, n.pos);
        const a = go(n.a), b = go(n.b);
        if (a === b) return a;
        if (NUM(a) && NUM(b)) return 'float';
        throw new ExprError(`both branches must have one type (got ${a}, ${b})`, n.pos);
      }
      case 'call': {
        const ts = n.args.map(go);
        if (n.fn === 'fmt') {
          if (n.args[0].k !== 'str') throw new ExprError('fmt() needs a literal pattern', n.pos);
          const specs = fmtSpecs(n.args[0].v, n.pos);
          if (specs.length !== ts.length - 1) throw new ExprError(`fmt() pattern has ${specs.length} placeholder(s) but ${ts.length - 1} value(s)`, n.pos);
          specs.forEach((s, k) => {
            const t = ts[k + 1];
            const ok = s === 's' ? t === 'string' : s === 'f' ? NUM(t) : t === 'int' || t === 'bool';
            if (!ok) throw new ExprError(`fmt() %${s} does not take ${t}`, n.args[k + 1].pos);
          });
          return 'string';
        }
        for (const t of ts) if (!NUM(t)) throw new ExprError(`${n.fn}() needs numbers`, n.pos);
        return ts.includes('float') ? 'float' : 'int';
      }
    }
    throw new ExprError('bad expression', n.pos);
  };
  const go = (n) => {
    const t = infer(n);
    n.type = t;
    return t;
  };
  return go(ast);
}

/** Placeholders of a fmt() pattern: %d %i %u %x %X %s %f (with flags / width / precision); %% is a literal. */
export function fmtSpecs(pattern, pos = 0) {
  const out = [];
  const re = /%([-+ 0#]*)(\d+)?(\.\d+)?([a-zA-Z%])/g;
  let m;
  let last = 0;
  while ((m = re.exec(pattern))) {
    if (pattern.slice(last, m.index).includes('%')) throw new ExprError('stray % in fmt() pattern', pos);
    last = re.lastIndex;
    const wd = m[2] !== undefined ? Number(m[2]) : 0;
    const prec = m[3] !== undefined ? Number(m[3].slice(1)) : 0;
    if (wd > 256) throw new ExprError('fmt() width must be at most 256', pos);
    if (prec > 20) throw new ExprError('fmt() precision must be at most 20', pos);
    const c = m[4];
    if (c === '%') continue;
    if ('diuxX'.includes(c)) out.push('d');
    else if (c === 's') out.push('s');
    else if (c === 'f') out.push('f');
    else throw new ExprError(`fmt() does not support %${c}`, pos);
  }
  if (pattern.slice(last).includes('%')) throw new ExprError('stray % in fmt() pattern', pos);
  return out;
}

/** True when the AST reads no variables (it can be folded at generation time). */
export function isConst(ast) {
  switch (ast.k) {
    case 'num': case 'str': case 'bool': case 'color': return true;
    case 'var': return false;
    case 'un': return isConst(ast.a);
    case 'bin': return isConst(ast.a) && isConst(ast.b);
    case 'tern': return isConst(ast.c) && isConst(ast.a) && isConst(ast.b);
    case 'call': return ast.args.every(isConst);
  }
  return false;
}

function isFloatNode(n) {
  if (n.type) return n.type === 'float';
  if (n.k === 'num') return !!n.float;
  if (n.k === 'un') return n.op === '-' && isFloatNode(n.a);
  if (n.k === 'bin' && '+-*/'.includes(n.op)) return isFloatNode(n.a) || isFloatNode(n.b);
  if (n.k === 'tern') return isFloatNode(n.a) || isFloatNode(n.b);
  if (n.k === 'call' && n.fn !== 'fmt') return n.args.some(isFloatNode);
  return false;
}

/** Evaluate an expression with JS semantics matching the generated C (32-bit int wrap, truncating division). */
export function evalExpr(ast, env = {}) {
  const go = (n) => {
    switch (n.k) {
      case 'num': case 'str': case 'bool': case 'color': return n.v;
      case 'var': return Object.hasOwn(env, n.name) ? env[n.name] : undefined;
      case 'un': {
        const v = go(n.a);
        if (n.op !== '-') return !v;
        const isInt = n.type ? n.type === 'int' : (Number.isInteger(v) && !isFloatNode(n.a));
        return isInt ? ((-v) | 0) : -v;
      }
      case 'tern': return go(n.c) ? go(n.a) : go(n.b);
      case 'bin': {
        const a = go(n.a), b = go(n.b);
        const ints = n.a.type && n.b.type
          ? (n.a.type === 'int' && n.b.type === 'int')
          : (Number.isInteger(a) && Number.isInteger(b) && !isFloatNode(n.a) && !isFloatNode(n.b));
        switch (n.op) {
          case '.': return `${typeof a === 'boolean' ? Number(a) : a}${typeof b === 'boolean' ? Number(b) : b}`;
          case '+': return ints ? ((a + b) | 0) : a + b;
          case '-': return ints ? ((a - b) | 0) : a - b;
          case '*': return ints ? Math.imul(a, b) : a * b;
          case '/':
            if (b === 0) return 0;
            if (ints) return (a === INT32_MIN && b === -1) ? 0 : (Math.trunc(a / b) | 0);
            return a / b;
          case '%': return (b === 0 || (ints && b === -1)) ? 0 : ((a % b) | 0);
          case '<': return a < b; case '<=': return a <= b; case '>': return a > b; case '>=': return a >= b;
          case '==': return a === b; case '!=': return a !== b;
          case '&&': return Boolean(a) && Boolean(b);
          case '||': return Boolean(a) || Boolean(b);
        }
        return undefined;
      }
      case 'call': {
        const v = n.args.map(go);
        if (n.fn === 'abs') {
          const x = v[0];
          const isInt = n.type ? n.type === 'int' : (Number.isInteger(x) && !isFloatNode(n.args[0]));
          if (isInt) return x === INT32_MIN ? INT32_MAX : (Math.abs(x) | 0);
          return Math.abs(x);
        }
        if (n.fn === 'min') return Math.min(v[0], v[1]);
        if (n.fn === 'max') return Math.max(v[0], v[1]);
        let k = 1;
        const formatted = v[0].replace(/%([-+ 0#]*)(\d+)?(\.(\d+))?([a-zA-Z%])/g, (m, fl, wd, _p, prec, c) => {
          if (c === '%') return '%';
          const w = wd ? Number(wd) : 0;
          const p = prec === undefined ? 6 : Number(prec);
          if (w > 256) throw new ExprError('fmt() width must be at most 256', n.pos);
          if (prec !== undefined && p > 20) throw new ExprError('fmt() precision must be at most 20', n.pos);
          const x = v[k++];
          if (c === 's') {
            let s = String(x);
            if (prec !== undefined) s = truncateUtf8(s, p);
            if (s.length < w) s = fl.includes('-') ? s.padEnd(w, ' ') : s.padStart(w, ' ');
            return s;
          }
          let sign = '';
          let digits;
          if (c === 'f') {
            const num = Number(x);
            const neg = num < 0 || Object.is(num, -0);
            digits = Math.abs(num).toFixed(p);
            if (neg) sign = '-';
            else if (fl.includes('+')) sign = '+';
            else if (fl.includes(' ')) sign = ' ';
          } else if (c === 'u') {
            digits = String(Number(x) >>> 0);
          } else if (c === 'x') {
            const u = Number(x) >>> 0;
            digits = u.toString(16);
            if (fl.includes('#') && u !== 0) sign = '0x';
          } else if (c === 'X') {
            const u = Number(x) >>> 0;
            digits = u.toString(16).toUpperCase();
            if (fl.includes('#') && u !== 0) sign = '0X';
          } else {
            const num = Math.trunc(Number(x));
            if (num < 0) { sign = '-'; digits = String(-num); }
            else {
              digits = String(num);
              if (fl.includes('+')) sign = '+';
              else if (fl.includes(' ')) sign = ' ';
            }
          }
          const full = sign + digits;
          if (full.length >= w) return full;
          if (fl.includes('-')) return full.padEnd(w, ' ');
          if (fl.includes('0')) return sign + digits.padStart(w - sign.length, '0');
          return full.padStart(w, ' ');
        });
        return truncateUtf8(formatted, 63);
      }
    }
    return undefined;
  };
  return go(ast);
}

/** Split an attribute value: `{...}` is an expression, anything else a literal. */
export function exprOf(value) {
  const v = value.trim();
  return v.startsWith('{') && v.endsWith('}') ? v.slice(1, -1) : null;
}
