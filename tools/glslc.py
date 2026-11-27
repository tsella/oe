#!/usr/bin/env python3
# Copyright (c) 2026 Tom Sella (@tsella)
# SPDX-License-Identifier: MIT
"""
tools/glslc.py — Dual-Backend GLSL-Subset Compiler for ws-optimi (ESP32-S3)

Compiles a Shadertoy-style GLSL fragment shader (`vec3 mainImage(vec2 uv)`) into:
  1. --target vm   : Compact row-vectorized bytecode (.oesh, <512 B) for
                     oe_shader_vm (60 FPS on ESP32-S3, <5 ms live hot-reload
                     over USB-Serial/JTAG via --push).
  2. --target cpp  : Native zero-overhead IRAM_ATTR C++ oe_shader_row_fn_t
                     using oe_sh_* fixed-point LUTs (drop-in for any app).

Zero external dependencies (stdlib Python + POSIX termios for --push).
"""
import argparse
import glob
import math
import os
import re
import select
import struct
import sys
import termios
import time

# Opcodes must match components/oe_shader/include/oe_shader_vm.h
OP_NOP        = 0
OP_LOAD_CONST = 1
OP_LOAD_UNI   = 2
OP_MOV        = 3
OP_ADD        = 4
OP_SUB        = 5
OP_MUL        = 6
OP_DIV        = 7
OP_ADDC       = 8
OP_MULC       = 9
OP_NEG        = 10
OP_ABS        = 11
OP_FRACT      = 12
OP_FLOOR      = 13
OP_MIN        = 14
OP_MAX        = 15
OP_CLAMP01    = 16
OP_SIN        = 17
OP_COS        = 18
OP_LEN        = 19
OP_ATAN2      = 20
OP_STEP       = 21
OP_SMOOTH01   = 22
OP_MIX        = 23

UNI_TIME       = 0
UNI_TOUCH_X    = 1
UNI_TOUCH_Y    = 2
UNI_TOUCH_DOWN = 3
UNI_IMU_X      = 4
UNI_IMU_Y      = 5

OUT_PALETTE = 0
OUT_RGB     = 1

MAX_REGS   = 16
MAX_CONSTS = 32
MAX_INSNS  = 128

# ============================================================================
# Lexer & Recursive-Descent Parser (GLSL subset)
# ============================================================================
TOKEN_RE = re.compile(
    r"\s*(?:"
    r"(//[^\n]*)|"
    r"(/\*[\s\S]*?\*/)|"
    r"(\d+\.\d*|\.\d+|\d+)|"
    r"([A-Za-z_][A-Za-z0-9_]*)|"
    r"([+\-*/=(),;.{}\[\]])"
    r")"
)


def tokenize(src: str):
    tokens = []
    pos = 0
    n = len(src)
    while pos < n:
        if not src[pos:].strip():
            break
        m = TOKEN_RE.match(src, pos)
        if not m:
            raise SyntaxError(f"Unexpected character at offset {pos}: {src[pos:pos+16]!r}")
        pos = m.end()
        if m.group(1) or m.group(2):
            continue
        if m.group(3):
            tokens.append(("NUM", float(m.group(3))))
        elif m.group(4):
            tokens.append(("ID", m.group(4)))
        elif m.group(5):
            tokens.append(("SYM", m.group(5)))
    tokens.append(("EOF", None))
    return tokens


