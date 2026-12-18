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
    log(f"port code copied, {copy_port(args.ce4, out)} leon360 patches applied")
    return 0


if __name__ == "__main__":
    sys.exit(main())
