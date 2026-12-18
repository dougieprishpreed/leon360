#!/usr/bin/env python3
"""Builds leon360 in WSL/Linux from the prepared sources (tools/prepare.py).

    tools/build.py --profile host|xsdk [--prep WORK/prep] [--out WORK/build-PROFILE] [-j N] [--stage compile|link|all]

Profiles:
  host  big-endian 32-bit PowerPC Linux (powerpc-linux-gnu GCC), a static program run under qemu-ppc: the game core
        with the test driver of host/ (no picture, sound to a WAV, scripted pads, logs).
  xsdk  the console: powerpc-xsdk-elf GCC 15 (-mcpu=cell), the objects console/xsdk/build.sh links into default.xex.

Stages: compile (ninja over every unit), link (the 114 REL modules linked statically: tools/link_modules.py, then the
program). Objects land in OUT/obj, generated sources in OUT/gen.
"""
import argparse
import json
import os
import shlex
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
XSDK_TOOLCHAIN = "/opt/ctr360-xsdk/toolchain/bin/powerpc-xsdk-elf-"
XSDK = os.environ.get("XSDK", "/opt/leon360-xsdk/deps/xsdk")
V4X = os.environ.get("V4X", "/opt/leon360-xsdk/deps/vulkan4xenon")
GLSLANG = os.environ.get("GLSLANG", "/opt/leon360-xsdk/deps/glslang")
# CubeEvil4's GX renderer (port/android-decomp/app/src/main/cpp), its Vulkan side, on the console through vulkan4xenon
RENDER = ["gx_core", "gx_renderer", "gx_texture", "gx_vk", "gx_vk_shader", "gx_gl_shader", "vk_api", "vk_context",
          "vk_memory", "vk_shader", "tex_pack", "word_sharpen"]

# CubeEvil4's unit lists (port/whole/CMakeLists.txt at the pinned commit)
PLATFORM = ["aram", "byte_order", "card_files", "dolphin_os", "dvd", "game_window", "gci", "gx_fifo", "gx_decode",
            "host_file", "log", "mem1", "module_loader", "newlib_ctype.c", "os_link", "os_thread", "pad", "vi",
            "watch"]
FORMATS = ["ai", "alarm", "dsp", "exi", "memcard", "tex_palette"] + [
    "formats/" + f for f in ("formats", "formats_arc", "formats_dbg", "formats_eff", "formats_event", "formats_id",
                             "formats_lit", "formats_mes", "formats_model", "formats_room", "formats_scene",
                             "formats_snd", "formats_tex")]
GAMEHOOKS = ["state_trace", "core_bridge", "movie_status", "dof", "gyro", "menu_touch", "picture", "knife_swipe",
             "qte_touch", "instant_game", "game_language", "cheats", "gx_owner", "potato", "aim_options",
             "sound_volume", "minimap", "laser_colour", "benchmark", "glow_check", "view_distance", "cpu_skip",
             "wheel_zoom", "enemy_random", "rt_shadow", "ashley_catchup", "health_bars", "mouse_menu", "title_skip",
             "berserker", "bloody", "rapid_fire", "parry", "photo_mode", "move_aim", "move_aim_legs",
             "quick_weapon", "text_rtl", "quiet_shot", "achievements"]
GLUE = ["core_api", "instant_store", "game_heap", "sn_runtime"]
SDK = ("OSAlloc OSArena Padclamp GXAttr GXBump GXDisplayList GXDraw GXFifo GXFrameBuf GXGeometry GXInit GXLight "
       "GXMisc GXPerf GXPixel GXTev GXTexture GXTransform AX AXAlloc AXAux AXCL AXComp AXOut AXProf AXSPB AXVPB "
       "DSPCode mix syn synctrl synenv synlfo synmix synpitch synsample synvoice synwt seq axart axart3d axartcents "
       "axartenv axartlfo axartlpf axartsound axfx delay chorus reverb_hi reverb_hi_4ch reverb_std").split()
SDK_C = ["mtx", "mtxvec", "mtx44", "mtx44vec", "vec", "quat"]
CARD = ("CARDBios CARDBlock CARDCheck CARDCreate CARDDelete CARDDir CARDFormat CARDMount CARDNet CARDOpen CARDRdwr "
        "CARDRead CARDStat CARDUnlock CARDWrite").split()
