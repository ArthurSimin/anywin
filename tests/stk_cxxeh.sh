#!/bin/bash
# MinGW-w64 GCC C++ exceptions (SEH-based, libgcc/libstdc++ static, msvcrt.dll like the game):
# builds tests/stk_cxxeh_probe.cpp, relinks and runs it under ANYWIN_STRICT=1, plus the uncaught path.
# Usage: tests/stk_cxxeh.sh [build-dir]   exit 0 PASS, 77 SKIP, 1 FAIL
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
command -v x86_64-w64-mingw32-g++ >/dev/null || { echo "stk_cxxeh: SKIP"; exit 77; }
M=/usr/x86_64-w64-mingw32/lib
x86_64-w64-mingw32-g++ -U_UCRT -O2 -Wall -Wno-unused -static-libgcc -static-libstdc++ \
    -o "$build/stk_cxxeh_probe.exe" "$root/tests/stk_cxxeh_probe.cpp" \
    -nostartfiles $M/crt2.o -nodefaultlibs -Wl,-Bstatic -lstdc++ -lwinpthread -lmingw32 -lgcc -lgcc_eh -lmingwex -lmoldname -Wl,-Bdynamic -lmsvcrt-os \
    -lkernel32 -lgcc -lgcc_eh || exit 2
"$build/anywin" -r "$build/libanywin.o" "$build/stk_cxxeh_probe.exe" -o "$build/stk_cxxeh" 2>&1 \
    | grep "not implemented" && exit 1
status=0
out=$(ANYWIN_STRICT=1 timeout 120 "$build/stk_cxxeh" 2>&1); rc=$?
echo "$out"
if [ $rc != 0 ] || ! echo "$out" | grep -q "fails=0"; then echo "stk_cxxeh: FAIL (rc=$rc)"; status=1; fi
# uncaught exception: std::terminate -> abort, a clean process end (no crash report, no SIGSEGV)
out=$(ANYWIN_STRICT=1 timeout 60 "$build/stk_cxxeh" uncaught 2>&1); rc=$?
echo "$out"
if [ $rc = 0 ] || [ $rc = 139 ] || [ $rc = 124 ] || ! echo "$out" | grep -q "terminate called after throwing an instance of 'std::runtime_error'"; then
    echo "stk_cxxeh: FAIL uncaught (rc=$rc)"; status=1
fi
[ $status = 0 ] && echo "stk_cxxeh: ok"
exit $status
