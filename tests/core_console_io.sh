#!/bin/bash
# Console title, cursor, fills and synthetic input records, on a pseudo-terminal (where the standard
# handles are a console). Usage: tests/core_console_io.sh [build-dir]
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
exe=$build/core_console_io_probe.exe
out=$build/core_console_io
log=$build/core_console_io.log

if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "core_console_io: run make first" >&2; exit 2; fi
command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1 || { echo "core_console_io: SKIP (no mingw)" >&2; exit 77; }
command -v python3 >/dev/null 2>&1 || { echo "core_console_io: SKIP (no python3)" >&2; exit 77; }

x86_64-w64-mingw32-gcc -O1 -Wall -o "$exe" "$root/tests/core_console_io_probe.c" -lkernel32 \
    || { echo "core_console_io: mingw compile failed"; exit 1; }
"$bin" "$exe" -o "$out" -r "$rt" >"$out.relink.log" 2>&1 \
    || { cat "$out.relink.log"; echo "core_console_io: relink failed"; exit 1; }
grep -q ', 0 unimplemented' "$out.relink.log" || { grep -i unimpl "$out.relink.log"; echo "core_console_io: unimplemented imports"; exit 1; }

timeout 60 python3 -I "$root/tests/core_console_io_pty.py" "$out" "$log"
rc=$?
grep -a -v '^ok ' "$log"
if [ $rc -ne 0 ] || ! grep -aq '^console_io_probe: ok' "$log"; then
    echo "core_console_io: FAILED (exit $rc, log $log)" >&2
    exit 1
fi
echo "core_console_io: ok ($(grep -ac '^ok ' "$log") checks)"
