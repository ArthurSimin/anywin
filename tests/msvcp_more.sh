#!/bin/bash
# msvcp140 gap closing: relinks tests/msvcp_more_probe.c (hand-built MSVC STL objects) and runs it
# under ANYWIN_STRICT=1. Covers std::_Lockit, _Xtime_get_ticks / Query_perf / _Random_device,
# ios_base::operator bool, basic_istream::_Ipfx, basic_ios::tie, basic_streambuf::_Init and the
# pointer accessors, getloc, the codecvt<char,char> facet / locale globals, std::_Fiopen, and the
# wide read/write/gcount/clear plus seekg/tellg of both character types.
# Needs clang (decorated asm labels) and MinGW-w64 (link, dlltool): SKIP without them.
# Usage: tests/msvcp_more.sh [build-dir]
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
work=$build/msvcp_more
log=$work/run.log

if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "msvcp_more: run make first" >&2; exit 2; fi
for t in clang x86_64-w64-mingw32-gcc x86_64-w64-mingw32-dlltool x86_64-w64-mingw32-nm; do
    command -v $t >/dev/null 2>&1 || { echo "msvcp_more: SKIP (no $t)" >&2; exit 77; }
done
rm -rf "$work"
mkdir -p "$work"

clang --target=x86_64-w64-mingw32 -fms-extensions -O1 -ffreestanding -fno-builtin -mno-stack-arg-probe \
    -Wall -Wno-unused-function -c "$root/tests/msvcp_more_probe.c" -o "$work/probe.o" 2>"$work/cc.log" \
    || { cat "$work/cc.log"; echo "msvcp_more: clang compile failed"; exit 1; }

# the import library: every msvcp140 symbol the probe leaves undefined
{
    echo "LIBRARY msvcp140.dll"
    echo "EXPORTS"
    x86_64-w64-mingw32-nm -u "$work/probe.o" | sed -n 's/^.* U __imp_//p' | grep -E '^(\?|_)' | sort -u
} >"$work/msvcp140.def"
x86_64-w64-mingw32-dlltool -d "$work/msvcp140.def" -l "$work/libmsvcp140.a" -D msvcp140.dll \
    || { echo "msvcp_more: dlltool failed"; exit 1; }
x86_64-w64-mingw32-gcc -nostdlib -e entry -o "$work/probe.exe" "$work/probe.o" "$work/libmsvcp140.a" -lkernel32 \
    || { echo "msvcp_more: link failed"; exit 1; }

"$bin" -r "$rt" "$work/probe.exe" -o "$work/probe" \
    >"$work/relink.log" 2>&1 \
    || { cat "$work/relink.log"; echo "msvcp_more: relink failed"; exit 1; }
if grep -q 'not implemented' "$work/relink.log"; then
    grep 'not implemented' "$work/relink.log"
    echo "msvcp_more: unimplemented imports"
    exit 1
fi

ANYWIN_STRICT=1 timeout 60 "$work/probe" >"$log" 2>&1
rc=$?
grep -v '=ok$' "$log"
if [ $rc -ne 0 ] || ! grep -q '^failures=0$' "$log"; then
    echo "msvcp_more: FAILED (exit $rc, log $log)" >&2
    exit 1
fi
echo "msvcp_more: ok ($(grep -c '=ok$' "$log") checks)"
