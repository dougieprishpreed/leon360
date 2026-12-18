#!/bin/bash
# leon360: the console renderer's pictures drawn on the PC. GX frames dumped by the big-endian test host
# (RE4_GX_DUMP=DIR under qemu-ppc, host/main.cpp) are turned little-endian (tools/gx_dump_le.py) and drawn by
# CubeEvil4's gx_chunk_render with its Vulkan renderer on Mesa's lavapipe, built as the console builds its renderer:
# the float TEV shaders (LEON360_FLOAT_TEV, patch 0004) and the EFB's 480 rows (LEON360_EFB_ROWS, patch 0006); run with
# the console's settings (2x, every EFB pass on the whole EFB, "16:9"). Run it in the xSDK distro after
# tools/prepare.py:
#
#   bash tools/gx_pictures.sh DUMP_DIR OUT_DIR [PREP]
#
# OUT_DIR gets the pictures as PPM (<frame>.ppm the display copy, <frame>-screen.ppm the 1280x720 screen) and
# run.log. The prepared tree's CubeEvil4 tools and tests folders are linked in from the checkout ($CE4), and its
# glslang.cmake taught the newer glslang of the xSDK distro (no OGLCompilersDLL); prepare.py undoes both.
# RE4_GX_* switches in the environment pass through (L360_PICTURE_SCALE=1, L360_PICTURE_FORMAT=1 for 4:3).
set -euo pipefail
dump=$(realpath "$1")
out=$(realpath -m "$2")
prep=${3:-/opt/leon360-xsdk/work/prep}
ce4=${CE4:-/opt/leon360-xsdk/deps/CubeEvil4-Android}
glslang=${GLSLANG_DIR:-/opt/ctr360-xsdk/glslang}
here=$(dirname "$(realpath "$0")")
app=$prep/port/android-decomp
for d in tools tests; do
    [ -e "$app/$d" ] || ln -s "$ce4/port/android-decomp/$d" "$app/$d"
done
python3 - "$app/app/src/main/cpp/cmake/glslang.cmake" << 'PY'
import sys
p = sys.argv[1]
s = open(p).read()
line = '        "${_g}/OGLCompilersDLL/InitializeDll.cpp"\n'
if line in s:
    s = s.replace(line, '').replace('    target_include_directories(re4_glslang SYSTEM PUBLIC',
        '    if(EXISTS "${_g}/OGLCompilersDLL/InitializeDll.cpp")\n'
        '        target_sources(re4_glslang PRIVATE "${_g}/OGLCompilersDLL/InitializeDll.cpp")\n'
        '    endif()\n'
        '    target_include_directories(re4_glslang SYSTEM PUBLIC', 1)
    open(p, 'w').write(s)
PY
build=${BUILD:-$(dirname "$prep")/gx-pictures-build}
flags="-DLEON360_FLOAT_TEV=1 -DLEON360_EFB_ROWS=480"
cmake -S "$app/app/src/main/cpp" -B "$build" -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
    -DCMAKE_BUILD_TYPE=Release -DRE4_BUILD_GL_CHECK=ON -DRE4_BUILD_VK_CHECK=ON -DRE4_GLSLANG_DIR="$glslang" \
    "-DCMAKE_CXX_FLAGS=$flags" "-DCMAKE_C_FLAGS=$flags" > "$build.cmake.log" 2>&1 ||
    { tail -20 "$build.cmake.log"; exit 1; }
grep -q RE4_GX_VULKAN "$build/build.ninja" || { echo "no Vulkan renderer in the build (glslang, Vulkan headers?)"; exit 1; }
ninja -C "$build" gx_chunk_render > "$build.log" 2>&1 || { grep -m20 error "$build.log"; exit 1; }
mkdir -p "$out/le"
python3 "$here/gx_dump_le.py" "$out/le" "$dump"/*.bin > /dev/null
scale=${L360_PICTURE_SCALE:-2}
format=${L360_PICTURE_FORMAT:-0}
export VK_ICD_FILENAMES=${VK_ICD_FILENAMES:-/usr/share/vulkan/icd.d/lvp_icd.json}
RE4_GX_API=vulkan RE4_GX_HALVES=$((2 * scale)) RE4_GX_VK_PART=0 RE4_GX_SCREEN=1280x720:$format \
    "$build/gx_chunk_render" "$out" "$out"/le/*.bin 2> "$out/run.log"
rm -rf "$out/le"
grep -i "fail\|error" "$out/run.log" | head -10 || true
