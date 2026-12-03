#!/bin/bash
# __RTDynamicCast / __RTCastToVoid / __RTtypeid against real MSVC x64 RTTI: tests/msvcp_rtti_probe.cpp
# is compiled by clang for the x86_64-pc-windows-msvc target (MSVC C++ ABI: complete object locators,
# class hierarchy / base class arrays, PMD entries, virtual bases) and linked with lld-link without a
# CRT; the runtime then supplies the three vcruntime functions. The probe returns the number of the
# first failing check, 0 when every cast is right.
# Needs clang (MSVC target), lld-link and MinGW-w64 dlltool: SKIP without them.
# Usage: tests/msvcp_rtti.sh [build-dir]
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
work=$build/msvcp_rtti

if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "msvcp_rtti: run make first" >&2; exit 2; fi
for t in clang lld-link x86_64-w64-mingw32-dlltool; do
    command -v $t >/dev/null 2>&1 || { echo "msvcp_rtti: SKIP (no $t)" >&2; exit 77; }
done
rm -rf "$work"
mkdir -p "$work"

clang --target=x86_64-pc-windows-msvc -fno-exceptions -O1 -c "$root/tests/msvcp_rtti_probe.cpp" \
    -o "$work/probe.obj" 2>"$work/cc.log" || { cat "$work/cc.log"; echo "msvcp_rtti: compile failed"; exit 1; }
clang --target=x86_64-pc-windows-msvc -fno-exceptions -O1 -c "$root/tests/msvcp_rtti_support.cpp" \
    -o "$work/support.obj" 2>>"$work/cc.log" || { cat "$work/cc.log"; echo "msvcp_rtti: compile failed"; exit 1; }

cat >"$work/vcruntime140.def" <<'EOF'
LIBRARY vcruntime140.dll
EXPORTS
__RTDynamicCast
__RTCastToVoid
__RTtypeid
__CxxThrowException
??3@YAXPEAX_K@Z
??_V@YAXPEAX_K@Z
EOF
x86_64-w64-mingw32-dlltool -d "$work/vcruntime140.def" -l "$work/vcruntime140.lib" -D vcruntime140.dll \
    || { echo "msvcp_rtti: dlltool failed"; exit 1; }
lld-link /nodefaultlib /entry:entry /subsystem:console /machine:x64 /out:"$work/probe.exe" \
    "$work/probe.obj" "$work/support.obj" "$work/vcruntime140.lib" >"$work/link.log" 2>&1 \
    || { cat "$work/link.log"; echo "msvcp_rtti: lld-link failed"; exit 1; }

"$bin" -r "$rt" "$work/probe.exe" -o "$work/probe" \
    >"$work/relink.log" 2>&1 \
    || { cat "$work/relink.log"; echo "msvcp_rtti: relink failed"; exit 1; }
if grep -q 'not implemented' "$work/relink.log"; then
    grep 'not implemented' "$work/relink.log"
    echo "msvcp_rtti: unimplemented imports"
    exit 1
fi

ANYWIN_STRICT=1 timeout 60 "$work/probe"
rc=$?
if [ $rc -ne 0 ]; then
    echo "msvcp_rtti: FAILED (first failing check $rc)" >&2
    exit 1
fi
echo "msvcp_rtti: ok (all casts)"
