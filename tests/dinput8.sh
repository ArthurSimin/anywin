#!/bin/bash
# DirectInput 8: relinks tests/dinput8_probe.c and drives it under Xvfb with xdotool.
# Checks: the system keyboard and mouse are enumerated and created; c_dfDIKeyboard / c_dfDIMouse2
# buffered data for Return (0x1c), the extended Down arrow (0xd0) and keypad Enter (0x9c), with
# GetDeviceState agreeing; a key released while another window had the focus; mouse buttons 0 (left)
# and 1 (right); relative motion while the program recenters the pointer with SetCursorPos every frame
# (the device's motion, not the pointer's position: XInput 2 raw motion).
# Usage: tests/dinput8.sh [build-dir]
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
bin=$build/anywin
rt=$build/libanywin.o
exe=$build/dinput8_probe.exe
out=$build/dinput8_probe
log=$build/dinput8.log

if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "dinput8: run make first" >&2; exit 2; fi
for t in x86_64-w64-mingw32-gcc xvfb-run xdotool; do
    command -v $t >/dev/null 2>&1 || { echo "dinput8: SKIP (no $t)" >&2; exit 77; }
done
x86_64-w64-mingw32-gcc -O1 -mwindows -o "$exe" "$root/tests/dinput8_probe.c" -ldinput8 -ldxguid ||
    { echo "dinput8: mingw compile failed"; exit 1; }
"$bin" "$exe" -o "$out" -r "$rt" >/dev/null 2>&1 || { echo "dinput8: relink failed"; exit 1; }
rm -f "$log"

xvfb-run -a -s "-screen 0 800x600x24" bash -c '
    out=$1 log=$2
    "$out" >>"$log" 2>&1 &
    pid=$!
    for _ in $(seq 1 80); do grep -q "^ready" "$log" 2>/dev/null && break; kill -0 $pid 2>/dev/null || break; sleep 0.1; done
    sleep 0.3
    xdotool mousemove 100 100; sleep 0.3
    xdotool key Return; sleep 0.3
    xdotool key Down; sleep 0.3
    xdotool key KP_Enter; sleep 0.3
    xdotool click 1; sleep 0.3
    xdotool click 3; sleep 0.3
    xdotool mousemove 160 140; sleep 0.3
    # Alt held, then released while another window has the keyboard: the release is reported
    # when the focus comes back (Alt+Tab through a window manager grab ends the same way)
    w=$(xdotool search --name "dinput8 probe" | head -1)
    root=$(xdotool search --maxdepth 0 --name "" | head -1)
    xdotool keydown Alt_L; sleep 0.3
    xdotool windowfocus --sync "$root"; sleep 0.2
    xdotool keyup Alt_L; sleep 0.2
    xdotool windowfocus --sync "$w"; sleep 0.4
    xdotool key q
    for _ in $(seq 1 50); do kill -0 $pid 2>/dev/null || break; sleep 0.1; done
    if kill -0 $pid 2>/dev/null; then kill $pid; echo HUNG >>"$log"; fi
    wait $pid
    echo "EXIT=$?" >>"$log"
' _ "$out" "$log"

fail=0
ok() { echo "  ok   $1"; }
bad() { echo "  FAIL $1"; fail=1; }
grep -q '^enum 1 1$' "$log" && ok "keyboard and mouse enumerated" || bad "enumeration: $(grep '^enum' "$log")"
grep -q '^ready fails=0$' "$log" && ok "devices created, formats set, acquired" || bad "setup"
grep -q '^key 1c down state$' "$log" && ok "Return down (buffered + state)" || bad "Return down"
grep -q '^key 1c up' "$log" && ok "Return up" || bad "Return up"
grep -q '^key d0 down' "$log" && ok "Down arrow (extended scancode 0xd0)" || bad "Down arrow"
grep -q '^key 9c down' "$log" && ok "keypad Enter (0x9c)" || bad "keypad Enter"
grep -q '^key 38 down' "$log" && grep -q '^key 38 up' "$log" && ok "Alt released elsewhere is released on refocus" ||
    bad "stuck Alt"
grep -q '^button 0 down$' "$log" && grep -q '^button 0 up$' "$log" && ok "left button" || bad "left button"
grep -q '^button 1 down$' "$log" && ok "right button is button 1" || bad "right button"
grep -q '^motion 60 40$' "$log" && ok "relative motion, pointer recentered every frame" || bad "relative motion: $(grep '^motion' "$log")"
grep -qx 'EXIT=0' "$log" && ok "clean exit" || bad "exit"
if [ $fail -ne 0 ]; then
    echo "dinput8: FAIL (log: $log)" >&2
    cat "$log" >&2
    exit 1
fi
echo "dinput8: PASS"
