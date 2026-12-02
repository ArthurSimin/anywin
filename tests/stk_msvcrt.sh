#!/bin/bash
# Builds tests/stk_msvcrt_probe.c against the real msvcrt.dll import library, relinks and runs it.
# Usage: tests/stk_msvcrt.sh [build-dir]   exit 0 PASS, 77 SKIP, 1 FAIL
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
command -v x86_64-w64-mingw32-gcc >/dev/null || { echo "stk_msvcrt: SKIP"; exit 77; }
M=/usr/x86_64-w64-mingw32/lib
x86_64-w64-mingw32-gcc -U_UCRT -O0 -Wall -Wno-unused -o "$build/stk_msvcrt_probe.exe" "$root/tests/stk_msvcrt_probe.c" \
    -nostartfiles $M/crt2.o -nodefaultlibs -lmingw32 -lgcc -lmingwex -lmoldname -lmsvcrt-os -lkernel32 -lgcc || exit 2
"$build/anywin" -r "$build/libanywin.o" "$build/stk_msvcrt_probe.exe" -o "$build/stk_msvcrt" 2>&1 | grep "not implemented" && exit 1
scr=$build/stk_msvcrt_scratch; rm -rf "$scr"; mkdir -p "$scr"
out=$(cd "$scr" && ANYWIN_STRICT=1 TZ=UTC "$build/stk_msvcrt" "Z:$(echo "$scr" | tr / '\\')" 2>&1)
echo "$out"
echo "$out" | grep -q "fails=0" && { echo "stk_msvcrt: ok"; exit 0; }
exit 1
