#!/bin/bash
# A DLL in the exe's folder that is not an x86-64 PE image (a 32-bit copy of a runtime DLL, as
# game folders sometimes ship) must not abort anywin. Three cases for an x64 exe that imports
# bad_value from bad.dll:
#  (a) only a 32-bit bad.dll next to the exe: `--list` exits 0, notes the file once on stderr,
#      and the import shows as MISS (it cannot be bundled);
#  (b) only an x86-64 bad.dll: the import is bundled (emb);
#  (c) a 32-bit bad.dll next to the exe and an x86-64 one in a --dll-path folder: the 64-bit one
#      is used, so the search goes on past a file that is not usable.
# Usage: tests/dll_wrong_arch.sh [build-dir]     exit 0 PASS, 77 SKIP (no mingw), else FAIL
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
status=0

if ! command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1 || ! command -v i686-w64-mingw32-gcc >/dev/null 2>&1; then
    echo "dll_wrong_arch: SKIP (no mingw)" >&2
    exit 77
fi
if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "dll_wrong_arch: run make first" >&2; exit 2; fi

work=$build/dll_wrong_arch
rm -rf "$work"
mkdir -p "$work/x64" "$work/x86" "$work/game" "$work/game_ok" "$work/lib64" "$work/game_mix"
src=$root/tests

check() { # name, status (0 = pass)
    if [ "$2" = 0 ]; then echo "PASS $1"; else echo "FAIL $1"; status=1; fi
}

# the import library side: an x64 DLL with one export, and an x64 exe that imports it
printf 'int bad_value(void) { return 42; }\n' >"$work/bad.c"
x86_64-w64-mingw32-gcc -O1 -shared -o "$work/x64/bad.dll" "$work/bad.c" || exit 2
i686-w64-mingw32-gcc -O1 -shared -o "$work/x86/bad.dll" "$work/bad.c" || exit 2
printf 'int bad_value(void);\nint main(void) { return bad_value() == 42 ? 0 : 1; }\n' >"$work/app.c"
x86_64-w64-mingw32-gcc -O1 -o "$work/app.exe" "$work/app.c" "$work/x64/bad.dll" || exit 2
cp "$work/app.exe" "$work/game/app.exe"
cp "$work/app.exe" "$work/game_ok/app.exe"
cp "$work/app.exe" "$work/game_mix/app.exe"
cp "$work/x86/bad.dll" "$work/game/bad.dll"
cp "$work/x86/bad.dll" "$work/game_mix/bad.dll"
cp "$work/x64/bad.dll" "$work/game_ok/bad.dll"
cp "$work/x64/bad.dll" "$work/lib64/bad.dll"

# (a) only the 32-bit copy
"$bin" --list -r "$rt" "$work/game/app.exe" >"$work/a.out" 2>"$work/a.err"
rc=$?
check "a: --list exits 0 with a 32-bit DLL next to the exe" $([ $rc = 0 ]; echo $?)
check "a: the file is noted on stderr" $(grep -q "ignoring .*bad.dll: not an x86-64 PE image" "$work/a.err"; echo $?)
check "a: no abort on the machine type" $(grep -q "unsupported machine" "$work/a.err"; [ $? != 0 ]; echo $?)
check "a: the import is listed as missing" $(grep -q "^MISS bad.dll .*bad_value" "$work/a.out"; echo $?)

# (b) only the x86-64 copy: bundled as before
"$bin" --list -r "$rt" "$work/game_ok/app.exe" >"$work/b.out" 2>"$work/b.err"
rc=$?
check "b: --list exits 0 with an x86-64 DLL" $([ $rc = 0 ]; echo $?)
check "b: no note for a usable DLL" $([ ! -s "$work/b.err" ]; echo $?)
check "b: the import is bundled" $(grep -q "^emb  bad.dll .*bad_value" "$work/b.out"; echo $?)

# (c) 32-bit copy next to the exe, 64-bit copy in a --dll-path folder
"$bin" --list -r "$rt" --dll-path "$work/lib64" "$work/game_mix/app.exe" >"$work/c.out" 2>"$work/c.err"
rc=$?
check "c: --list exits 0 with both copies" $([ $rc = 0 ]; echo $?)
check "c: the x86-64 copy is used" $(grep -q "^emb  bad.dll .*bad_value" "$work/c.out"; echo $?)

# the full relink of case (c) also goes through, and the program runs
"$bin" -r "$rt" --dll-path "$work/lib64" "$work/game_mix/app.exe" -o "$work/app_c" >"$work/c.relink.log" 2>&1
rc=$?
check "c: relink succeeds" $([ $rc = 0 ]; echo $?)
if [ $rc = 0 ]; then
    "$work/app_c" >/dev/null 2>&1
    check "c: the relinked program calls the 64-bit bad_value" $([ $? = 0 ]; echo $?)
fi

[ $status = 0 ] && echo "dll_wrong_arch: PASS"
exit $status
