#!/bin/bash
# Builds tests/ucrt_io_probe.c with MinGW against the UCRT (wmain, -municode), relinks and runs it:
# wide startup and environment, swprintf / sscanf / swscanf, fd <-> HANDLE, _dup2 / _chsize_s / _commit,
# _wstat64i32, _setmode / _isatty, conio, clock, _tzset.
# Usage: tests/ucrt_io.sh [build-dir]   exit 0 PASS, 77 SKIP, 1 FAIL
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
command -v x86_64-w64-mingw32-gcc >/dev/null || { echo "ucrt_io: SKIP"; exit 77; }
[ -f /usr/x86_64-w64-mingw32/lib/libucrt.a ] || { echo "ucrt_io: SKIP (no UCRT import library)"; exit 77; }
x86_64-w64-mingw32-gcc -mcrtdll=ucrt -municode -D__USE_MINGW_ANSI_STDIO=0 -O0 -Wall -Wno-unused -o "$build/ucrt_io_probe.exe" \
    "$root/tests/ucrt_io_probe.c" || exit 2
"$build/anywin" -r "$build/libanywin.o" "$build/ucrt_io_probe.exe" -o "$build/ucrt_io" 2>&1 | grep "not implemented" && exit 1
scr=$build/ucrt_io_scratch; rm -rf "$scr"; mkdir -p "$scr"
out=$(cd "$scr" && ANYWIN_STRICT=1 TZ=UTC "$build/ucrt_io" one "two words" "ção" 2>&1 </dev/null)
echo "$out"
echo "$out" | grep -q "fails=0" && { echo "ucrt_io: ok"; exit 0; }
exit 1
