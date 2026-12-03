#!/bin/bash
# Unit test of the GDI+ JPEG decoder (runtime/gdiplus_jpeg.c), native, no Wine and no relinking.
#   fixtures   ImageMagick (libjpeg) writes JPEGs of a photo-like synthetic picture in every layout the
#              decoder supports: 4:4:4, 4:2:2, 4:2:0, 4:1:1, 4:4:0, progressive, grayscale, restart
#              intervals, odd sizes, CMYK/YCCK, quality 100 and 10, JFIF densities
#   accuracy   each is decoded and compared with libjpeg's own decode (magick FILE rgba:), mean and
#              maximum absolute error per file
#   damage     truncations and random byte changes of every fixture must give an error or a valid
#              image, under AddressSanitizer and UndefinedBehaviorSanitizer
#   speed      a 4000x3000 baseline picture is decoded in an optimised build and must take < 1 s
# Skips (exit 77) without ImageMagick or a host C compiler.
# GDIPLUS_JPEG_FUZZ=N raises the random byte changes per fixture from 400.
# Usage: tests/gdiplus_jpeg.sh [build-dir]
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}

command -v magick >/dev/null 2>&1 || { echo "gdiplus_jpeg: SKIP (no magick)" >&2; exit 77; }
command -v gcc >/dev/null 2>&1 || { echo "gdiplus_jpeg: SKIP (no gcc)" >&2; exit 77; }

work=$(mktemp -d "${TMPDIR:-/tmp}/gdiplus_jpeg.XXXXXX") || exit 1
trap 'rm -rf "$work"' EXIT
rt=$root/runtime
srcs="$rt/gdiplus_codec.c $rt/gdiplus_png.c $rt/gdiplus_bmp.c $rt/gdiplus_jpeg.c $rt/gdiplus_gif.c $rt/gdiplus_ico.c"
fail=0

# ---- build the test, sanitized (the other decoders are linked only for their symbols) ----
gcc -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra \
    -I "$rt" -o "$work/unit" "$root/tests/gdiplus_jpeg_unit.c" $srcs 2>"$work/cc.log" \
    || { cat "$work/cc.log"; echo "FAIL gdiplus_jpeg: test build failed"; exit 1; }
if [ -s "$work/cc.log" ]; then cat "$work/cc.log"; fi

# ---- fixtures ----
cd "$work" || exit 1
# a picture with smooth gradients, texture and hard edges, the same every run
magick -seed 7 -size 333x217 plasma:fractal -fill black -draw "rectangle 20,20 120,80" \
    -fill white -draw "circle 250,120 250,170" -fill red -draw "line 0,0 333,217" \
    -fill '#00ff00' -draw "rectangle 200,10 210,200" src.png || { echo "FAIL gdiplus_jpeg: magick"; exit 1; }
