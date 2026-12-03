#!/bin/bash
# Unit test of the PNG decoder of the GDI+ implementation (runtime/gdiplus_png.c), run natively.
#  1. builds tests/gdiplus_png_unit.c with the decoder under ASan + UBSan
#  2. makes fixtures with ImageMagick covering every color type and bit depth, palette and color key
#     transparency, 16-bit samples, Adam7, many IDAT chunks, stored / fixed / dynamic deflate blocks,
#     all scanline filters and pHYs
#  3. compares every pixel with `magick FILE -depth 8 rgba:`, checks pixel_format, palette and dpi,
#     then damages each fixture (truncation, random byte flips, broken chunk rules)
# Usage: tests/gdiplus_png.sh    exit 0 PASS, 77 SKIP (no ImageMagick or gcc), 1 FAIL, 2 setup error
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
command -v magick >/dev/null 2>&1 || { echo "gdiplus_png: SKIP (no magick)"; exit 77; }
command -v gcc >/dev/null 2>&1 || { echo "gdiplus_png: SKIP (no gcc)"; exit 77; }

tmp=$(mktemp -d "${TMPDIR:-/tmp}/gdiplus_png.XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
unit=$tmp/unit

# the other decoders are linked only so that gdiplus_codec.c resolves; only PNG is tested here
gcc -fsanitize=address,undefined -fno-sanitize-recover=undefined -g -Wall -Wextra -I "$root/runtime" \
    -o "$unit" "$root/tests/gdiplus_png_unit.c" "$root/runtime/gdiplus_codec.c" "$root/runtime/gdiplus_png.c" \
    "$root/runtime/gdiplus_bmp.c" "$root/runtime/gdiplus_jpeg.c" "$root/runtime/gdiplus_gif.c" \
    "$root/runtime/gdiplus_ico.c" -lm 2>"$tmp/cc.log" || { cat "$tmp/cc.log" >&2; echo "gdiplus_png: build failed" >&2; exit 2; }
[ -s "$tmp/cc.log" ] && cat "$tmp/cc.log" >&2

PF_1=00030101 PF_4=00030402 PF_8=00030803 PF_24=00021808 PF_32=0026200A PF_48=0010300C PF_64=0034400D
fails=0 total=0

# fx NAME CTYPE DEPTH PIXELFORMAT PALCOUNT DPIX DPIY -- magick arguments (the output file is appended)
fx() {
    local n=$1 ct=$2 d=$3 pf=$4 pal=$5 dx=$6 dy=$7
    shift 8
    total=$((total + 1))
    if ! magick "$@" "$tmp/$n.png" 2>"$tmp/$n.err" || ! magick "$tmp/$n.png" -depth 8 "rgba:$tmp/$n.rgba" 2>>"$tmp/$n.err"; then
        echo "FAIL $n: ImageMagick could not make the fixture: $(head -c 200 "$tmp/$n.err")"
        fails=$((fails + 1))
        return
    fi
    if ! "$unit" "$n" "$tmp/$n.png" "$tmp/$n.rgba" "$ct" "$d" "$pf" "$pal" "$dx" "$dy" >"$tmp/$n.out" 2>&1; then
        fails=$((fails + 1))
        grep -v '^ok' "$tmp/$n.out" | head -20
        grep -q FAIL "$tmp/$n.out" || echo "FAIL $n: unit test crashed or sanitizer report above"
    fi
    grep '^ok' "$tmp/$n.out"
}

W=61 H=37
P="-seed 7 -size ${W}x${H} plasma:fractal"                 # 16-bit values, not multiples of 257
ALPHA="( -size ${W}x${H} gradient:white-black ) -alpha off -compose CopyOpacity -composite"
GRAY="-colorspace gray"
CT="-define png:color-type"
# key transparency: the color of pixel 0,0 becomes transparent
key() { magick "$@" -format '%[pixel:p{0,0}]' info:; }

# color types and bit depths
fx rgb8     2  8 $PF_24 0 -1 -1 -- $P -depth 8  $CT=2
fx rgb16    2 16 $PF_48 0 -1 -1 -- $P -depth 16 $CT=2
fx rgba8    6  8 $PF_32 0 -1 -1 -- $P $ALPHA -depth 8  $CT=6
fx rgba16   6 16 $PF_64 0 -1 -1 -- $P $ALPHA -depth 16 $CT=6
fx gray8    0  8 $PF_8  256 -1 -1 -- $P $GRAY -depth 8  $CT=0
fx gray16   0 16 $PF_8  256 -1 -1 -- $P $GRAY -depth 16 $CT=0
fx gray4    0  4 $PF_8  256 -1 -1 -- $P $GRAY -depth 4  $CT=0 -define png:bit-depth=4
fx gray2    0  2 $PF_8  256 -1 -1 -- $P $GRAY -depth 2  $CT=0 -define png:bit-depth=2
fx gray1    0  1 $PF_8  256 -1 -1 -- $P $GRAY -depth 1  $CT=0 -define png:bit-depth=1
fx ga8      4  8 $PF_32 0 -1 -1 -- $P $GRAY $ALPHA -depth 8  $CT=4
fx ga16     4 16 $PF_32 0 -1 -1 -- $P $GRAY $ALPHA -depth 16 $CT=4
fx pal8     3  8 $PF_8  -2 -1 -1 -- $P -depth 8 -colors 200 -define png:format=png8
fx pal4     3  4 $PF_4  -2 -1 -1 -- $P -depth 8 -colors 16 $CT=3 -define png:bit-depth=4
fx pal2     3  2 $PF_4  -2 -1 -1 -- $P -depth 8 -colors 4  $CT=3 -define png:bit-depth=2
fx pal1     3  1 $PF_1  -2 -1 -1 -- $P -depth 8 -colors 2  $CT=3 -define png:bit-depth=1
fx pal8a    3  8 $PF_8  -2 -1 -1 -- $P $ALPHA -depth 8 -colors 64 -define png:format=png8
fx pal4a    3  4 $PF_4  -2 -1 -1 -- $P $ALPHA -depth 8 -colors 12 $CT=3 -define png:bit-depth=4

# color key transparency (tRNS on gray and RGB)
g8=$(key $P $GRAY -depth 8 -posterize 4) g16=$(key $P $GRAY -depth 16 -posterize 4)
c8=$(key $P -depth 8 -posterize 4) c16=$(key $P -depth 16 -posterize 4)
fx gray8key  0  8 $PF_32 0 -1 -1 -- $P $GRAY -depth 8  -posterize 4 -transparent "$g8"  $CT=0
fx gray16key 0 16 $PF_32 0 -1 -1 -- $P $GRAY -depth 16 -posterize 4 -transparent "$g16" $CT=0 -define png:bit-depth=16
fx rgb8key   2  8 $PF_32 0 -1 -1 -- $P -depth 8  -posterize 4 -transparent "$c8"  $CT=2
fx rgb16key  2 16 $PF_32 0 -1 -1 -- $P -depth 16 -posterize 4 -transparent "$c16" $CT=2 -define png:bit-depth=16

# Adam7, including images smaller than 8x8 where passes are empty
fx adam_rgb8   2  8 $PF_24 0 -1 -1 -- $P -depth 8  $CT=2 -interlace PNG
fx adam_rgba16 6 16 $PF_64 0 -1 -1 -- $P $ALPHA -depth 16 $CT=6 -interlace PNG
fx adam_pal4   3  4 $PF_4  -2 -1 -1 -- $P -depth 8 -colors 16 $CT=3 -define png:bit-depth=4 -interlace PNG
fx adam_gray1  0  1 $PF_8  256 -1 -1 -- $P $GRAY -depth 1 $CT=0 -define png:bit-depth=1 -interlace PNG
fx adam_ga8    4  8 $PF_32 0 -1 -1 -- $P $GRAY $ALPHA -depth 8 $CT=4 -interlace PNG
for sz in 1x1 2x1 1x3 3x2 5x7 8x8 9x9; do
    fx adam_rgb8_$sz 2 8 $PF_24 0 -1 -1 -- -seed 3 -size $sz plasma:fractal -depth 8 $CT=2 -interlace PNG
    fx plain_rgb8_$sz 2 8 $PF_24 0 -1 -1 -- -seed 3 -size $sz plasma:fractal -depth 8 $CT=2
done

# deflate: dynamic (default), stored, fixed Huffman, Huffman only, long matches, noise, many IDAT
fx many_idat   2 16 $PF_48 0 -1 -1 -- -seed 2 -size 400x300 plasma:fractal -depth 16 $CT=2
fx noise8      2  8 $PF_24 0 -1 -1 -- -size 300x200 xc: +noise Random -depth 8 $CT=2
fx many_idat_noise 6 8 $PF_32 0 -1 -1 -- -size 200x200 xc: +noise Random -depth 8 $CT=6
fx flat8       2  8 $PF_24 0 -1 -1 -- -size 512x512 xc:rgb\(10,20,30\) -depth 8 $CT=2
fx flat_pal1   3  1 $PF_1  -2 -1 -1 -- -size 700x300 xc:white -colors 2 $CT=3 -define png:bit-depth=1
fx stored      2  8 $PF_24 0 -1 -1 -- $P -depth 8 $CT=2 -define png:compression-level=0
fx stored_big  2  8 $PF_24 0 -1 -1 -- -size 400x300 xc: +noise Random -depth 8 $CT=2 -define png:compression-level=0
fx fixed       2  8 $PF_24 0 -1 -1 -- -size 200x100 plasma:fractal -blur 0x4 -depth 8 $CT=2 -define png:compression-strategy=4
fx huffonly    2  8 $PF_24 0 -1 -1 -- $P -depth 8 $CT=2 -define png:compression-strategy=2
fx rle         2  8 $PF_24 0 -1 -1 -- -size 200x100 plasma:fractal -blur 0x4 -depth 8 $CT=2 -define png:compression-strategy=3

# every scanline filter, on pixel sizes 1 byte (sub-byte depths), 3 and 8
for f in 0 1 2 3 4; do
    fx filter${f}_rgb8   2  8 $PF_24 0 -1 -1 -- $P -depth 8 $CT=2 -define png:compression-filter=$f
    fx filter${f}_rgba16 6 16 $PF_64 0 -1 -1 -- $P $ALPHA -depth 16 $CT=6 -define png:compression-filter=$f
    fx filter${f}_pal2   3  2 $PF_4  -2 -1 -1 -- $P -depth 8 -colors 4 $CT=3 -define png:bit-depth=2 -define png:compression-filter=$f
    fx filter${f}_ga8    4  8 $PF_32 0 -1 -1 -- $P $GRAY $ALPHA -depth 8 $CT=4 -define png:compression-filter=$f
done

# pHYs: pixels per metre -> dpi
fx dpi_inch 2 8 $PF_24 0 299.9994 149.987 -- $P -depth 8 $CT=2 -units PixelsPerInch -density 300x150
fx dpi_cm   2 8 $PF_24 0 299.72 149.86 -- $P -depth 8 $CT=2 -units PixelsPerCentimeter -density 118x59

if [ "$fails" -eq 0 ]; then
    echo "gdiplus_png: PASS ($total fixtures)"
    exit 0
fi
echo "gdiplus_png: FAIL ($fails of $total fixtures)"
exit 1
