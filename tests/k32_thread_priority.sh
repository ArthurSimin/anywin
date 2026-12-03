#!/bin/bash
# Thread and process priorities as nice values: relinks tests/k32_thread_priority_probe.c (MinGW)
# and runs it twice: with the limits the test runs under, and under RLIMIT_NICE 0 (prlimit), where
# no nice value may be lowered and the runtime must leave every thread where it started while still
# reporting the levels and classes that were set. The probe computes the expected nice values from
# its own starting nice and limits, so both runs hold on any machine.
# Covers SetThreadPriority/GetThreadPriority, SetPriorityClass/GetPriorityClass, background modes,
# new threads and child processes not inheriting their creator's priority, and the primary-thread
# handle of a child process.
# Usage: tests/k32_thread_priority.sh [build-dir]    exit 0 PASS, 77 SKIP (no mingw), 1 FAIL, 2 setup error
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
exe=$build/k32_thread_priority_probe.exe
out=$build/k32_thread_priority_probe
log=$build/k32_thread_priority.log
home=$build/k32_thread_priority_home

if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "k32_thread_priority: run make first" >&2; exit 2; fi
command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1 || { echo "k32_thread_priority: SKIP (no x86_64-w64-mingw32-gcc)" >&2; exit 77; }

x86_64-w64-mingw32-gcc -O1 -Wall -o "$exe" "$root/tests/k32_thread_priority_probe.c" \
    || { echo "k32_thread_priority: mingw compile failed"; exit 1; }
"$bin" "$exe" -o "$out" -r "$rt" >"$out.relink.log" 2>&1 || { cat "$out.relink.log"; echo "k32_thread_priority: relink failed"; exit 1; }
grep -q ', 0 unimplemented' "$out.relink.log" || { grep -i unimpl "$out.relink.log"; echo "k32_thread_priority: unimplemented imports"; exit 1; }

# run [prefix...]: one pass of the probe, its log appended to $log
run() {
    rm -rf "$home"; mkdir -p "$home"
    echo "---- ${*:-as started}" >>"$log"
    HOME="$home" timeout 60 "$@" "$out" "$out" >>"$log" 2>&1
}

: >"$log"
fail=0
passes=1
run || fail=1
if command -v prlimit >/dev/null 2>&1; then
    passes=2
    run prlimit --nice=0 -- || fail=1
else
    echo "---- prlimit not found: the RLIMIT_NICE 0 pass was skipped" >>"$log"
fi
grep -v '=ok$' "$log"
if [ $fail -ne 0 ] || [ "$(grep -c '^failures=0$' "$log")" -ne $passes ]; then
    echo "k32_thread_priority: FAILED (log $log)" >&2
    exit 1
fi
echo "k32_thread_priority: ok ($(grep -c '=ok$' "$log") checks)"
