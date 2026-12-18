#!/bin/bash
# leon360: builds the l360_fastcast GCC plugin (l360_fastcast.cpp) for a compiler: build.sh COMPILER OUT.so
# The plugin is built by the machine's g++ against the compiler's plugin headers (COMPILER -print-file-name=plugin;
# Debian's cross GCC: the gcc-N-plugin-dev-<target> package).
set -euo pipefail
cc=$1
out=$2
here=$(dirname "$(realpath "$0")")
plugin=$("$cc" -print-file-name=plugin)
[ -f "$plugin/include/gcc-plugin.h" ] || { echo "no plugin headers for $cc ($plugin)"; exit 1; }
mkdir -p "$(dirname "$out")"
g++ -std=gnu++17 -shared -fPIC -fno-rtti -O2 -I "$plugin/include" "$here/l360_fastcast.cpp" -o "$out"
