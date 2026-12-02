#!/bin/bash
# Second wave of kernel-side APIs: relinks tests/k32_more_probe.c (MinGW, no CRT) and runs it under
# Xvfb with ANYWIN_STRICT=1 (an unimplemented import aborts the run). Covers VirtualAlloc/Free/Query
# reserve-commit-decommit-release, thread-pool work/timer/wait, fibers (rbx and xmm6 preserved across
# switches), waitable timers, timeSetEvent, BCryptGenRandom, CompareStringOrdinal, GetUserNameW,
# RegQueryInfoKeyW, copy/link/volume/path/pipe/mapping functions, Uuid strings, interface tables,
# MIDI absence, certificate stores, wsprintfA and Uniscribe.
# Usage: tests/k32_more.sh [build-dir]
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
exe=$build/k32_more_probe.exe
out=$build/k32_more_probe
log=$build/k32_more.log
home=$build/k32_more_home
work=$build/k32_more_work

if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "k32_more: run make first" >&2; exit 2; fi
for t in x86_64-w64-mingw32-gcc xvfb-run; do
    command -v $t >/dev/null 2>&1 || { echo "k32_more: SKIP (no $t)" >&2; exit 77; }
done

x86_64-w64-mingw32-gcc -O1 -Wall -ffreestanding -fno-builtin -mno-stack-arg-probe -nostdlib -e entry -o "$exe" \
    "$root/tests/k32_more_probe.c" \
    -lkernel32 -ladvapi32 -lshell32 -lws2_32 -liphlpapi -lole32 -loleaut32 -lrpcrt4 -lwinmm -lbcrypt -lcrypt32 \
    -lusp10 -lgdi32 -luser32 -lpropsys -lcfgmgr32 -lpathcch -luuid \
    || { echo "k32_more: mingw compile failed"; exit 1; }
"$bin" -r "$rt" "$exe" -o "$out" >"$out.relink.log" 2>&1 || { cat "$out.relink.log"; echo "k32_more: relink failed"; exit 1; }
grep -q ', 0 unimplemented' "$out.relink.log" || { grep -i unimpl "$out.relink.log"; echo "k32_more: unimplemented imports"; exit 1; }
rm -rf "$home" "$work"; mkdir -p "$home" "$work"
winwork="Z:$(echo "$work" | sed 's#/#\\#g')"
HOME="$home" ANYWIN_STRICT=1 timeout 120 xvfb-run -a "$out" "$winwork" >"$log" 2>&1
rc=$?
grep -v '=ok$' "$log"
if [ $rc -ne 0 ] || ! grep -q '^failures=0$' "$log"; then echo "k32_more: FAILED (exit $rc, log $log)" >&2; exit 1; fi
echo "k32_more: ok ($(grep -c '=ok$' "$log") checks)"
