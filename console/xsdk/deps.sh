#!/usr/bin/env bash
# leon360's own xsdk checkout, with console/xsdk/patches/xsdk-*.patch on top and its libraries built. vulkan4xenon,
# glslang and the toolchain stay the CTR360-XSDK distro's shared ones in /opt/ctr360-xsdk (read only).
#
#   [XSDK=/opt/leon360-xsdk/deps/xsdk TOOLCHAIN=/opt/ctr360-xsdk/toolchain/bin/powerpc-xsdk-elf-] console/xsdk/deps.sh
#
# The checkout starts as a clone of the shared one (or of github.com/xenosworks/xsdk where there's none) at the same
# commit. Patches: xsdk-interlaced-output (1280x720 scaled onto 1080i and 480i outputs, which kept the kernel's 640x480
# and so failed vulkan4xenon's swapchain; progressive outputs unchanged). A patch already in the checkout is left as
# it is; one that no longer applies stops here.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SHARED=/opt/ctr360-xsdk/xsdk
XSDK="${XSDK:-/opt/leon360-xsdk/deps/xsdk}"
TOOLCHAIN="${TOOLCHAIN:-/opt/ctr360-xsdk/toolchain/bin/powerpc-xsdk-elf-}"
if [ ! -d "$XSDK/.git" ]; then
  mkdir -p "$(dirname "$XSDK")"
  if [ -d "$SHARED/.git" ]; then
    git clone -q "$SHARED" "$XSDK"
    git -C "$XSDK" checkout -q "$(git -C "$SHARED" rev-parse HEAD)"
    git -C "$XSDK" remote set-url origin https://github.com/xenosworks/xsdk.git
  else
    git clone -q https://github.com/xenosworks/xsdk.git "$XSDK"
  fi
fi
for p in "$ROOT"/console/xsdk/patches/xsdk-*.patch; do
  git -C "$XSDK" apply --reverse --check "$p" 2>/dev/null && continue
  git -C "$XSDK" apply "$p" || { echo "$(basename "$p") no longer applies to xsdk $(git -C "$XSDK" rev-parse --short HEAD)" >&2; exit 1; }
  echo "applied $(basename "$p")"
done
make -C "$XSDK" -s -j2 TOOLCHAIN="$TOOLCHAIN" build/libxsdk.a build/host/libxsc.so
