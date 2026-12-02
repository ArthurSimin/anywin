#!/bin/bash
# Builds tests/ucrt_math_probe.c against the UCRT import library (libucrt.a), relinks and runs it.
# Usage: tests/ucrt_math.sh [build-dir]   exit 0 PASS, 77 SKIP, 1 FAIL
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
command -v x86_64-w64-mingw32-gcc >/dev/null || { echo "ucrt_math: SKIP"; exit 77; }
M=/usr/x86_64-w64-mingw32/lib
[ -f $M/libucrt.a ] || { echo "ucrt_math: SKIP (no libucrt.a)"; exit 77; }
x86_64-w64-mingw32-gcc -D_UCRT -O1 -fno-builtin-pow -Wall -Wno-unused -o "$build/ucrt_math_probe.exe" "$root/tests/ucrt_math_probe.c" \
    -nostartfiles $M/crt2.o -nodefaultlibs -lmingw32 -lgcc -lmingwex -lmoldname -lucrt -lkernel32 -lgcc || exit 2
"$build/anywin" -r "$build/libanywin.o" "$build/ucrt_math_probe.exe" -o "$build/ucrt_math" 2>&1 | grep "not implemented" && exit 1
out=$(ANYWIN_STRICT=1 TZ=UTC "$build/ucrt_math" 2>&1)
echo "$out"
echo "$out" | grep -q "fails=0" && { echo "ucrt_math: ok"; exit 0; }
exit 1
