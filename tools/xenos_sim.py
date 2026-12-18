#!/usr/bin/env python3
"""leon360: the console's GX shaders run on xost's simulator, checked against their own SPIR-V.

tools/shader_check.py only asks whether xost (the compiler vulkan4xenon runs on the console) takes a shader. This runs
what it makes: each SPIR-V file is compiled as vulkan4xenon compiles it (xsdk_xsc_compile, the optimiser on) and, for
comparison, with the optimiser off, then run on xenos-toolchain/xdis/simulate.py (the Xenos ALU and control flow as
Xenia's interpreter has them) for random but GX-like inputs: blocks filled by their members' names as gx_vk.cpp fills
them (matrices, lights, the viewport, TEV registers, fog), vertices and interpolants in the ranges the game gives. The
reference is this file's interpreter of the SPIR-V itself, so a difference is xost's, not the GLSL's. Prints each
shader that differs, and the totals. Run it in the xSDK distro on the shaders tools/shader_check.py --keep wrote and
glslang compiled (NAME.vert.spv, NAME.frag.spv):

    python3 tools/xenos_sim.py /opt/leon360-xsdk/work/xshaders [--trials N] [--jobs N] [--only NAME]
"""
import argparse
import concurrent.futures
import math
import os
import random
import struct
import sys
import zlib
from pathlib import Path

XOST = Path(os.environ.get("XOST", "/opt/leon360-xsdk/deps/xsdk/xenos-toolchain"))

# ---------------------------------------------------------------------------------------------------------------
# SPIR-V reference interpreter: the subset glslang makes of the GX shaders (gx_gl_shader.cpp, LEON360_FLOAT_TEV).

TYPE_AND_RESULT = {1, 12, 41, 42, 43, 44, 46, 54, 55, 57, 59, 61, 65, 66, 79, 80, 81, 82, 83, 84, 86, 87, 88, 89,
                   90, 91, 92, 100, 109, 110, 111, 112, 124, 126, 127, 128, 129, 130, 131, 132, 133, 134, 135, 136,
                   137, 138, 139, 140, 141, 142, 143, 144, 145, 146, 148, 154, 155, 156, 157, 164, 165, 166, 167,
                   168, 169, 170, 171, 172, 173, 174, 175, 176, 177, 178, 179, 180, 181, 182, 183, 184, 185, 186,
                   187, 188, 189, 190, 191, 194, 195, 196, 197, 198, 199, 200, 245}
RESULT_ONLY = {11, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 248}
INPUT, UNIFORM, OUTPUT, PRIVATE, FUNCTION, PUSH, UNIFORM_CONSTANT = 1, 2, 3, 6, 7, 9, 0
LOCATION, BINDING, SET, OFFSET, ARRAY_STRIDE, BUILTIN = 30, 33, 34, 35, 6, 11


class Killed(Exception):
    pass


def f32(x):
    """x as a single holds it."""
    if type(x) is not float or x != x or x in (math.inf, -math.inf):
        return x
    try:
        return struct.unpack("<f", struct.pack("<f", x))[0]
    except OverflowError:
        return math.copysign(math.inf, x)


def cw(fn, *args):
    """fn component by component over scalars and equal vectors."""
    n = next((len(a) for a in args if isinstance(a, list)), None)
    if n is None:
        return fn(*args)
    return [fn(*(a[i] if isinstance(a, list) else a for a in args)) for i in range(n)]


def fdiv(a, b):
    if b == 0.0:
        if a == 0.0 or a != a:
            return math.nan
        return math.copysign(math.inf, a) * math.copysign(1.0, b)
    return a / b


def ffloor(x):
    return x if x != x or x in (math.inf, -math.inf) else float(math.floor(x))


def fmod(x, y):
    return x - y * ffloor(fdiv(x, y))


def fmax(a, b):
    return b if a < b else a


def fmin(a, b):
    return b if b < a else a


def isqrt(x):
    if x == 0.0:
        return math.inf
    return math.nan if x < 0 or x != x else 1.0 / math.sqrt(x)


def fsqrt(x):
    return math.nan if x < 0 or x != x else math.sqrt(x)


def exp2(x):
    try:
        return 2.0 ** x
    except OverflowError:
        return math.inf


def smoothstep(e0, e1, x):
    t = min(max(fdiv(x - e0, e1 - e0), 0.0), 1.0)
    return t * t * (3.0 - 2.0 * t)


