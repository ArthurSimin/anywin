#!/bin/bash
# Runtime fast paths found by profiling (tools/prof): msvcrt string/memory functions
# (tests/perf_crt_probe.c) and waits/locks under contention (tests/perf_sync_probe.c).
# Usage: tests/perf_rt.sh [build-dir]   exit 0 PASS, 77 SKIP, 1 FAIL
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
command -v x86_64-w64-mingw32-gcc >/dev/null || { echo "perf_rt: SKIP"; exit 77; }
rc=0
for t in perf_crt perf_sync; do
    x86_64-w64-mingw32-gcc -O0 -Wall -Wno-unused -o "$build/$t.exe" "$root/tests/${t}_probe.c" || exit 2
    "$build/anywin" -r "$build/libanywin.o" "$build/$t.exe" -o "$build/$t" >"$build/$t.relink.log" 2>&1 || { cat "$build/$t.relink.log"; exit 2; }
    grep -q "not implemented" "$build/$t.relink.log" && { grep "not implemented" "$build/$t.relink.log"; exit 1; }
    out=$(ANYWIN_STRICT=1 timeout 120 "$build/$t" 2>&1)
    echo "$out" | tail -25
    if echo "$out" | grep -q "^fails=0"; then echo "$t: ok"; else echo "$t: FAIL"; rc=1; fi
done
exit $rc
