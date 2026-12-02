#!/bin/bash
# Embedded DLLs, part 2 (runtime/modules.c, seh.c, start.c):
#  (1) tlsmod.dll with __declspec(thread) variables and a TLS callback: every thread starts from the
#      template value, values stay per thread, the callback gets PROCESS_ATTACH once and
#      THREAD_ATTACH for each thread started after the load;
#  (2) two DLLs built at the same --image-base (the relinker must move one): function pointers,
#      pointers to strings and a pointer to a global, all data relocations inside the DLL;
#  (4) SEH across DLL frames (clang __try in the DLL; a fault unwinds through DLL code to the exe);
#  (3) a real MinGW delay-load import (dlltool --output-delaylib, __delayLoadHelper2 calls
#      LoadLibrary/GetProcAddress): delayed.dll is bound on the first call; absent.dll is never
#      shipped, so the delay-load fails through the miss path (ERROR_MOD_NOT_FOUND, STRICT log).
# Usage: tests/dll_tls.sh [build-dir]     exit 0 PASS, 77 SKIP (no mingw), else FAIL
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
status=0

if ! command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1; then echo "dll_tls: SKIP (no mingw)" >&2; exit 77; fi
if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "dll_tls: run make first" >&2; exit 2; fi

work=$build/dll_tls
rm -rf "$work"
mkdir -p "$work"
src=$root/tests
mingw() { x86_64-w64-mingw32-gcc -O1 "$@"; }
die() { echo "dll_tls: $*"; exit 1; }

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

# ---- build -------------------------------------------------------------------------------------
# __declspec(thread) is native PE TLS only in clang (-fms-extensions); MinGW gcc ignores it and
# its __thread is emulated through libgcc_s, which the runtime does not provide
have_clang=0
command -v clang >/dev/null 2>&1 && have_clang=1
if [ $have_clang = 1 ]; then
    clang --target=x86_64-w64-mingw32 -fms-extensions -O1 -c "$src/dll_tls_mod.c" -o "$work/tlsmod.o" \
        || die "clang failed (tlsmod)"
    mingw -shared -o "$work/tlsmod.dll" "$work/tlsmod.o" -Wl,--out-implib,"$work/libtlsmod.a" || die "mingw failed (tlsmod)"
    mingw -o "$work/tls.exe" "$src/dll_tls_exe.c" -L"$work" -ltlsmod || die "mingw failed (tls exe)"
else
    echo "dll_tls: SKIP TLS part (no clang)" >&2
fi
for x in a b; do
    sed "s/RBX/rb_$x/g" "$src/dll_tls_rb.c" >"$work/rb_$x.c"
    mingw -shared -o "$work/rb_$x.dll" "$work/rb_$x.c" -Wl,--image-base,0x10000000 \
        -Wl,--out-implib,"$work/librb_$x.a" || die "mingw failed (rb_$x)"
done
mingw -o "$work/rbexe.exe" "$src/dll_tls_rbexe.c" -L"$work" -lrb_a -lrb_b || die "mingw failed (rb exe)"
mingw -shared -o "$work/delayed.dll" "$src/dll_tls_delayed.c" || die "mingw failed (delayed.dll)"
x86_64-w64-mingw32-dlltool --output-delaylib "$work/libdelayed_d.a" --dllname delayed.dll \
    --def "$src/dll_tls_delayed.def" || die "dlltool failed (delayed)"
x86_64-w64-mingw32-dlltool --output-delaylib "$work/libabsent_d.a" --dllname absent.dll \
    --def "$src/dll_tls_absent.def" || die "dlltool failed (absent)"
mingw -o "$work/delay.exe" "$src/dll_tls_delay_exe.c" -L"$work" -l:libdelayed_d.a -l:libabsent_d.a -ldelayimp \
    || die "mingw failed (delay exe)"

