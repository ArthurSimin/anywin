#!/bin/bash
# Builds tests/msvcrt_undname_probe.c with MinGW against the UCRT, relinks and runs it: __unDName on
# a table of decorated names (functions, members, operators, data, RTTI, templates, type_info names,
# flags), __std_type_info_name / _compare, the msvcrt.dll std::exception members, operator new /
# delete with the new handler and the std::bad_alloc throw, __pioinfo / __badioinfo, _XcptFilter.
# Usage: tests/msvcrt_undname.sh [build-dir]   exit 0 PASS, 77 SKIP, 1 FAIL
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
command -v x86_64-w64-mingw32-gcc >/dev/null || { echo "msvcrt_undname: SKIP"; exit 77; }
[ -f /usr/x86_64-w64-mingw32/lib/libucrt.a ] || { echo "msvcrt_undname: SKIP (no UCRT import library)"; exit 77; }
x86_64-w64-mingw32-gcc -mcrtdll=ucrt -D__USE_MINGW_ANSI_STDIO=0 -O0 -Wall -Wno-unused -o "$build/msvcrt_undname_probe.exe" \
    "$root/tests/msvcrt_undname_probe.c" || exit 2
"$build/anywin" -r "$build/libanywin.o" "$build/msvcrt_undname_probe.exe" -o "$build/msvcrt_undname" 2>&1 | grep "not implemented" && exit 1
scr=$build/msvcrt_undname_scratch; rm -rf "$scr"; mkdir -p "$scr"
out=$(cd "$scr" && ANYWIN_STRICT=1 "$build/msvcrt_undname" 2>&1 </dev/null)
echo "$out"
echo "$out" | grep -q "fails=0" && { echo "msvcrt_undname: ok"; exit 0; }
exit 1
