#!/usr/bin/env python3
"""Prepares the sources leon360 builds: CubeEvil4's prepared game tree plus leon360's own changes.

    tools/prepare.py --ce4 DEPS/CubeEvil4-Android --out WORK/prep

1. CubeEvil4's port/tools/whole_prepare.py writes WORK/prep/tree (the decompiled game with CubeEvil4's patches, but
   the little-endian ones in SKIP_CE4) and WORK/prep/modules.json.
2. CubeEvil4's port code (port/whole/runtime, port/whole/include, port/src) is copied to WORK/prep/port and
   leon360's patches (patches/port/*.patch, GPL code of CubeEvil4) are applied to the copy.
3. leon360's rewrites of the game tree (below). They are scripted, so this repository carries none of the game's
   code: each rule names a function or an address constant and what to do with it.

The game tree is rewritten in place after step 1 regenerates it, so every run starts from CubeEvil4's output.
"""
import argparse
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from mem1_sites import code_only  # noqa: E402

# --- explicit returns ----------------------------------------------------------------------------------------------
# GCC treats flowing off the end of a non-void C++ function as unreachable and drops the path at -O2 (clang kept it
# with -fno-strict-return). The original returned whatever r3 held; the callers of these ignore the value on the
# paths that fall off. Found by the -O2 survey (-Wreturn-type) of all 703 game units.
RETURNS = [
    # (file, function signature start, value)
    ("src/game/item.cpp", "int cItemMgr::available(", "0"),
    ("src/game/emwindow.cpp", "int cEmWindow::SetBreakEsp(", "0"),
    ("src/game/mercenaries.cpp", "int MercSysSetAddTime(", "0"),
]

# --- MEM1 relocation -----------------------------------------------------------------------------------------------
# GameCube main RAM lies at RE4_MEM1_ADDR on the 360 (leon360_mem1.h). Physical addresses stay "virtual - 0x80000000"
# (OSPhysicalToCached unchanged), so only literal addresses move: RE4_GC(0x80xxxxxx) for a fixed virtual address,
# RE4_PHYS(0xNN) for a literal physical low-memory address. Reviewed with tools/mem1_sites.py; bit masks, colours,
# EXI/DSP/card command words and fdlibm constants keep their values.
GC_EVERYWHERE = {0x82FFFFFF}  # the upper bound of the game's pointer checks (VALID_PTR and its 42 copies)
GC_FILES = {
    "src/game/dvd.cpp": {0x80350000, 0x80360000, 0x816D3100, 0x817D3EE0},
    "src/game/exception.cpp": {0x817FFFEF, 0x817FFFF0, 0x817FFFFF, 0x80400000},
    "src/game/file.cpp": {0x81800000},
    "src/game/game.cpp": {0x807EC000, 0x80974000},
    "src/game/main_mem.cpp": {0x826F4000, 0x80350000, 0x80370000, 0x803F0000, 0x80460000, 0x80578000, 0x807AC000,
                              0x807EC000, 0x80904000, 0x80974000, 0x81800000, 0x8181FB00, 0x8034FFFF},
    "src/game/main_sub.cpp": {0x80460000, 0x803F0000},
    "src/game/player.cpp": {0x807EC000},
    "src/game/read.cpp": {0x80578000, 0x807AC000, 0x807EC000, 0x80904000},
    "src/game/snd.cpp": {0x80370000},
    "src/lib/OSAudioSystem.c": {0x81000000},
    "src/lib/OSExec.c": {0x812FDFF0, 0x812FDFEC, 0x800030E2, 0x81200000, 0x81300000, 0x81280000, 0x812F0000},
    "src/lib/OSReboot.c": {0x81280000, 0x812F0000, 0x80700000, 0x81200000},
    "src/lib/OSFatal.c": {0x81400000},
    "src/lib/OSMemory.c": {0x81800000},
    "src/lib/uty_tmr.c": {0x800000F8},
    "include/dolphin/os/OSExec.h": {0x800030F0, 0x800030F4},
    "include/dolphin/os/OSTime.h": {0x800030D8},
}
# literal physical low-memory addresses handed to the OS conversions
PHYS_CALL = re.compile(r"\b(OSPhysicalToCached|OSPhysicalToUncached)\s*\(\s*(0[xX][0-9a-fA-F]+|\d+)[uUlL]*\s*\)")
# the SDK's low-memory globals (os.h: __OSBusClock is *(u32*)(OS_BASE_CACHED | 0x00F8)); RE4_PHYS keeps bit 31 clear,
# so the OR still works
PHYS_OR = re.compile(r"\bOS_BASE_(?:UN)?CACHED\s*[|+]\s*\(?\s*(0[xX][0-9a-fA-F]+)\b")
# MEM1's start as a pointer: the low-memory page as a structure (OSLowMem in debug.cpp, dvd.cpp, main_sub.cpp, from
# CubeEvil4's patches); 0x80000000 as a bit stays
BASE_CAST = re.compile(r"\(\s*(?:const\s+)?(?:volatile\s+)?[A-Za-z_][\w:]*(?:\s+[A-Za-z_]\w*)*\s*\*+\s*\)\s*\(?\s*"
                       r"(0[xX]80000000[uUlL]*)\b")