def ftrunc(x):
    return 0 if x != x or x in (math.inf, -math.inf) else int(x)


GLSL = {
    1: lambda x: cw(lambda v: float(math.floor(v + 0.5)), x), 3: lambda x: cw(lambda v: float(ftrunc(v)), x),
    4: lambda x: cw(abs, x), 6: lambda x: cw(lambda v: (v > 0) - (v < 0) + 0.0, x),
    8: lambda x: cw(ffloor, x), 9: lambda x: cw(lambda v: -ffloor(-v), x), 10: lambda x: cw(lambda v: v - ffloor(v), x),
    13: lambda x: cw(math.sin, x), 14: lambda x: cw(math.cos, x), 26: lambda x, y: cw(lambda a, b: a ** b, x, y),
    27: lambda x: cw(math.exp, x), 29: lambda x: cw(exp2, x), 30: lambda x: cw(math.log2, x),
    31: lambda x: cw(fsqrt, x), 32: lambda x: cw(isqrt, x), 37: lambda a, b: cw(fmin, a, b),
    40: lambda a, b: cw(fmax, a, b), 43: lambda x, lo, hi: cw(lambda v, l, h: fmin(fmax(v, l), h), x, lo, hi),
    46: lambda x, y, a: cw(lambda p, q, r: p * (1.0 - r) + q * r, x, y, a),
    48: lambda e, x: cw(lambda a, b: 0.0 if b < a else 1.0, e, x), 49: lambda a, b, x: cw(smoothstep, a, b, x),
    50: lambda a, b, c: cw(lambda p, q, r: p * q + r, a, b, c),
    66: lambda v: fsqrt(sum(c * c for c in v)) if isinstance(v, list) else abs(v),
    69: lambda v: [c * isqrt(sum(d * d for d in v)) for c in v] if isinstance(v, list) else math.copysign(1.0, v),
}


def deep(v):
    return [deep(x) for x in v] if isinstance(v, list) else v


