#!/bin/bash
# Builds tests/ucrt_more_probe.c with MinGW against the UCRT, relinks and runs it: locale objects and
# _strtod_l, the _mbs* functions, _beginthread / _endthread, __stdio_common_vfprintf_s, _popen /
# _pclose, tmpfile, div, getenv_s, the narrow WinMain command line, _splitpath / _makepath (narrow,
# wide, secure), the msvcrt.dll secure printf names, time / ctime / _wctime, _set_purecall_handler.
# Usage: tests/ucrt_more.sh [build-dir]   exit 0 PASS, 77 SKIP, 1 FAIL
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
command -v x86_64-w64-mingw32-gcc >/dev/null || { echo "ucrt_more: SKIP"; exit 77; }
[ -f /usr/x86_64-w64-mingw32/lib/libucrt.a ] || { echo "ucrt_more: SKIP (no UCRT import library)"; exit 77; }
x86_64-w64-mingw32-gcc -mcrtdll=ucrt -D__USE_MINGW_ANSI_STDIO=0 -O0 -Wall -Wno-unused -o "$build/ucrt_more_probe.exe" \
    "$root/tests/ucrt_more_probe.c" || exit 2
"$build/anywin" -r "$build/libanywin.o" "$build/ucrt_more_probe.exe" -o "$build/ucrt_more" 2>&1 | grep "not implemented" && exit 1
scr=$build/ucrt_more_scratch; rm -rf "$scr"; mkdir -p "$scr"
out=$(cd "$scr" && ANYWIN_STRICT=1 TZ=UTC "$build/ucrt_more" one "two words" 2>&1 </dev/null)
echo "$out"
echo "$out" | grep -q "fails=0" && echo "$out" | grep -q "purecall-handler-ran" && { echo "ucrt_more: ok"; exit 0; }
exit 1