HEX = re.compile(r"\b0[xX]([0-9a-fA-F]{8})([uUlL]*)\b")
# The folded form of the game's pointer checks, `(u32) p - 0x80000000 <= 0x02FFFFFF` (valid) or `> 0x02FFFFFF`
# (invalid): an offset from MEM1's GameCube start against its 48 MB span, so no literal address to move. Its own
# copies in light.cpp (IN_RANGE: the room's light data at 0x846F0A80 failed it, the light manager stayed empty and
# the first room crashed), pl_class.cpp, trans.cpp, ss_item_draw.cpp, t_scroll.cpp. They get the moved span and,
# as VALID_PTR does, the port's own memory (re4_valid_port_ptr: the program's data and stacks).
FOLDED = re.compile(r"\(u32\)\s*(\([^()]*\)|[A-Za-z_][\w.\[\]]*(?:->[A-Za-z_]\w*)*)\s*-\s*0[xX]80000000[uU]?\s*"
                    r"(<=|>)\s*0[xX]0?2FFFFFF[uU]?\b")
FOLDED_SPAN = "(RE4_GC(0x82FFFFFF) - 0x80000000)"
FOLDED_DECL = 'extern "C" int re4_valid_port_ptr(const void* p); /* leon360: the folded pointer checks */\n'


def log(msg):
    print(f"prepare: {msg}", flush=True)


def rewrite_returns(tree: Path) -> int:
    done = 0
    for rel, signature, value in RETURNS:
        path = tree / rel
        text = path.read_text(encoding="utf-8", errors="surrogateescape")
        start = text.find(signature)
        if start < 0:
            sys.exit(f"returns: {rel}: `{signature}` not found")
        code = code_only(text)
        brace = code.find("{", start)
        depth, i = 0, brace
        while True:
            c = code[i]
            if c == "{":
                depth += 1
            elif c == "}":
                depth -= 1
                if depth == 0:
                    break
            i += 1
        body = text[brace:i]
        marker = f"return {value}; /* leon360: the path falls off the end */"
        if marker not in body:
            text = text[:i] + f"    {marker}\n" + text[i:]
            path.write_text(text, encoding="utf-8", errors="surrogateescape")
        done += 1
    return done


def rewrite_mem1(tree: Path) -> tuple:
    gc = phys = 0
    files = {p for p in (tree / "src").rglob("*") if p.suffix in (".c", ".cpp", ".h", ".inc")}
    files |= {p for p in (tree / "include").rglob("*") if p.suffix in (".h", ".inc")}
    wanted = {tree / k: v for k, v in GC_FILES.items()}
    missing = [k for k in GC_FILES if not (tree / k).exists()]
    if missing:
        sys.exit(f"mem1: files not in the tree: {missing}")
    seen = {k: set() for k in wanted}
    for path in sorted(files):
        text = path.read_text(encoding="utf-8", errors="surrogateescape")
        code = code_only(text)
        values = GC_EVERYWHERE | wanted.get(path, set())
        edits = []
        for m in HEX.finditer(code):
            v = int(m.group(1), 16)
            if v not in values:
                continue
            if code[max(0, m.start() - 7):m.start()].endswith("RE4_GC("):
                if path in seen:
                    seen[path].add(v)  # a second run over the same tree
                continue
            edits.append((m.start(), m.end(), f"RE4_GC({m.group(0)})"))
            if path in seen:
                seen[path].add(v)
        for m in PHYS_CALL.finditer(code):
            if int(m.group(2), 0 if m.group(2)[1:2] in "xX" else 10) >= 0x4000:  # (RE4_PHYS(...) no longer matches)
                continue
            edits.append((m.start(2), m.end(2), f"RE4_PHYS({m.group(2)})"))
        for m in BASE_CAST.finditer(code):
            edits.append((m.start(1), m.end(1), f"RE4_GC({m.group(1)})"))
        for m in PHYS_OR.finditer(code):
            if int(m.group(1), 16) >= 0x4000:  # (a RE4_PHYS(...) operand no longer matches)
                continue
            edits.append((m.start(1), m.end(1), f"RE4_PHYS({m.group(1)})"))
        if not edits:
            continue
        edits.sort()
        out, last = [], 0
        for s, e, new in edits:
            out.append(text[last:s])
            out.append(new)
            last = e
            if new.startswith("RE4_GC"):
                gc += 1
            else:
                phys += 1
        out.append(text[last:])
        path.write_text("".join(out), encoding="utf-8", errors="surrogateescape")
    for path, values in wanted.items():
        if values - seen[path]:
            sys.exit(f"mem1: {path.relative_to(tree)}: {sorted(hex(v) for v in values - seen[path])} not found")
    return gc, phys


