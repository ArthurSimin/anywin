#!/bin/bash
# Win32 gaps of D3D runtimes (DXVK): LUIDs, registry notification, session ids, temp file names,
# SetupDiOpenDevRegKey, RtlDllShutdownInProgress, gdi32 D3DKMT thunks, wctype / mbsrtowcs / _wfopen_s.
# Usage: tests/win32_gaps3.sh [build-dir]
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
exe=$build/win32_gaps3_probe.exe
out=$build/win32_gaps3_probe
log=$build/win32_gaps3_probe.log
if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "win32_gaps3: run make first" >&2; exit 2; fi
command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1 || { echo "win32_gaps3: SKIP (no mingw)" >&2; exit 77; }
x86_64-w64-mingw32-gcc -O1 -Wall -o "$exe" "$root/tests/win32_gaps3_probe.c" \
    -ladvapi32 -lsetupapi \
    || { echo "win32_gaps3: mingw compile failed"; exit 1; }
"$bin" "$exe" -o "$out" -r "$rt" >"$out.relink.log" 2>&1 \
    || { cat "$out.relink.log"; echo "win32_gaps3: relink failed"; exit 1; }
grep -q ', 0 unimplemented' "$out.relink.log" || { grep -i unimpl "$out.relink.log"; echo "win32_gaps3: unimplemented imports"; exit 1; }
mkdir -p "$build/gaps3_run" && cd "$build/gaps2_run"
ANYWIN_STRICT=1 timeout 60 "$out" >"$log" 2>&1
rc=$?
grep -v '^ok ' "$log"
if [ $rc -ne 0 ] || grep -q '^FAIL' "$log" || ! grep -q '^win32_gaps3: ok$' "$log"; then
    echo "win32_gaps3: FAILED (exit $rc, log $log)" >&2
    exit 1
fi
echo "win32_gaps3: ok ($(grep -c '^ok ' "$log") checks)"