# ---- (1) TLS and TLS callbacks -----------------------------------------------------------------
cat >"$work/tls.want" <<'EOT'
proc_attach=1
main before=7
main after=1
thread 0: ok
thread 1: ok
main still=1 bump=1
thread_attach=2
EOT
if [ $have_clang = 1 ]; then
    relink "$work/tls.exe" "$work/tls" || die "relink (tls) failed, see $work/tls.relink.log"
    "$work/tls" >"$work/tls.out" 2>"$work/tls.err"; rc=$?
    same "TLS: per-thread values, template per thread, callbacks" "$work/tls.want" "$work/tls.out"
    check "TLS: exit code 0" "$([ $rc = 0 ]; echo $?)"
    check "TLS: no unimplemented calls" "$(! grep -q unimplemented "$work/tls.err"; echo $?)"
fi

# ---- (2) two DLLs at the same preferred base ---------------------------------------------------
cat >"$work/rb.want" <<'EOT'
a: call0=1005 call1=15 name=rb_a-beta read=1000
b: call0=1005 call1=15 name=rb_b-alpha read=1000
EOT
relink "$work/rbexe.exe" "$work/rb" || die "relink (rb) failed, see $work/rb.relink.log"
"$work/rb" >"$work/rb.out" 2>"$work/rb.err"; rc=$?
same "rebase: function pointers, string pointers and global pointers after the move" \
    "$work/rb.want" "$work/rb.out"
check "rebase: exit code 0" "$([ $rc = 0 ]; echo $?)"

# ---- (3) delay-load: bound on first call; a missing DLL takes the miss path ----------------------
echo "delay_add=105" >"$work/delay.want"
relink "$work/delay.exe" "$work/delay" || die "relink (delay) failed, see $work/delay.relink.log"
"$work/delay" >"$work/delay.out" 2>"$work/delay.err"; rc=$?
same "delay-load: delayed.dll bound on the first call" "$work/delay.want" "$work/delay.out"
check "delay-load: exit code 0" "$([ $rc = 0 ]; echo $?)"

ANYWIN_STRICT=1 "$work/delay" missing >"$work/delay_miss.out" 2>"$work/delay_miss.err"; rc=$?
check "delay-load, missing DLL: STRICT logs the exact module name" \
    "$(grep -q '\[anywin\] LoadLibrary: module not found: absent.dll' "$work/delay_miss.err"; echo $?)"
check "delay-load, missing DLL: fails with the delay-load exception (0xc06d007e), not a crash" \
    "$(grep -q 'unhandled exception 0xc06d007e' "$work/delay_miss.err"; echo $?)"
check "delay-load, missing DLL: process ends non-zero" "$([ $rc != 0 ]; echo $?)"

# ---- (4) SEH across DLL frames (clang) ---------------------------------------------------------
if [ $have_clang = 1 ]; then
    clang --target=x86_64-w64-mingw32 -fms-extensions -O1 -c "$src/dll_tls_seh.c" -o "$work/sehdll.o" \
        && x86_64-w64-mingw32-gcc -shared -o "$work/sehdll.dll" "$work/sehdll.o" -Wl,--out-implib,"$work/libsehdll.a" \
        || die "build failed (sehdll)"
    clang --target=x86_64-w64-mingw32 -fms-extensions -O1 -c "$src/dll_tls_seh_exe.c" -o "$work/sehexe.o" \
        && mingw -o "$work/sehexe.exe" "$work/sehexe.o" -L"$work" -lsehdll || die "build failed (sehexe)"
    cat >"$work/seh.want" <<'EOT'
inside=2
exe caught fault in dll code=c0000005
done
EOT
    relink "$work/sehexe.exe" "$work/seh" || die "relink (seh) failed, see $work/seh.relink.log"
    "$work/seh" >"$work/seh.out" 2>"$work/seh.err"; rc=$?
    same "SEH: handler inside a DLL, and a fault unwound through DLL frames" "$work/seh.want" "$work/seh.out"
    check "SEH: exit code 0" "$([ $rc = 0 ]; echo $?)"
fi

exit $status