def rewrite_folded_checks(tree: Path) -> int:
    done = 0
    files = {p for p in (tree / "src").rglob("*") if p.suffix in (".c", ".cpp", ".h", ".inc")}
    for path in sorted(files):
        text = path.read_text(encoding="utf-8", errors="surrogateescape")
        code = code_only(text)
        edits = []
        for m in FOLDED.finditer(code):
            x, op = text[m.start(1):m.end(1)], m.group(2)
            if re.match(r"\s*\|\|\s*re4_valid_port_ptr", code[m.end():]):  # (pl_class.cpp: it has the port test)
                new = f"(u32) {x} - 0x80000000 {op} {FOLDED_SPAN}"
            elif op == "<=":
                new = f"((u32) {x} - 0x80000000 <= {FOLDED_SPAN} || re4_valid_port_ptr((const void*) {x}))"
            else:
                new = f"((u32) {x} - 0x80000000 > {FOLDED_SPAN} && !re4_valid_port_ptr((const void*) {x}))"
            edits.append((m.start(), m.end(), new))
        if not edits:
            continue
        if path.suffix != ".cpp":
            sys.exit(f"folded checks: {path.relative_to(tree)}: only C++ files are handled")
        out, last = [], 0
        for s0, e0, new in edits:
            out.append(text[last:s0])
            out.append(new)
            last = e0
        out.append(text[last:])
        text = "".join(out)
        if FOLDED_DECL not in text:
            text = FOLDED_DECL + text
        path.write_text(text, encoding="utf-8", errors="surrogateescape")
        done += len(edits)
    return done


# --- CubeEvil4's little-endian CRI changes ------------------------------------------------------------------------
# CubeEvil4's patch 0051 (cri-byte-order) reads the movies' headers and bitstreams through re4_be16 / re4_be32, which
# holds on any host, but two of its changes assume a little-endian one. Boot test 7's new-game movie had loud noise
# for its sound and a wrong picture. The later patches 0053 and 0070 build on 0051's text, so it stays and these two
# parts become little-endian only:
#  - ax_rna.c swaps the bytes of each decoded PCM16 sample before the DMA to ARAM, "into the GameCube's byte order";
#    on the Xenon the samples are in it already, and the swap made them noise;
#  - mpv_vlc.c's six run/level tables hold two Sint16 per word, their halves swapped for a little-endian host's
#    halfword reads; on the Xenon the GameCube's order is the right one (the halves swapped back from 0051's).
CRI_PCM_MARK = "/* port: the AX voices (runtime/dsp.cpp) read PCM16 in the GameCube's byte order;"
CRI_TABLE_MARK = "/* port: two Sint16 entries per word that mpvabdec.c reads as halfwords; the GameCube"
LITTLE_ONLY = "#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__ /* leon360: CubeEvil4's little-endian change */\n"


def rewrite_cri_little_endian(tree: Path) -> int:
    done = 0
    path = tree / "src/lib/ax_rna.c"
    text = path.read_text(encoding="utf-8", errors="surrogateescape")
    if LITTLE_ONLY not in text:
        at = text.find(CRI_PCM_MARK)
        if at < 0:
            sys.exit("cri: ax_rna.c: the PCM16 swap of CubeEvil4's 0051 not found")
        start = text.rfind("\n", 0, at) + 1
        brace = text.find("{", text.find("*/", at))
        depth, i = 0, brace
        while True:
            depth += {"{": 1, "}": -1}.get(text[i], 0)
            if depth == 0:
                break
            i += 1
        end = text.find("\n", i) + 1
        text = text[:start] + LITTLE_ONLY + text[start:end] + "#endif\n" + text[end:]
        path.write_text(text, encoding="utf-8", errors="surrogateescape")
    done += 1
    path = tree / "src/lib/mpv_vlc.c"
    text = path.read_text(encoding="utf-8", errors="surrogateescape")
    if LITTLE_ONLY not in text:
        at = text.find(CRI_TABLE_MARK)
        if at < 0:
            sys.exit("cri: mpv_vlc.c: the run/level tables of CubeEvil4's 0051 not found")
        start = text.find("const Uint32 mpvvlt_run_level_0c[", at)
        last = text.find("const Uint32 mpvvlt_run_level_4[", start)
        if start < 0 or last < 0:
            sys.exit("cri: mpv_vlc.c: the six run/level tables not found")
        end = text.find("};\n", last) + 3
        tables = text[start:end]
        swapped = re.sub(r"0x([0-9A-Fa-f]{4})([0-9A-Fa-f]{4})\b", lambda m: f"0x{m.group(2)}{m.group(1)}", tables)
        if swapped.count("0x") != 44:
            sys.exit(f"cri: mpv_vlc.c: {swapped.count('0x')} table words, 44 expected")
        text = (text[:start] + LITTLE_ONLY + tables + "#else /* the GameCube's halfword order */\n" + swapped +
                "#endif\n" + text[end:])
        path.write_text(text, encoding="utf-8", errors="surrogateescape")
    done += 1
    return done


