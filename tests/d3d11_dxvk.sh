#!/bin/bash
# D3D11 through DXVK: relinks tests/d3d11_dxvk_probe.c together with DXVK's unmodified 64-bit d3d11.dll and
# dxgi.dll (bundled into the ELF like any DLL next to an exe) and runs it.  DXVK renders on the host's Vulkan
# driver through the runtime's vulkan-1.dll and presents into the anywin window.  The probe checks the
# rendered back buffer itself; this script also captures the X window while the probe keeps presenting and
# checks that the frame is on screen.
#   tests/d3d11_dxvk.sh [build-dir]                        private Xvfb + lavapipe (host loader, software ICD)
#   ANYWIN_VK_DISPLAY=:0 tests/d3d11_dxvk.sh [build-dir]   that X display, the host's default drivers (GPU)
# DXVK: ANYWIN_DXVK_DIR=<dir with d3d11.dll and dxgi.dll>, else DXVK 3.2 is downloaded once (checksum
# verified) into <build-dir>/dxvk-3.2.  exit 0 PASS, 77 SKIP, 1 FAIL, 2 setup error
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
dir=$build/d3d11_dxvk
exe=$dir/d3d11_dxvk.exe
out=$dir/d3d11_dxvk
DXVK_VER=3.2
DXVK_SHA256=17449ed21602377971289eb2984750699825ac1bac3bbfa2426b2bba0f355692

if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "d3d11_dxvk: run make BUILD=$(basename "$build") first" >&2; exit 2; fi
for t in x86_64-w64-mingw32-gcc xdotool import python3; do
    command -v $t >/dev/null 2>&1 || { echo "d3d11_dxvk: SKIP (no $t)"; exit 77; }
done
if ! ldconfig -p 2>/dev/null | grep -q 'libvulkan\.so\.1'; then echo "d3d11_dxvk: SKIP (no host libvulkan.so.1)"; exit 77; fi

# DXVK's DLLs
dxvk=${ANYWIN_DXVK_DIR:-}
if [ -n "$dxvk" ]; then
    [ -f "$dxvk/x64/d3d11.dll" ] && dxvk=$dxvk/x64
else
    dxvk=$build/dxvk-$DXVK_VER/x64
    if [ ! -f "$dxvk/d3d11.dll" ]; then
        command -v curl >/dev/null 2>&1 || { echo "d3d11_dxvk: SKIP (no curl to fetch DXVK; set ANYWIN_DXVK_DIR)"; exit 77; }
        tgz=$build/dxvk-$DXVK_VER.tar.gz
        curl -sfL -o "$tgz" "https://github.com/doitsujin/dxvk/releases/download/v$DXVK_VER/dxvk-$DXVK_VER.tar.gz" \
            || { rm -f "$tgz"; echo "d3d11_dxvk: SKIP (cannot download DXVK $DXVK_VER; set ANYWIN_DXVK_DIR)"; exit 77; }
        echo "$DXVK_SHA256  $tgz" | sha256sum -c --quiet - || { rm -f "$tgz"; echo "d3d11_dxvk: FAIL (DXVK checksum)"; exit 1; }
        tar xzf "$tgz" -C "$build" "dxvk-$DXVK_VER/x64/d3d11.dll" "dxvk-$DXVK_VER/x64/dxgi.dll" || exit 2
        rm -f "$tgz"
    fi
fi
[ -f "$dxvk/d3d11.dll" ] && [ -f "$dxvk/dxgi.dll" ] || { echo "d3d11_dxvk: SKIP (no d3d11.dll / dxgi.dll in $dxvk)"; exit 77; }

mkdir -p "$dir"
cp "$dxvk/d3d11.dll" "$dxvk/dxgi.dll" "$dir/"
x86_64-w64-mingw32-gcc -O1 -Wall -o "$exe" "$root/tests/d3d11_dxvk_probe.c" -ld3d11 -ldxgi -luser32 -lgdi32 \
    || { echo "d3d11_dxvk: mingw compile failed"; exit 1; }
"$bin" "$exe" -o "$out" -r "$rt" >"$out.relink.log" 2>&1 || { cat "$out.relink.log"; echo "d3d11_dxvk: relink failed"; exit 1; }
cat "$out.relink.log"
grep -q '2 dlls' "$out.relink.log" || { echo "d3d11_dxvk: FAIL (d3d11.dll / dxgi.dll not bundled)"; exit 1; }
grep -q 'linking dynamically' "$out.relink.log" || { echo "d3d11_dxvk: FAIL (not linked dynamically)"; exit 1; }

