#!/bin/bash
# PEB.Ldr: relinks tests/ntdll_ldr_probe.c (MinGW, no CRT) and runs it with ANYWIN_STRICT=1. Covers the
# three module lists of PEB_LDR_DATA (order, names, DllBase, links) and the export directories of the
# runtime's system modules, walked by hand as code that avoids imports does.
# Usage: tests/ntdll_ldr.sh [build-dir]    exit 0 PASS, 77 SKIP (no mingw), 1 FAIL, 2 setup error
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
exe=$build/ntdll_ldr_probe.exe
out=$build/ntdll_ldr_probe
log=$build/ntdll_ldr.log
home=$build/ntdll_ldr_home

if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "ntdll_ldr: run make first" >&2; exit 2; fi
command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1 || { echo "ntdll_ldr: SKIP (no x86_64-w64-mingw32-gcc)" >&2; exit 77; }

x86_64-w64-mingw32-gcc -O1 -Wall -ffreestanding -fno-builtin -mno-stack-arg-probe -nostdlib -e entry -o "$exe" \
    "$root/tests/ntdll_ldr_probe.c" -lkernel32 -luser32 \
    || { echo "ntdll_ldr: mingw compile failed"; exit 1; }
"$bin" -r "$rt" "$exe" -o "$out" >"$out.relink.log" 2>&1 || { cat "$out.relink.log"; echo "ntdll_ldr: relink failed"; exit 1; }
grep -q ', 0 unimplemented' "$out.relink.log" || { grep -i unimpl "$out.relink.log"; echo "ntdll_ldr: unimplemented imports"; exit 1; }
rm -rf "$home"; mkdir -p "$home"
HOME="$home" ANYWIN_STRICT=1 timeout 120 "$out" >"$log" 2>&1
rc=$?
grep -v '=ok$' "$log"
if [ $rc -ne 0 ] || ! grep -q '^failures=0$' "$log"; then echo "ntdll_ldr: FAILED (exit $rc, log $log)" >&2; exit 1; fi
echo "ntdll_ldr: ok ($(grep -c '=ok$' "$log") checks)"
