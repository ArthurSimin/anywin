#!/bin/bash
# Native unit test of the waveOutSetVolume sample scaling (runtime/winmm_volume.c): no audio server,
# no relinking. Usage: tests/winmm_volume_unit.sh [build-dir]
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
command -v cc >/dev/null 2>&1 || { echo "winmm_volume_unit: SKIP (no cc)" >&2; exit 77; }
mkdir -p "$build"
cc -std=gnu11 -O1 -Wall -o "$build/winmm_volume_unit" "$root/tests/winmm_volume_unit.c" "$root/runtime/winmm_volume.c" -lm \
    || { echo "winmm_volume_unit: build failed"; exit 1; }
"$build/winmm_volume_unit" >"$build/winmm_volume_unit.log" 2>&1
rc=$?
grep -v '^ok ' "$build/winmm_volume_unit.log"
[ $rc -eq 0 ] || { echo "winmm_volume_unit: FAILED" >&2; exit 1; }
echo "winmm_volume_unit: ok ($(grep -c '^ok ' "$build/winmm_volume_unit.log") checks)"
