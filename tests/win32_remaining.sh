#!/bin/bash
# Win32 entry points that were still missing after the main gap pass: THREADENTRY32,
# GetLogicalProcessorInformationEx, GetTempFileNameW/ReplaceFileW/GetWindowsDirectoryW,
# HeapQueryInformation, GetComputerNameW, key names, EnumWindows/DragDetect,
# EnumDisplaySettingsA, GetUserObjectInformationA, PROPERTY helpers, SHDeleteKeyW, WinHTTP proxy
# lookup, WSASendDisconnect and the no-device answers of IMM/HID/waveIn.
# Usage: tests/win32_remaining.sh [build-dir]
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
exe=$build/win32_remaining_probe.exe
out=$build/win32_remaining_probe
log=$build/win32_remaining.log
rundir=$build/win32_remaining_run

if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "win32_remaining: run make first" >&2; exit 2; fi
for t in x86_64-w64-mingw32-gcc xvfb-run; do
    command -v $t >/dev/null 2>&1 || { echo "win32_remaining: SKIP (no $t)" >&2; exit 77; }
done

x86_64-w64-mingw32-gcc -O1 -Wall -o "$exe" "$root/tests/win32_remaining_probe.c" \
    -limm32 -lhid -lwinmm -lole32 -loleaut32 -luuid -lshlwapi -lcrypt32 -lwinhttp -lws2_32 \
    || { echo "win32_remaining: mingw compile failed"; exit 1; }
"$bin" "$exe" -o "$out" -r "$rt" >"$out.relink.log" 2>&1 \
    || { cat "$out.relink.log"; echo "win32_remaining: relink failed"; exit 1; }
grep -q ', 0 unimplemented' "$out.relink.log" \
    || { grep -i unimpl "$out.relink.log"; echo "win32_remaining: unimplemented imports"; exit 1; }

rm -rf "$rundir" && mkdir -p "$rundir" && cd "$rundir"
# http_proxy is what WinHttpOpen/WinHttpGetIEProxyConfigForCurrentUser must report as the system
# proxy; the probe checks for this exact value.
http_proxy=http://127.0.0.1:3128 https_proxy= all_proxy= no_proxy= \
    ANYWIN_STRICT=1 timeout 120 xvfb-run -a "$out" >"$log" 2>&1
rc=$?
grep -v '^ok ' "$log"
if [ $rc -ne 0 ] || grep -q '^FAIL' "$log" || ! grep -q '^win32_remaining: ok' "$log"; then
    echo "win32_remaining: FAILED (exit $rc, log $log)" >&2
    exit 1
fi