class Parser:
    def __init__(self, tokens):
        self.toks = tokens
        self.i = 0

    def peek(self, off=0):
        return self.toks[min(self.i + off, len(self.toks) - 1)]

    def eat(self, kind=None, val=None):
        k, v = self.peek()
        if kind and k != kind:
            raise SyntaxError(f"Expected {kind}, got {k} ({v!r})")
        if val is not None and v != val:
            raise SyntaxError(f"Expected {val!r}, got {v!r}")
        self.i += 1
        return v

    def parse_program(self):
        # Accept either bare statements or `vec3 mainImage(vec2 uv) { ... }`
        stmts = []
        while self.peek()[0] != "EOF":
            k0, v0 = self.peek(0)
            k1, v1 = self.peek(1)
            k2, v2 = self.peek(2)
            if k0 == "ID" and v0 in ("vec3", "void", "float") and k1 == "ID" and k2 == "SYM" and v2 == "(":
                self.eat("ID")
                fn_name = self.eat("ID")
                self.eat("SYM", "(")
                while self.peek()[0] != "EOF" and not (self.peek()[0] == "SYM" and self.peek()[1] == ")"):
                    self.i += 1
                self.eat("SYM", ")")
                self.eat("SYM", "{")
                while self.peek()[0] != "EOF" and not (self.peek()[0] == "SYM" and self.peek()[1] == "}"):
                    stmts.append(self.parse_stmt())
                self.eat("SYM", "}")
                if fn_name != "mainImage":
                    raise SyntaxError(f"Only mainImage(vec2 uv) is supported, got {fn_name}")
            else:
                stmts.append(self.parse_stmt())
        return stmts

    def parse_stmt(self):
        k, v = self.peek()
        if k == "ID" and v == "return":
            self.eat("ID", "return")
            expr = self.parse_expr()
            self.eat("SYM", ";")
            return ("RET", expr)
        if k == "ID" and v in ("float", "vec2", "vec3"):
            ty = self.eat("ID")
            name = self.eat("ID")
            self.eat("SYM", "=")
            expr = self.parse_expr()
            self.eat("SYM", ";")
            return ("DECL", ty, name, expr)
        if k == "ID" and self.peek(1) == ("SYM", "="):
            name = self.eat("ID")
            self.eat("SYM", "=")
            expr = self.parse_expr()
            self.eat("SYM", ";")
            return ("ASSIGN", name, expr)
        raise SyntaxError(f"Unexpected statement starting with {k} {v!r}")

    def parse_expr(self):
        left = self.parse_term()
        while self.peek()[0] == "SYM" and self.peek()[1] in ("+", "-"):
            op = self.eat("SYM")
            right = self.parse_term()
            left = ("BIN", op, left, right)
        return left

    def parse_term(self):
        left = self.parse_unary()
        while self.peek()[0] == "SYM" and self.peek()[1] in ("*", "/"):
            op = self.eat("SYM")
            right = self.parse_unary()
            left = ("BIN", op, left, right)
        return left

    def parse_unary(self):
        if self.peek() == ("SYM", "-"):
            self.eat("SYM", "-")
            return ("NEG", self.parse_unary())
        if self.peek() == ("SYM", "+"):
            self.eat("SYM", "+")
            return self.parse_unary()
        return self.parse_postfix()

    def parse_postfix(self):
        node = self.parse_primary()
        while self.peek() == ("SYM", "."):
            self.eat("SYM", ".")
            swiz = self.eat("ID")
            node = ("SWIZ", node, swiz)
        return node

    def parse_primary(self):
        k, v = self.peek()
        if k == "NUM":
            self.eat("NUM")
            return ("NUM", v)
        if k == "SYM" and v == "(":
            self.eat("SYM", "(")
            e = self.parse_expr()
            self.eat("SYM", ")")
            return e
        if k == "ID":
            name = self.eat("ID")
            if self.peek() == ("SYM", "("):
                self.eat("SYM", "(")
                args = []
                if self.peek() != ("SYM", ")"):
                    args.append(self.parse_expr())
                    while self.peek() == ("SYM", ","):
                        self.eat("SYM", ",")
                        args.append(self.parse_expr())
                self.eat("SYM", ")")
                return ("CALL", name, args)
            return ("VAR", name)
        raise SyntaxError(f"Unexpected token {k} {v!r}")


