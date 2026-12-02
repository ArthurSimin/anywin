#!/bin/bash
# CryptoAPI keys and symmetric encryption (CryptGenKey / CryptEncrypt / CryptDecrypt /
# CryptDestroyKey and the import / export / derive calls around them): AES known answers, RC4
# known answers, padding and chaining rules. Relinks tests/advapi32_crypt_probe.c (MinGW).
# Usage: tests/advapi32_crypt.sh [build-dir]
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
exe=$build/advapi32_crypt_probe.exe
out=$build/advapi32_crypt_probe
log=$build/advapi32_crypt_probe.log
if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "advapi32_crypt: run make first" >&2; exit 2; fi
if ! command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1; then echo "advapi32_crypt: SKIP (no mingw)" >&2; exit 77; fi
x86_64-w64-mingw32-gcc -O1 -Wall -o "$exe" "$root/tests/advapi32_crypt_probe.c" -ladvapi32 \
    || { echo "advapi32_crypt: mingw compile failed"; exit 1; }
"$bin" "$exe" -o "$out" -r "$rt" >"$out.relink.log" 2>&1 \
    || { cat "$out.relink.log"; echo "advapi32_crypt: relink failed"; exit 1; }
grep -q ', 0 unimplemented' "$out.relink.log" || { grep -i unimpl "$out.relink.log"; echo "advapi32_crypt: unimplemented imports"; exit 1; }
ANYWIN_STRICT=1 timeout 30 "$out" >"$log" 2>&1
rc=$?
grep -v '^ok ' "$log"
if [ $rc -ne 0 ] || grep -q '^FAIL' "$log" || ! grep -q '^advapi32_crypt: ok$' "$log"; then
    echo "advapi32_crypt: FAILED (exit $rc, log $log)" >&2
    exit 1
fi
echo "advapi32_crypt: ok ($(grep -c '^ok ' "$log") checks)"