CRI = """adx_tlk adx_tsvr adx_rnaa lsc lsc_ini lsc_svr sj_rbf sj_utl sj_err svm ax_rna rna_res
    adx_inis adx_sjd adx_bahx adx_bsc adx_bsps adx_amp adx_crs adx_dcd adx_errs adx_fsvr
    adx_stmc adx_xpnd adx_mgc adx_dcd5 adx_fini adx_fs cri_cvfs lsc_err lsc_crs sj_crs sj_mem
    sj_uni rna_err rna_crs adx_bwav adx_baif adx_bau adx_fcch adx_insh adx_sfa adx_sje adx_sugc
    adx_gc adx_dcd3 mwsfdfrm mwsfdsvm mwsfdsfx mwsfdcre mwsfdlib mwsfdply mwsfdset mwsfdsvr
    mwsfdsst mwsfx_ARGB8888PLN mwsfx_Y84C44 sud_lib sfx_set sfx_cnv sfx_lib sfx_alp sfx_zmv
    sfx_sud sfx_cnv_to_ARGB8888PLN sfx_cnv_to_Y84C44 sfx_YCC420PLN_to_ARGB8888PLN
    sfx_YCC420PLN_to_Y84C44 sfd_adxt sfd_aoap sfd_buf sfd_con sfd_cre sfd_hds sfd_lib sfd_mem
    sfd_mps sfd_mpv sfd_mpvf sfd_pl2 sfd_ply sfd_pts sfd_see sfd_set sfd_tim sfd_trn sfd_uo
    sfd_vom sfd_tmr sfd_tst sfh_main cmptime memsetd muldiv muldivr uty_tmr mwsfdrna mwsfdrsc
    mwsfdsl mwstm mwsfdsee cftyp422_ppc cftfx cftcoladj sfx_inf mcp_not mps_dec mps_del mps_get
    mps_lib mpv_deli mpv_emp mpv_err mpv_frm mpv_get mpv_hdec mpv_lib mpv_vlc mpv_umc mpv_mcy
    mpv_m2v mpvabdec memcpyd uty_ppc dct_fsri mpv_bdec mpv_cdec mpv_cmc mpv_dec mpv_mc dct_ac
    dct_ver pl2link pl2enc cft_common mfci gcci gcci_sub""".split()


class Profile:
    def __init__(self, name):
        self.name = name
        if name == "host":
            self.prefix = "powerpc-linux-gnu-"
            self.cc = ["powerpc-linux-gnu-gcc-14"]
            self.cxx = ["powerpc-linux-gnu-g++-14"]
            # a static program at fixed addresses (the image above 0x80000000, MEM1 at RE4_MEM1_ADDR): no PIE,
            # which Debian's cross GCC makes by default
            self.arch = ["-mcpu=750", "-mno-altivec", "-fno-pie"]
            self.defines = ["-DLEON360_HOST=1"]
            self.system = []
        elif name == "xsdk":
            self.prefix = XSDK_TOOLCHAIN
            launcher = ["python3", str(ROOT / "console" / "xsdk" / "record_forms.py")]
            self.cc = launcher + [XSDK_TOOLCHAIN + "gcc"]
            self.cxx = launcher + [XSDK_TOOLCHAIN + "g++"]
            self.arch = ["-mcpu=cell", "-fno-pic", "-fno-branch-count-reg"]
            self.defines = ["-DLEON360_XSDK=1"]
            # <dlfcn.h> and <link.h>, which the xSDK's newlib lacks (core/include/xsdk_compat)
            self.system = ["-isystem", f"{XSDK}/include", "-isystem", str(ROOT / "core" / "include" / "xsdk_compat")]
        else:
            sys.exit(f"unknown profile {name}")