class Spirv:
    def __init__(self, data):
        words = struct.unpack(f"<{len(data) // 4}I", data)
        self.ins = []
        i = 5
        while i < len(words):
            wc, op = words[i] >> 16, words[i] & 0xFFFF
            ops = list(words[i + 1:i + wc])
            rt = rid = None
            if op in TYPE_AND_RESULT:
                rt, rid, ops = ops[0], ops[1], ops[2:]
            elif op in RESULT_ONLY:
                rid, ops = ops[0], ops[1:]
            self.ins.append((op, rt, rid, ops))
            i += wc
        self.types, self.consts, self.deco, self.mdeco, self.names, self.mnames = {}, {}, {}, {}, {}, {}
        self.funcs, self.globals, self.entry, self.model = {}, {}, None, None
        func = None
        for op, rt, rid, ops in self.ins:
            if op == 5:
                self.names[ops[0]] = self.string(ops[1:])
            elif op == 6:
                self.mnames[(ops[0], ops[1])] = self.string(ops[2:])
            elif op == 71:
                self.deco.setdefault(ops[0], {})[ops[1]] = ops[2:]
            elif op == 72:
                self.mdeco.setdefault((ops[0], ops[1]), {})[ops[2]] = ops[3:]
            elif op == 15:
                self.model, self.entry = ops[0], ops[1]
            elif 19 <= op <= 39:
                self.types[rid] = (op, ops)
            elif op == 43:
                kind = self.types[rt]
                if kind[0] == 22:
                    self.consts[rid] = struct.unpack("<f", struct.pack("<I", ops[0]))[0]
                else:
                    v = ops[0]
                    self.consts[rid] = v - (1 << 32) if kind[1][1] and v >= 1 << 31 else v
            elif op in (41, 42):
                self.consts[rid] = op == 41
            elif op == 44:
                self.consts[rid] = [deep(self.consts[c]) for c in ops]
            elif op == 46:
                self.consts[rid] = self.zero(rt)
            elif op == 54:
                func = {"params": [], "blocks": {}, "first": None}
                self.funcs[rid] = func
            elif op == 56:
                func = None
            elif func is not None:
                if op == 55:
                    func["params"].append(rid)
                elif op == 248:
                    block = func["blocks"].setdefault(rid, [])
                    func["first"] = func["first"] or rid
                else:
                    block.append((op, rt, rid, ops))
            elif op == 59:
                self.globals[rid] = (rt, ops[0])

    @staticmethod
    def string(words):
        raw = struct.pack(f"<{len(words)}I", *words)
        return raw[:raw.index(b"\0")].decode()

    def zero(self, t):
        op, ops = self.types[t]
        if op == 20:
            return False
        if op == 21:
            return 0
        if op == 22:
            return 0.0
        if op in (23, 24):
            return [self.zero(ops[0]) for _ in range(ops[1])]
        if op == 28:
            return [self.zero(ops[0]) for _ in range(self.consts[ops[1]])]
        if op == 30:
            return [self.zero(m) for m in ops]
        return None

    def read(self, t, data, at):
        """A block member of type t at byte at, as std140 lays it out (the Offset and ArrayStride decorations)."""
        op, ops = self.types[t]
        if op == 22:
            return struct.unpack_from("<f", data, at)[0] if at + 4 <= len(data) else 0.0
        if op == 21:
            return struct.unpack_from("<i", data, at)[0] if at + 4 <= len(data) else 0
        if op == 23:
            return [self.read(ops[0], data, at + 4 * i) for i in range(ops[1])]
        if op == 24:
            return [self.read(ops[0], data, at + 16 * i) for i in range(ops[1])]
        if op == 28:
            stride = self.deco.get(t, {}).get(ARRAY_STRIDE, [16])[0]
            return [self.read(ops[0], data, at + stride * i) for i in range(self.consts[ops[1]])]
        if op == 30:
            return [self.read(m, data, at + self.mdeco.get((t, i), {}).get(OFFSET, [0])[0]) for i, m in enumerate(ops)]
        raise ValueError(f"block member of type op {op}")

    def block_members(self, var):
        """(name, offset, type) of a block variable's members."""
        t = self.types[self.globals[var][0]][1][1]
        return [(self.mnames.get((t, i), ""), self.mdeco.get((t, i), {}).get(OFFSET, [0])[0], m)
                for i, m in enumerate(self.types[t][1])]

    def run(self, inputs, blocks, push, samplers, texture):
        """Runs the entry point. inputs: location -> 4 floats; blocks: (set, binding) -> bytes; push: bytes;
        samplers: (set, binding) -> fetch slot; texture(slot, coords, bias). Returns (outputs location -> list,
        position or None, killed)."""
        self.cells = {}
        outputs = {}
        for var, (ptr_t, storage) in self.globals.items():
            pointee = self.types[ptr_t][1][1]
            d = self.deco.get(var, {})
            if storage == INPUT:
                v = inputs.get(d.get(LOCATION, [None])[0], [0.0] * 4)
                op, ops = self.types[pointee]
                value = v[0] if op == 22 else list(v[:ops[1]]) if op == 23 else self.zero(pointee)
            elif storage == UNIFORM:
                value = self.read(pointee, blocks.get((d.get(SET, [0])[0], d.get(BINDING, [0])[0]), b""), 0)
            elif storage == PUSH:
                value = self.read(pointee, push, 0)
            elif storage == UNIFORM_CONSTANT:
                value = ("tex", samplers.get((d.get(SET, [0])[0], d.get(BINDING, [0])[0]), 0))
            else:
                value = self.zero(pointee)
            self.cells[var] = [value]
            if storage == OUTPUT:
                outputs[var] = pointee
        self.texture = texture
        killed = False
        try:
            self.call(self.entry, [])
        except Killed:
            killed = True
        result, position = {}, None
        for var, pointee in outputs.items():
            d = self.deco.get(var, {})
            value = self.cells[var][0]
            if LOCATION in d:
                result[d[LOCATION][0]] = value if isinstance(value, list) else [value]
            elif self.types[pointee][0] == 30:
                for i in range(len(self.types[pointee][1])):
                    if self.mdeco.get((pointee, i), {}).get(BUILTIN, [None])[0] == 0:
                        position = value[i]
            elif d.get(BUILTIN, [None])[0] == 0:
                position = value
        return result, position, killed

    def value(self, env, i):
        if i in env:
            return env[i]
        if i in self.consts:
            return deep(self.consts[i])
        if i in self.cells:
            return (self.cells[i], ())
        raise KeyError(f"SPIR-V id {i}")

    @staticmethod
    def get(ptr):
        cell, path = ptr
        v = cell[0]
        for p in path:
            v = v[p]
        return deep(v)

    @staticmethod
    def put(ptr, value):
        cell, path = ptr
        if not path:
            cell[0] = value
            return
        v = cell[0]
        for p in path[:-1]:
            v = v[p]
        v[path[-1]] = value

    def call(self, fid, args):
        func = self.funcs[fid]
        env = dict(zip(func["params"], args))
        label, prev = func["first"], None
        while True:
            jump = None
            for op, rt, rid, ops in func["blocks"][label]:
                V = lambda k: self.value(env, ops[k])  # noqa: E731
                if op == 245:  # Phi
                    for k in range(0, len(ops), 2):
                        if ops[k + 1] == prev:
                            env[rid] = self.value(env, ops[k])
                elif op == 59:
                    env[rid] = ([self.value(env, ops[1]) if len(ops) > 1 else self.zero(self.types[rt][1][1])], ())
                elif op == 61:
                    env[rid] = self.get(V(0))
                elif op == 62:
                    self.put(V(0), V(1))
                elif op in (65, 66):
                    cell, path = V(0)
                    env[rid] = (cell, path + tuple(int(self.value(env, k)) for k in ops[1:]))
                elif op in (129, 131, 133, 136, 141, 127, 126, 142, 128, 130, 132, 135, 139):
                    a = V(0)
                    if op in (126, 127):
                        env[rid] = cw(lambda x: -x, a)
                        continue
                    b = V(1)
                    fn = {129: lambda x, y: f32(x + y), 131: lambda x, y: f32(x - y), 133: lambda x, y: f32(x * y),
                          142: lambda x, y: f32(x * y), 136: lambda x, y: f32(fdiv(x, y)),
                          141: lambda x, y: f32(fmod(x, y)), 128: lambda x, y: x + y, 130: lambda x, y: x - y,
                          132: lambda x, y: x * y, 135: lambda x, y: int(x / y) if y else 0,
                          139: lambda x, y: x % y if y else 0}[op]
                    env[rid] = cw(fn, a, b)
                elif op == 148:
                    env[rid] = f32(sum(x * y for x, y in zip(V(0), V(1))))
                elif op == 80:
                    t = self.types[rt]
                    if t[0] == 23:
                        flat = []
                        for k in range(len(ops)):
                            x = V(k)
                            flat += x if isinstance(x, list) else [x]
                        env[rid] = flat
                    else:
                        env[rid] = [V(k) for k in range(len(ops))]
                elif op == 81:
                    v = V(0)
                    for k in ops[1:]:
                        v = v[k]
                    env[rid] = deep(v)
                elif op == 82:
                    obj, comp = V(0), V(1)
                    target = comp
                    for k in ops[2:-1]:
                        target = target[k]
                    target[ops[-1]] = obj
                    env[rid] = comp
                elif op == 79:
                    a, b = V(0), V(1)
                    both = (a if isinstance(a, list) else [a]) + (b if isinstance(b, list) else [b])
                    env[rid] = [both[k] if k != 0xFFFFFFFF else 0.0 for k in ops[2:]]
                elif op == 83:
                    env[rid] = V(0)
                elif op == 12:
                    env[rid] = cw(f32, GLSL[ops[1]](*[self.value(env, k) for k in ops[2:]]))
                elif op == 110:
                    env[rid] = cw(ftrunc, V(0))
                elif op == 111:
                    env[rid] = cw(float, V(0))
                elif op in (180, 181, 182, 183, 184, 185, 186, 187, 188, 189, 190, 191, 170, 171, 173, 175, 177, 179):
                    unordered = op in (181, 183, 185, 187, 189, 191)
                    base = {180: "eq", 181: "eq", 182: "ne", 183: "ne", 184: "lt", 185: "lt", 186: "gt", 187: "gt",
                            188: "le", 189: "le", 190: "ge", 191: "ge", 170: "eq", 171: "ne", 173: "gt", 175: "ge",
                            177: "lt", 179: "le"}[op]
                    cmp = {"eq": lambda x, y: x == y, "ne": lambda x, y: x != y, "lt": lambda x, y: x < y,
                           "gt": lambda x, y: x > y, "le": lambda x, y: x <= y, "ge": lambda x, y: x >= y}[base]

                    def compare(x, y, cmp=cmp, unordered=unordered):
                        return unordered if x != x or y != y else cmp(x, y)

                    env[rid] = cw(compare, V(0), V(1))
                elif op == 169:
                    c, a, b = V(0), V(1), V(2)
                    env[rid] = cw(lambda p, x, y: x if p else y, c, a, b) if isinstance(c, list) else (a if c else b)
                elif op in (166, 167, 168, 164, 165):
                    env[rid] = cw({166: lambda x, y: x or y, 167: lambda x, y: x and y, 164: lambda x, y: x == y,
                                   165: lambda x, y: x != y}[op], V(0), V(1)) if op != 168 else cw(lambda x: not x, V(0))
                elif op in (154, 155):
                    env[rid] = (any if op == 154 else all)(V(0))
                elif op == 86:
                    env[rid] = V(0)
                elif op in (87, 88):
                    tex, coord = V(0), V(1)
                    bias = None
                    if len(ops) > 2:
                        mask, extra = ops[2], ops[3:]
                        if mask & 1:
                            bias = self.value(env, extra[0])
                        if mask & 2:
                            bias = ("lod", self.value(env, extra[0]))
                    env[rid] = [f32(x) for x in self.texture(tex[1], coord, bias)]
                elif op == 57:
                    env[rid] = self.call(ops[0], [self.value(env, k) for k in ops[1:]])
                elif op in (246, 247):
                    pass
                elif op == 249:
                    jump = ops[0]
                    break
                elif op == 250:
                    jump = ops[1] if V(0) else ops[2]
                    break
                elif op == 253:
                    return None
                elif op == 254:
                    return V(0)
                elif op in (252, 4416, 5380):
                    raise Killed()
                elif op == 1:
                    env[rid] = self.zero(rt)
                else:
                    raise NotImplementedError(f"SPIR-V op {op}")
            if jump is None:
                raise RuntimeError("a block without a branch")
            prev, label = label, jump


