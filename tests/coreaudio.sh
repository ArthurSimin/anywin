#!/bin/bash
# Core Audio (WASAPI) probe: relinks tests/coreaudio_probe.c (MinGW) and drives an IAudioClient
# through the runtime's Core Audio COM objects to the host sound server.
# Usage: tests/coreaudio.sh [build-dir]   exit 0 PASS, 77 SKIP, 1 FAIL
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
exe=$build/coreaudio_probe.exe
out=$build/coreaudio_probe
log=$build/coreaudio.log

if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "coreaudio: run make first" >&2; exit 2; fi
if ! command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1; then echo "coreaudio: SKIP (no mingw)" >&2; exit 77; fi

x86_64-w64-mingw32-gcc -O1 -Wall -o "$exe" "$root/tests/coreaudio_probe.c" -lole32 \
    || { echo "coreaudio: mingw compile failed"; exit 1; }
"$bin" "$exe" -o "$out" --dynamic -r "$rt" >"$out.relink.log" 2>&1 \
    || { cat "$out.relink.log"; echo "coreaudio: relink failed"; exit 1; }

ANYWIN_STRICT=1 timeout 30 "$out" >"$log" 2>&1
rc=$?
cat "$log"
if [ $rc -eq 77 ]; then echo "coreaudio: SKIP (no render endpoint)"; exit 77; fi
if [ $rc -ne 0 ] || grep -q '^FAIL' "$log" || ! grep -q '^coreaudio: ok$' "$log"; then
    echo "coreaudio: FAILED (exit $rc, log $log)" >&2
    exit 1
fi
echo "coreaudio: ok"