# --- the movie's macroblocks in integers ---------------------------------------------------------------------------
# Sofdec's three kernels that make a macroblock's pixels (mpv_umc.c) add and clamp whole numbers through the Gekko's
# paired singles; in the port each conversion is a call to re4_psq_l / re4_psq_st and, on the Xenon, a trip through
# memory. Boot test 8 played the opening movie at 13 frames a second. The kernels are renamed (..._cri, kept for
# L360_MPV=0 and L360_MPV_VERIFY=1) and wrappers in their place call leon360's integer versions
# (core/runtime/l360_mpv.c), which give the same bytes.
MPV_KERNELS = [
    ("void mpvumc_BiMakeMb(MPVUMC_WORK *wk, MPVUMC_OUTBLK *ob, Sint32 cbp)", "mpvumc_BiMakeMb"),
    ("void mpvumc_OneMakeMb(MPVUMC_WORK *wk, MPVUMC_OUTBLK *ob, Sint32 cbp)", "mpvumc_OneMakeMb"),
    ("void mpvumc_OutputIntra6blk(Uint8 *blk, MPVUMC_OUTBLK *ob, Uint8 *clip)", "mpvumc_OutputIntra6blk"),
]
MPV_MARK = "/* leon360 (tools/prepare.py): the macroblocks in integers */"
MPV_WRAPPERS = MPV_MARK + """
#include "l360_mpv.h"

#define L360_MPV_OUT(ob) {(const unsigned char *)(ob) + MPVUMC_K_RT, MPVUMC_K_REF, MPVUMC_K_PITCH}
#define L360_MPV_PTR(wk, k) (*(void **)((Uint8 *)(wk) + (k)))

void mpvumc_BiMakeMb(MPVUMC_WORK *wk, MPVUMC_OUTBLK *ob, Sint32 cbp)
{
	const L360MpvOut o = L360_MPV_OUT(ob);
	const int mode = l360_mpv_mode();
	L360MpvSaved before, fast;
	if (mode == 0) {
		mpvumc_BiMakeMb_cri(wk, ob, cbp);
		return;
	}
	if (mode == 2)
		l360_mpv_save(&o, &before);
	l360_mpv_bi(&o, (const unsigned char *)L360_MPV_PTR(wk, MPVUMC_K_WORK),
		(const unsigned char *)L360_MPV_PTR(wk, MPVUMC_K_WORK2), (const short *)L360_MPV_PTR(wk, MPVUMC_K_BUF0), cbp);
	if (mode == 2) {
		l360_mpv_save(&o, &fast);
		l360_mpv_restore(&o, &before);
		mpvumc_BiMakeMb_cri(wk, ob, cbp);
		l360_mpv_compare(&o, &fast, "two-prediction");
	}
}

void mpvumc_OneMakeMb(MPVUMC_WORK *wk, MPVUMC_OUTBLK *ob, Sint32 cbp)
{
	const L360MpvOut o = L360_MPV_OUT(ob);
	const int mode = l360_mpv_mode();
	L360MpvSaved before, fast;
	if (mode == 0) {
		mpvumc_OneMakeMb_cri(wk, ob, cbp);
		return;
	}
	if (mode == 2)
		l360_mpv_save(&o, &before);
	l360_mpv_one(&o, (const unsigned char *)L360_MPV_PTR(wk, MPVUMC_K_WORK),
		(const short *)L360_MPV_PTR(wk, MPVUMC_K_BUF0), cbp);
	if (mode == 2) {
		l360_mpv_save(&o, &fast);
		l360_mpv_restore(&o, &before);
		mpvumc_OneMakeMb_cri(wk, ob, cbp);
		l360_mpv_compare(&o, &fast, "one-prediction");
	}
}

void mpvumc_OutputIntra6blk(Uint8 *blk, MPVUMC_OUTBLK *ob, Uint8 *clip)
{
	const L360MpvOut o = L360_MPV_OUT(ob);
	const int mode = l360_mpv_mode();
	L360MpvSaved before, fast;
	if (mode == 0) {
		mpvumc_OutputIntra6blk_cri(blk, ob, clip);
		return;
	}
	if (mode == 2)
		l360_mpv_save(&o, &before);
	l360_mpv_intra(&o, (const short *)blk);
	if (mode == 2) {
		l360_mpv_save(&o, &fast);
		l360_mpv_restore(&o, &before);
		mpvumc_OutputIntra6blk_cri(blk, ob, clip);
		l360_mpv_compare(&o, &fast, "intra");
	}
}
"""


