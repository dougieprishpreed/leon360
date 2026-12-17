#!/usr/bin/env bash
# leon360's own checkouts of xsdk, vulkan4xenon and glslang (xenosworks' fork, which runs on the console), each at the
# commit deps.txt names, with console/xsdk/patches/<name>-*.patch on top, and their libraries built. The toolchain
# stays the CTR360-XSDK distro's shared one in /opt/ctr360-xsdk (read only).
#
#   [DEPS=/opt/leon360-xsdk/deps TOOLCHAIN=/opt/ctr360-xsdk/toolchain/bin/powerpc-xsdk-elf-] console/xsdk/deps.sh
#
# Each checkout starts as a clone of the distro's shared one where there is one (else of github.com/xenosworks). A
# patch already in a checkout is left as it is; one that no longer applies stops here. xsdk's patches:
# xsdk-interlaced-output (1280x720 scaled onto 1080i and 480i outputs, which kept the kernel's 640x480 and so failed
# vulkan4xenon's swapchain; progressive outputs unchanged).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
DEPS="${DEPS:-/opt/leon360-xsdk/deps}"
TOOLCHAIN="${TOOLCHAIN:-/opt/ctr360-xsdk/toolchain/bin/powerpc-xsdk-elf-}"

pin() { awk -v n="$1" '$1 == n { print $3; exit }' "$ROOT/deps.txt"; }

checkout() {  # name, shared clone, upstream URL
  local dir="$DEPS/$1" commit
  commit="$(pin "$1")"
  [ -n "$commit" ] || { echo "deps.txt names no commit for $1" >&2; exit 1; }
  if [ ! -d "$dir/.git" ]; then
    mkdir -p "$DEPS"
    if [ -d "$2/.git" ]; then git clone -q "$2" "$dir"; else git clone -q "$3" "$dir"; fi
    git -C "$dir" remote set-url origin "$3"
  fi
  if [ "$(git -C "$dir" rev-parse HEAD)" != "$(git -C "$dir" rev-parse "$commit^{commit}" 2>/dev/null)" ]; then
    git -C "$dir" fetch -q origin 2>/dev/null || true
    git -C "$dir" checkout -q "$commit"
  fi
  for p in "$ROOT"/console/xsdk/patches/"$1"-*.patch; do
    [ -e "$p" ] || continue
    git -C "$dir" apply --reverse --check "$p" 2>/dev/null && continue
    git -C "$dir" apply "$p" || { echo "$(basename "$p") no longer applies to $1 $commit" >&2; exit 1; }
    echo "applied $(basename "$p")"
  done
}

checkout xsdk /opt/ctr360-xsdk/xsdk https://github.com/xenosworks/xsdk.git
make -C "$DEPS/xsdk" -s -j2 TOOLCHAIN="$TOOLCHAIN" build/libxsdk.a build/host/libxsc.so

checkout vulkan4xenon /opt/ctr360-xsdk/vulkan4xenon https://github.com/xenosworks/vulkan4xenon.git
make -C "$DEPS/vulkan4xenon" -s -j2 XSDK="$DEPS/xsdk" TOOLCHAIN="$TOOLCHAIN" build/libvulkan4xenon.a

# glslang for the console (GLSL to SPIR-V only: no optimiser, no HLSL), through xsdk's CMake toolchain
checkout glslang /opt/ctr360-xsdk/glslang https://github.com/xenosworks/glslang-xenon.git
cmake -S "$ROOT/console/xsdk/glslang" -B "$DEPS/glslang/build-xsdk" -GNinja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$DEPS/xsdk/cmake/xsdk.cmake" -DXSDK_TOOLCHAIN="$(dirname "$(dirname "$TOOLCHAIN")")" \
  -DGLSLANG_SOURCE="$DEPS/glslang" > "$DEPS/glslang/build-xsdk.log"
cmake --build "$DEPS/glslang/build-xsdk" --target glslang glslang-default-resource-limits >> "$DEPS/glslang/build-xsdk.log"
echo "deps: xsdk $(git -C "$DEPS/xsdk" rev-parse --short HEAD), vulkan4xenon $(git -C "$DEPS/vulkan4xenon" rev-parse --short HEAD), glslang $(git -C "$DEPS/glslang" rev-parse --short HEAD)"