# ---------------------------------------------------------------------------------------------------------------
# GX-like inputs.

def rotation(rng):
    """A random rotation's rows."""
    a, b, c = (rng.uniform(-math.pi, math.pi) for _ in range(3))
    ca, sa, cb, sb, cc, sc = math.cos(a), math.sin(a), math.cos(b), math.sin(b), math.cos(c), math.sin(c)
    return [[cb * cc, -cb * sc, sb], [sa * sb * cc + ca * sc, -sa * sb * sc + ca * cc, -sa * cb],
            [-ca * sb * cc + sa * sc, ca * sb * sc + sa * cc, ca * cb]]


def member_values(name, count, rng, ortho):
    """count vec4s for a block member, as gx_vk.cpp's blocks hold them in a frame of the game."""
    v = []
    if name == "posTex":
        for k in range(count // 3 + 1):
            if k < 10:  # position matrices: a model in front of the camera
                r, s = rotation(rng), rng.uniform(0.5, 2.0)
                t = [rng.uniform(-400, 400), rng.uniform(-300, 300), rng.uniform(-3000, -200)]
                if ortho:
                    t = [rng.uniform(0, 512), rng.uniform(0, 448), rng.uniform(-10, 0)]
                v += [[r[i][0] * s, r[i][1] * s, r[i][2] * s, t[i]] for i in range(3)]
            else:  # texture matrices
                v += [[rng.uniform(-1, 1) for _ in range(3)] + [rng.uniform(-1, 1)] for _ in range(3)]
    elif name == "nrmMtx":
        for _ in range(count // 3 + 1):
            v += [row + [0.0] for row in rotation(rng)]
    elif name == "postMtx":
        v = [[rng.uniform(-1, 1) for _ in range(4)] for _ in range(count)]
    elif name == "lights":
        for _ in range(count // 5 + 1):
            d = [rng.gauss(0, 1) for _ in range(3)]
            n = math.sqrt(sum(x * x for x in d)) or 1.0
            cos = rng.choice([[1.0, 0.0, 0.0], [rng.uniform(-1, 1) for _ in range(3)]])
            v += [[rng.uniform(0, 1) for _ in range(4)], cos + [0.0],
                  [rng.uniform(0.5, 1.5), rng.uniform(0, 0.01), rng.uniform(0, 1e-5), 0.0],
                  [rng.uniform(-2000, 2000), rng.uniform(-2000, 2000), rng.uniform(-3000, 500), 0.0],
                  [x / n for x in d] + [0.0]]
    elif name == "matAmb":
        v = [[rng.uniform(0, 1) for _ in range(4)] for _ in range(count)]
    elif name == "vp":
        v = [[320.0, -224.0, 16777215.0, 342.0 + 320.0], [342.0 + 224.0, 16777215.0, 640.0, 480.0]]
    elif name == "proj":
        if ortho:
            v = [[2.0 / 512, -1.0, -2.0 / 448, 1.0], [-1.0 / 1000, -0.5, 0.0, 1.0]]
        else:
            v = [[rng.uniform(1, 2), rng.uniform(-0.1, 0.1), rng.uniform(1, 2), rng.uniform(-0.1, 0.1)],
                 [rng.uniform(-1.001, -1.0), rng.uniform(-30, -1), 0.0, 1.0]]
    elif name in ("uMtxA", "uMtxB"):
        v = [[float(3 * rng.randrange(10))] + [float(30 + 3 * rng.randrange(11)) for _ in range(3)]]
        if name == "uMtxB":
            v = [[float(30 + 3 * rng.randrange(11)) for _ in range(4)]]
    elif name == "uMtxC":
        v = [[float(30 + 3 * rng.randrange(11)), rng.uniform(0.75, 1.0), 0.0, 0.0]]
    elif name in ("colors", "konst"):
        v = [[float(rng.randrange(0, 256)) for _ in range(4)] for _ in range(count)]
        if name == "colors" and rng.random() < 0.3:
            v[0] = [float(rng.randrange(-1024, 1024)) for _ in range(4)]
    elif name == "alphaRef":
        v = [[float(rng.randrange(256)), float(rng.randrange(256)), rng.choice([-1.0, float(rng.randrange(256))], ), 0.0]]
    elif name == "fogParam":
        shift = rng.randrange(0, 4)
        v = [[rng.uniform(0.01, 0.2), rng.uniform(0, 1), float(rng.randrange(0x800000 >> shift, 0x1000000 >> shift) + 1),
              2.0 ** -(shift + 1)],
             [float(rng.randrange(256)), float(rng.randrange(256)), float(rng.randrange(256)), rng.choice([0.0, 1.0])]]
    elif name == "coordSize":
        v = [[float(rng.choice([16, 32, 64, 128, 256, 512])), float(rng.choice([16, 32, 64, 128, 256, 512])), 0.0, 0.0]
             for _ in range(count)]
    elif name == "mapSize":
        v = [[float(rng.choice([16, 32, 64, 128, 256, 512])), float(rng.choice([16, 32, 64, 128, 256, 512])),
              rng.choice([0.0, rng.uniform(-1, 1)]), 0.0] for _ in range(count)]
    elif name == "indScale":
        v = [[2.0 ** -rng.randrange(4), 2.0 ** -rng.randrange(4), 0.0, 0.0] for _ in range(count)]
    elif name == "indMtx":
        v = [[float(rng.randrange(-1024, 1024)) for _ in range(3)] + [2.0 ** rng.randrange(-4, 5)] for _ in range(count)]
    else:
        v = [[rng.uniform(0, 1) for _ in range(4)] for _ in range(count)]
    return (v + [[0.0] * 4] * count)[:count]


def fill_block(spirv, var, rng, ortho):
    """The block's bytes: each member's vec4s at its offset."""
    data = bytearray(16 * 512)
    top = 0
    for name, offset, t in spirv.block_members(var):
        op, ops = spirv.types[t]
        count = spirv.consts[ops[1]] if op == 28 else 1
        for i, vec in enumerate(member_values(name, count, rng, ortho)):
            struct.pack_into("<4f", data, offset + 16 * i, *vec)
        top = max(top, offset + 16 * count)
    return bytes(data[:top])


def texel(slot, coords, bias=None):
    """A smooth pattern of the coordinates, in whole steps of 1/255 as an 8-bit texture holds them."""
    u, v = coords[0], coords[1]
    if not (math.isfinite(u) and math.isfinite(v)):
        return [0.0, 0.0, 0.0, 0.0]
    raw = [0.5 + 0.5 * math.sin(7 * u), 0.5 + 0.5 * math.cos(5 * v), (3 * u + 2 * v) % 1.0,
           0.75 + 0.25 * math.sin(u + v)]
    return [round(x * 255.0) / 255.0 for x in raw]


# ---------------------------------------------------------------------------------------------------------------
# The check.

def location_of(usage, index):
    """A vertex input's location from its D3D usage (xsdk:src/xsc_resolve.c, vertex_usage)."""
    return 0 if usage == 0 else 1 if usage == 10 else index + 2


def fetch_locations(blob):
    d = struct.unpack(f">{len(blob) // 4}I", blob)
    rec = d[6] // 4
    skip, n = d[rec + 6], d[rec + 7]
    first = rec + 8 + skip * 2
    return [location_of(p >> 12 & 0xF, p >> 16 & 0xF) for p in d[first:first + n]]


def differ(a, b):
    """How far apart, NaN or infinity against anything else counting as far."""
    worst = 0.0
    for x, y in zip(a, b):
        if math.isfinite(x) and math.isfinite(y):
            worst = max(worst, abs(x - y))
        elif not (x != x and y != y) and x != y:
            worst = math.inf
    return worst


def check(path, trials, seed):
    sys.path.insert(0, str(XOST))
    from xasm.program import XSDK_REGISTERS
    from xdis import simulate
    from xsc import native

    spv = Path(path).read_bytes()
    ref = Spirv(spv)
    vertex = ref.model == 0
    text = Path(str(path)[:-4]).read_text() if Path(str(path)[:-4]).exists() else ""
    ortho = vertex and "-pos.z" not in text
    builds = {}
    for optimize in (True, False):
        try:
            builds[optimize] = native.compile_spirv(spv, XSDK_REGISTERS.pixel, XSDK_REGISTERS.vertex, optimize)
        except Exception as e:  # noqa: BLE001
            return path, f"not compiled ({'optimised' if optimize else 'plain'}): {str(e)[:200]}", None
    rng = random.Random(seed ^ zlib.crc32(Path(path).name.encode()))
    worst = {True: 0.0, False: 0.0}
    bad = {True: 0, False: 0}
    example = {}
    lod_problem = None
    blocks_vars = [(v, s) for v, (t, s) in ref.globals.items() if s in (UNIFORM, PUSH)]
    samplers = {}
    for kind, s, b, reg, regs in builds[True][2]:
        if kind == "sampler":
            samplers[(s, b)] = reg
    for trial in range(trials):
        blocks, push = {}, b""
        for var, storage in blocks_vars:
            data = fill_block(ref, var, rng, ortho)
            if storage == PUSH:
                push = data
            else:
                d = ref.deco.get(var, {})
                blocks[(d.get(SET, [0])[0], d.get(BINDING, [0])[0])] = data
        inputs = {}
        for var, (t, s) in ref.globals.items():
            if s != INPUT:
                continue
            loc = ref.deco.get(var, {}).get(LOCATION, [None])[0]
            name = ref.names.get(var, "")
            if name == "aPos":
                inputs[loc] = [rng.uniform(-100, 100) for _ in range(3)] + [1.0]
            elif name in ("aNrm", "aBin", "aTan"):
                inputs[loc] = [rng.uniform(-1, 1) for _ in range(3)] + [1.0]
            elif name.startswith("aMtx"):
                inputs[loc] = [float(3 * rng.randrange(10)) for _ in range(4)]
            elif name.startswith("aTex"):
                inputs[loc] = [rng.uniform(-2, 2), rng.uniform(-2, 2), 0.0, 1.0]
            elif name == "vDepth":
                w = rng.uniform(1, 3000)
                inputs[loc] = [w * rng.uniform(0.01, 0.99), w, 0.0, 0.0]
            elif name.startswith("vTex"):
                inputs[loc] = [rng.uniform(-2, 2), rng.uniform(-2, 2), rng.choice([1.0, rng.uniform(0.5, 1.5)]), 0.0]
            else:  # colours
                inputs[loc] = [rng.uniform(0, 1) for _ in range(4)]
        try:
            want, position, killed = ref.run(inputs, blocks, push, samplers, texel)
        except Exception as e:  # noqa: BLE001
            return path, f"reference failed: {type(e).__name__}: {e}", None
        for optimize, (blob, manifest, resources) in builds.items():
            consts = {m[0]: list(m[1]) for m in manifest if isinstance(m, tuple) and isinstance(m[0], int)}
            loops = {}
            for m in manifest:
                if isinstance(m, tuple) and m and m[0] == "fixed_loop":
                    loops[m[1]] = m[2]
            for kind, s, b, reg, regs in resources:
                data = push if kind == "push" else blocks.get((s, b)) if kind == "uniform" else None
                if data is None:
                    continue
                padded = data + bytes(16 * regs)
                for k in range(regs):
                    consts[reg + k] = list(struct.unpack_from("<4f", padded, 16 * k))
            consts[native.FRAG_COORD_CONSTANT] = [0.5, 0.5, 0.0, 0.0]
            lods = []

            def tex_lod(slot, coords, lod):
                lods.append(lod)
                return texel(0, coords)  # the slot of the reference's sampler: both are binding-ordered here

            try:
                if vertex:
                    locs = fetch_locations(blob)
                    run = simulate.run(blob, registers={0: [0.0] * 4}, constants=consts, loops=loops or None,
                                       vertex_fetch=lambda n, fetch, index: inputs.get(locs[n], [0.0] * 4))
                    got = [(-1, run.exports.get(62, [math.nan] * 4), position or [0.0] * 4)]
                    got += [(loc, run.exports.get(loc, [math.nan] * 4), v) for loc, v in want.items()]
                else:
                    regs = {loc: (v + [0.0] * 4)[:4] for loc, v in inputs.items()}
                    run = simulate.run(blob, registers=regs, constants=consts, loops=loops or None,
                                       texture_lod=tex_lod)
                    got = [(0, run.exports.get(0, [math.nan] * 4), want.get(0, [0.0] * 4))]
                    if run.killed != killed:
                        got.append(("kill", [float(run.killed)], [float(killed)]))
            except Exception as e:  # noqa: BLE001
                return path, f"simulator failed ({'optimised' if optimize else 'plain'}): {type(e).__name__}: {e}", None
            if os.environ.get("XSIM_DEBUG") and trial == 0:
                for loc, g, w in got:
                    print(f"  {Path(path).name} {'opt' if optimize else 'plain'} {loc}: xost {[round(x, 4) for x in g]} "
                          f"ref {[round(x, 4) for x in w]}", flush=True)
            trial_worst = 0.0
            for loc, g, w in got:
                if loc == "kill":
                    trial_worst = math.inf
                    continue
                n = min(len(g), len(w))
                d = differ(g[:n], w[:n])
                # positions and coordinates relative to their size; colours in steps of 1/255
                scale = max(1.0, max((abs(x) for x in w[:n] if math.isfinite(x)), default=1.0)) if vertex else 1.0
                d = d / scale if math.isfinite(d) else d
                if not killed and d > trial_worst:
                    trial_worst = d
                    if d > (1e-3 if vertex else 2.5 / 255) and optimize not in example:
                        example[optimize] = (trial, loc, [round(x, 5) for x in g], [round(x, 5) for x in w])
            worst[optimize] = max(worst[optimize], trial_worst)
            bad[optimize] += trial_worst > (1e-3 if vertex else 2.5 / 255)
    if bad[True] or bad[False]:
        lines = [f"optimised {bad[True]}/{trials} differ (worst {worst[True]:.3g}), plain {bad[False]}/{trials} "
                 f"(worst {worst[False]:.3g})"]
        for optimize, (trial, loc, g, w) in sorted(example.items(), reverse=True):
            lines.append(f"    {'optimised' if optimize else 'plain'}, trial {trial}, "
                         f"{'position' if loc == -1 else 'location ' + str(loc)}: xost {g}, SPIR-V {w}")
        return path, "\n".join(lines), bad
    return path, None, bad


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("folder", type=Path)
    ap.add_argument("--trials", type=int, default=12)
    ap.add_argument("--seed", type=int, default=360)
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--only", action="append", default=[], help="only shaders whose name starts so")
    ap.add_argument("--stage", choices=("vert", "frag"))
    args = ap.parse_args()
    files = sorted(args.folder.glob("*.spv"))
    if args.only:
        files = [f for f in files if any(f.name.startswith(o) for o in args.only)]
    if args.stage:
        files = [f for f in files if f.name.endswith(f".{args.stage}.spv")]
    differing = failing = 0
    with concurrent.futures.ProcessPoolExecutor(args.jobs) as pool:
        futures = [pool.submit(check, str(f), args.trials, args.seed) for f in files]
        for fut in concurrent.futures.as_completed(futures):
            path, problem, bad = fut.result()
            if problem:
                if bad is None:
                    failing += 1
                else:
                    differing += 1
                print(f"{Path(path).name}: {problem}", flush=True)
    print(f"xenos_sim: {len(files)} shaders, {differing} differ from their SPIR-V, {failing} not checked")
    return 1 if differing or failing else 0


if __name__ == "__main__":
    sys.exit(main())
