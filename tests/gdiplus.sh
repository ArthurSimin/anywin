#!/bin/bash
# GDI+ flat API test: builds tests/gdiplus_probe.c with MinGW (-lgdiplus -lole32 -lgdi32 -luser32),
# relinks it and runs it.  It covers the image functions (bitmaps in every pixel format, pixels,
# LockBits and its conversions, clone / rotate-flip, palettes, HBITMAP / HICON, Graphics and
# DrawImage on a memory DC and on a bitmap, error statuses, startup rules) and, with ImageMagick,
# loading PNG / BMP / JPEG / GIF (frames, delay and loop properties) / ICO files and streams made
# at run time, plus truncated and corrupt data.  Checks named load.* depend on the image decoders.
# Usage: tests/gdiplus.sh [build-dir]    exit 0 PASS, 77 SKIP (no mingw), 1 FAIL, 2 setup error
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
case $build in /*) ;; *) build=$PWD/$build ;; esac
bin=$build/anywin
rt=$build/libanywin.o
exe=$build/gdiplus_probe.exe
out=$build/gdiplus_probe
log=$build/gdiplus_probe.log
run=$build/gdiplus_run
if [ ! -x "$bin" ] || [ ! -f "$rt" ]; then echo "gdiplus: run make first" >&2; exit 2; fi
command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1 || { echo "gdiplus: SKIP (no mingw)" >&2; exit 77; }

rm -rf "$run"; mkdir -p "$run"

# fixtures (ImageMagick): the same 4x3 picture as PNG with alpha, opaque PNG, BMP, plus a flat
# JPEG, a three frame GIF with delays 10/20/30 and loop forever, and an ICO with a transparent half
fx=1
if command -v magick >/dev/null 2>&1; then
    {
        echo "# ImageMagick pixel enumeration: 4,3,255,srgba"
        echo "0,0: (255,0,0,255)  #FF0000FF red"
        echo "1,0: (0,255,0,255)  #00FF00FF lime"
        echo "2,0: (0,0,255,255)  #0000FFFF blue"
        echo "3,0: (255,255,255,128)  #FFFFFF80 white"
        echo "0,1: (10,20,30,255)  #0A141EFF"
        echo "1,1: (255,255,0,255)  #FFFF00FF yellow"
        echo "2,1: (0,255,255,255)  #00FFFFFF cyan"
        echo "3,1: (255,0,255,255)  #FF00FFFF magenta"
        echo "0,2: (0,0,0,255)  #000000FF black"
        echo "1,2: (64,64,64,255)  #404040FF"
        echo "2,2: (128,128,128,255)  #808080FF"
        echo "3,2: (255,255,255,255)  #FFFFFFFF white"
    } >"$run/px.txt"
    sed 's/(255,255,255,128)/(255,255,255,255)/; s/#FFFFFF80/#FFFFFFFF/' "$run/px.txt" >"$run/px_opaque.txt"
    ( cd "$run" &&
      magick -depth 8 txt:px.txt PNG32:fx_rgba.png &&
      magick -depth 8 txt:px_opaque.txt PNG24:fx_rgb.png &&
      magick -depth 8 txt:px_opaque.txt BMP3:fx_24.bmp &&
      magick -size 16x16 xc:'rgb(200,50,50)' -quality 100 -sampling-factor 1x1 fx_flat.jpg &&
      magick -size 4x3 -delay 10 xc:'rgb(255,0,0)' -delay 20 xc:'rgb(0,255,0)' -delay 30 xc:'rgb(0,0,255)' -loop 0 fx_anim.gif &&
      magick -size 4x3 -delay 10 xc:'rgb(255,0,0)' -delay 20 xc:'rgb(0,255,0)' -loop 1 fx_once.gif &&
      magick -size 16x16 xc:none -fill 'rgb(255,0,0)' -draw 'rectangle 0,0 7,15' PNG32:fx_ico_src.png &&
      magick fx_ico_src.png -define icon:auto-resize=16 fx_icon.ico ) >"$run/magick.log" 2>&1 || fx=0
    [ $fx = 1 ] || { echo "gdiplus: fixtures could not be made, load checks skipped"; sed 's/^/  /' "$run/magick.log"; }
else
    fx=0
    echo "gdiplus: ImageMagick (magick) not found, load checks skipped"
fi

# a bitmap resource for GdipCreateBitmapFromResource (MinGW windres)
res=
defs=
if [ $fx = 1 ] && command -v x86_64-w64-mingw32-windres >/dev/null 2>&1; then
    cp "$run/fx_24.bmp" "$run/fx_res.bmp"
    printf '101 BITMAP "fx_res.bmp"\nPICTURE BITMAP "fx_res.bmp"\n' >"$run/gdiplus_probe.rc"
    ( cd "$run" && x86_64-w64-mingw32-windres -o "$build/gdiplus_probe.res.o" gdiplus_probe.rc ) 2>/dev/null \
        && res=$build/gdiplus_probe.res.o && defs=-DHAVE_RES
fi

x86_64-w64-mingw32-gcc -O1 -Wall -Wno-unused $defs -o "$exe" "$root/tests/gdiplus_probe.c" $res \
    -lgdiplus -lole32 -lgdi32 -luser32 || { echo "gdiplus: mingw compile failed"; exit 1; }
"$bin" -r "$rt" "$exe" -o "$out" >"$out.relink.log" 2>&1 || { cat "$out.relink.log"; echo "gdiplus: relink failed"; exit 1; }
grep -i "not implemented" "$out.relink.log" && { echo "gdiplus: unimplemented imports"; exit 1; }

cd "$run"
args=
[ $fx = 1 ] || args=nofx
ANYWIN_STRICT=1 timeout 120 "$out" $args >"$log" 2>&1 </dev/null
rc=$?
cat "$log"
if [ $rc -ne 0 ] || grep -q '^FAIL' "$log" || ! grep -q '^gdiplus_probe: .* fails=0$' "$log"; then
    echo "gdiplus: FAILED (exit $rc, $(grep -c '^FAIL' "$log") failing checks, log $log)" >&2
    exit 1
fi
echo "gdiplus: ok ($(grep -c '^ok ' "$log") checks)"
