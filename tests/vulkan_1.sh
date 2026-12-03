#!/bin/bash
# vulkan-1.dll on the host's libvulkan: relinks tests/vulkan_1_probe.c (dynamic ELF: it refers to vulkan-1.dll)
# and runs it under a private Xvfb with Mesa's software Vulkan driver (lavapipe) through the host loader;
# also relinks it with --static and checks that Vulkan fails cleanly there.
#   tests/vulkan_1.sh [build-dir]                        Xvfb + lavapipe
#   ANYWIN_VK_DISPLAY=:0 tests/vulkan_1.sh [build-dir]   that X display, the host's default Vulkan drivers (GPU)
# exit 0 PASS, 77 SKIP, 1 FAIL, 2 setup error
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
dir=$build/vulkan_1
exe=$dir/vulkan_1.exe
out=$dir/vulkan_1

if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "vulkan_1: run make BUILD=$(basename "$build") first" >&2; exit 2; fi
if ! command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1; then echo "vulkan_1: SKIP (no mingw)"; exit 77; fi
if ! ldconfig -p 2>/dev/null | grep -q 'libvulkan\.so\.1'; then echo "vulkan_1: SKIP (no host libvulkan.so.1)"; exit 77; fi
mkdir -p "$dir"
x86_64-w64-mingw32-gcc -O1 -Wall -o "$exe" "$root/tests/vulkan_1_probe.c" -luser32 -lgdi32 \
    || { echo "vulkan_1: mingw compile failed"; exit 1; }
"$bin" "$exe" -o "$out" -r "$rt" >"$out.relink.log" 2>&1 || { cat "$out.relink.log"; echo "vulkan_1: relink failed"; exit 1; }
grep -q 'linking dynamically' "$out.relink.log" || { cat "$out.relink.log"; echo "vulkan_1: FAIL (not linked dynamically)"; exit 1; }
"$bin" --static "$exe" -o "$out-static" -r "$rt" >"$out-static.relink.log" 2>&1 \
    || { cat "$out-static.relink.log"; echo "vulkan_1: static relink failed"; exit 1; }

echo "== static ELF (no host Vulkan: clean failure)"
(cd "$dir" && timeout 30 "$out-static" static) >"$dir/static.log" 2>&1
st=$?
cat "$dir/static.log"
[ $st -eq 0 ] && grep -q '^vulkan_probe: .* 0 failures' "$dir/static.log" || { echo "vulkan_1: FAIL (static)"; exit 1; }

echo "== dynamic ELF"
if [ -n "${ANYWIN_VK_DISPLAY:-}" ]; then
    (cd "$dir" && DISPLAY=$ANYWIN_VK_DISPLAY timeout 60 "$out") >"$dir/run.log" 2>&1
    st=$?
else
    command -v xvfb-run >/dev/null 2>&1 || { echo "vulkan_1: SKIP (no xvfb-run)"; exit 77; }
    lvp=$(ls /usr/share/vulkan/icd.d/lvp_icd*.json /etc/vulkan/icd.d/lvp_icd*.json 2>/dev/null | head -1)
    [ -n "$lvp" ] || { echo "vulkan_1: SKIP (no lavapipe ICD; set ANYWIN_VK_DISPLAY to use a real display)"; exit 77; }
    (cd "$dir" && VK_DRIVER_FILES=$lvp VK_ICD_FILENAMES=$lvp ANYWIN_STRICT=1 timeout 60 \
        xvfb-run -a -s "-screen 0 1280x720x24" "$out") >"$dir/run.log" 2>&1
    st=$?
fi
cat "$dir/run.log"
if [ $st -ne 0 ]; then echo "vulkan_1: FAIL (exit $st)"; exit 1; fi
grep -q '^FAIL' "$dir/run.log" && { echo "vulkan_1: FAIL"; exit 1; }
grep -q '^vulkan_probe: .* 0 failures' "$dir/run.log" || { echo "vulkan_1: FAIL (no summary)"; exit 1; }
echo "vulkan_1: PASS"
exit 0
