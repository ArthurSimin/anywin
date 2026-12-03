#!/bin/bash
# Steam API bridge: proves that an import of steam_api64 does not force a dynamic ELF, and that a
# --steam relink forwards every interface value to the client instead of inventing one. The fake
# client (tests/steamclient_fake.c) is logged off and owns nothing, so a hard-coded true or a
# hard-coded app id fails here without needing an unowned Steam account.
# Usage: tests/steam_api.sh [build-dir]
#   exit 0 PASS, 77 SKIP (no mingw/host cc), 1 FAIL, 2 setup error
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
dir=$build/steam_api
exe=$dir/steam_api_probe.exe
probe=$dir/steam_api_probe
fake=$dir/steamclient.so

fail() { echo "steam_api: FAILED ($*)" >&2; exit 1; }

if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "steam_api: run make first" >&2; exit 2; fi
command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1 || { echo "steam_api: SKIP (no mingw)" >&2; exit 77; }
command -v cc >/dev/null 2>&1 || { echo "steam_api: SKIP (no host cc)" >&2; exit 77; }

rm -rf "$dir"
mkdir -p "$dir/empty"

x86_64-w64-mingw32-gcc -O1 -Wall -o "$exe" "$root/tests/steam_api_probe.c" \
    || fail "mingw compile"
cc -shared -fPIC -O2 -Wall -o "$fake" "$root/tests/steamclient_fake.c" \
    || fail "fake steamclient compile"

# 1. Without --steam the import must not make the program dynamic, and Steam must fail cleanly.
"$bin" "$exe" -o "$dir/probe_static" -r "$rt" >"$dir/static.relink.log" 2>&1 \
    || { cat "$dir/static.relink.log"; fail "static relink"; }
file "$dir/probe_static" | grep -q "statically linked" \
    || fail "importing steam_api64 forced a dynamic ELF without --steam"
SteamAppId=424242 ANYWIN_STRICT=1 "$dir/probe_static" nosteam >"$dir/static.log" 2>&1
rc=$?
cat "$dir/static.log"
[ $rc -eq 0 ] || fail "static ELF (exit $rc)"

# 1b. A program that is dynamic for another reason (OpenGL, Vulkan) must still not reach the
#     Steam client without --steam; that is the case for Geometry Dash, which uses OpenGL.
"$bin" --dynamic "$exe" -o "$dir/probe_dynamic" -r "$rt" >"$dir/dynamic.relink.log" 2>&1 \
    || { cat "$dir/dynamic.relink.log"; fail "dynamic relink"; }
file "$dir/probe_dynamic" | grep -q "dynamically linked" || fail "--dynamic did not link dynamically"
SteamAppId=424242 ANYWIN_STEAMCLIENT="$fake" "$dir/probe_dynamic" nosteam >"$dir/dynamic.log" 2>&1
rc=$?
cat "$dir/dynamic.log"
[ $rc -eq 0 ] || fail "dynamic ELF without --steam (exit $rc)"

# 2. With --steam, every interface call must reach the fake client.
"$bin" --steam "$exe" -o "$probe" -r "$rt" >"$dir/steam.relink.log" 2>&1 \
    || { cat "$dir/steam.relink.log"; fail "--steam relink"; }
file "$probe" | grep -q "dynamically linked" || fail "--steam did not link dynamically"

SteamAppId=424242 ANYWIN_STEAMCLIENT="$fake" ANYWIN_STRICT=1 "$probe" fake >"$dir/fake.log" 2>&1
rc=$?
cat "$dir/fake.log"
[ $rc -eq 0 ] || fail "fake client (exit $rc)"

# 2b. A second fake with a different app id: a bridge that hard-codes 424242 would fail here,
#     so this proves GetAppID is forwarded and not invented.
cc -shared -fPIC -O2 -Wall -DFAKE_APPID=515151u -o "$dir/steamclient_b.so" \
    "$root/tests/steamclient_fake.c" || fail "second fake steamclient compile"
SteamAppId=515151 ANYWIN_STEAMCLIENT="$dir/steamclient_b.so" ANYWIN_STRICT=1 \
    "$probe" fake 515151 >"$dir/fake_b.log" 2>&1
rc=$?
cat "$dir/fake_b.log"
[ $rc -eq 0 ] || fail "second fake app id (exit $rc)"

# 3. The app id must agree with the client, and there is no built-in default.
SteamAppId=1 ANYWIN_STEAMCLIENT="$fake" "$probe" mismatch >"$dir/mismatch.log" 2>&1
rc=$?
cat "$dir/mismatch.log"
[ $rc -eq 0 ] || fail "app id mismatch (exit $rc)"

(cd "$dir/empty" && env -u SteamAppId -u SteamGameId "$probe" noappid >"$dir/noappid.log" 2>&1)
rc=$?
cat "$dir/noappid.log"
[ $rc -eq 0 ] || fail "missing app id (exit $rc)"

# 4. An interface missing from the client is the same version mismatch the real DLL reports.
SteamAppId=424242 ANYWIN_STEAMCLIENT="$fake" "$probe" badver >"$dir/badver.log" 2>&1
rc=$?
cat "$dir/badver.log"
[ $rc -eq 0 ] || fail "version mismatch (exit $rc)"

# 5. A real client is optional; the deterministic fake above is the regression test.
if [ -n "${STEAM_TEST_APPID:-}" ]; then
    SteamAppId="$STEAM_TEST_APPID" "$probe" real "$STEAM_TEST_APPID" >"$dir/real.log" 2>&1
    rc=$?
    cat "$dir/real.log"
    if [ $rc -eq 77 ]; then
        echo "steam_api: SKIP (real Steam client not running)"
    else
        [ $rc -eq 0 ] || fail "real client (exit $rc)"
    fi
else
    echo "steam_api: real-client check skipped (set STEAM_TEST_APPID to enable)"
fi

echo "steam_api: ok"
