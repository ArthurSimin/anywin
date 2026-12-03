#!/bin/bash
# Core Audio (WASAPI): relinks tests/mmdevapi_probe.c (MinGW) twice. The static ELF must report no
# render endpoint; the dynamic one drives a shared-mode IAudioClient to the host sound server.
# Usage: tests/mmdevapi.sh [build-dir]
#   exit 0 PASS, 77 SKIP (no mingw, or no sound server for the dynamic half), 1 FAIL, 2 setup error
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
exe=$build/mmdevapi_probe.exe
out=$build/mmdevapi_probe

if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "mmdevapi: run make first" >&2; exit 2; fi
command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1 || { echo "mmdevapi: SKIP (no x86_64-w64-mingw32-gcc)" >&2; exit 77; }

x86_64-w64-mingw32-gcc -O1 -Wall -o "$exe" "$root/tests/mmdevapi_probe.c" -lole32 \
    || { echo "mmdevapi: mingw compile failed"; exit 1; }

# runs one link mode; prints the log and returns the probe's exit status
probe() {
    local mode=$1 elf=$out-$1 log=$build/mmdevapi-$1.log
    "$bin" "$exe" -o "$elf" "--$mode" -r "$rt" >"$elf.relink.log" 2>&1 \
        || { cat "$elf.relink.log"; echo "mmdevapi: $mode relink failed"; return 1; }
    ANYWIN_STRICT=1 timeout 60 "$elf" "$mode" >"$log" 2>&1
    local rc=$?
    cat "$log"
    # a FAIL line is a failure whatever the exit status, including 77
    if grep -q '^FAIL' "$log"; then return 1; fi
    if [ $rc -eq 77 ]; then return 77; fi
    if [ $rc -ne 0 ] || ! grep -q '^mmdevapi: ok$' "$log"; then return 1; fi
    return 0
}

probe static
rc=$?
if [ $rc -ne 0 ]; then echo "mmdevapi: FAILED (static, exit $rc)" >&2; exit 1; fi
probe dynamic
rc=$?
if [ $rc -eq 77 ]; then echo "mmdevapi: SKIP (static part ok; no sound server for the dynamic part)"; exit 77; fi
if [ $rc -ne 0 ]; then echo "mmdevapi: FAILED (dynamic, exit $rc)" >&2; exit 1; fi
echo "mmdevapi: ok"
