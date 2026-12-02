#!/bin/bash
# Timer queues, registered waits and small kernel32 services: relinks tests/k32_threadpool_probe.c
# (MinGW, no CRT) and runs it with ANYWIN_STRICT=1 (an unimplemented import aborts the run).
# Covers CreateTimerQueue(Timer)/ChangeTimerQueueTimer/DeleteTimerQueue(Timer|Ex) with their
# completion-event semantics, RegisterWaitForSingleObject/UnregisterWait(Ex), OpenThread,
# SetThreadIdealProcessor, thread priority boost, FreeLibraryAndExitThread, GetPriorityClass,
# ReadProcessMemory, VirtualQueryEx, IsBadReadPtr/IsBadWritePtr/IsBadCodePtr, HeapSetInformation,
# SetHandleCount, CallNamedPipeA, LCMapStringA, GetStringTypeA and __chkstk.
# Usage: tests/k32_threadpool.sh [build-dir]    exit 0 PASS, 77 SKIP (no mingw), 1 FAIL, 2 setup error
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
exe=$build/k32_threadpool_probe.exe
out=$build/k32_threadpool_probe
log=$build/k32_threadpool.log
home=$build/k32_threadpool_home

if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "k32_threadpool: run make first" >&2; exit 2; fi
command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1 || { echo "k32_threadpool: SKIP (no x86_64-w64-mingw32-gcc)" >&2; exit 77; }

x86_64-w64-mingw32-gcc -O1 -Wall -ffreestanding -fno-builtin -mno-stack-arg-probe -nostdlib -e entry -o "$exe" \
    "$root/tests/k32_threadpool_probe.c" -lkernel32 \
    || { echo "k32_threadpool: mingw compile failed"; exit 1; }
"$bin" -r "$rt" "$exe" -o "$out" >"$out.relink.log" 2>&1 || { cat "$out.relink.log"; echo "k32_threadpool: relink failed"; exit 1; }
grep -q ', 0 unimplemented' "$out.relink.log" || { grep -i unimpl "$out.relink.log"; echo "k32_threadpool: unimplemented imports"; exit 1; }
rm -rf "$home"; mkdir -p "$home"
HOME="$home" ANYWIN_STRICT=1 timeout 120 "$out" >"$log" 2>&1
rc=$?
grep -v '=ok$' "$log"
if [ $rc -ne 0 ] || ! grep -q '^failures=0$' "$log"; then echo "k32_threadpool: FAILED (exit $rc, log $log)" >&2; exit 1; fi
echo "k32_threadpool: ok ($(grep -c '=ok$' "$log") checks)"