def rewrite_mpv_kernels(tree: Path) -> int:
    path = tree / "src/lib/mpv_umc.c"
    text = path.read_text(encoding="utf-8", errors="surrogateescape")
    if MPV_MARK in text:
        return len(MPV_KERNELS)
    for head, name in MPV_KERNELS:
        if text.count(head + "\n{") != 1:
            sys.exit(f"mpv: mpv_umc.c: the definition of {name} not found once")
        text = text.replace(head + "\n{", "static " + head.replace(name + "(", name + "_cri(", 1) + "\n{")
    text = text.rstrip("\n") + "\n\n" + MPV_WRAPPERS
    path.write_text(text, encoding="utf-8", errors="surrogateescape")
    return len(MPV_KERNELS)


# The IDCT's column pass (dct_fsri.c) ends with 32 quantised pair stores to 16 bits a block: on the Xenon each value
# is stored and loaded back to reach an integer register. They go to a block of 32-bit integers instead
# (core/include/l360_idct.h), narrowed once the block is done.
IDCT_MARK = "/* leon360 (tools/prepare.py): the IDCT's 16-bit stores (l360_idct.h) */"


def rewrite_idct_stores(tree: Path) -> int:
    path = tree / "src/lib/dct_fsri.c"
    text = path.read_text(encoding="utf-8", errors="surrogateescape")
    if IDCT_MARK in text:
        return 1
    stores = re.compile(r"re4_psq_st\(&(x\d+), \(void \*\)\(v_dst\), 0, re4_cri_gqr\[7\]\);")
    text, n = stores.subn(r"L360_IDCT_ST(&\1, v_dst, v_o, l360_stage, l360_idct);", text)
    if n != 8:
        sys.exit(f"idct: dct_fsri.c: {n} 16-bit pair stores, 8 expected")
    for old, new in [
        ('#include "mpv.h"\n', '#include "mpv.h"\n' + IDCT_MARK + '\n#include "l360_idct.h"\n'),
        ("\tUint32 *out;\n\n\twork = pa->work;",
         "\tUint32 *out;\n\tint l360_stage[64];\n\tconst int l360_idct = l360_idct_mode(re4_cri_gqr[7]);\n\n"
         "\twork = pa->work;"),
        ("\tidct_done:;\n", "\tidct_done:;\n\t\tif (l360_idct) l360_idct_flush(l360_stage, (Sint16 *)v_o, l360_idct);\n"),
    ]:
        if text.count(old) != 1:
            sys.exit(f"idct: dct_fsri.c: {old.strip()!r} not found once")
        text = text.replace(old, new)
    path.write_text(text, encoding="utf-8", errors="surrogateescape")
    return 1


