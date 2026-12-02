#!/bin/bash
# Win32 odds and ends that need no window: WSAStringToAddressA/W, WSASocketA and
# WSAGetOverlappedResult over loopback UDP, CommandLineToArgvW quoting, IStream over global memory,
# StringFromGUID2, PathCanonicalizeW/A, RtlPcToFileHeader, LoadStringA/W, GetKeyboardLayoutList,
# EnumDisplayDevicesA, ExtEscape, waveOut volume and the crypt32 "no signature" path.
# Usage: tests/win32_misc_more.sh [build-dir]
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
exe=$build/win32_misc_more_probe.exe
res=$build/win32_misc_more_res.o
out=$build/win32_misc_more_probe
log=$build/win32_misc_more_probe.log
if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "win32_misc_more: run make first" >&2; exit 2; fi
for t in x86_64-w64-mingw32-gcc x86_64-w64-mingw32-windres; do
    command -v $t >/dev/null 2>&1 || { echo "win32_misc_more: SKIP (no $t)" >&2; exit 77; }
done
x86_64-w64-mingw32-windres "$root/tests/win32_misc_more.rc" -O coff -o "$res" || { echo "win32_misc_more: windres failed"; exit 1; }
x86_64-w64-mingw32-gcc -O1 -Wall -o "$exe" "$root/tests/win32_misc_more_probe.c" "$res" \
    -lws2_32 -lshell32 -lole32 -luuid -lshlwapi -lntdll -lcrypt32 -lwinmm -lgdi32 -luser32 -ladvapi32 \
    || { echo "win32_misc_more: mingw compile failed"; exit 1; }
"$bin" "$exe" -o "$out" -r "$rt" >"$out.relink.log" 2>&1 \
    || { cat "$out.relink.log"; echo "win32_misc_more: relink failed"; exit 1; }
grep -q ', 0 unimplemented' "$out.relink.log" || { grep -i unimpl "$out.relink.log"; echo "win32_misc_more: unimplemented imports"; exit 1; }
ANYWIN_STRICT=1 timeout 60 "$out" >"$log" 2>&1
rc=$?
grep -v '^ok ' "$log"
if [ $rc -ne 0 ] || grep -q '^FAIL' "$log" || ! grep -q '^win32_misc_more: ok$' "$log"; then
    echo "win32_misc_more: FAILED (exit $rc, log $log)" >&2
    exit 1
fi
echo "win32_misc_more: ok ($(grep -c '^ok ' "$log") checks)"
