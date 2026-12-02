#!/bin/bash
# kernel32 file, time, system-information, locale, string, INI and console APIs: relinks
# tests/k32_files_time_probe.c (MinGW, no CRT) and runs it under ANYWIN_STRICT=1 in two modes.
#  main:    FileTimeToSystemTime/LocalFileTime (TZ=EST5), GetFileAttributesExA, MoveFileW, CopyFileExW,
#           FindFirstFileExA, disk/drive/system-directory/computer-name queries, MapViewOfFileEx,
#           ReadDirectoryChangesW (sync, overlapped, subtree, rename, overflow, cancel on close),
#           logical processor information checked against /proc/cpuinfo, NUMA node, installed memory
#           checked against /proc/meminfo, geo and UI language, lstr*, GetPrivateProfile*,
#           SetConsoleCtrlHandler (own process, SIGINT/SIGQUIT), non-console input failures.
#  console: ReadConsoleInputA and FlushConsoleInputBuffer on a pseudo-terminal driven by
#           tests/k32_files_time_pty.py.
# Usage: tests/k32_files_time.sh [build-dir]    exit 0 PASS, 77 SKIP, 1 FAIL, 2 setup error
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
exe=$build/k32_files_time_probe.exe
out=$build/k32_files_time_probe
log=$build/k32_files_time.log
clog=$build/k32_files_time_console.log
home=$build/k32_files_time_home
work=$build/k32_files_time_work

if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "k32_files_time: run make first" >&2; exit 2; fi
for t in x86_64-w64-mingw32-gcc python3 setsid; do
    command -v $t >/dev/null 2>&1 || { echo "k32_files_time: SKIP (no $t)" >&2; exit 77; }
done

x86_64-w64-mingw32-gcc -O1 -Wall -ffreestanding -fno-builtin -mno-stack-arg-probe -nostdlib -e entry -o "$exe" \
    "$root/tests/k32_files_time_probe.c" -lkernel32 \
    || { echo "k32_files_time: mingw compile failed"; exit 1; }
"$bin" -r "$rt" "$exe" -o "$out" >"$out.relink.log" 2>&1 || { cat "$out.relink.log"; echo "k32_files_time: relink failed"; exit 1; }
grep -q ', 0 unimplemented' "$out.relink.log" || { grep -i unimpl "$out.relink.log"; echo "k32_files_time: unimplemented imports"; exit 1; }

rm -rf "$home" "$work"
mkdir -p "$home" "$work" "$home/.anywin/drive_c/Windows"
printf '[s]\nk=42\n' >"$home/.anywin/drive_c/Windows/bare.ini"
winwork="Z:$(echo "$work" | sed 's#/#\\#g')"
ncpu=$(grep -c '^processor' /proc/cpuinfo)
memkb=$(awk '/^MemTotal:/ {print $2}' /proc/meminfo)

# main mode: stdin is /dev/null (not a console); own session, so its Ctrl events stay inside it
HOME="$home" TZ=EST5 ANYWIN_STRICT=1 T_WORK="$winwork" T_NCPU="$ncpu" T_MEMKB="$memkb" \
    timeout 180 setsid "$out" </dev/null >"$log" 2>&1
rc=$?
grep -v '=ok$' "$log"
if [ $rc -ne 0 ] || ! grep -q '^failures=0$' "$log"; then
    echo "k32_files_time: FAILED (exit $rc, log $log)" >&2
    exit 1
fi
nmain=$(grep -c '=ok$' "$log")

# console mode on a pseudo-terminal
timeout 120 python3 -I "$root/tests/k32_files_time_pty.py" "$out" "$clog" "$home" "$winwork"
rc=$?
tr -d '\r' <"$clog" | grep -E '=FAIL|failures=' | grep -v '^failures=0$'
if [ $rc -ne 0 ] || ! tr -d '\r' <"$clog" | grep -q '^failures=0$'; then
    echo "k32_files_time: console mode FAILED (exit $rc, log $clog)" >&2
    exit 1
fi
nc=$(tr -d '\r' <"$clog" | grep -c '=ok$')
echo "k32_files_time: ok ($nmain main checks, $nc console checks)"
