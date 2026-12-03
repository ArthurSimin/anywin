#!/bin/bash
# GIF decoder (runtime/gdiplus_gif.c) native unit test, built with ASan and UBSan.
#  1. fixtures made at test time with ImageMagick: still GIFs of 2, 16 and 256 colors, interlaced,
#     transparent, a large noisy image that forces LZW table resets, animations with frames of
#     different sizes and offsets and every disposal method (also -layers Optimize)
#  2. tests/gdiplus_gif_unit.c decodes them and compares frame 0 and every composed frame with
#     `magick -coalesce`, plus GIFs built by the unit's own encoder (deferred clear, clipped frames,
#     all minimum code sizes, ...) against a naive composer, and damaged copies (truncations at a
#     coarse step, random byte flips) of all of them
# The other decoders are linked only for their symbols; nothing but the GIF decoder is tested.
# Usage: tests/gdiplus_gif.sh    exit 0 PASS, 77 SKIP (no ImageMagick or gcc), 1 FAIL, 2 setup error
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
work=${TMPDIR:-/tmp}/gdiplus_gif.$$
trap 'rm -rf "$work"' EXIT

command -v magick >/dev/null 2>&1 || { echo "gdiplus_gif: SKIP (no magick)"; exit 77; }
command -v gcc >/dev/null 2>&1 || { echo "gdiplus_gif: SKIP (no gcc)"; exit 77; }
mkdir -p "$work" || exit 2
cd "$work" || exit 2

setup_fail() { echo "gdiplus_gif: setup error: $*" >&2; exit 2; }

rt=$root/runtime
gcc -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -I "$rt" \
    -o unit "$root/tests/gdiplus_gif_unit.c" \
    "$rt/gdiplus_codec.c" "$rt/gdiplus_png.c" "$rt/gdiplus_bmp.c" "$rt/gdiplus_jpeg.c" \
    "$rt/gdiplus_gif.c" "$rt/gdiplus_ico.c" || setup_fail "build"

: > manifest

# ---- stills
magick -size 40x30 xc:red -fill blue -draw "rectangle 5,5 20,20" two.gif || setup_fail magick
magick -size 48x32 gradient:red-blue -colors 16 c16.gif || setup_fail magick
magick -size 64x64 plasma:fractal -colors 256 c256.gif || setup_fail magick
magick c256.gif -interlace GIF il256.gif || setup_fail magick
magick -size 41x27 gradient:yellow-green -colors 8 -interlace GIF il8.gif || setup_fail magick
magick -size 40x30 xc:none -fill red -draw "circle 20,15 20,5" tr.gif || setup_fail magick
# incompressible noise: the LZW table fills many times over
magick -size 300x240 xc: +noise Random -colors 256 big.gif || setup_fail magick
magick big.gif -interlace GIF bigil.gif || setup_fail magick
# one-pixel and one-row images
magick -size 1x1 xc:green one.gif || setup_fail magick
magick -size 90x1 gradient:white-black -colors 4 row.gif || setup_fail magick

still() { # name file expected-palette-count has-alpha
    magick "$2" -depth 8 "rgba:$1.rgba" || setup_fail "magick rgba $2"
    echo "still $1 $PWD/$2 $PWD/$1.rgba $3 $4" >> manifest
}
count() { # palette entries a decoder should report: the gif's table size, a power of 2
    magick identify -format %k "$1[0]"
}
still two two.gif 2 0
still c16 c16.gif 16 0
still c256 c256.gif 256 0
still interlaced256 il256.gif 256 0
still interlaced8 il8.gif 8 0
still transparent tr.gif 2 1
still noise-resets big.gif 256 0
still noise-resets-interlaced bigil.gif 256 0
still 1x1 one.gif 2 0
still one-row row.gif 4 0