# CubeEvil4's C version of the GameCube's paired-single skinning loops (Sk1Loop in src/game/trans.cpp: CalcSk1_x,
# CalcSk1_x2) converts each component through memory on the Xenon, six load-hit-stores a vertex. It is renamed
# Sk1Loop_ref and an Sk1Loop in its place calls leon360's batched version (core/runtime/l360_skin.c): the same bytes.
# L360_SKIN=0 keeps CubeEvil4's, L360_SKIN=2 runs both and compares them.
SKIN_MARK = "/* leon360 (tools/prepare.py): the skinning loops' conversions batched (core/runtime/l360_skin.c) */"
SKIN_HEAD = "static void Sk1Loop(void* dst, const void* src, u32 n, int bytes)\n{"
SKIN_NEXT = "// Skin `n` vertices (s16 x/y/z + s16 matrix index, 8 bytes) from src into dst"
SKIN_WRAPPER = SKIN_MARK + """
#include <stdlib.h>
#include <string.h>
extern "C" unsigned l360_skin(void* dst, const void* src, unsigned n, int bytes, float ld, float st,
                              const float* palette, unsigned matrices);
extern "C" int l360_skin_mode(void);
extern "C" void l360_skin_verified(unsigned vertices, unsigned differ);
static void Sk1Loop(void* dst, const void* src, u32 n, int bytes)
{
    const int mode = l360_skin_mode();
    if (mode == 0) {
        Sk1Loop_ref(dst, src, n, bytes);
        return;
    }
    const u32 gqr = sGqr6;
    const f32 ld = ldexpf(1.0f, -re4_gqr_scale(gqr >> 24));
    const f32 st = ldexpf(1.0f, re4_gqr_scale(gqr >> 8));
    const u32 type = bytes ? 6 : 7;
    if (((gqr >> 16) & 7) != type || (gqr & 7) != type) {
        static int reported;
        if (!reported) {
            reported = 1;
            re4_log("CalcSk1: GQR6 %08lx does not match the vertex type", (unsigned long) gqr);
        }
    }
    const f32* palette = (const f32*) (RE4_LC_BASE);
    const u32 matrices = RE4_LOCKED_CACHE_SIZE / 0x30;
    if (mode == 2) {
        const u32 size = n * (bytes ? 3 : 6);
        u8* mine = (u8*) malloc(size ? size : 1);
        memcpy(mine, dst, size);
        l360_skin(mine, src, n, bytes, ld, st, palette, matrices);
        Sk1Loop_ref(dst, src, n, bytes);
        u32 differ = 0;
        for (u32 i = 0; i < size; i++) {
            differ += mine[i] != ((const u8*) dst)[i];
        }
        l360_skin_verified(n, differ);
        free(mine);
        return;
    }
    if (l360_skin(dst, src, n, bytes, ld, st, palette, matrices)) {
        static int bad;
        if (!bad) {
            bad = 1;
            re4_log("CalcSk1: a matrix index outside the locked cache");
        }
    }
}

"""


def rewrite_skin_loops(tree: Path) -> int:
    path = tree / "src/game/trans.cpp"
    text = path.read_text(encoding="utf-8", errors="surrogateescape")
    if SKIN_MARK in text:
        return 1
    if text.count(SKIN_HEAD) != 1 or text.count(SKIN_NEXT) != 1:
        sys.exit("skin: trans.cpp: Sk1Loop or CalcSk1_x's comment not found once")
    text = text.replace(SKIN_HEAD, SKIN_HEAD.replace("Sk1Loop(", "Sk1Loop_ref("))
    text = text.replace(SKIN_NEXT, SKIN_WRAPPER + SKIN_NEXT)
    path.write_text(text, encoding="utf-8", errors="surrogateescape")
    return 1


# GXSetDrawDone (src/lib/GXMisc.c) tells the port's GX front end a draw-done was queued (gx_fifo.cpp, patch 0012):
# a thread going to sleep waits for the decoder's thread only then, as GXWaitDrawDone needs.
DRAWDONE_MARK = "/* leon360 (tools/prepare.py): GXSetDrawDone tells the GX front end (gx_fifo.cpp) */"


def rewrite_draw_done(tree: Path) -> int:
    path = tree / "src/lib/GXMisc.c"
    text = path.read_text(encoding="utf-8", errors="surrogateescape")
    if DRAWDONE_MARK in text:
        return 1
    for old, new in [
        ("static GXDrawDoneCallback DrawDoneCB;\n",
         DRAWDONE_MARK + "\nvoid re4_gx_draw_done_queued(void);\nstatic GXDrawDoneCallback DrawDoneCB;\n"),
        ("    reg = 0x45000002;\n    GX_WRITE_RAS_REG(reg);\n",
         "    reg = 0x45000002;\n    GX_WRITE_RAS_REG(reg);\n    re4_gx_draw_done_queued();\n"),
    ]:
        if text.count(old) != 1:
            sys.exit(f"draw done: GXMisc.c: {old.strip()!r} not found once")
        text = text.replace(old, new)
    path.write_text(text, encoding="utf-8", errors="surrogateescape")
    return 1