# ============================================================================
# Scalarized SSA IR (Shared by BOTH VM and C++ Backends!)
# ============================================================================
# Every SSA value is either:
#   ("C", float_val)          -> compile-time constant
#   ("S", ssa_id)             -> scalar value (index into ir.ops)
# Vectors are represented as Python tuples of 1, 2, or 3 SSA values!
class ScalarIR:
    def __init__(self):
        self.ops = []  # list of (op, args...) -> produces ("S", idx)
        # Pre-seed uv.x = S0, uv.y = S1
        self.uv_x = self._emit("UV_X")
        self.uv_y = self._emit("UV_Y")
        self.env = {
            "uv": (self.uv_x, self.uv_y),
            "iTime": (self._emit("UNI", UNI_TIME),),
            "iMouse": (self._emit("UNI", UNI_TOUCH_X), self._emit("UNI", UNI_TOUCH_Y)),
            "iTouch": (self._emit("UNI", UNI_TOUCH_DOWN),),
            "iImu": (self._emit("UNI", UNI_IMU_X), self._emit("UNI", UNI_IMU_Y)),
        }
        self.out_mode = None
        self.out_vals = None

    def _emit(self, op, *args):
        idx = len(self.ops)
        self.ops.append((op, *args))
        return ("S", idx)

    def broadcast(self, a, b):
        if len(a) == len(b):
            return a, b
        if len(a) == 1:
            return a * len(b), b
        if len(b) == 1:
            return a, b * len(a)
        raise ValueError(f"Vector length mismatch: {len(a)} vs {len(b)}")

    def broadcast3(self, a, b, c):
        n = max(len(a), len(b), len(c))
        res = []
        for v in (a, b, c):
            if len(v) == n:
                res.append(v)
            elif len(v) == 1:
                res.append(v * n)
            else:
                raise ValueError(f"Vector length mismatch: {len(a)} vs {len(b)} vs {len(c)}")
        return tuple(res)

    def s_bin(self, op, a, b):
        # Constant folding
        if a[0] == "C" and b[0] == "C":
            av, bv = a[1], b[1]
            if op == "+": return ("C", av + bv)
            if op == "-": return ("C", av - bv)
            if op == "*": return ("C", av * bv)
            if op == "/": return ("C", av / bv if bv != 0 else 0.0)
        if op == "+":
            if a[0] == "C" and a[1] == 0.0: return b
            if b[0] == "C" and b[1] == 0.0: return a
            return self._emit("ADD", a, b)
        if op == "-":
            if b[0] == "C" and b[1] == 0.0: return a
            return self._emit("SUB", a, b)
        if op == "*":
            if (a[0] == "C" and a[1] == 0.0) or (b[0] == "C" and b[1] == 0.0):
                return ("C", 0.0)
            if a[0] == "C" and a[1] == 1.0: return b
            if b[0] == "C" and b[1] == 1.0: return a
            return self._emit("MUL", a, b)
        if op == "/":
            if b[0] == "C" and b[1] != 0.0:
                return self.s_bin("*", a, ("C", 1.0 / b[1]))
            return self._emit("DIV", a, b)
        raise ValueError(f"Unknown binary op {op}")

    def s_un(self, op, a):
        if a[0] == "C":
            v = a[1]
            if op == "NEG": return ("C", -v)
            if op == "ABS": return ("C", abs(v))
            if op == "FRACT": return ("C", v - math.floor(v))
            if op == "FLOOR": return ("C", math.floor(v))
            if op == "SIN": return ("C", math.sin(v))
            if op == "COS": return ("C", math.cos(v))
            if op == "CLAMP01": return ("C", max(0.0, min(1.0, v)))
            if op == "SMOOTH01":
                t = max(0.0, min(1.0, v))
                return ("C", t * t * (3.0 - 2.0 * t))
        return self._emit(op, a)

    def eval_expr(self, node):
        kind = node[0]
        if kind == "NUM":
            return (("C", node[1]),)
        if kind == "VAR":
            name = node[1]
            if name not in self.env:
                raise NameError(f"Undefined variable: {name}")
            return self.env[name]
        if kind == "NEG":
            v = self.eval_expr(node[1])
            return tuple(self.s_un("NEG", c) for c in v)
        if kind == "BIN":
            _, op, l, r = node
            a, b = self.broadcast(self.eval_expr(l), self.eval_expr(r))
            return tuple(self.s_bin(op, ca, cb) for ca, cb in zip(a, b))
        if kind == "SWIZ":
            v = self.eval_expr(node[1])
            swiz = node[2]
            cmap = {"x": 0, "r": 0, "y": 1, "g": 1, "z": 2, "b": 2}
            out = []
            for ch in swiz:
                if ch not in cmap or cmap[ch] >= len(v):
                    raise ValueError(f"Invalid swizzle .{swiz} on vec{len(v)}")
                out.append(v[cmap[ch]])
            return tuple(out)
        if kind == "CALL":
            _, fn, raw_args = node
            if fn == "palette":
                if len(raw_args) != 1:
                    raise ValueError("palette(t) takes 1 scalar argument")
                t = self.eval_expr(raw_args[0])
                if len(t) != 1:
                    raise ValueError("palette(t) argument must be scalar")
                return ("PALETTE_TAG", t[0])
            args = [self.eval_expr(a) for a in raw_args]
            if fn == "vec2":
                flat = [c for a in args for c in a]
                if len(flat) == 1: flat = [flat[0], flat[0]]
                if len(flat) != 2: raise ValueError("vec2 requires 1 or 2 components")
                return tuple(flat)
            if fn == "vec3":
                flat = [c for a in args for c in a]
                if len(flat) == 1: flat = [flat[0], flat[0], flat[0]]
                if len(flat) != 3: raise ValueError("vec3 requires 1 or 3 components")
                return tuple(flat)
            if fn in ("sin", "cos", "abs", "fract", "floor"):
                if len(args) != 1:
                    raise ValueError(f"{fn}() takes 1 argument")
                op = fn.upper()
                return tuple(self.s_un(op, c) for c in args[0])
            if fn in ("min", "max"):
                if len(args) != 2:
                    raise ValueError(f"{fn}() takes 2 arguments")
                a, b = self.broadcast(args[0], args[1])
                op = fn.upper()
                return tuple(self._emit(op, ca, cb) for ca, cb in zip(a, b))
            if fn == "clamp":
                if len(args) != 3:
                    raise ValueError("clamp() takes 3 arguments")
                x, lo, hi = args
                if len(lo) == 1 and len(hi) == 1 and lo[0] == ("C", 0.0) and hi[0] == ("C", 1.0):
                    return tuple(self.s_un("CLAMP01", c) for c in x)
                x, lo, hi = self.broadcast3(x, lo, hi)
                return tuple(self._emit("MIN", self._emit("MAX", cx, clo), chi) for cx, clo, chi in zip(x, lo, hi))
            if fn == "length":
                if len(args) != 1:
                    raise ValueError("length() takes 1 argument")
                v = args[0]
                if len(v) == 2:
                    return (self._emit("LEN", v[0], v[1]),)
                if len(v) == 1:
                    return (self.s_un("ABS", v[0]),)
                raise ValueError("length() supports vec2 or float")
            if fn == "distance":
                if len(args) != 2:
                    raise ValueError("distance() takes 2 arguments")
                a, b = self.broadcast(args[0], args[1])
                d = tuple(self.s_bin("-", ca, cb) for ca, cb in zip(a, b))
                if len(d) == 2:
                    return (self._emit("LEN", d[0], d[1]),)
                if len(d) == 1:
                    return (self.s_un("ABS", d[0]),)
                raise ValueError("distance() supports vec2 or float")
            if fn == "dot":
                if len(args) != 2:
                    raise ValueError("dot() takes 2 arguments")
                a, b = self.broadcast(args[0], args[1])
                acc = self.s_bin("*", a[0], b[0])
                for ca, cb in zip(a[1:], b[1:]):
                    acc = self.s_bin("+", acc, self.s_bin("*", ca, cb))
                return (acc,)
            if fn == "atan":
                if len(args) != 2 or len(args[0]) != 1 or len(args[1]) != 1:
                    raise ValueError("atan(y, x) requires 2 scalar args")
                return (self._emit("ATAN2", args[0][0], args[1][0]),)
            if fn == "step":
                if len(args) != 2:
                    raise ValueError("step() takes 2 arguments")
                e, x = self.broadcast(args[0], args[1])
                return tuple(self._emit("STEP", ce, cx) for ce, cx in zip(e, x))
            if fn == "smoothstep":
                if len(args) != 3:
                    raise ValueError("smoothstep() takes 3 arguments")
                e0, e1, x = self.broadcast3(*args)
                out = []
                for c0, c1, cx in zip(e0, e1, x):
                    if c0 == ("C", 0.0) and c1 == ("C", 1.0):
                        out.append(self.s_un("SMOOTH01", cx))
                    else:
                        t = self.s_bin("/", self.s_bin("-", cx, c0), self.s_bin("-", c1, c0))
                        out.append(self.s_un("SMOOTH01", t))
                return tuple(out)
            if fn == "mix":
                if len(args) != 3:
                    raise ValueError("mix() takes 3 arguments")
                a, b, t = self.broadcast3(*args)
                return tuple(self._emit("MIX", ca, cb, ct) for ca, cb, ct in zip(a, b, t))
            raise NameError(f"Unsupported GLSL function: {fn}()")
        raise ValueError(f"Unknown AST node: {node}")

    def lower(self, stmts):
        for st in stmts:
            if st[0] == "DECL":
                _, ty, name, expr = st
                v = self.eval_expr(expr)
                want = {"float": 1, "vec2": 2, "vec3": 3}[ty]
                if len(v) == 1 and want > 1:
                    v = v * want
                if len(v) != want:
                    raise ValueError(f"Type mismatch for {ty} {name}: got vec{len(v)}")
                self.env[name] = v
            elif st[0] == "ASSIGN":
                _, name, expr = st
                if name not in self.env:
                    raise NameError(f"Assignment to undeclared variable {name}")
                v = self.eval_expr(expr)
                want = len(self.env[name])
                if len(v) == 1 and want > 1:
                    v = v * want
                if len(v) != want:
                    raise ValueError(f"Type mismatch assigning to {name}")
                self.env[name] = v
            elif st[0] == "RET":
                v = self.eval_expr(st[1])
                if isinstance(v, tuple) and len(v) == 2 and v[0] == "PALETTE_TAG":
                    self.out_mode = OUT_PALETTE
                    self.out_vals = (v[1],)
                elif isinstance(v, tuple) and len(v) == 3:
                    self.out_mode = OUT_RGB
                    self.out_vals = v
                elif isinstance(v, tuple) and len(v) == 1:
                    self.out_mode = OUT_PALETTE
                    self.out_vals = v
                else:
                    raise ValueError("return must be palette(t), vec3(r,g,b), or float")
                return
        raise ValueError("Shader must end with a return statement")


