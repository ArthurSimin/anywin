#!/bin/bash
# Borderless fullscreen windows under a real window manager (metacity on Xvfb), driven with xdotool.
# The probe (tests/user32_fullscreen_probe.c) switches a window to fullscreen the way GLFW does and
# minimizes itself on WM_KILLFOCUS while fullscreen. Checks:
#   - the window is managed, undecorated (_MOTIF_WM_HINTS) and in _NET_WM_STATE_FULLSCREEN;
#   - the window manager's focus shuffle during the switch does not reach the program as a focus
#     loss (it would minimize itself), so the first click lands;
#   - a minimize and a restore done by the window manager reach the program as WM_SIZE
#     SIZE_MINIMIZED / SIZE_RESTORED, and IsIconic follows;
#   - SetWindowPos from WM_SIZE does not recurse;
#   - WM_DELETE_WINDOW reaches the program's WM_CLOSE and it exits.
# Usage: tests/user32_fullscreen.sh [build-dir]
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
bin=$build/anywin
rt=$build/libanywin.o
exe=$build/user32_fullscreen_probe.exe
out=$build/user32_fullscreen
log=$build/user32_fullscreen.log
xlog=$build/user32_fullscreen.x.log

if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "user32_fullscreen: run make first" >&2; exit 2; fi
for t in x86_64-w64-mingw32-gcc Xvfb metacity xdotool xprop; do
    command -v $t >/dev/null 2>&1 || { echo "user32_fullscreen: SKIP (no $t)" >&2; exit 77; }
done

x86_64-w64-mingw32-gcc -O1 -mwindows -o "$exe" "$root/tests/user32_fullscreen_probe.c" ||
    { echo "user32_fullscreen: mingw compile failed"; exit 1; }
"$bin" "$exe" -o "$out" -r "$rt" >/dev/null 2>&1 || { echo "user32_fullscreen: relink failed"; exit 1; }
rm -f "$log" "$xlog"

disp=""
for n in $(seq 140 199); do
    [ -e "/tmp/.X$n-lock" ] || [ -e "/tmp/.X11-unix/X$n" ] || { disp=":$n"; break; }
done
[ -n "$disp" ] || { echo "user32_fullscreen: SKIP (no free display)" >&2; exit 77; }
Xvfb "$disp" -screen 0 800x600x24 -nolisten tcp >/dev/null 2>&1 &
xpid=$!
mpid=""
cleanup() {
    [ -n "$mpid" ] && kill "$mpid" 2>/dev/null
    kill "$xpid" 2>/dev/null
    wait 2>/dev/null
}
trap cleanup EXIT
export DISPLAY=$disp
for _ in $(seq 1 50); do xprop -root >/dev/null 2>&1 && break; sleep 0.1; done
metacity --replace >/dev/null 2>&1 &
mpid=$!
for _ in $(seq 1 50); do xprop -root _NET_SUPPORTING_WM_CHECK 2>/dev/null | grep -q window && break; sleep 0.1; done
sleep 1.0 # metacity moves the focus to its own window once it has finished starting

"$out" >>"$log" 2>&1 &
pid=$!
for _ in $(seq 1 100); do grep -q '^fullscreen' "$log" && break; kill -0 $pid 2>/dev/null || break; sleep 0.1; done
sleep 1.0
wid=$(xdotool search --name "Fullscreen Probe" 2>/dev/null | head -1)
{
    echo "wid=$wid"
    xprop -id "$wid" _NET_WM_STATE _MOTIF_WM_HINTS
} >>"$xlog" 2>&1
echo "-- click1" >>"$log"
xdotool mousemove 400 300 click 1
sleep 0.5
echo "-- minimize" >>"$log"
xdotool windowminimize "$wid"
sleep 0.8
echo "-- activate" >>"$log"
xdotool windowactivate "$wid" 2>/dev/null
sleep 0.8
echo "-- click2" >>"$log"
xdotool mousemove 200 100 click 1
sleep 0.5
echo "-- quit" >>"$log"
xdotool windowquit "$wid" 2>/dev/null
for _ in $(seq 1 50); do kill -0 $pid 2>/dev/null || break; sleep 0.1; done
if kill -0 $pid 2>/dev/null; then kill $pid 2>/dev/null; echo "HUNG" >>"$log"; fi
wait $pid
echo "EXIT=$?" >>"$log"

fail=0
ok() { echo "  ok   $1"; }
bad() { echo "  FAIL $1"; fail=1; }
# the lines of the probe between two driver markers
between() { awk -v a="$1" -v b="$2" '$0 == a {on = 1; next} $0 == b {on = 0} on' "$log"; }

[ -n "$wid" ] && ok "window found" || bad "window not found"
grep -q '^fullscreen 0 0 800 600 client 800 600$' "$log" && ok "fullscreen geometry" || bad "fullscreen geometry"
grep -q '_NET_WM_STATE_FULLSCREEN' "$xlog" && ok "_NET_WM_STATE_FULLSCREEN" || bad "not in the fullscreen state"
grep -q '_MOTIF_WM_HINTS(_MOTIF_WM_HINTS) = 0x2, 0x0, 0x0' "$xlog" && ok "no decorations" || bad "decorations not removed"
# before the first click nothing may have taken the focus away (the probe would have minimized)
if awk '/^fullscreen / {on = 1} /^-- click1$/ {exit} on && /^killfocus$|^size 1 /' "$log" | grep -q .; then bad "focus lost during the switch"; else ok "no focus loss during the switch"; fi
between "-- click1" "-- minimize" | grep -q '^click 400 300$' && ok "first click delivered" || bad "first click lost"
between "-- minimize" "-- activate" | grep -q '^size 1 0 0$' && ok "WM minimize -> SIZE_MINIMIZED" || bad "WM minimize not reported"
between "-- activate" "-- click2" | grep -q '^size 0 800 600$' && ok "WM restore -> SIZE_RESTORED" || bad "WM restore not reported"
between "-- click2" "-- quit" | grep -q '^click 200 100$' && ok "click after restore delivered" || bad "click after restore lost"
grep -q '^close$' "$log" && ok "WM_DELETE_WINDOW -> WM_CLOSE" || bad "no WM_CLOSE"
grep -q '^iconic 0$' "$log" && ok "IsIconic false after restore" || bad "IsIconic still true"
grep -q '^exit close=1$' "$log" && grep -qx 'EXIT=0' "$log" && ok "clean exit" || bad "exit"
if [ $fail -ne 0 ]; then
    echo "user32_fullscreen: FAIL (log: $log)" >&2
    cat "$log" "$xlog" >&2
    exit 1
fi
echo "user32_fullscreen: PASS"
