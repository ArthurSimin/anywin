#!/bin/bash
# Steam API bridge probe: relinks tests/steam_api_probe.c and (when a Steam client is running)
# checks that the runtime's steam_api64 implementation authenticates and returns the logged-in
# user. SKIPs with exit 77 when no Steam client is reachable.
# Usage: tests/steam_api.sh [build-dir]
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
exe=$build/steam_api_probe.exe
out=$build/steam_api_probe
log=$build/steam_api.log

if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "steam_api: run make first" >&2; exit 2; fi
if ! command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1; then echo "steam_api: SKIP (no mingw)" >&2; exit 77; fi

x86_64-w64-mingw32-gcc -O1 -Wall -o "$exe" "$root/tests/steam_api_probe.c" \
    || { echo "steam_api: mingw compile failed"; exit 1; }
"$bin" "$exe" -o "$out" -r "$rt" >"$out.relink.log" 2>&1 \
    || { cat "$out.relink.log"; echo "steam_api: relink failed"; exit 1; }

timeout 30 "$out" >"$log" 2>&1
rc=$?
cat "$log"
if [ $rc -eq 77 ]; then echo "steam_api: SKIP (no Steam client)"; exit 77; fi
if [ $rc -ne 0 ] || grep -q '^FAIL' "$log" || ! grep -q '^steam_api: ok$' "$log"; then
    echo "steam_api: FAILED (exit $rc, log $log)" >&2
    exit 1
fi
echo "steam_api: ok"