# ============================================================================
# Backend 1: Row-Vectorized Bytecode VM (.oesh)
# ============================================================================
def q8(val: float) -> int:
    iv = int(round(val * 256.0))
    return max(-32768, min(32767, iv))


def compile_vm(ir: ScalarIR, scale: int = 3) -> bytes:
    if scale not in (2, 3, 4):
        raise ValueError(f"VM target only supports scale 2..4, got {scale}")
    # 1. Dead-code elimination (only keep SSA nodes reachable from out_vals)
    live = set()
    stack = [v[1] for v in ir.out_vals if v[0] == "S"]
    while stack:
        sid = stack.pop()
        if sid in live:
            continue
        live.add(sid)
        for arg in ir.ops[sid][1:]:
            if isinstance(arg, tuple) and arg[0] == "S":
                stack.append(arg[1])
    live.add(0)  # uv.x -> r0
    live.add(1)  # uv.y -> r1
    order = sorted(live)

    # 2. Last-use liveness for linear-scan register allocation over r2..r15
    last_use = {}
    for step, sid in enumerate(order):
        for arg in ir.ops[sid][1:]:
            if isinstance(arg, tuple) and arg[0] == "S":
                last_use[arg[1]] = step
    for v in ir.out_vals:
        if v[0] == "S":
            last_use[v[1]] = len(order) + 1

    consts = []
    const_map = {}

    def intern_const(val: float) -> int:
        iv = q8(val)
        if iv not in const_map:
            if len(consts) >= MAX_CONSTS:
                raise ValueError(f"Constant pool overflow (> {MAX_CONSTS})")
            const_map[iv] = len(consts)
            consts.append(iv)
        return const_map[iv]

    reg_of = {0: 0, 1: 1}
    free_regs = list(range(MAX_REGS - 1, 1, -1))  # allocate r2..r15
    max_reg_used = 1
    insns = []

    def alloc_reg() -> int:
        nonlocal max_reg_used
        if not free_regs:
            raise ValueError(f"Out of VM registers (max {MAX_REGS}); simplify expression")
        r = free_regs.pop()
        if r > max_reg_used:
            max_reg_used = r
        return r

    def free_dead(step: int):
        for sid, lu in list(last_use.items()):
            if lu == step and sid in reg_of and reg_of[sid] >= 2:
                free_regs.append(reg_of.pop(sid))

    def ensure_reg(val):
        if val[0] == "S":
            return reg_of[val[1]], False
        r = alloc_reg()
        insns.append((OP_LOAD_CONST, r, intern_const(val[1]), 0))
        return r, True

    for step, sid in enumerate(order):
        if sid in (0, 1):
            continue
        node = ir.ops[sid]
        op = node[0]

        if op == "UNI":
            dst = alloc_reg()
            insns.append((OP_LOAD_UNI, dst, node[1], 0))
        elif op in ("ADD", "MUL"):
            a, b = node[1], node[2]
            if b[0] == "C" and a[0] == "S":
                ra = reg_of[a[1]]
                ci = intern_const(b[1])
                free_dead(step)
                dst = alloc_reg()
                insns.append((OP_ADDC if op == "ADD" else OP_MULC, dst, ra, ci))
            elif a[0] == "C" and b[0] == "S":
                rb = reg_of[b[1]]
                ci = intern_const(a[1])
                free_dead(step)
                dst = alloc_reg()
                insns.append((OP_ADDC if op == "ADD" else OP_MULC, dst, rb, ci))
            else:
                ra, ta = ensure_reg(a)
                rb, tb = ensure_reg(b)
                if ta: free_regs.append(ra)
                if tb: free_regs.append(rb)
                free_dead(step)
                dst = alloc_reg()
                insns.append((OP_ADD if op == "ADD" else OP_MUL, dst, ra, rb))
        elif op == "SUB" and node[2][0] == "C" and node[1][0] == "S":
            ra = reg_of[node[1][1]]
            ci = intern_const(-node[2][1])
            free_dead(step)
            dst = alloc_reg()
            insns.append((OP_ADDC, dst, ra, ci))
        elif op in ("SUB", "DIV", "MIN", "MAX", "LEN", "ATAN2", "STEP"):
            ra, ta = ensure_reg(node[1])
            rb, tb = ensure_reg(node[2])
            if ta: free_regs.append(ra)
            if tb: free_regs.append(rb)
            free_dead(step)
            dst = alloc_reg()
            op_map = {
                "SUB": OP_SUB, "DIV": OP_DIV, "MIN": OP_MIN, "MAX": OP_MAX,
                "LEN": OP_LEN, "ATAN2": OP_ATAN2, "STEP": OP_STEP,
            }
            insns.append((op_map[op], dst, ra, rb))
        elif op == "MIX":
            # OP_MIX: d = mix(d, b, t=a)
            va, vb, vt = node[1], node[2], node[3]
            rb, tb = ensure_reg(vb)
            rt, tt = ensure_reg(vt)
            dst = alloc_reg()
            if va[0] == "C":
                insns.append((OP_LOAD_CONST, dst, intern_const(va[1]), 0))
            else:
                insns.append((OP_MOV, dst, reg_of[va[1]], 0))
            insns.append((OP_MIX, dst, rt, rb))
            if tb: free_regs.append(rb)
            if tt: free_regs.append(rt)
            free_dead(step)
        elif op in ("NEG", "ABS", "FRACT", "FLOOR", "CLAMP01", "SIN", "COS", "SMOOTH01"):
            ra, ta = ensure_reg(node[1])
            if ta: free_regs.append(ra)
            free_dead(step)
            dst = alloc_reg()
            op_map = {
                "NEG": OP_NEG, "ABS": OP_ABS, "FRACT": OP_FRACT, "FLOOR": OP_FLOOR,
                "CLAMP01": OP_CLAMP01, "SIN": OP_SIN, "COS": OP_COS, "SMOOTH01": OP_SMOOTH01,
            }
            insns.append((op_map[op], dst, ra, 0))
        else:
            raise ValueError(f"Unhandled IR op {op}")

        reg_of[sid] = dst

    # Output registers
    out_regs = [0, 0, 0]
    for idx, v in enumerate(ir.out_vals):
        r, _ = ensure_reg(v)
        out_regs[idx] = r

    if len(insns) > MAX_INSNS:
        raise ValueError(f"Bytecode too large ({len(insns)} > {MAX_INSNS} insns)")

    num_regs = max(2, max_reg_used + 1)
    hdr = struct.pack(
        "<4sBBBBHBBBBH",
        b"OESH",
        1,
        scale,
        num_regs,
        len(consts),
        len(insns),
        ir.out_mode,
        out_regs[0],
        out_regs[1],
        out_regs[2],
        0,
    )
    cpool = b"".join(struct.pack("<h", c) for c in consts)
    ibytes = b"".join(struct.pack("<BBBB", *ins) for ins in insns)
    return hdr + cpool + ibytes, num_regs, len(consts), len(insns)


