#!/bin/bash
# Builds tests/ucrt_extras_probe.c with MinGW against the UCRT, relinks it and runs it: atoll,
# _ecvt_s, mbstowcs_s / wcstombs_s, rename (Windows no-replace semantics), _wstat32i64,
# _msize, _get_errno / _set_errno, fopen_s, _ftime64, _mkgmtime64.
# Usage: tests/ucrt_extras.sh [build-dir]   exit 0 PASS, 77 SKIP, 1 FAIL
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
command -v x86_64-w64-mingw32-gcc >/dev/null || { echo "ucrt_extras: SKIP"; exit 77; }
[ -f /usr/x86_64-w64-mingw32/lib/libucrt.a ] || { echo "ucrt_extras: SKIP (no UCRT import library)"; exit 77; }
x86_64-w64-mingw32-gcc -mcrtdll=ucrt -D__USE_MINGW_ANSI_STDIO=0 -O0 -Wall -Wno-unused -o "$build/ucrt_extras_probe.exe" \
    "$root/tests/ucrt_extras_probe.c" || exit 2
"$build/anywin" -r "$build/libanywin.o" "$build/ucrt_extras_probe.exe" \
    -o "$build/ucrt_extras" 2>&1 | grep "not implemented" && exit 1
scr=$build/ucrt_extras_scratch; rm -rf "$scr"; mkdir -p "$scr"
out=$(cd "$scr" && ANYWIN_STRICT=1 TZ=UTC "$build/ucrt_extras" 2>&1 </dev/null)
echo "$out"
echo "$out" | grep -q "fails=0" && { echo "ucrt_extras: ok"; exit 0; }
exit 1
