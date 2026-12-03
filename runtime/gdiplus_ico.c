/* GDI+ ico/cur decoder.
 *
 * An .ico or .cur file is a directory (ICONDIR + ICONDIRENTRYs) of images. Each image is either a
 * PNG stream or a packed DIB without file header (BITMAPINFOHEADER whose height is twice the image
 * height, color table, XOR bits, 1 bpp AND mask); the PNG and DIB decoders do the pixels, this file
 * only reads the directory, picks the entry GDI+ would show and passes it through.
 *
 * Entry selection, which GdipLoadImageFromFile does the same way for icon files: one image is
 * exposed, the largest by area; among equal areas the one with the highest color depth; among
 * those the first in the directory. Width, height and depth come from the entry's own data (the
 * PNG IHDR or the DIB header), because real files often carry a wrong or zero bColorCount and
 * wBitCount in the directory (and in a cursor those two fields are the hotspot, not a depth). The
 * directory values (width/height byte 0 meaning 256) are used only for an entry whose data header
 * cannot be read, and such an entry then fails to decode and the next best is tried.
 *
 * Every entry whose offset and size lie inside the file is a candidate, best first. The first
 * candidate that decodes wins: a damaged best entry falls back to the next best instead of
 * failing the whole file. Entries outside the file, or overlapping the directory itself, are
 * ignored. Entries may overlap each other (shared data is legal), no pointer leaves the file. */
#include "gdiplus_codec.h"
#include <stdlib.h>
#include <string.h>

/* One usable directory entry, as ranked. Exposed (not static) so tests/gdiplus_ico_unit.c can check
 * the selection without depending on the PNG and DIB decoders. */
typedef struct gp_ico_cand {
    uint32_t off, size; /* the entry's bytes: data[off .. off + size) */
    int width, height;  /* from the entry's data, else the directory */
    int bpp;            /* from the entry's data, else the directory (0 when unknown) */
    int index;          /* position in the directory */
    int is_png;
} gp_ico_cand;

int gp_ico_candidates(const uint8_t *d, size_t n, gp_ico_cand **out, int *count);

static unsigned rd16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t rdbe32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

/* Dimensions and depth of a PNG entry from its IHDR. 0 when the header is unusable. */
static int png_info(const uint8_t *p, size_t n, int *w, int *h, int *bpp)
{
    if (n < 29 || memcmp(p + 12, "IHDR", 4))
        return 0;
    uint32_t pw = rdbe32(p + 16), ph = rdbe32(p + 20);
    unsigned depth = p[24], ctype = p[25], ch;
    if (!pw || !ph || pw > 0x7fffffff || ph > 0x7fffffff)
        return 0;
    switch (ctype) { /* samples per pixel; palette images are `depth` bits per index */
    case 0: case 3: ch = 1; break;
    case 2: ch = 3; break;
    case 4: ch = 2; break;
    case 6: ch = 4; break;
    default: return 0;
    }
    *w = (int)pw, *h = (int)ph, *bpp = (int)(ch * depth);
    return 1;
}

/* Same for a packed DIB entry. The height counts the AND mask too, so the image is half of it. */
static int dib_info(const uint8_t *p, size_t n, int *w, int *h, int *bpp)
{
    if (n < 12)
        return 0;
    uint32_t bsize = rd32(p);
    int64_t dw, dh;
    if (bsize == 12) { /* BITMAPCOREHEADER: unsigned 16 bit fields */
        dw = rd16(p + 4), dh = rd16(p + 6), *bpp = (int)rd16(p + 10);
    } else if (bsize >= 40 && bsize <= n && n >= 16) {
        dw = (int32_t)rd32(p + 4), dh = (int32_t)rd32(p + 8), *bpp = (int)rd16(p + 14);
    } else {
        return 0;
    }
    if (dh < 0)
        dh = -dh;
    dh /= 2;
    if (dw <= 0 || dh <= 0 || dw > 0x7fffffff || dh > 0x7fffffff)
        return 0;
    *w = (int)dw, *h = (int)dh;
    return 1;
}

/* Best first: larger area, then deeper, then earlier in the directory (index makes the order total,
 * so qsort's instability does not matter). */
static int cand_cmp(const void *pa, const void *pb)
{
    const gp_ico_cand *a = pa, *b = pb;
    uint64_t aa = (uint64_t)a->width * (uint64_t)a->height, ab = (uint64_t)b->width * (uint64_t)b->height;
    if (aa != ab)
        return aa > ab ? -1 : 1;
    if (a->bpp != b->bpp)
        return a->bpp > b->bpp ? -1 : 1;
    return a->index - b->index;
}