# ============================================================================
# Backend 2: Native IRAM_ATTR C++ oe_shader_row_fn_t Transpiler
# ============================================================================
def compile_cpp(ir: ScalarIR, name: str, scale: int = 3) -> str:
    live = set()
    stack = [v[1] for v in ir.out_vals if v[0] == "S"]
    while stack:
        sid = stack.pop()
        if sid in live:
            continue
        live.add(sid)
        for arg in ir.ops[sid][1:]:
            if isinstance(arg, tuple) and arg[0] == "S":
                stack.append(arg[1])
    live.add(0)
    live.add(1)
    order = sorted(live)

    def ref(v):
        if v[0] == "C":
            return str(q8(v[1]))
        if v[1] == 0:
            return "ux"
        if v[1] == 1:
            return "vy"
        return f"t{v[1]}"

    uni_expr = {
        UNI_TIME:       "(int32_t)((int32_t)(u->u_time * 256.0f) & 0x7FFF)",
        UNI_TOUCH_X:    "(((int32_t)u->u_touch_gx - 116) * 256) / 116",
        UNI_TOUCH_Y:    "(((int32_t)u->u_touch_gy - 116) * 256) / 116",
        UNI_TOUCH_DOWN: "(u->u_touch_down ? 256 : 0)",
        UNI_IMU_X:      "(int32_t)(u->u_imu_x * 256.0f)",
        UNI_IMU_Y:      "(int32_t)(u->u_imu_y * 256.0f)",
    }

    is_1x = (scale == 1)
    dst_ty = "uint16_t *__restrict dst_px" if is_1x else "uint32_t *__restrict dst_pairs"
    lines = [
        f"// Auto-generated by tools/glslc.py --target cpp (scale={scale})",
        "#pragma once",
        "#include <stdint.h>",
        '#include "oe_shader.h"',
        "#ifdef ESP_PLATFORM",
        '#include "esp_attr.h"',
        f"#define {name.upper()}_IRAM IRAM_ATTR",
        "#else",
        f"#define {name.upper()}_IRAM",
        "#endif",
        "",
        f"static void {name.upper()}_IRAM {name}_eval_row({dst_ty},",
        "                                          int gx0, int count, int gy,",
        "                                          const oe_shader_uniforms_t *u) {",
        f"    const int grid = (OE_DISP_W + {scale - 1}) / {scale};",
        "    const int half = grid >> 1;",
        "    const int32_t step_q16 = (512 << 16) / (grid > 1 ? grid : 1);",
        "    int32_t u_q16 = (gx0 - half) * step_q16;",
        "    const int32_t vy = ((gy - half) * step_q16) >> 16;",
    ]

    # Hoist all loop-invariant SSA nodes (uniforms + pure expressions of uniforms/constants,
    # e.g. sin(iTime), cos(iTime), hand direction vectors!) outside the pixel loop!
    hoisted = set()
    lines_hoist = []
    def emit_op_cpp(sid, indent):
        node = ir.ops[sid]
        op = node[0]
        if op == "UNI":
            return [f"{indent}const int32_t t{sid} = {uni_expr[node[1]]};"]
        if op == "ADD":
            return [f"{indent}const int32_t t{sid} = {ref(node[1])} + {ref(node[2])};"]
        if op == "SUB":
            return [f"{indent}const int32_t t{sid} = {ref(node[1])} - {ref(node[2])};"]
        if op == "MUL":
            return [f"{indent}const int32_t t{sid} = ({ref(node[1])} * {ref(node[2])}) >> 8;"]
        if op == "DIV":
            return [f"{indent}const int32_t d{sid} = {ref(node[2])}; const int32_t t{sid} = ({ref(node[1])} * 256) / (d{sid} ? d{sid} : 1);"]
        if op == "NEG":
            return [f"{indent}const int32_t t{sid} = -{ref(node[1])};"]
        if op == "ABS":
            r = ref(node[1])
            return [f"{indent}const int32_t t{sid} = ({r} < 0) ? -{r} : {r};"]
        if op == "FRACT":
            return [f"{indent}const int32_t t{sid} = {ref(node[1])} & 255;"]
        if op == "FLOOR":
            return [f"{indent}const int32_t t{sid} = {ref(node[1])} & ~255;"]
        if op == "MIN":
            a, b = ref(node[1]), ref(node[2])
            return [f"{indent}const int32_t t{sid} = ({a} < {b}) ? {a} : {b};"]
        if op == "MAX":
            a, b = ref(node[1]), ref(node[2])
            return [f"{indent}const int32_t t{sid} = ({a} > {b}) ? {a} : {b};"]
        if op == "CLAMP01":
            r = ref(node[1])
            return [f"{indent}const int32_t t{sid} = ({r} < 0) ? 0 : (({r} > 256) ? 256 : {r});"]
        if op == "SIN":
            return [f"{indent}const int32_t t{sid} = g_oe_sh_sin[(({ref(node[1])} * 41) >> 8) & 255] << 1;"]
        if op == "COS":
            return [f"{indent}const int32_t t{sid} = g_oe_sh_sin[((({ref(node[1])} * 41) >> 8) + 64) & 255] << 1;"]
        if op == "LEN":
            return [f"{indent}const int32_t t{sid} = oe_sh_dist({ref(node[1])}, {ref(node[2])});"]
        if op == "ATAN2":
            return [f"{indent}const int32_t t{sid} = ((int32_t)oe_sh_atan2({ref(node[1])}, {ref(node[2])}) * 1608) >> 8;"]
        if op == "STEP":
            return [f"{indent}const int32_t t{sid} = ({ref(node[2])} >= {ref(node[1])}) ? 256 : 0;"]
        if op == "SMOOTH01":
            r = ref(node[1])
            return [
                f"{indent}const int32_t s{sid} = ({r} < 0) ? 0 : (({r} > 256) ? 256 : {r});",
                f"{indent}const int32_t t{sid} = (s{sid} * s{sid} * (768 - 2 * s{sid})) >> 16;",
            ]
        if op == "MIX":
            a, b, t = ref(node[1]), ref(node[2]), ref(node[3])
            return [f"{indent}const int32_t t{sid} = {a} + ((({b} - {a}) * {t}) >> 8);"]
        return []

    for sid in order:
        if sid in (0, 1):
            continue
        node = ir.ops[sid]
        # Any op that does not depend on ux (sid=0) is row-invariant (depends only on vy, uniforms, consts)!
        deps_ux = any(isinstance(arg, tuple) and arg[0] == "S" and (arg[1] == 0 or (arg[1] != 1 and arg[1] not in hoisted)) for arg in node[1:])
        if not deps_ux:
            lines_hoist.extend(emit_op_cpp(sid, "    "))
            hoisted.add(sid)

    lines.extend(lines_hoist)
    if ir.out_mode == OUT_PALETTE:
        lines.append("    const uint32_t *__restrict pal = u->u_pal32;")
    lines.append("    for (int i = 0; i < count; i++) {")
    lines.append("        const int32_t ux = u_q16 >> 16;")
    lines.append("        u_q16 += step_q16;")

    for sid in order:
        if sid in (0, 1) or sid in hoisted:
            continue
        lines.extend(emit_op_cpp(sid, "        "))

    if ir.out_mode == OUT_PALETTE:
        if is_1x:
            lines.append(f"        dst_px[i] = (uint16_t)(pal[{ref(ir.out_vals[0])} & 255] & 0xFFFFu);")
        else:
            lines.append(f"        dst_pairs[i] = pal[{ref(ir.out_vals[0])} & 255];")
    else:
        rr, rg, rb = ref(ir.out_vals[0]), ref(ir.out_vals[1]), ref(ir.out_vals[2])
        lines += [
            f"        int32_t r = {rr}; if (r < 0) r = 0; else if (r > 255) r = 255;",
            f"        int32_t g = {rg}; if (g < 0) g = 0; else if (g > 255) g = 255;",
            f"        int32_t b = {rb}; if (b < 0) b = 0; else if (b > 255) b = 255;",
            "        uint16_t c = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));",
            "        uint16_t be = (uint16_t)((c >> 8) | (c << 8));",
            "        dst_px[i] = be;" if is_1x else "        dst_pairs[i] = ((uint32_t)be << 16) | be;",
        ]
    lines += [
        "    }",
        "}",
        "",
    ]
    if not is_1x:
        lines += [
            f"static const oe_shader_t g_shader_{name} = {{",
            f'    "{name}",',
            f"    {scale},",
            f"    {name}_eval_row,",
            "};",
            "",
        ]
    return "\n".join(lines)