# The GX library writes the FIFO a value at a time (__gx.h's GX_WRITE_U8/U32/F32: one call of the port's
# re4_gx_put_* each). Each call reloads the ring position the call before had just stored, a load-hit-store on the
# Xenon (the host profile of boot test 11's first build: 184,000 a frame). The library's runs of writes become one
# call each (patch 0012, re4_gx_fifo.h): its register macros, GXBegin, GXCallDisplayList, the matrix loads and the
# vertex functions of the game's gx.h.
GXRUN_MARK = "/* leon360 (tools/prepare.py): FIFO writes in runs (re4_gx_fifo.h, patch 0012) */"
GXRUN_EDITS = [
    ("src/lib/__gx.h", [
        ("    GX_WRITE_U8(0x10); \\\n    GX_WRITE_U32(0x1000 + (addr)); \\\n    GX_WRITE_U32(value); \\\n",
         "    re4_gx_put_op_u32_u32(0x10, (u32)(0x1000 + (addr)), (u32)(value)); \\\n", 1),
        ("    GX_WRITE_U8(0x61); \\\n    GX_WRITE_U32(value); \\\n",
         "    re4_gx_put_op_u32(0x61, (u32)(value)); \\\n", 1),
        ("    GX_WRITE_U8(a); \\\n    GX_WRITE_U8(b); \\\n    GX_WRITE_U32(c); \\\n",
         "    re4_gx_put_u8_u8_u32((u8)(a), (u8)(b), (u32)(c)); \\\n", 5),
    ]),
    ("src/lib/GXGeometry.c", [
        ("    GX_WRITE_U8(vtxfmt | type);\n    GX_WRITE_U16(nverts);\n",
         "    re4_gx_put_u8_u16((u8)(vtxfmt | type), (u16)(nverts));\n", 1),
    ]),
    ("src/lib/GXDisplayList.c", [
        ("    GX_WRITE_U8(GX_CMD_CALL_DL);\n    GX_WRITE_U32(list);\n    GX_WRITE_U32(nbytes);\n",
         "    re4_gx_put_op_u32_u32(GX_CMD_CALL_DL, (u32)(list), (u32)(nbytes));\n", 1),
    ]),
    ("src/lib/GXTransform.c", [
        ("    GX_WRITE_U8(0x10);\n    GX_WRITE_U32(reg);\n", "    re4_gx_put_op_u32(0x10, (u32)(reg));\n", 6),
    ] + [
        ("static void %s(%s) {\n    int r, c;\n\n    for (r = 0; r < %d; r++) {\n        for (c = 0; c < %d; c++) {\n"
         "            re4_gx_put_f32(mtx[r][c]);\n        }\n    }\n}\n" % (name, args, rows, cols),
         "static void %s(%s) {\n    (void) dest;\n    re4_gx_put_rows(&mtx[0][0], %d, %d, %d);\n}\n"
         % (name, args, rows, cols, stride), 1)
        for name, args, rows, cols, stride in [
            ("WriteMTXPS4x3", "const register f32 mtx[3][4], register volatile f32* dest", 3, 4, 4),
            ("WriteMTXPS3x3from3x4", "register f32 mtx[3][4], register volatile f32* dest", 3, 3, 4),
            ("WriteMTXPS3x3", "register f32 mtx[3][3], register volatile f32* dest", 3, 3, 3),
            ("WriteMTXPS4x2", "const register f32 mtx[2][4], register volatile f32* dest", 2, 4, 4),
        ]
    ]),
    ("include/gx.h", [
        ("    re4_gx_put_f32(x);\n    re4_gx_put_f32(y);\n    re4_gx_put_f32(z);\n",
         "    re4_gx_put_f32x3(x, y, z);\n", 2),
        ("    re4_gx_put_f32(s);\n    re4_gx_put_f32(t);\n", "    re4_gx_put_f32x2(s, t);\n", 1),
        ("    re4_gx_put_u8(r);\n    re4_gx_put_u8(g);\n    re4_gx_put_u8(b);\n    re4_gx_put_u8(a);\n",
         "    re4_gx_put_u32((u32) r << 24 | (u32) g << 16 | (u32) b << 8 | a);\n", 1),
        ("    re4_gx_put_s16(x);\n    re4_gx_put_s16(y);\n    re4_gx_put_s16(z);\n",
         "    re4_gx_put_u32((u32) (u16) x << 16 | (u16) y);\n    re4_gx_put_s16(z);\n", 1),
        ("    re4_gx_put_s8(x);\n    re4_gx_put_s8(y);\n    re4_gx_put_s8(z);\n",
         "    re4_gx_put_u8_u16((u8) x, (u16) ((u8) y << 8 | (u8) z));\n", 1),
        ("    re4_gx_put_u16(x);\n    re4_gx_put_u16(y);\n", "    re4_gx_put_u32((u32) x << 16 | y);\n", 1),
        ("    re4_gx_put_s16(s);\n    re4_gx_put_s16(t);\n", "    re4_gx_put_u32((u32) (u16) s << 16 | (u16) t);\n", 1),
    ]),
]


def rewrite_gx_runs(tree: Path) -> int:
    done = 0
    for rel, edits in GXRUN_EDITS:
        path = tree / rel
        text = path.read_text(encoding="utf-8", errors="surrogateescape")
        if GXRUN_MARK in text:
            done += sum(n for _, _, n in edits)
            continue
        for old, new, n in edits:
            if text.count(old) != n:
                sys.exit(f"gx runs: {rel}: {old.splitlines()[0].strip()!r} found {text.count(old)} times, {n} expected")
            text = text.replace(old, new)
            done += n
        # the mark after the first line (gx.h and __gx.h start with their #include "re4_gx_fifo.h")
        first, rest = text.split("\n", 1)
        text = first + "\n" + GXRUN_MARK + "\n" + rest
        path.write_text(text, encoding="utf-8", errors="surrogateescape")
    return done


