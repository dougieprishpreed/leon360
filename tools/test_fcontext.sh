#!/usr/bin/env bash
# Builds tools/test_fcontext.cpp with the 32-bit variant of core/runtime/l360_fcontext.S and runs it under qemu-ppc on
# a 7450 (AltiVec, like the Xenon's VMX for v20-v31). The console's 64-bit saves differ only in their width.
#   wsl -d CTR360-XSDK -- bash tools/test_fcontext.sh
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${OUT:-/opt/leon360-xsdk/work/test-fcontext}"
mkdir -p "$OUT"
CXX="powerpc-linux-gnu-g++-14 -mcpu=7450 -maltivec -O2 -fno-pie -DL360_FCONTEXT_TEST32"
$CXX -c "$ROOT/core/runtime/l360_fcontext.S" -o "$OUT/fcontext_s.o"
$CXX -std=gnu++17 -c "$ROOT/core/runtime/l360_fcontext.cpp" -o "$OUT/fcontext_c.o"
$CXX -std=gnu++17 -c "$ROOT/tools/test_fcontext.cpp" -o "$OUT/test.o"
$CXX -static -no-pie "$OUT/test.o" "$OUT/fcontext_c.o" "$OUT/fcontext_s.o" -o "$OUT/test_fcontext"
qemu-ppc -cpu 7450 "$OUT/test_fcontext"
