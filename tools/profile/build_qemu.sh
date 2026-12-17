#!/bin/sh
# leon360: a qemu-ppc with TCG plugins (Debian's qemu-user has none) and the instruction-count plugin tbprof.c.
#   tools/profile/build_qemu.sh [WORK]   (default /opt/leon360-xsdk/tools-src)
# Makes WORK/qemu-10.0.0/build/qemu-ppc and WORK/libtbprof.so. Needs python3-venv, ninja, glib's headers.
set -e
WORK=${1:-/opt/leon360-xsdk/tools-src}
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$WORK"
cd "$WORK"
[ -f qemu-10.0.0.tar.xz ] || curl -sfLO https://download.qemu.org/qemu-10.0.0.tar.xz
[ -d qemu-10.0.0 ] || tar xf qemu-10.0.0.tar.xz
if [ ! -x qemu-10.0.0/build/qemu-ppc ]; then
    mkdir -p qemu-10.0.0/build
    (cd qemu-10.0.0/build && ../configure --target-list=ppc-linux-user --enable-plugins --disable-docs \
        --disable-werror --disable-system --disable-tools && ninja)
fi
gcc -O2 -shared -fPIC -o libtbprof.so "$HERE/tbprof.c" -I qemu-10.0.0/include/qemu $(pkg-config --cflags glib-2.0)
echo "qemu: $WORK/qemu-10.0.0/build/qemu-ppc  plugin: $WORK/libtbprof.so"