def copy_port(ce4: Path, out: Path) -> int:
    port = out / "port"
    if port.exists():
        shutil.rmtree(port)
    # (port/android-decomp/app/src/main/cpp: the GX renderer the console uses, and headers the runtime includes)
    for rel in ("port/whole/runtime", "port/whole/include", "port/whole/host", "port/whole/data", "port/src",
                "port/include", "port/android-decomp/app/src/main/cpp", "port/tools/texpack"):
        src = ce4 / rel
        if src.exists():
            shutil.copytree(src, out / rel)
    patches = sorted((ROOT / "patches" / "port").glob("*.patch"))
    for p in patches:
        r = subprocess.run(["patch", "-p1", "--forward", "--quiet", "-d", str(out), "-i", str(p)],
                           capture_output=True, text=True)
        if r.returncode != 0:
            sys.exit(f"{p.name} does not apply:\n{r.stdout}{r.stderr}")
    return len(patches)


# CubeEvil4 patches left out on the big-endian Xbox 360: each one only holds on a little-endian host.
SKIP_CE4 = {
    # mwply.h MWPLY_HDRINF: width and height at 0x08 / 0x0C, where a little-endian host finds the low halves of the
    # CRI library's words; the GameCube's 0x0A / 0x0E are right on the Xenon (else the movie player is made 0 x 0:
    # "max_width, max_height of creation parameter is small")
    "0052-mwply-hdrinf-halves.patch",
}


def run_whole(ce4: Path, out: Path) -> int:
    """CubeEvil4's whole_prepare.py with its patches but SKIP_CE4 (their copies in OUT/ce4-patches)."""
    patches = out / "ce4-patches"
    shutil.rmtree(patches, ignore_errors=True)
    patches.mkdir(parents=True)
    every = sorted((ce4 / "port" / "whole" / "patches").glob("*.patch"))
    missing = SKIP_CE4 - {q.name for q in every}
    if missing:
        sys.exit(f"whole: CubeEvil4 has no {sorted(missing)} any more: review SKIP_CE4")
    for q in every:
        if q.name not in SKIP_CE4:
            shutil.copy2(q, patches / q.name)
    code = ("import pathlib, sys; a = sys.argv[1:]; sys.path.insert(0, a[0]); import whole_prepare as w; "
            "w.PATCHES = pathlib.Path(a[1]); sys.argv = ['whole_prepare.py', '--out', a[2]]; sys.exit(w.main())")
    log(f"whole_prepare: {len(every) - len(SKIP_CE4)} of CubeEvil4's {len(every)} patches ({', '.join(sorted(SKIP_CE4))} "
        "left out)")
    return subprocess.run([sys.executable, "-c", code, str(ce4 / "port" / "tools"), str(patches), str(out)]).returncode


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--ce4", type=Path, required=True, help="the CubeEvil4-Android checkout")
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--skip-whole", action="store_true", help="reuse the tree whole_prepare.py wrote last")
    args = ap.parse_args()
    out = args.out.resolve()
    if not args.skip_whole:
        r = run_whole(args.ce4.resolve(), out)
        if r != 0:
            return r
    tree = out / "tree"
    log(f"{rewrite_returns(tree)} explicit returns")
    gc, phys = rewrite_mem1(tree)
    log(f"MEM1: {gc} fixed addresses, {phys} low-memory physical addresses")
    log(f"MEM1: {rewrite_folded_checks(tree)} folded pointer checks")
    log(f"CRI: {rewrite_cri_little_endian(tree)} little-endian changes of CubeEvil4's 0051 kept to little-endian hosts")
    log(f"CRI: {rewrite_mpv_kernels(tree)} movie macroblock kernels in integers (core/runtime/l360_mpv.c)")
    log(f"CRI: {rewrite_idct_stores(tree)} IDCT with its 16-bit stores batched (core/include/l360_idct.h)")
    log(f"skin: {rewrite_skin_loops(tree)} skinning loop with its conversions batched (core/runtime/l360_skin.c)")
    log(f"GX: {rewrite_draw_done(tree)} draw-done reported to the GX front end (patch 0012)")
    log(f"GX: {rewrite_gx_runs(tree)} runs of FIFO writes made one call each (patch 0012)")
    log(f"port code copied, {copy_port(args.ce4, out)} leon360 patches applied")
    return 0


if __name__ == "__main__":
    sys.exit(main())
