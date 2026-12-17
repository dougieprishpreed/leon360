#!/usr/bin/env python3
"""leon360: the GX shaders the console's renderer makes, checked on the PC.

Builds tools/shader_dump.cpp against the prepared tree (tools/prepare.py) with LEON360_FLOAT_TEV, writes the Vulkan GLSL
of every different shader a key list makes, then compiles each as the console does: glslang to SPIR-V, then xost (the
xenos-toolchain in xsdk, what vulkan4xenon runs on the console) to Xenos microcode. Prints the shaders xost refuses,
grouped by its message. Run it in the xSDK distro:

    python3 tools/shader_check.py --prep /opt/leon360-xsdk/work/prep [--keys LIST] [--limit N] [--jobs N]

By default the key list is CubeEvil4's asset gx-programs.keys (the shaders of a whole run of the game), from its
checkout ($CE4, by default /opt/leon360-xsdk/deps/CubeEvil4-Android).
"""
import argparse
import collections
import concurrent.futures
import os
import random
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
XOST = Path(os.environ.get("XOST", "/opt/leon360-xsdk/deps/xsdk/xenos-toolchain"))
GLSLANG = Path(os.environ.get("GLSLANG_BIN", "/opt/ctr360-xsdk/glslang/build-host/StandAlone/glslang"))


def build_dump(prep, out):
    cpp = prep / "port" / "android-decomp" / "app" / "src" / "main" / "cpp"
    exe = out / "shader_dump"
    cmd = ["g++", "-O1", "-std=gnu++17", "-w", "-DLEON360_FLOAT_TEV=1", f"-I{cpp}", str(ROOT / "tools" / "shader_dump.cpp"),
           str(cpp / "gx_gl_shader.cpp"), str(cpp / "gx_vk_shader.cpp"), "-o", str(exe)]
    subprocess.run(cmd, check=True)
    return exe


def check(path):
    """None if glslang and xost take it, else (stage, message)."""
    spv = path.with_suffix(path.suffix + ".spv")
    r = subprocess.run([str(GLSLANG), "-V", str(path), "-o", str(spv)], capture_output=True, text=True)
    if r.returncode != 0:
        lines = [l for l in (r.stdout + r.stderr).splitlines() if "ERROR" in l]
        return ("glslang", lines[0] if lines else (r.stdout + r.stderr).strip()[:300])
    sys.path.insert(0, str(XOST))
    from xasm.program import XSDK_REGISTERS
    from xsc import native
    try:
        native.compile_spirv(spv.read_bytes(), XSDK_REGISTERS.pixel, XSDK_REGISTERS.vertex, False)
    except native.CompileError as error:
        return ("xost", str(error).splitlines()[0][:300])
    except Exception as error:  # an xost failure of its own: reported the same way
        return ("xost-crash", f"{type(error).__name__}: {error}"[:300])
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--prep", type=Path, required=True)
    ap.add_argument("--keys", type=Path)
    ap.add_argument("--limit", type=int, default=0, help="check at most this many of each stage (a random sample)")
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--keep", type=Path, help="write the shaders here (else a temporary folder)")
    args = ap.parse_args()
    ce4 = Path(os.environ.get("CE4", "/opt/leon360-xsdk/deps/CubeEvil4-Android"))
    keys = args.keys or ce4 / "port" / "android-decomp" / "app" / "src" / "main" / "assets" / "gx-programs.keys"
    with tempfile.TemporaryDirectory() as tmp:
        work = args.keep or Path(tmp)
        work.mkdir(parents=True, exist_ok=True)
        exe = build_dump(args.prep, Path(tmp))
        subprocess.run([str(exe), str(keys), str(work)], check=True)
        shaders = {"vert": sorted(work.glob("*.vert")), "frag": sorted(work.glob("*.frag"))}
        if args.limit:
            rng = random.Random(360)
            shaders = {k: sorted(rng.sample(v, min(args.limit, len(v)))) for k, v in shaders.items()}
        every = shaders["vert"] + shaders["frag"]
        failures = collections.defaultdict(list)
        with concurrent.futures.ProcessPoolExecutor(args.jobs) as pool:
            for path, result in zip(every, pool.map(check, every, chunksize=8)):
                if result:
                    failures[result].append(path)
        bad = sum(len(v) for v in failures.values())
        print(f"shader_check: {len(shaders['vert'])} vertex and {len(shaders['frag'])} fragment shaders, {bad} refused")
        for (stage, message), paths in sorted(failures.items(), key=lambda kv: -len(kv[1])):
            print(f"  {len(paths):5d}  {stage}: {message}")
            print(f"         e.g. {paths[0].name}")
        return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