# ---- animations. (ImageMagick writes N-1 as the loop count of -loop N, so the counts below are the
# file's: -loop 3 gives 2, -loop 0 gives 0,
# -loop 1 writes no loop extension at all: -1, play once.)
# The first frame covers the screen: GDI+ starts from a transparent canvas where
# ImageMagick's coalesce starts from the background color, so a partly covered first frame would
# differ by design (documented in gdiplus_gif.c).
anim() { # name file nframes loop delays
    magick "$2" -coalesce -depth 8 "rgba:$1_f%d.rgba" || setup_fail "coalesce $2"
    echo "anim $1 $PWD/$2 $PWD/$1_f $3 $4 $5" >> manifest
}
fr() { # WxH color +X+Y dispose delay
    echo "( -size $1 xc:$2 -set page 60x44$3 -set dispose $4 -set delay $5 )"
}
magick -loop 3 \
    \( -size 60x44 gradient:red-blue -set page 60x44+0+0 -set dispose none -set delay 7 \) \
    $(fr 10x10 yellow +5+5 background 9) \
    $(fr 12x8 green +15+20 previous 11) \
    $(fr 20x10 white +0+30 none 13) \
    $(fr 30x30 cyan +40+25 background 15) \
    $(fr 15x15 magenta +20+10 previous 17) \
    $(fr 8x8 black +10+10 none 19) \
    anim_dispose.gif || setup_fail "magick anim"
anim dispose-methods anim_dispose.gif 7 2 7,9,11,13,15,17,19

magick -loop 0 -dispose none -delay 5 \
    \( -size 50x40 xc:none -fill red -draw "circle 15,15 15,3" \) \
    \( -size 50x40 xc:none -fill blue -draw "rectangle 20,10 45,30" \) \
    \( -size 50x40 xc:none -fill green -draw "circle 30,25 30,15" \) \
    \( -size 50x40 xc:none -fill yellow -draw "rectangle 0,30 49,39" \) \
    anim_tr_none.gif || setup_fail "magick anim"
anim transparent-frames anim_tr_none.gif 4 0 5,5,5,5

magick -loop 2 -dispose background -delay 4 \
    \( -size 50x40 xc:white \) \
    \( -size 50x40 xc:none -fill red -draw "circle 15,15 15,3" \) \
    \( -size 50x40 xc:none -fill blue -draw "rectangle 20,10 45,30" \) \
    anim_tr_bg.gif || setup_fail "magick anim"
anim transparent-dispose-background anim_tr_bg.gif 3 1 4,4,4

# (dispose previous on the first frame has nothing to restore: ImageMagick keeps the frame, we
# restore the blank canvas like browsers do, so the first frame here uses dispose none)
magick -loop 5 -delay 3 \
    \( -size 50x40 gradient:white-gray -set dispose none \) \
    \( -size 50x40 xc:none -fill red -draw "circle 15,15 15,3" -set dispose previous \) \
    \( -size 50x40 xc:none -fill blue -draw "rectangle 20,10 45,30" -set dispose previous \) \
    anim_tr_prev.gif || setup_fail "magick anim"
anim transparent-dispose-previous anim_tr_prev.gif 3 4 3,3,3

magick anim_dispose.gif -coalesce -layers Optimize anim_opt.gif || setup_fail "magick optimize"
anim optimized anim_opt.gif 7 2 7,9,11,13,15,17,19
magick anim_tr_none.gif -coalesce -layers OptimizeTransparency anim_tropt.gif || setup_fail "magick optimize"
anim optimized-transparent anim_tropt.gif 4 0 5,5,5,5
magick anim_dispose.gif -coalesce -layers OptimizePlus -interlace GIF anim_il.gif || setup_fail "magick optimize"
anim optimized-interlaced anim_il.gif 7 2 7,9,11,13,15,17,19

# a long animation of noise frames: LZW resets in every frame
magick -loop 1 -delay 2 -size 80x60 \
    xc: +noise Random -colors 128 \( xc: +noise Random -colors 200 \) \
    \( xc: +noise Random -colors 64 \) anim_noise.gif 2>/dev/null || true
if [ -s anim_noise.gif ]; then
    n=$(magick identify anim_noise.gif | wc -l)
    anim noise-frames anim_noise.gif "$n" -1 $(yes 2 | head -n "$n" | paste -sd,)
fi

out=$(./unit manifest 2>&1)
rc=$?
echo "$out"
if [ $rc -ne 0 ]; then
    echo "gdiplus_gif: FAIL"
    exit 1
fi
echo "gdiplus_gif: PASS"
exit 0