/* Reads the directory and returns the usable entries ranked best first (malloc, *count of them).
 * GP_DEC_BAD_DATA: not an ICONDIR, a truncated directory, or no entry inside the file. */
int gp_ico_candidates(const uint8_t *d, size_t n, gp_ico_cand **out, int *count)
{
    *out = NULL, *count = 0;
    if (!d || n < 6 || rd16(d) != 0)
        return GP_DEC_BAD_DATA;
    unsigned type = rd16(d + 2), num = rd16(d + 4);
    if ((type != 1 && type != 2) || !num)
        return GP_DEC_BAD_DATA;
    size_t dir_end = 6 + (size_t)num * 16;
    if (dir_end > n)
        return GP_DEC_BAD_DATA;
    gp_ico_cand *c = malloc(num * sizeof *c);
    if (!c)
        return GP_DEC_NO_MEMORY;
    int k = 0;
    for (unsigned i = 0; i < num; i++) {
        const uint8_t *e = d + 6 + (size_t)i * 16;
        uint32_t size = rd32(e + 8), off = rd32(e + 12);
        /* 64-bit sums: offset + size must not wrap and must end inside the file */
        if (!size || off < dir_end || (uint64_t)off + size > n)
            continue;
        const uint8_t *p = d + off;
        gp_ico_cand *q = &c[k];
        q->off = off, q->size = size, q->index = (int)i;
        q->is_png = size >= 8 && !memcmp(p, "\x89PNG\r\n\x1a\n", 8);
        int ok = q->is_png ? png_info(p, size, &q->width, &q->height, &q->bpp)
                           : dib_info(p, size, &q->width, &q->height, &q->bpp);
        if (!ok) {
            /* data header unreadable: fall back to the directory, where 0 means 256. In a cursor
             * wPlanes/wBitCount are the hotspot, so they say nothing about depth. */
            q->width = e[0] ? e[0] : 256;
            q->height = e[1] ? e[1] : 256;
            q->bpp = type == 1 ? (int)rd16(e + 6) : 0;
        }
        k++;
    }
    if (!k) {
        free(c);
        return GP_DEC_BAD_DATA;
    }
    qsort(c, (size_t)k, sizeof *c, cand_cmp);
    *out = c, *count = k;
    return GP_DEC_OK;
}

int gp_decode_ico(const uint8_t *data, size_t len, gp_decoded *out)
{
    memset(out, 0, sizeof *out);
    gp_ico_cand *cand;
    int count;
    int rc = gp_ico_candidates(data, len, &cand, &count);
    if (rc != GP_DEC_OK)
        return rc;

    /* The result to report when no candidate decodes: UNSUPPORTED if some entry was a valid image
     * we cannot handle, otherwise BAD_DATA. */
    int fail = GP_DEC_BAD_DATA;
    for (int i = 0; i < count; i++) {
        const uint8_t *p = data + cand[i].off;
        size_t n = cand[i].size;
        gp_decoded tmp;
        memset(&tmp, 0, sizeof tmp);
        rc = cand[i].is_png ? gp_decode_png(p, n, &tmp) : gp_decode_dib(p, n, 1, &tmp);
        if (rc == GP_DEC_OK && (tmp.width <= 0 || tmp.height <= 0 || !tmp.pixels)) {
            gp_decoded_free(&tmp); /* a decoder that "succeeds" with nothing is a bad entry */
            rc = GP_DEC_BAD_DATA;
        }
        if (rc == GP_DEC_OK) {
            /* GDI+ loads icons as 32bpp ARGB, not indexed, one image, no resolution of its own. */
            tmp.format = GP_IMG_ICO;
            tmp.pixel_format = GP_PF_32BPP_ARGB;
            free(tmp.indices);
            tmp.indices = NULL;
            memset(tmp.palette, 0, sizeof tmp.palette);
            tmp.palette_count = 0;
            tmp.palette_has_alpha = 0;
            tmp.dpi_x = tmp.dpi_y = 0;
            if (tmp.frames) { /* only an animated inner image has these; frames[0] == pixels */
                for (int f = 0; f < tmp.frame_count; f++)
                    if (tmp.frames[f] != tmp.pixels)
                        free(tmp.frames[f]);
                free(tmp.frames);
                tmp.frames = NULL;
            }
            free(tmp.delays);
            tmp.delays = NULL;
            tmp.frame_count = 1;
            tmp.loop_count = 0;
            *out = tmp;
            free(cand);
            return GP_DEC_OK;
        }
        if (rc == GP_DEC_NO_MEMORY) {
            free(cand);
            return rc;
        }
        if (rc == GP_DEC_UNSUPPORTED)
            fail = GP_DEC_UNSUPPORTED;
    }
    free(cand);
    return fail;
}
