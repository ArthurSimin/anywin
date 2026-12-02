#!/bin/bash
# Embedded DLLs (runtime/modules.c, contract runtime/modtab.h). A MinGW foo.dll imports bar.dll
# statically; it exports by name, by ordinal (.def @7 and NONAME @9), and forwards to bar.bar_value
# and kernel32.Sleep. Three exes:
#  (a) static import of foo.dll: DllMain order at process start, a THREAD_ATTACH with CreateThread,
#      DisableThreadLibraryCalls in bar, PROCESS_DETACH at exit in reverse order;
#  (b) LoadLibraryA("foo.dll") with a literal name: by name, by ordinal, forwarder, GetModuleHandle,
#      GetProcAddress miss (127), FreeLibrary detaching foo and then bar;
#  (c) the name is computed at run time: works only when bundled (--bundle foo.dll); without the
#      bundle LoadLibrary returns NULL with 126, and ANYWIN_STRICT=1 logs the name.
# Usage: tests/dll_basic.sh [build-dir]     exit 0 PASS, 77 SKIP (no mingw), else FAIL
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
status=0

if ! command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1; then echo "dll_basic: SKIP (no mingw)" >&2; exit 77; fi
if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "dll_basic: run make first" >&2; exit 2; fi

work=$build/dll_basic
rm -rf "$work"
mkdir -p "$work"
src=$root/tests
mingw() { x86_64-w64-mingw32-gcc -O1 "$@"; }

check() { # name, status (0 = pass)
    if [ "$2" = 0 ]; then echo "PASS $1"; else echo "FAIL $1"; status=1; fi
}
same() { # name, expected-file, actual-file
    diff -u "$2" "$3" >"$3.diff" 2>&1
    check "$1" $?
}
relink() { # exe out [extra relink flags...]
    local exe=$1 out=$2
    shift 2
    "$bin" "$exe" -o "$out" -r "$rt" --dll-path "$work" "$@" >"$out.relink.log" 2>&1
}

# ---- build the DLLs and the exes (MinGW) ----------------------------------------------------
mingw -shared -o "$work/bar.dll" "$src/dll_basic_bar.c" -Wl,--out-implib,"$work/libbar.a" \
    || { echo "dll_basic: mingw failed (bar.dll)"; exit 1; }
mingw -shared -o "$work/foo.dll" "$src/dll_basic_foo.c" "$src/dll_basic_foo.def" -L"$work" -lbar \
    -Wl,--out-implib,"$work/libfoo.a" || { echo "dll_basic: mingw failed (foo.dll)"; exit 1; }
mingw -o "$work/exe_static.exe" "$src/dll_basic_static.c" -L"$work" -lfoo || { echo "dll_basic: mingw failed (static)"; exit 1; }
mingw -o "$work/exe_dyn.exe" "$src/dll_basic_dyn.c" || { echo "dll_basic: mingw failed (dyn)"; exit 1; }
mingw -o "$work/exe_name.exe" "$src/dll_basic_name.c" || { echo "dll_basic: mingw failed (name)"; exit 1; }

# ---- (a) static import --------------------------------------------------------------------
cat >"$work/static.want" <<'EOT'
bar ATTACH reserved=1
foo ATTACH reserved=1
main start
foo THREAD_ATTACH
worker
foo THREAD_DETACH
add=5 uses_bar=43 fwd=42
main end
foo DETACH reserved=1
bar DETACH reserved=1
EOT
relink "$work/exe_static.exe" "$work/static" || { echo "dll_basic: relink (static) failed, see $work/static.relink.log"; exit 1; }
"$work/static" >"$work/static.out" 2>"$work/static.err"; rc=$?
same "static: DllMain order, thread notifications, detach at exit" "$work/static.want" "$work/static.out"
check "static: exit code 0" "$([ $rc = 0 ]; echo $?)"

# ---- (b) LoadLibraryA with a literal name ------------------------------------------------------
cat >"$work/dyn.want" <<'EOT'
bar ATTACH reserved=0
foo ATTACH reserved=0
load=1
by-name add=5
by-ordinal 7=700
by-ordinal 9=900
forwarded=42
handle by name=1
file=foo.dll
handle by address=1
forwarded to system=1
missing proc=1 err=127
foo DETACH reserved=0
bar DETACH reserved=0
free=1
main end
EOT
relink "$work/exe_dyn.exe" "$work/dyn" || { echo "dll_basic: relink (dyn) failed, see $work/dyn.relink.log"; exit 1; }
"$work/dyn" >"$work/dyn.out" 2>"$work/dyn.err"; rc=$?
same "dynamic: LoadLibrary/GetProcAddress/forwarders/FreeLibrary" "$work/dyn.want" "$work/dyn.out"
check "dynamic: exit code 0" "$([ $rc = 0 ]; echo $?)"

# ---- (c) computed name: bundled vs not ----------------------------------------------------------
check "computed name: \"foo.dll\" is not a literal in the exe" \
    "$(! grep -aq 'foo\.dll' "$work/exe_name.exe"; echo $?)"

cat >"$work/name.want" <<'EOT'
bar ATTACH reserved=0
foo ATTACH reserved=0
computed add=5
foo DETACH reserved=1
bar DETACH reserved=1
EOT
relink "$work/exe_name.exe" "$work/name" --bundle foo.dll || { echo "dll_basic: relink (name) failed, see $work/name.relink.log"; exit 1; }
"$work/name" >"$work/name.out" 2>"$work/name.err"; rc=$?
same "computed name, bundled: loads and runs" "$work/name.want" "$work/name.out"
check "computed name, bundled: exit code 0" "$([ $rc = 0 ]; echo $?)"

relink "$work/exe_name.exe" "$work/name_nob" || { echo "dll_basic: relink (name, no bundle) failed"; exit 1; }
ANYWIN_STRICT=1 "$work/name_nob" >"$work/name_nob.out" 2>"$work/name_nob.err"; rc=$?
echo "computed load failed err=126" >"$work/name_nob.want"
same "computed name, not bundled: LoadLibrary returns NULL with 126" "$work/name_nob.want" "$work/name_nob.out"
check "computed name, not bundled: STRICT logs the module name" \
    "$(grep -q '\[anywin\] LoadLibrary: module not found: foo.dll' "$work/name_nob.err"; echo $?)"
check "computed name, not bundled: exit code 0" "$([ $rc = 0 ]; echo $?)"

exit $status