# ============================================================================
# Live USB-Serial/JTAG Hot-Reload Push ('U' + uint16_t len + .oesh bytes)
# ============================================================================
def push_vm_blob(blob: bytes, port: str = None):
    if not port:
        ports = sorted(glob.glob("/dev/cu.usbmodem*"))
        if not ports:
            raise RuntimeError("No /dev/cu.usbmodem* port found")
        port = ports[0]
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        attrs = termios.tcgetattr(fd)
        attrs[0] = attrs[1] = attrs[3] = 0
        attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        attrs[4] = attrs[5] = termios.B115200
        termios.tcsetattr(fd, termios.TCSANOW, attrs)
        # Drain pending log output briefly
        t0 = time.monotonic()
        while time.monotonic() - t0 < 0.12:
            r, _, _ = select.select([fd], [], [], 0.02)
            if r:
                os.read(fd, 8192)
        pkt = b"U" + struct.pack("<H", len(blob)) + blob
        t_send = time.monotonic()
        sent = 0
        while sent < len(pkt):
            _, w, _ = select.select([], [fd], [], 2.0)
            if not w:
                raise TimeoutError("Serial write timeout")
            sent += os.write(fd, pkt[sent:])
        buf = bytearray()
        deadline = time.monotonic() + 3.0
        while time.monotonic() < deadline:
            r, _, _ = select.select([fd], [], [], 0.05)
            if r:
                c = os.read(fd, 4096)
                if c:
                    buf.extend(c)
                    if b"<<<SHVM_OK>>>" in buf:
                        ms = (time.monotonic() - t_send) * 1000.0
                        print(f"Hot-reloaded {len(blob)} B shader on {port} in {ms:.1f} ms!")
                        return
                    if b"<<<SHVM_ERR>>>" in buf:
                        raise RuntimeError("Device rejected shader bytecode (<<<SHVM_ERR>>>)")
        raise TimeoutError(f"Timed out waiting for <<<SHVM_OK>>> (rx: {bytes(buf[-120:])!r})")
    finally:
        os.close(fd)