def units(prep: Path, prof: Profile, fastcast: Path):
    """(source, object, language, flags) for every unit."""
    tree, port = prep / "tree", prep / "port"
    run, inc = port / "whole" / "runtime", port / "whole" / "include"
    core_inc = ROOT / "core" / "include"
    common = ["-O2", "-g1", *prof.arch, *prof.defines, *prof.system, "-ffp-contract=off", "-fno-strict-aliasing",
              "-fwrapv", "-fno-delete-null-pointer-checks", "-fno-aggressive-loop-optimizations",
              f"-fmacro-prefix-map={tree}/=", f"-fmacro-prefix-map={port}/=port/", "-I", str(core_inc),
              "-include", str(core_inc / "leon360_port.h")]
    # -fplugin: tools/fastcast, the game's float -> u8/s8/u16/s16 conversions clamp as ProDG's -mfast-cast built them
    # (CubeEvil4: clang -fno-strict-float-cast-overflow). Not for CRI and the SDK: their compilers wrapped
    game = common + [f"-fplugin={fastcast}",
                     "-std=gnu++11", "-fpermissive", "-Wno-narrowing", "-w", "-D_GLIBCXX_INCLUDE_NEXT_C_HEADERS",
                     "-include", str(inc / "re4_whole_prelude.h"), "-I", str(inc), "-I", str(tree / "include"),
                     "-I", str(tree / "src")]
    # the dynamic loader calls of the runtime (module_loader, os_link, os_thread, mem1, core_api, watch) go to the
    # statically linked modules (core/runtime/l360_static_dl.cpp)
    plat = common + ["-std=gnu++17", "-w", "-I", str(run), "-I", str(port / "src"), "-I", str(inc),
                     "-include", str(core_inc / "l360_dl.h")]
    sdk = common + ["-std=gnu99", "-w", "-fpermissive", "-DSDK_REVISION=1", "-DNDEBUG=1",
                    "-include", str(inc / "re4_sdk_intrinsics.h"), "-I", str(inc), "-I", str(tree / "include"),
                    "-I", str(tree / "src" / "lib")]
    out = []
    plan = json.loads((prep / "modules.json").read_text())

    def add(group, src, lang, flags):
        src = Path(src)
        rel = src.relative_to(prep) if src.is_relative_to(prep) else Path("leon360") / src.relative_to(ROOT)
        obj = Path("obj") / group / rel.with_suffix(".o")
        out.append((group, src, obj, lang, flags))

    for u in plan["main"]:
        add("main", tree / u, "c++", game + ["-I", str((tree / u).parent)])
    for mod, m in plan["modules"].items():
        for u in m["sources"]:
            add("mod_" + mod, tree / u, "c++", game + ["-I", str((tree / u).parent)] + ["-D" + d for d in m["defines"]])
    for u in PLATFORM:
        src = run / (u if u.endswith(".c") else u + ".cpp")
        add("platform", src, "c" if u.endswith(".c") else "c++", (common + ["-std=gnu99", "-w", "-I", str(run)])
            if u.endswith(".c") else plat)
    add("platform", port / "src" / "stack_context.cpp", "c++", plat)
    for u in FORMATS:
        add("formats", run / (u + ".cpp"), "c++", game + ["-I", str(run), "-I", str(run / "formats")])
    for u in GAMEHOOKS:
        add("gamehooks", run / (u + ".cpp"), "c++", game + ["-I", str(run)])
    bench = port / "whole" / "data" / "benchmark-place.ce4benchmark"
    for u in GLUE:
        add("glue", run / (u + ".cpp"), "c++", plat + [f'-DRE4_BENCH_PLACE="{bench}"'])
    for u in SDK:
        add("sdk", tree / "src" / "lib" / (u + ".c"), "c", sdk + (["-std=c99"] if u == "GXDraw" else []))
    add("sdk", run / "mtx_ps.c", "c", sdk)
    for u in SDK_C:
        add("sdk", prep / "sdk_c" / (u + ".c"), "c", sdk)
    for u in CARD:
        add("card", tree / "src" / "lib" / (u + ".c"), "c", sdk + ["-include", str(inc / "re4_card_port.h")])
    cri = common + ["-std=gnu99", "-fsigned-char", "-w", "-fpermissive", "-Wno-error=implicit-function-declaration",
                    "-Wno-error=int-conversion", "-Wno-error=incompatible-pointer-types", "-DSDK_REVISION=1",
                    "-DNDEBUG=1", "-include", str(inc / "re4_cri_port.h"), "-I", str(inc), "-I", str(tree / "include"),
                    "-I", str(tree / "src" / "lib"), "-I", str(tree / "src" / "lib" / "cri")]
    for u in CRI:
        add("cri", tree / "src" / "lib" / (u + ".c"), "c", cri)
    reuse = plat + ["-I", str(prep / "reuse"), "-I", str(port / "include")]
    add("reuse", port / "src" / "yz2_kernel.cpp", "c++", reuse)
    add("reuse", run / "yz2_decode.cpp", "c++", reuse)
    add("crt", run / "module_crt.cpp", "c++", plat)
    return out


