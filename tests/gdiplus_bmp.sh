#!/bin/bash
# GDI+ BMP / packed DIB decoder (runtime/gdiplus_bmp.c): native unit test under ASan and UBSan.
#  1. ImageMagick writes BMPs (BMP2 core header, BMP3 and V5 headers; 1, 4, 8, 16 (555, 565), 24 and
#     32 bpp; RLE8; 32 bpp with alpha) and the reference pixels (magick FILE -depth 8 rgba:FILE.rgba)
#  2. tests/gdiplus_bmp_unit.c decodes each file as file, as packed DIB and as a top-down variant,
#     compares every pixel exactly, then builds the rest by hand (RLE4, RLE8 escapes, OS/2 headers,
#     2 bpp, odd bitfields, icon DIBs with an AND mask, broken input) and fuzzes all of it
# Needs no anywin build, only gcc and ImageMagick.
# Usage: tests/gdiplus_bmp.sh    exit 0 PASS, 77 SKIP (no magick or gcc), 1 FAIL, 2 setup error
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
if ! command -v magick >/dev/null 2>&1; then echo "gdiplus_bmp: SKIP (no magick)"; exit 77; fi
if ! command -v gcc >/dev/null 2>&1; then echo "gdiplus_bmp: SKIP (no gcc)"; exit 77; fi

work=$(mktemp -d "${TMPDIR:-/tmp}/gdiplus_bmp.XXXXXX") || exit 2
trap 'rm -rf "$work"' EXIT
fix=$work/fix
mkdir -p "$fix"

# the other decoders are linked only for their symbols (gp_decode_any needs them)
srcs="gdiplus_codec.c gdiplus_png.c gdiplus_bmp.c gdiplus_jpeg.c gdiplus_gif.c gdiplus_ico.c"
files=""
for s in $srcs; do files="$files $root/runtime/$s"; done
# shellcheck disable=SC2086
if ! gcc -fsanitize=address,undefined -fno-sanitize-recover=undefined -g -Wall -Wextra \
        -I "$root/runtime" -o "$work/unit" "$root/tests/gdiplus_bmp_unit.c" $files -lm \
        2>"$work/cc.log"; then
    cat "$work/cc.log" >&2
    echo "gdiplus_bmp: FAIL (build)"; exit 1
fi
if [ -s "$work/cc.log" ]; then cat "$work/cc.log" >&2; echo "gdiplus_bmp: FAIL (compiler warnings)"; exit 1; fi

# 37x23 (odd width, so every row has padding): red grows to the right, green downwards, blue is a
# lattice. srca adds an alpha ramp.
cd "$fix" || exit 2
magick \( -size 37x23 xc: -fx 'i/36' \) \( -size 37x23 xc: -fx 'j/22' \) \
       \( -size 37x23 xc: -fx '((i*7+j*13)%17)/16' \) -combine -depth 8 src.png || exit 2
magick src.png -alpha set -channel A -fx 'i/36' -channel RGBA +channel srca.png || exit 2

: > manifest
# add NAME IGNORE_ALPHA PIXEL_FORMAT FLAGS MAGICK-ARGS... FORMAT: writes NAME.bmp as FORMAT (BMP:,
# BMP2:, BMP3:), NAME.rgba and a manifest line
add() {
    local name=$1 ia=$2 pf=$3 flags=$4; shift 4
    local fmt=${!#}
    set -- "${@:1:$#-1}"
    if ! magick "$@" "$fmt$name.bmp" 2>/dev/null; then echo "gdiplus_bmp: cannot make $name" >&2; exit 2; fi
    magick "$name.bmp" -depth 8 "rgba:$name.rgba" || exit 2
    echo "$name $ia $pf $flags" >> manifest
}
add core24    0 00021808 -   src.png BMP2:
add core8     0 00030803 -   src.png -colors 200 -type palette -compress None BMP2:
add v3_24     0 00021808 td  src.png BMP3:
add v5_24     0 00021808 td  src.png BMP:
add v3_32     1 00022009 td  srca.png -define bmp3:alpha=true BMP3:
add v5_32a    0 0026200A td  srca.png BMP:
add v5_555    0 00021005 td,rgb555,tol1 src.png -define bmp:subtype=RGB555 BMP:
add v5_565    0 00021006 td,tol1  src.png -define bmp:subtype=RGB565 BMP:
add v3_1      0 00030101 td  src.png -monochrome BMP3:
add v3_4      0 00030402 td  src.png -colors 16 -type palette -compress None BMP3:
add v3_8      0 00030803 td  src.png -colors 200 -type palette -compress None BMP3:
add v5_8      0 00030803 td  src.png -colors 200 -type palette -compress None BMP:
add v5_4      0 00030402 td  src.png -colors 16 -type palette -compress None BMP:
add v3_gray8  0 00030803 td  src.png -colors 256 -type palette -compress None BMP3:
add v3_rle8   0 00030803 -   src.png -colors 200 -type palette -compress RLE BMP3:
add v3_rle8g  0 00030803 -   src.png -colors 256 -type palette -compress RLE BMP3:
add v5_rle8   0 00030803 -   src.png -colors 40 -type palette -compress RLE BMP:
# the BI_RLE4 case is hand-built in the unit test (ImageMagick cannot write it)

# ImageMagick keeps the stored compression for these; make sure the RLE files really are RLE
for f in v3_rle8 v3_rle8g v5_rle8; do
    c=$(od -An -tu4 -j30 -N4 "$f.bmp" | tr -d ' ')
    if [ "$c" != 1 ]; then echo "gdiplus_bmp: $f.bmp is not BI_RLE8 (compression $c)" >&2; exit 2; fi
done

ASAN_OPTIONS=allocator_may_return_null=1:max_allocation_size_mb=64:detect_leaks=1:abort_on_error=0 \
UBSAN_OPTIONS=print_stacktrace=1 \
    "$work/unit" "$fix" > "$work/out.txt" 2>"$work/err.txt"
rc=$?
cat "$work/out.txt"
# ASan reports the oversized allocations it refuses on purpose (max_allocation_size_mb makes the
# decoder's NO_MEMORY path run on damaged headers that claim a huge image); anything else is a bug
grep -v 'AddressSanitizer failed to allocate' "$work/err.txt" > "$work/err2.txt"
if [ -s "$work/err2.txt" ]; then head -40 "$work/err2.txt" >&2; rc=1; fi
if [ $rc -ne 0 ]; then echo "gdiplus_bmp: FAIL"; exit 1; fi
echo "gdiplus_bmp: PASS"
exit 0