def emit_c_header(blob: bytes, sym: str) -> str:
    hex_rows = []
    for i in range(0, len(blob), 16):
        hex_rows.append("    " + ", ".join(f"0x{b:02X}" for b in blob[i:i + 16]) + ",")
    return (
        f"// Auto-generated by tools/glslc.py --target vm ({len(blob)} bytes)\n"
        "#pragma once\n"
        "#include <stdint.h>\n\n"
        f"static const uint8_t {sym}_oesh[{len(blob)}] = {{\n"
        + "\n".join(hex_rows)
        + "\n};\n"
    )


def main():
    ap = argparse.ArgumentParser(description="GLSL-subset compiler for ws-optimi (VM bytecode & native C++)")
    ap.add_argument("input", nargs="?", help="Input .glsl file")
    ap.add_argument("--target", choices=("vm", "cpp"), default="vm", help="Backend: vm (.oesh bytecode) or cpp (IRAM_ATTR C++)")
    ap.add_argument("--scale", type=int, choices=(1, 2, 3, 4), default=None, help="Pixel block scale (1=466x466 native cpp, 2=233x233, 3=156x156, 4=117x117; default: 4 for vm, 3 for cpp)")
    ap.add_argument("--name", default=None, help="Symbol name for C++/header output (default: stem of input)")
    ap.add_argument("-o", "--out", default=None, help="Output file path (.oesh, .h, or .cpp)")
    ap.add_argument("--c-header", action="store_true", help="With --target vm: emit a C uint8_t[] header instead of raw binary")
    ap.add_argument("--push", action="store_true", help="With --target vm: hot-reload bytecode live onto ESP32-S3 over USB")
    ap.add_argument("--stop", action="store_true", help="Exit live VM shader mode on the board (sends 0-byte 'U')")
    ap.add_argument("--port", default=None, help="Serial port for --push/--stop (default: auto /dev/cu.usbmodem*)")
    args = ap.parse_args()

    if args.stop:
        push_vm_blob(b"", args.port)
        return

    if not args.input:
        ap.error("input .glsl file is required (unless --stop is passed)")
    if args.scale is None:
        args.scale = 4 if args.target == "vm" else 3
    if args.target == "vm" and args.scale == 1:
        ap.error("--target vm only supports --scale 2, 3, or 4 (scale 1 requires --target cpp)")

    sym_re = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
    if args.name is not None:
        sym = args.name
        if not sym_re.match(sym):
            raise ValueError(f"Invalid --name {sym!r}: must match ^[A-Za-z_][A-Za-z0-9_]*$")
    else:
        sym = re.sub(r"[^A-Za-z0-9_]", "_", os.path.splitext(os.path.basename(args.input))[0])
        if not sym or sym[0].isdigit():
            sym = "_" + sym
        if not sym_re.match(sym):
            raise ValueError(f"Invalid derived symbol name {sym!r}: must match ^[A-Za-z_][A-Za-z0-9_]*$")

    with open(args.input, "r", encoding="utf-8") as f:
        src = f.read()

    stmts = Parser(tokenize(src)).parse_program()
    ir = ScalarIR()
    ir.lower(stmts)

    if args.target == "vm":
        blob, nregs, nconsts, ninsns = compile_vm(ir, args.scale)
        print(f"glslc [vm]: {args.input} -> {len(blob)} B (scale={args.scale}, regs={nregs}, consts={nconsts}, insns={ninsns})")
        if args.out:
            if args.c_header:
                with open(args.out, "w", encoding="utf-8") as f:
                    f.write(emit_c_header(blob, sym))
            else:
                with open(args.out, "wb") as f:
                    f.write(blob)
        elif args.c_header:
            sys.stdout.write(emit_c_header(blob, sym))
        if args.push:
            push_vm_blob(blob, args.port)
    else:
        cpp = compile_cpp(ir, sym, args.scale)
        print(f"glslc [cpp]: {args.input} -> {len(cpp)} B C++ ({sym}_eval_row, scale={args.scale})", file=sys.stderr)
        if args.out:
            with open(args.out, "w", encoding="utf-8") as f:
                f.write(cpp)
        else:
            sys.stdout.write(cpp)


if __name__ == "__main__":
    main()
