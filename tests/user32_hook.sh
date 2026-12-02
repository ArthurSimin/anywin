#!/bin/bash
# In-process Windows hooks (WH_CALLWNDPROC / RET, GETMESSAGE, KEYBOARD, KEYBOARD_LL, MOUSE_LL),
# CallNextHookEx chains, UnhookWindowsHookEx and UpdateLayeredWindow. Relinks
# tests/user32_hook_probe.c (MinGW) and runs it under Xvfb; xdotool injects the input for the
# low-level hooks (pointer motion + click, the keys "a" "b" and Return).
# Usage: tests/user32_hook.sh [build-dir]
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
exe=$build/user32_hook_probe.exe
out=$build/user32_hook_probe
log=$build/user32_hook.log
run_out=$build/user32_hook_probe.out

if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "user32_hook: run make first" >&2; exit 2; fi
for t in x86_64-w64-mingw32-gcc xvfb-run xdotool; do
    command -v $t >/dev/null 2>&1 || { echo "user32_hook: SKIP (no $t)" >&2; exit 77; }
done

x86_64-w64-mingw32-gcc -O1 -Wall -mwindows -o "$exe" "$root/tests/user32_hook_probe.c" -lgdi32 -luser32 \
    || { echo "user32_hook: mingw compile failed"; exit 1; }
"$bin" "$exe" -o "$out" -r "$rt" >"$out.relink.log" 2>&1 || { cat "$out.relink.log"; echo "user32_hook: relink failed"; exit 1; }
grep -q ', 0 unimplemented' "$out.relink.log" || { grep -i unimpl "$out.relink.log"; echo "user32_hook: unimplemented imports"; exit 1; }

drive() {
    ANYWIN_STRICT=1 "$out" > "$run_out" 2>&1 &
    local pid=$!
    local i wid=
    for i in $(seq 1 60); do
        wid=$(xdotool search --name hook-probe 2>/dev/null | head -1)
        [ -n "$wid" ] && grep -q '^READY' "$run_out" 2>/dev/null && break
        sleep 0.1
    done
    [ -n "$wid" ] && xdotool windowfocus --sync "$wid" 2>/dev/null
    sleep 0.3
    xdotool mousemove 40 40 mousemove 60 60 click 1
    sleep 0.2
    xdotool type --delay 150 "ab"
    sleep 0.3
    xdotool key --delay 150 Return
    wait $pid
}

xvfb-run -a -s "-screen 0 1024x768x24" bash -c "$(declare -f drive); out=$out; run_out=$run_out; drive" >"$log" 2>&1

grep -v '^ok \|^READY' "$run_out"
if ! grep -q '^user32_hook: ok$' "$run_out" || grep -q '^FAIL' "$run_out"; then
    echo "user32_hook: FAILED (see $run_out)" >&2
    exit 1
fi
echo "user32_hook: ok ($(grep -c '^ok ' "$run_out") checks)"
