#!/bin/bash
# Completion ports, the thread-pool work item, waitable timers, the process statistics /
# Toolhelp / job-object calls and the named-pipe state queries. Relinks tests/core_iocp_probe.c
# and runs it against a scratch work directory. Usage: tests/core_iocp.sh [build-dir]
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
exe=$build/core_iocp_probe.exe
out=$build/core_iocp
log=$build/core_iocp.log
work=$build/core_iocp_work

if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "core_iocp: run make first" >&2; exit 2; fi
command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1 || { echo "core_iocp: SKIP (no mingw)" >&2; exit 77; }

x86_64-w64-mingw32-gcc -O1 -Wall -o "$exe" "$root/tests/core_iocp_probe.c" \
    -lkernel32 -lpsapi -luser32 || { echo "core_iocp: mingw compile failed"; exit 1; }
"$bin" "$exe" -o "$out" -r "$rt" >"$out.relink.log" 2>&1 \
    || { cat "$out.relink.log"; echo "core_iocp: relink failed"; exit 1; }
grep -q ', 0 unimplemented' "$out.relink.log" || { grep -i unimpl "$out.relink.log"; echo "core_iocp: unimplemented imports"; exit 1; }
rm -rf "$work"; mkdir -p "$work"
winwork="Z:$(echo "$work" | sed 's#/#\\#g')"
ANYWIN_STRICT=1 timeout 60 "$out" "$winwork" >"$log" 2>&1
rc=$?
grep -v '^ok ' "$log"
if [ $rc -ne 0 ] || ! grep -q '^iocp_probe: ok' "$log"; then
    echo "core_iocp: FAILED (exit $rc, log $log)" >&2
    exit 1
fi
echo "core_iocp: ok ($(grep -c '^ok ' "$log") checks)"
