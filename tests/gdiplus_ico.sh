#!/bin/sh
# GDI+ ico/cur decoder (runtime/gdiplus_ico.c): native unit test under ASan + UBSan.
#  - directory-level checks (entry ranking, bounds, cursor type, "0 means 256") and robustness on
#    crafted files need only the ico decoder;
#  - pixel checks compare the selected entry with ImageMagick's decode of the same entry
#    (multi-size .ico with a PNG entry, DIB-only icons at 1/4/8/32 bpp with transparency, a .cur)
#    and print "skip" while gp_decode_png / gp_decode_dib are still placeholders.
# Usage: tests/gdiplus_ico.sh [work-dir]    Exit 0 PASS, 77 SKIP (no cc, or no magick or python3 for the pixel checks), 1 FAIL.
set -u
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
work=${1:-$root/build-gdiplus-ico}
mkdir -p "$work" || exit 1

command -v cc >/dev/null 2>&1 || { echo "gdiplus_ico: SKIP (no cc)"; exit 77; }


src=
for f in gdiplus_codec gdiplus_png gdiplus_bmp gdiplus_jpeg gdiplus_gif gdiplus_ico; do
    src="$src $root/runtime/$f.c"
done
if ! cc -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
        -Wall -Wextra -I "$root/runtime" -o "$work/gdiplus_ico_unit" \
        "$root/tests/gdiplus_ico_unit.c" $src 2>"$work/build.log"; then
    echo "FAIL gdiplus_ico: build"; cat "$work/build.log"; exit 1
fi
[ -s "$work/build.log" ] && cat "$work/build.log"

status=0
fix="$work/fixtures"
if command -v magick >/dev/null 2>&1 && command -v python3 >/dev/null 2>&1; then
    rm -rf "$fix"; mkdir -p "$fix" || exit 1
    (
    set -e
    cd "$fix"
    # a 64x64 picture with partly and fully transparent areas
    magick -size 64x64 xc:none -fill red -draw "circle 32,32 32,4" \
        -fill 'rgba(0,0,255,0.5)' -draw "rectangle 0,0 20,20" \
        -fill lime -draw "rectangle 40,40 63,63" src.png
    magick src.png -define icon:auto-resize=48,32,16 bmponly.ico
    # ImageMagick writes every entry as a DIB, so the 256x256 PNG entry of multi.ico is spliced in:
    # directory of 4 (PNG 256 first, then 48, 32, 16 as magick wrote them), then the PNG, then the DIBs
    magick src.png -resize 256x256 PNG32:big.png
    python3 -I -c '
import struct, sys
ico = open("bmponly.ico", "rb").read()
png = open("big.png", "rb").read()
n = struct.unpack_from("<H", ico, 4)[0]
dir_old, dir_new = 6 + 16 * n, 6 + 16 * (n + 1)
out = struct.pack("<HHH", 0, 1, n + 1) + struct.pack("<BBBBHHII", 0, 0, 0, 0, 1, 32, len(png), dir_new)
for i in range(n):
    e = bytearray(ico[6 + 16 * i : 22 + 16 * i])
    struct.pack_into("<I", e, 12, struct.unpack_from("<I", e, 12)[0] - dir_old + dir_new + len(png))
    out += e
open("multi.ico", "wb").write(out + png + ico[dir_old:])
' || exit 1
    magick src.png -resize 32x32 -colors 15 -type palette p4.png
    magick src.png -resize 32x32 -colors 100 -type palette p8.png
    magick src.png -resize 32x32 -colors 2 -type palette p1.png
    magick src.png -resize 32x32 p32.png
    magick p4.png bmp4.ico
    magick p8.png bmp8.ico
    magick p1.png bmp1.ico
    magick p32.png bmp32.ico
    magick p4.png p8.png p32.png mixed.ico
    magick p32.png cur:cursor.cur
    # ImageMagick's decode of every entry: <name>.<N>.rgba (8 bit R,G,B,A) and <name>.<N>.dim
    for f in multi bmponly bmp4 bmp8 bmp1 bmp32 mixed cursor; do
        ext=ico; [ "$f" = cursor ] && ext=cur
        n=$(magick identify "$f.$ext" | wc -l)
        i=0
        while [ "$i" -lt "$n" ]; do
            magick "$f.$ext[$i]" -depth 8 "rgba:$f.$i.rgba"
            magick identify -format '%w %h\n' "$f.$ext[$i]" > "$f.$i.dim"
            i=$((i + 1))
        done
        [ "$ext" = ico ] || mv "$f.cur" "$f.ico"
    done
    ) >"$work/fixtures.log" 2>&1 || { echo "FAIL gdiplus_ico: fixture generation"; cat "$work/fixtures.log"; exit 1; }
    "$work/gdiplus_ico_unit" "$fix" || status=1
else
    "$work/gdiplus_ico_unit" || status=1
    if [ "$status" -eq 0 ]; then
        echo "skip gdiplus_ico: pixel checks (no magick or python3)"
        echo "gdiplus_ico: SKIP (directory-level checks passed, no magick or python3)"
        exit 77
    fi
fi

if [ "$status" -eq 0 ]; then echo "gdiplus_ico: PASS"; else echo "gdiplus_ico: FAIL"; fi
exit "$status"
