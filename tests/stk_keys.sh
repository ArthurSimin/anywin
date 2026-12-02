#!/bin/bash
# Keyboard scancodes through the real SuperTuxKart SDL2.dll: SDL derives its scancodes from the
# WM_KEYDOWN lParam, so arrows/navigation keys must carry PC set-1 codes with the extended bit.
# Usage: tests/stk_keys.sh [build-dir]   exit 0 PASS, 77 SKIP, 1 FAIL, 2 setup error
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
dll=$root/build/tuxkart/build-x86_64/bin/SDL2.dll
work=$build/stk_keys.d
if [ ! -x "$build/anywin" ] || [ ! -f "$build/libanywin.o" ]; then echo "stk_keys: run make first" >&2; exit 2; fi
[ -f "$dll" ] || { echo "stk_keys: SKIP (no SDL2.dll)"; exit 77; }
for t in x86_64-w64-mingw32-gcc xvfb-run xdotool; do command -v $t >/dev/null || { echo "stk_keys: SKIP (no $t)"; exit 77; }; done
rm -rf "$work"; mkdir -p "$work"; cp "$dll" "$work/"
x86_64-w64-mingw32-gcc -O1 -o "$work/keyprobe.exe" "$root/tests/stk_keys_probe.c" "$work/SDL2.dll" || { echo "stk_keys: compile failed"; exit 1; }
"$build/anywin" "$work/keyprobe.exe" -o "$work/keyprobe" -r "$build/libanywin.o" >"$work/relink.log" 2>&1 || { cat "$work/relink.log"; echo "stk_keys: relink failed"; exit 1; }
cat > "$work/drive.sh" <<'EOS'
#!/bin/bash
cd "$(dirname "$0")"
./keyprobe > out.txt 2>&1 &
sleep 2
xdotool windowfocus "$(xdotool search --name keyprobe | head -1)" 2>/dev/null
for k in w Up Down Left Right Home End Prior Insert Delete KP_Enter KP_Divide; do xdotool keydown $k; sleep 0.2; xdotool keyup $k; sleep 0.1; done
wait
EOS
chmod +x "$work/drive.sh"
PULSE_SERVER=unix:/nonexistent ANYWIN_STRICT=1 timeout -s KILL 60 xvfb-run -a "$work/drive.sh"
got=$(grep '^DOWN' "$work/out.txt" | sed 's/.*(\(.*\)) sym.*/\1/' | tr '\n' ' ')
want="W Up Down Left Right Home End PageUp Insert Delete Keypad Enter Keypad / "
echo "got:  $got"
[ "$got" = "$want" ] || { echo "want: $want"; echo "stk_keys: FAIL"; exit 1; }
echo "stk_keys: PASS"
