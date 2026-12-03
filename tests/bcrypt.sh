#!/bin/bash
# bcrypt (CNG): providers and properties, hashes and HMAC, AES CBC / ECB / GCM, ECDH and ECDSA on
# the NIST curves, key blobs, the RNG, and the algorithms that are not provided failing cleanly.
# Relinks tests/bcrypt_probe.c (MinGW) and runs it with ANYWIN_STRICT=1.
# Usage: tests/bcrypt.sh [build-dir]
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
exe=$build/bcrypt_probe.exe
out=$build/bcrypt_probe
log=$build/bcrypt_probe.log
if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "bcrypt: run make first" >&2; exit 2; fi
if ! command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1; then echo "bcrypt: SKIP (no mingw)" >&2; exit 77; fi
x86_64-w64-mingw32-gcc -O1 -Wall -o "$exe" "$root/tests/bcrypt_probe.c" -lbcrypt \
    || { echo "bcrypt: mingw compile failed"; exit 1; }
"$bin" "$exe" -o "$out" -r "$rt" >"$out.relink.log" 2>&1 \
    || { cat "$out.relink.log"; echo "bcrypt: relink failed"; exit 1; }
grep -q ', 0 unimplemented' "$out.relink.log" || { grep -i unimpl "$out.relink.log"; echo "bcrypt: unimplemented imports"; exit 1; }
ANYWIN_STRICT=1 timeout 30 "$out" >"$log" 2>&1
rc=$?
grep -v '^ok ' "$log"
if [ $rc -ne 0 ] || grep -q '^FAIL' "$log" || ! grep -q '^bcrypt: ok$' "$log"; then
    echo "bcrypt: FAILED (exit $rc, log $log)" >&2
    exit 1
fi
echo "bcrypt: ok ($(grep -c '^ok ' "$log") checks)"
