#!/bin/bash
# SuperTuxKart bring-up, worker wC: USER32 / GDI32 / IMM32 / SETUPAPI / HID / WINMM / SDL2 probes under Xvfb.
#   stk_user_probe  display enumeration, DIB sections, icons, ClipCursor, hooks, raw input, IME, SETUPAPI, HID
#   stk_sdl_probe   (needs the stock SDL2.dll of the SuperTuxKart build) SDL_Init(video+audio+joystick), display
#                   modes, a window with icon and surface, relative mouse, grab, fullscreen, audio device
#   stk_wav_probe   waveOut: PCM playback through PulseAudio (skipped when there is no audio output)
# Usage: tests/stk_user.sh [build-dir]
set -u
# never play on the real speakers: a missing pulse server must give "no device"
export PULSE_SERVER=${PULSE_SERVER:-unix:/nonexistent}
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
sdl=$root/build/tuxkart/build-x86_64/bin/SDL2.dll
if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "stk_user: run make first" >&2; exit 2; fi
if ! command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1; then echo "stk_user: SKIP (no mingw)" >&2; exit 77; fi
if ! command -v xvfb-run >/dev/null 2>&1; then echo "stk_user: SKIP (no xvfb-run)" >&2; exit 77; fi
mkdir -p "$build/stk_user"
w=$build/stk_user
fail=0
CC=x86_64-w64-mingw32-gcc

run() { # run NAME EXE [relink flags...]   -> log in $w/NAME.log
    local name=$1 exe=$2; shift 2
    "$bin" "$@" "$exe" -o "$w/$name" -r "$rt" >"$w/$name.relink.log" 2>&1 || { echo "FAIL $name: relink (see $w/$name.relink.log)"; fail=1; return 1; }
    ANYWIN_STRICT=1 timeout 90 xvfb-run -a -s "-screen 0 1024x768x24" "$w/$name" >"$w/$name.log" 2>&1
}

$CC -O1 -o "$w/stk_user_probe.exe" "$root/tests/stk_user_probe.c" -lgdi32 -luser32 -lshell32 -limm32 -lsetupapi -lhid || { echo "FAIL compile stk_user_probe"; exit 1; }
if run stk_user_probe "$w/stk_user_probe.exe" && grep -q "stk_user_probe: all ok" "$w/stk_user_probe.log"; then
    echo "ok   stk_user_probe"
else
    echo "FAIL stk_user_probe (log: $w/stk_user_probe.log)"; grep -v "^ok" "$w/stk_user_probe.log" | tail -10; fail=1
fi

if [ -f "$sdl" ]; then
    cp "$sdl" "$w/SDL2.dll"
    $CC -O1 -o "$w/stk_sdl_probe.exe" "$root/tests/stk_sdl_probe.c" "$w/SDL2.dll" || { echo "FAIL compile stk_sdl_probe"; exit 1; }
    run stk_sdl_probe "$w/stk_sdl_probe.exe"
    l=$w/stk_sdl_probe.log
    for pat in "^displays 1" "^window ok" "^icon set" "^surface ok" "^relative mouse ok" "^grab ok" "^done$"; do
        if grep -q -- "$pat" "$l"; then echo "ok   stk_sdl_probe: $pat"; else echo "FAIL stk_sdl_probe: no '$pat' (log: $l)"; fail=1; fi
    done
    if grep -q "^audio open" "$l"; then echo "ok   stk_sdl_probe: audio device opened"; else echo "note stk_sdl_probe: no audio device (static link or no PulseAudio)"; fi
else
    echo "note stk_sdl_probe: SKIP (no $sdl)"
fi

$CC -O1 -o "$w/stk_wav_probe.exe" "$root/tests/stk_wav_probe.c" -lwinmm || { echo "FAIL compile stk_wav_probe"; exit 1; }
run stk_wav_probe "$w/stk_wav_probe.exe" --dynamic
if grep -q "^numdevs 0" "$w/stk_wav_probe.log"; then
    echo "note stk_wav_probe: no audio output available, skipped"
elif grep -q "^wav: all ok" "$w/stk_wav_probe.log"; then
    echo "ok   stk_wav_probe"
else
    echo "FAIL stk_wav_probe (log: $w/stk_wav_probe.log)"; tail -10 "$w/stk_wav_probe.log"; fail=1
fi
[ $fail -eq 0 ] && echo "stk_user: ok" || { echo "stk_user: FAIL" >&2; exit 1; }