# runs the probe, waits until it presents, captures its window, lets it finish
cat >"$dir/run.sh" <<'EOS'
#!/bin/bash
cd "$(dirname "$0")"
rm -f d3d11_stop capture.ppm
./d3d11_dxvk >probe.log 2>&1 &
pid=$!
for i in $(seq 300); do grep -q '^presenting' probe.log && break; kill -0 $pid 2>/dev/null || break; sleep 0.1; done
if grep -q '^presenting' probe.log; then
    sleep 0.5
    w=$(xdotool search --name '^anywin d3d11 probe$' | head -1)
    [ -n "$w" ] && import -window "$w" capture.ppm
fi
touch d3d11_stop
wait $pid
EOS
chmod +x "$dir/run.sh"
if [ -n "${ANYWIN_VK_DISPLAY:-}" ]; then
    DISPLAY=$ANYWIN_VK_DISPLAY timeout 120 "$dir/run.sh"
    st=$?
else
    command -v xvfb-run >/dev/null 2>&1 || { echo "d3d11_dxvk: SKIP (no xvfb-run)"; exit 77; }
    lvp=$(ls /usr/share/vulkan/icd.d/lvp_icd*.json /etc/vulkan/icd.d/lvp_icd*.json 2>/dev/null | head -1)
    [ -n "$lvp" ] || { echo "d3d11_dxvk: SKIP (no lavapipe ICD; set ANYWIN_VK_DISPLAY to use a real display)"; exit 77; }
    VK_DRIVER_FILES=$lvp VK_ICD_FILENAMES=$lvp timeout 120 xvfb-run -a -s "-screen 0 1280x720x24" "$dir/run.sh"
    st=$?
fi
cat "$dir/probe.log"
grep -h -A1 '^info:  Creating device' "$dir/d3d11_dxvk_d3d11.log" 2>/dev/null | sed 's/^info:  /DXVK: /' 
if [ $st -ne 0 ]; then echo "d3d11_dxvk: FAIL (exit $st)"; exit 1; fi
grep -q '^FAIL' "$dir/probe.log" && { echo "d3d11_dxvk: FAIL"; exit 1; }
grep -q '^d3d11_probe: .* 0 failures' "$dir/probe.log" || { echo "d3d11_dxvk: FAIL (no summary)"; exit 1; }

# the presented frame in the window: clear colour around a red / green / blue triangle with a mixed middle
[ -s "$dir/capture.ppm" ] || { echo "d3d11_dxvk: FAIL (window not captured)"; exit 1; }
python3 -I - "$dir/capture.ppm" <<'EOP' || { echo "d3d11_dxvk: FAIL (presented frame not in the window)"; exit 1; }
import re, sys
d = open(sys.argv[1], "rb").read()
m = re.match(rb"P6\s+(\d+)\s+(\d+)\s+(\d+)\s", d)
w, h, mx = int(m.group(1)), int(m.group(2)), int(m.group(3))
px = d[m.end():]
bpp = 6 if mx > 255 else 3
def at(x, y):
    o = (y * w + x) * bpp
    return tuple(px[o + k * (bpp // 3)] for k in range(3))
near = lambda p, q, t=24: all(abs(a - b) <= t for a, b in zip(p, q))
n = w * h
clear = sum(1 for i in range(0, n, 7) if near(at(i % w, i // w), (0, 0, 64))) * 7
red = sum(1 for i in range(n) if (lambda p: p[0] > 200 and p[1] < 70 and p[2] < 70)(at(i % w, i // w)))
green = sum(1 for i in range(n) if (lambda p: p[1] > 200 and p[0] < 70 and p[2] < 70)(at(i % w, i // w)))
blue = sum(1 for i in range(n) if (lambda p: p[2] > 200 and p[0] < 70 and p[1] < 70)(at(i % w, i // w)))
mid = at(w // 2, h // 2)
print("window capture %dx%d: corner %s middle %s, clear %d%%, red %d, green %d, blue %d px" %
      (w, h, at(3, 3), mid, 100 * clear // n, red, green, blue))
ok = (w, h) == (400, 300) and near(at(3, 3), (0, 0, 64)) and clear > n // 3 and min(red, green, blue) > 20 \
     and min(mid) > 30
sys.exit(0 if ok else 1)
EOP
echo "d3d11_dxvk: PASS"
exit 0