def write_yz2_structs(prep: Path, ce4: Path):
    """reuse/yz2_structs.inc as CubeEvil4's CMake extracts it (the original structs + the kernel's state)."""
    text = (ce4 / "src" / "game" / "yz2code.cpp").read_text(encoding="utf-8", errors="surrogateescape")
    text = text.replace("\r\n", "\n")
    s = text[text.find("struct Yz2InEv {"):text.find("// Parses the yz2 header")]
    s = s.replace("static Yz2InEv in_ev;", "")
    s = s.replace("u32 size1;    // 0x10  second hex field of the header string",
                  "u32 size1;    // Original scalar; following members are native adapter state.\n    const u8* srcEnd;\n"
                  "    u8* workEnd;\n    Yz2Checkpoint checkpoint;\n    Yz2Statistics* statistics;")
    out = prep / "reuse" / "yz2_structs.inc"
    out.parent.mkdir(exist_ok=True)
    content = "// Original field definitions (src/game/yz2code.cpp) plus the kernel's state.\n" + s
    if not out.exists() or out.read_text(encoding="utf-8", errors="surrogateescape") != content:
        out.write_text(content, encoding="utf-8", errors="surrogateescape")


def write_ninja(prep: Path, out: Path, prof: Profile, extra: list):
    lines = ["ninja_required_version = 1.10", f"builddir = {out}", ""]
    # the l360_fastcast GCC plugin, built by the machine's g++ for this profile's compiler; units that load it wait
    fastcast = out / "fastcast" / "l360_fastcast.so"
    fc_src = ROOT / "tools" / "fastcast"
    lines += ["rule fastcast", f"  command = bash {fc_src / 'build.sh'} {prof.cc[-1]} $out",
              "  description = fastcast $out", "",
              f"build {fastcast}: fastcast {fc_src / 'l360_fastcast.cpp'} | {fc_src / 'build.sh'}", ""]
    plugin_flag = f"-fplugin={fastcast}"
    for lang, tool in (("c", prof.cc), ("c++", prof.cxx)):
        rule = "cc" if lang == "c" else "cxx"
        lines += [f"rule {rule}", f"  command = {shlex.join(tool)} $flags -MMD -MF $out.d -c $in -o $out",
                  "  depfile = $out.d", "  deps = gcc", f"  description = {rule} $in", ""]
    groups = {}
    for group, src, obj, lang, flags in units(prep, prof, fastcast) + extra:
        rule = "cxx" if lang == "c++" else "cc"  # C and assembler (.S) through gcc
        lines.append(f"build {out / obj}: {rule} {src}" + (f" | {fastcast}" if plugin_flag in flags else ""))
        lines.append(f"  flags = {shlex.join(flags)}")
        groups.setdefault(group, []).append(str(out / obj))
    lines.append("")
    manifest = {g: objs for g, objs in groups.items()}
    (out / "objects.json").write_text(json.dumps(manifest, indent=1))
    for g, objs in groups.items():
        lines.append(f"build {g}: phony {' '.join(objs)}")
    (out / "build.ninja").write_text("\n".join(lines) + "\n")
    return groups


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--profile", required=True, choices=("host", "xsdk"))
    ap.add_argument("--prep", type=Path, default=Path("/opt/leon360-xsdk/work/prep"))
    ap.add_argument("--ce4", type=Path, default=Path("/opt/leon360-xsdk/deps/CubeEvil4-Android"))
    ap.add_argument("--out", type=Path)
    ap.add_argument("-j", type=int, default=10)
    ap.add_argument("-k", type=int, default=1, help="ninja -k: failures to tolerate")
    ap.add_argument("--stage", default="all", choices=("compile", "link", "all"))
    ap.add_argument("--shader-bundle", type=Path,
                    help="xsdk: vulkan4xenon's bundle of the console's shaders (tools/shader_bundle.py) into the xex")
    ap.add_argument("targets", nargs="*")
    args = ap.parse_args()
    prof = Profile(args.profile)
    out = (args.out or Path(f"/opt/leon360-xsdk/work/build-{args.profile}")).resolve()
    out.mkdir(parents=True, exist_ok=True)
    prep = args.prep.resolve()
    write_yz2_structs(prep, args.ce4)
    extra = []
    # leon360's own runtime (static modules, MEM1 section): both profiles
    core_rt = ROOT / "core" / "runtime"
    for src in sorted(core_rt.glob("*.cpp")) + sorted(core_rt.glob("*.c")) + sorted(core_rt.glob("*.S")):
        lang = {".cpp": "c++", ".c": "c", ".S": "asm"}[src.suffix]
        flags = ["-O2", "-g1", *prof.arch, *prof.defines, *prof.system,
                 *(["-std=gnu++17"] if lang == "c++" else ["-std=gnu99"] if lang == "c" else []),
                 "-I", str(prep / "port" / "whole" / "runtime"), "-I", str(ROOT / "core" / "include"),
                 "-include", str(ROOT / "core" / "include" / "leon360_port.h")]
        extra.append(("leon360", src, Path("obj") / "leon360" / "core" / (src.name + ".o"), lang, flags))
    if args.profile == "xsdk":
        # the GX renderer: CubeEvil4's GxCore with its Vulkan renderer (gx_vk.cpp) on vulkan4xenon, GLSL compiled on
        # the console by glslang; leon360's glue in core/render
        cpp = prep / "port" / "android-decomp" / "app" / "src" / "main" / "cpp"
        texpack = prep / "port" / "tools" / "texpack"
        # LEON360_EFB_ROWS (patch 0006): the EFB 480 rows high, so at 2x colour and depth fit eDRAM (l360_render.cpp)
        rflags = ["-O2", "-g1", *prof.arch, *prof.defines, *prof.system, "-std=gnu++17", "-w", "-DRE4_GX_VULKAN=1",
                  "-DLEON360_FLOAT_TEV=1", "-DLEON360_EFB_ROWS=480",
                  "-I", str(cpp), "-I", str(texpack),
                  "-I", str(prep / "port" / "whole" / "runtime"), "-isystem", f"{V4X}/include",
                  "-isystem", f"{V4X}/third_party/vulkan-headers/include", "-isystem", GLSLANG,
                  "-isystem", f"{GLSLANG}/build-xsdk/include"]
        for name in RENDER:
            extra.append(("render", cpp / f"{name}.cpp", Path("obj") / "render" / f"{name}.o", "c++", rflags))
        extra.append(("render", texpack / "etc2.cpp", Path("obj") / "render" / "etc2.o", "c++", rflags))
        for src in sorted((ROOT / "core" / "render").glob("*.cpp")):
            extra.append(("render", src, Path("obj") / "render" / f"l360_{src.stem}.o", "c++", rflags))
        # the shaders compiled ahead (tools/shader_bundle.py): vulkan4xenon finds each SPIR-V there before it compiles
        if args.shader_bundle:
            bflags = ["-O1", *prof.arch, *prof.defines, *prof.system, "-std=gnu99", "-w",
                      "-isystem", f"{V4X}/include", "-isystem", f"{V4X}/third_party/vulkan-headers/include"]
            extra.append(("render", args.shader_bundle.resolve(), Path("obj") / "render" / "l360_shader_bundle.o", "c",
                          bflags))
    # the program's entry: host/ (the qemu test driver) or console/xsdk/ (the Xbox 360)
    entry_dir = ROOT / "host" if args.profile == "host" else ROOT / "console" / "xsdk"
    # the commit built, for the log's first line (main.cpp L360_COMMIT); "-dirty" with uncommitted changes
    git = subprocess.run(["git", "-C", str(ROOT), "rev-parse", "--short", "HEAD"], capture_output=True, text=True)
    commit = git.stdout.strip() if git.returncode == 0 else "unknown"
    if commit != "unknown" and subprocess.run(["git", "-C", str(ROOT), "status", "--porcelain", "--untracked-files=no"],
                                              capture_output=True, text=True).stdout.strip():
        commit += "-dirty"
    if entry_dir.is_dir():
        host = entry_dir
        for src in sorted(host.glob("*.cpp")) + sorted(host.glob("*.c")):
            lang = "c" if src.suffix == ".c" else "c++"
            flags = ["-O2", "-g1", *prof.arch, *prof.defines, *prof.system,
                     "-std=gnu++17" if lang == "c++" else "-std=gnu99",
                     "-I", str(prep / "port" / "whole" / "runtime"), "-I", str(ROOT / "core" / "include"),
                     "-include", str(ROOT / "core" / "include" / "leon360_port.h"), f'-DL360_COMMIT="{commit}"']
            extra.append(("leon360", src, Path("obj") / "leon360" / "host" / (src.stem + ".o"), lang, flags))
    write_ninja(prep, out, prof, extra)
    if args.stage in ("compile", "all"):
        r = subprocess.run(["ninja", "-C", str(out), "-j", str(args.j), "-k", str(args.k), *args.targets])
        if r.returncode != 0:
            return r.returncode
    if args.stage in ("link", "all"):
        r = subprocess.run([sys.executable, str(ROOT / "tools" / "link_modules.py"), "--profile", args.profile,
                            "--prep", str(prep), "--out", str(out)])
        return r.returncode
    return 0


if __name__ == "__main__":
    sys.exit(main())