: >manifest.txt
# add NAME KIND WIDTH HEIGHT DPI MAGICK-ARGS...: encode src.png (or a crop) and add the reference decode
add() {
    local name=$1 kind=$2 w=$3 h=$4 dpi=$5
    shift 5
    magick "$SRC" "$@" "$name.jpg" || { echo "FAIL gdiplus_jpeg: encoding $name"; fail=1; return; }
    magick "$name.jpg" -depth 8 "rgba:$name.rgba" || { echo "FAIL gdiplus_jpeg: reference of $name"; fail=1; return; }
    echo "$name $kind $w $h $dpi" >>manifest.txt
}
SRC=src.png
add base444 color 333 217 0 -sampling-factor 1x1 -quality 90
add base422 color 333 217 0 -sampling-factor 2x1 -quality 90
add base420 color 333 217 0 -sampling-factor 2x2 -quality 90
add base411 color 333 217 0 -sampling-factor 4x1 -quality 90
add base440 color 333 217 0 -sampling-factor 1x2 -quality 90
add prog444 color 333 217 0 -sampling-factor 1x1 -interlace JPEG -quality 90
add prog420 color 333 217 0 -sampling-factor 2x2 -interlace JPEG -quality 90
add prog422 color 333 217 0 -sampling-factor 2x1 -interlace JPEG -quality 75
add gray gray 333 217 0 -colorspace Gray -quality 90
add gray_prog gray 333 217 0 -colorspace Gray -interlace JPEG -quality 90
add rst420 color 333 217 0 -sampling-factor 2x2 -define jpeg:restart-interval=7 -quality 85
add rst444 color 333 217 0 -sampling-factor 1x1 -define jpeg:restart-interval=1 -quality 85
add rst_prog color 333 217 0 -sampling-factor 2x2 -interlace JPEG -define jpeg:restart-interval=5 -quality 85
add cmyk cmyk 333 217 0 -colorspace CMYK -quality 90
add q100 color 333 217 0 -sampling-factor 1x1 -quality 100
add q10 color 333 217 0 -sampling-factor 2x2 -quality 10
add dpi300 color 333 217 300 -density 300 -units PixelsPerInch -quality 90
add dpi_cm color 333 217 299.72 -density 118 -units PixelsPerCentimeter -quality 90
add noopt color 333 217 0 -sampling-factor 2x2 -define jpeg:optimize-coding=false -quality 90
# odd sizes: a crop of the picture, so the last MCUs are partly outside the image
for sz in 1x1 7x13 17x9 8x8 16x16 33x15; do
    SRC="src.png[${sz}+40+30]"
    for s in 1x1 2x2 2x1; do
        add "odd_${sz}_$s" color "${sz%x*}" "${sz#*x}" 0 +repage -type TrueColor -sampling-factor $s -quality 92
    done
    add "odd_${sz}_prog" color "${sz%x*}" "${sz#*x}" 0 +repage -type TrueColor -sampling-factor 2x2 -interlace JPEG -quality 92
    add "odd_${sz}_gray" gray "${sz%x*}" "${sz#*x}" 0 +repage -colorspace Gray -quality 92
done
# Layouts ImageMagick does not write, from other tools when they are installed: RGB stored as such
# (Adobe transform 0) from cjpeg, and CMYK with transform 0 with and without the Adobe marker from
# Pillow. The reference is still ImageMagick's decode.
add_file() { # add_file NAME KIND: NAME.jpg already exists
    magick "$1.jpg" -depth 8 "rgba:$1.rgba" && echo "$1 $2 333 217 0" >>manifest.txt
}
if command -v cjpeg >/dev/null 2>&1 && magick src.png ppm:src.ppm && cjpeg -rgb -quality 90 src.ppm >rgb.jpg 2>/dev/null; then
    add_file rgb color
else
    echo "skip rgb (Adobe transform 0): no cjpeg"
fi
if python3 -I -c 'import PIL.Image' >/dev/null 2>&1; then
    python3 -I - <<'PY' && add_file cmyk_t0 cmyk && add_file cmyk_noadobe cmyk
from PIL import Image
Image.open('src.png').convert('CMYK').save('cmyk_t0.jpg', quality=90)
d = open('cmyk_t0.jpg', 'rb').read()
i = d.find(b'\xff\xee')
n = d[i + 2] << 8 | d[i + 3]
open('cmyk_noadobe.jpg', 'wb').write(d[:i] + d[i + 2 + n:])
PY
else
    echo "skip cmyk (transform 0, no Adobe marker): no Pillow"
fi
[ "$fail" = 0 ] || exit 1

# ---- accuracy, structure and damage ----
"$work/unit" "$work" >"$work/unit.log" 2>&1
rc=$?
cat "$work/unit.log"
[ "$rc" = 0 ] || fail=1

# ---- speed ----
magick -size 400x300 plasma:fractal -resize 1000% -sampling-factor 2x2 -quality 90 big.jpg 2>/dev/null &&
    gcc -std=gnu11 -O2 -I "$rt" -o "$work/unit_fast" "$root/tests/gdiplus_jpeg_unit.c" $srcs 2>/dev/null &&
    ms=$("$work/unit_fast" --speed big.jpg) || ms=
if [ -z "$ms" ]; then
    echo "FAIL speed: could not build or decode the 4000x3000 picture"
    fail=1
elif awk -v m="$ms" 'BEGIN { exit !(m < 1000) }'; then
    echo "ok   speed: 4000x3000 baseline 4:2:0 decodes in $ms ms (best of 3, -O2)"
else
    echo "FAIL speed: 4000x3000 baseline took $ms ms (limit 1000)"
    fail=1
fi

if [ "$fail" = 0 ]; then
    echo "gdiplus_jpeg: PASS"
    exit 0
fi
echo "gdiplus_jpeg: FAIL"
exit 1
