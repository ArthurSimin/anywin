/* GDI+ bmp decoder: BMP files and packed DIBs (CF_DIB, icon entries, resources).
 *
 * Supported
 *   headers      BITMAPCOREHEADER (12, RGBTRIPLE palette), OS/2 2.x short (16) and full (64) headers,
 *                BITMAPINFOHEADER (40), the 52 and 56 byte variants, BITMAPV4HEADER (108) and
 *                BITMAPV5HEADER (124). Color profiles and gamma in V4/V5 are ignored.
 *   bit counts   1, 2, 4, 8, 16, 24, 32. 2 bpp has no GDI+ pixel format: it is reported as
 *                4bppIndexed with a 4 entry palette.
 *   compression  BI_RGB, BI_RLE8, BI_RLE4, BI_BITFIELDS, BI_ALPHABITFIELDS (16 and 32 bpp, any
 *                contiguous masks, scaled to 8 bits by bit replication, which is exact for the
 *                usual 555 and 565 and maps a full channel to 255).
 *   orientation  bottom-up and top-down (negative height). RLE is always bottom-up, a top-down RLE
 *                header is rejected.
 * Not supported (GP_DEC_UNSUPPORTED): BI_JPEG, BI_PNG, OS/2 Huffman 1D and RLE24.
 *
 * Policies a caller can rely on
 *   - 32 bpp BI_RGB ignores the fourth byte (alpha 255, GP_PF_32BPP_RGB). Alpha is read only from
 *     an alpha mask of BI_BITFIELDS (V4/V5 header) or BI_ALPHABITFIELDS, which gives GP_PF_32BPP_ARGB
 *     (GP_PF_16BPP_ARGB1555 for 5-5-5 plus a 1 bit alpha). The masks of a V4/V5 header are only used
 *     when the compression says so, as GDI does.
 *   - BI_BITFIELDS with a 40 byte header reads the masks that follow the header; with all three
 *     color masks zero the usual defaults are used (565 for 16 bpp, 8-8-8 for 32 bpp).
 *   - Indexed images always report a palette of 2^bpp entries (4 for 2 bpp); entries the file does
 *     not store are opaque black, so every index is valid. Palette alpha is always 255 (the fourth
 *     byte of an RGBQUAD is reserved).
 *   - RLE pixels that the stream never defines (skipped by a delta or an end of line, or lost to a
 *     truncated stream) stay transparent black (0x00000000) in pixels; their index is 0.
 *   - BI_RGB pixel data that is shorter than the rows it needs (the padding of the last row may be
 *     missing) is rejected with GP_DEC_BAD_DATA, never partially decoded. A truncated RLE stream
 *     is accepted, see above.
 *   - bfOffBits locates the bits in a file; when it points inside the headers or past the end of
 *     the file the implicit offset (header, masks, color table) is used instead.
 *   - icon mode: the header height is twice the image height. A 1 bpp AND mask follows the XOR bits.
 *     A set mask bit clears the alpha of the pixel (its color is kept). When the image has its own
 *     alpha channel (32 bpp, or an alpha mask) and any pixel has a non-zero alpha, the alpha is used
 *     and the mask ignored, as Windows does; with an all-zero alpha channel the image is opaque
 *     before the mask is applied. A missing or truncated mask is ignored. pixel_format is
 *     GP_PF_32BPP_ARGB, but palette and indices are still filled for 1/4/8 bpp.
 *   - dpi comes from the pixels per meter fields (0 stays 0). */
#include "gdiplus_codec.h"
#include <stdlib.h>
#include <string.h>

enum { BMP_RGB = 0, BMP_RLE8 = 1, BMP_RLE4 = 2, BMP_BITFIELDS = 3, BMP_JPEG = 4, BMP_PNG = 5,
       BMP_ALPHABITFIELDS = 6 };

/* the largest image we decode, in pixels (1 GiB of ARGB) */
#define BMP_MAX_PIXELS ((uint64_t)1 << 28)

static uint32_t rd16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* One color channel of a bitfield pixel. lut maps a channel value of up to 8 bits to 0..255. */
typedef struct {
    uint32_t mask;
    int shift, bits;
    uint8_t lut[256];
} bmp_chan;

/* Mask must be contiguous and fit in the pixel (bpp bits). A zero mask is an absent channel. */
static int chan_init(bmp_chan *c, uint32_t mask, int bpp)
{
    memset(c, 0, sizeof *c);
    if (!mask)
        return 0;
    if (bpp < 32 && (mask >> bpp))
        return -1;
    int shift = 0;
    while (!((mask >> shift) & 1))
        shift++;
    uint32_t m = mask >> shift;
    if (m & (m + 1)) /* a hole between set bits */
        return -1;
    int bits = 0;
    for (uint32_t t = m; t; t >>= 1)
        bits++;
    c->mask = mask;
    c->shift = shift;
    c->bits = bits;
    if (bits <= 8) {
        /* widen by replicating the channel's bits downward: 5 bits abcde -> abcdeabc */
        for (uint32_t v = 0; v < (1u << bits); v++) {
            uint32_t x = v << (8 - bits);
            for (int s = bits; s < 8; s *= 2)
                x |= x >> s;
            c->lut[v] = (uint8_t)x;
        }
    }
    return 0;
}

static uint32_t chan_get(const bmp_chan *c, uint32_t v)
{
    uint32_t t = (v & c->mask) >> c->shift;
    return c->bits > 8 ? t >> (c->bits - 8) : c->lut[t];
}

typedef struct {
    uint32_t hsize;
    int w, h; /* h is the image height (halved in icon mode) */
    int top_down;
    int bpp;
    uint32_t comp;
    double dpi_x, dpi_y;
    int nmax;             /* palette size reported: 2^bpp, 0 for bpp > 8 */
    uint32_t pal[256];
    bmp_chan ch[4];       /* R, G, B, A */
    int has_alpha;        /* the pixel data carries an alpha channel */
    uint32_t pixel_format;
    size_t hdr_end;       /* header plus masks stored behind a 40 byte header */
    size_t implicit_off;  /* hdr_end plus the color table */
} bmp_hdr;

static int bmp_parse(const uint8_t *d, size_t len, int icon, bmp_hdr *b)
{
    memset(b, 0, sizeof *b);
    if (len < 12)
        return GP_DEC_BAD_DATA;
    uint32_t hs = rd32(d);
    if (!(hs == 12 || hs == 16 || hs == 40 || hs == 52 || hs == 56 || hs == 64 || hs == 108 ||
          hs == 124))
        return GP_DEC_BAD_DATA;
    if (len < hs)
        return GP_DEC_BAD_DATA;
    /* the zero padded copy lets every field be read without a bounds check; the 16 byte OS/2
     * header then behaves as a 40 byte one whose remaining fields are zero */
    uint8_t h[124] = {0};
    memcpy(h, d, hs);
    b->hsize = hs;

    int64_t w, ht;
    size_t esz; /* bytes per color table entry */
    if (hs == 12) {
        w = rd16(h + 4);
        ht = rd16(h + 6);
        b->bpp = (int)rd16(h + 10);
        b->comp = BMP_RGB;
        esz = 3;
    } else {
        w = (int32_t)rd32(h + 4);
        ht = (int32_t)rd32(h + 8);
        b->bpp = (int)rd16(h + 14);
        b->comp = rd32(h + 16);
        esz = 4;
        uint32_t xp = rd32(h + 24), yp = rd32(h + 28);
        if ((int32_t)xp > 0)
            b->dpi_x = (double)xp * 0.0254;
        if ((int32_t)yp > 0)
            b->dpi_y = (double)yp * 0.0254;
    }
    if (hs == 64 && (b->comp == 3 || b->comp == 4)) /* OS/2 Huffman 1D and RLE24 reuse the codes */
        return GP_DEC_UNSUPPORTED;
    if (ht < 0) {
        b->top_down = 1;
        ht = -ht;
    }
    if (icon)
        ht /= 2;
    if (w <= 0 || ht <= 0 || w > INT32_MAX || ht > INT32_MAX)
        return GP_DEC_BAD_DATA;
    if ((uint64_t)w * (uint64_t)ht > BMP_MAX_PIXELS)
        return GP_DEC_BAD_DATA;
    b->w = (int)w;
    b->h = (int)ht;

    int bpp = b->bpp;
    switch (b->comp) {
    case BMP_RGB:
        if (!(bpp == 1 || bpp == 2 || bpp == 4 || bpp == 8 || bpp == 16 || bpp == 24 || bpp == 32))
            return GP_DEC_BAD_DATA;
        break;
    case BMP_RLE8:
        if (bpp != 8)
            return GP_DEC_BAD_DATA;
        break;
    case BMP_RLE4:
        if (bpp != 4)
            return GP_DEC_BAD_DATA;
        break;
    case BMP_BITFIELDS:
    case BMP_ALPHABITFIELDS:
        if (bpp != 16 && bpp != 32)
            return GP_DEC_BAD_DATA;
        break;
    case BMP_JPEG:
    case BMP_PNG:
        return GP_DEC_UNSUPPORTED;
    default:
        return GP_DEC_BAD_DATA;
    }
    if ((b->comp == BMP_RLE8 || b->comp == BMP_RLE4) && (b->top_down || icon))
        return GP_DEC_BAD_DATA; /* RLE is bottom-up, and an icon's AND mask has no place in it */

    /* masks */
    size_t extra = 0;
    uint32_t m[4] = {0, 0, 0, 0};
    int bitfields = b->comp == BMP_BITFIELDS || b->comp == BMP_ALPHABITFIELDS;
    if (bitfields) {
        if (hs >= 52) {
            m[0] = rd32(h + 40), m[1] = rd32(h + 44), m[2] = rd32(h + 48);
            if (hs >= 56)
                m[3] = rd32(h + 52);
        } else { /* the masks follow the 40 byte header */
            size_t n = b->comp == BMP_ALPHABITFIELDS ? 16 : 12;
            if (hs != 40 || len < hs + n)
                return GP_DEC_BAD_DATA;
            m[0] = rd32(d + 40), m[1] = rd32(d + 44), m[2] = rd32(d + 48);
            if (n == 16)
                m[3] = rd32(d + 52);
            extra = n;
        }
        if (!m[0] && !m[1] && !m[2]) {
            if (bpp == 16)
                m[0] = 0xF800, m[1] = 0x07E0, m[2] = 0x001F;
            else
                m[0] = 0x00FF0000, m[1] = 0x0000FF00, m[2] = 0x000000FF;
        }
    } else if (bpp == 16) {
        m[0] = 0x7C00, m[1] = 0x03E0, m[2] = 0x001F; /* BI_RGB 16 bpp is 5-5-5 */
    } else if (bpp == 32) {
        m[0] = 0x00FF0000, m[1] = 0x0000FF00, m[2] = 0x000000FF;
        if (icon) /* an icon's 32 bpp BI_RGB bitmap carries real alpha in the fourth byte */
            m[3] = 0xFF000000u;
    }
    if (bpp == 16 || bpp == 32) {
        for (int i = 0; i < 4; i++)
            if (chan_init(&b->ch[i], m[i], bpp) < 0)
                return GP_DEC_BAD_DATA;
        b->has_alpha = m[3] != 0;
    }
    b->hdr_end = hs + extra;

    /* color table */
    size_t tbl = 0;
    if (bpp <= 8) {
        uint32_t used = hs == 12 ? 0 : rd32(h + 32);
        b->nmax = 1 << bpp;
        uint64_t n = used && used < (uint32_t)b->nmax ? used : (uint64_t)b->nmax;
        tbl = (size_t)(n * esz);
        if (b->hdr_end + tbl > len)
            return GP_DEC_BAD_DATA;
        for (int i = 0; i < b->nmax; i++)
            b->pal[i] = 0xFF000000u;
        const uint8_t *p = d + b->hdr_end;
        for (uint64_t i = 0; i < n; i++, p += esz)
            b->pal[i] = 0xFF000000u | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
    } else if (hs != 12) {
        /* a color table behind a true color image only optimizes palette devices: skip it */
        uint64_t n = rd32(h + 32);
        if (n > 256 * 256 * 16)
            return GP_DEC_BAD_DATA;
        tbl = (size_t)(n * 4);
        if (b->hdr_end + tbl > len)
            return GP_DEC_BAD_DATA;
    }
    b->implicit_off = b->hdr_end + tbl;

    /* what GDI+ reports */
    if (icon) {
        b->pixel_format = GP_PF_32BPP_ARGB;
    } else if (bpp <= 8) {
        b->pixel_format = bpp == 1 ? GP_PF_1BPP_INDEXED : bpp == 8 ? GP_PF_8BPP_INDEXED
                                                                    : GP_PF_4BPP_INDEXED;
    } else if (bpp == 24) {
        b->pixel_format = GP_PF_24BPP_RGB;
    } else if (bpp == 16 && m[0] == 0x7C00 && m[1] == 0x03E0 && m[2] == 0x001F &&
               (m[3] == 0 || m[3] == 0x8000)) {
        b->pixel_format = m[3] ? GP_PF_16BPP_ARGB1555 : GP_PF_16BPP_RGB555;
    } else if (bpp == 16 && m[0] == 0xF800 && m[1] == 0x07E0 && m[2] == 0x001F && m[3] == 0) {
        b->pixel_format = GP_PF_16BPP_RGB565;
    } else {
        b->pixel_format = b->has_alpha ? GP_PF_32BPP_ARGB : GP_PF_32BPP_RGB;
    }
    return GP_DEC_OK;
}

/* BI_RGB and the bitfield formats. bits/blen: the pixel data and what follows it. */
static int bmp_decode_rows(const bmp_hdr *b, const uint8_t *bits, size_t blen, int icon,
                           gp_decoded *o)
{
    int w = b->w, h = b->h, bpp = b->bpp;
    uint64_t rowbytes = ((uint64_t)w * (uint64_t)bpp + 7) / 8;
    uint64_t stride = (((uint64_t)w * (uint64_t)bpp + 31) / 32) * 4;
    /* the padding of the very last row may be missing */
    if (stride * (uint64_t)(h - 1) + rowbytes > blen)
        return GP_DEC_BAD_DATA;

    size_t npix = (size_t)w * (size_t)h;
    uint32_t *pix = calloc(npix, 4);
    uint8_t *ind = bpp <= 8 ? malloc(npix) : NULL;
    if (!pix || (bpp <= 8 && !ind)) {
        free(pix);
        free(ind);
        return GP_DEC_NO_MEMORY;
    }

    int std_rgb = bpp == 32 && b->ch[0].mask == 0x00FF0000 && b->ch[1].mask == 0x0000FF00 &&
                  b->ch[2].mask == 0x000000FF;
    uint32_t any_alpha = 0;
    for (int y = 0; y < h; y++) {
        const uint8_t *src = bits + (size_t)stride * (size_t)y;
        size_t oy = b->top_down ? (size_t)y : (size_t)(h - 1 - y);
        uint32_t *dst = pix + oy * (size_t)w;
        if (bpp <= 8) {
            uint8_t *di = ind + oy * (size_t)w;
            unsigned vmask = (1u << bpp) - 1;
            for (int x = 0; x < w; x++) {
                unsigned bit = (unsigned)x * (unsigned)bpp;
                unsigned v = (src[bit >> 3] >> (8 - bpp - (bit & 7))) & vmask;
                di[x] = (uint8_t)v;
                dst[x] = b->pal[v];
            }
        } else if (bpp == 24) {
            for (int x = 0; x < w; x++, src += 3)
                dst[x] = 0xFF000000u | (uint32_t)src[2] << 16 | (uint32_t)src[1] << 8 | src[0];
        } else if (bpp == 32 && std_rgb && (!b->has_alpha || b->ch[3].mask == 0xFF000000u)) {
            uint32_t am = b->has_alpha ? 0 : 0xFF000000u;
            for (int x = 0; x < w; x++, src += 4) {
                uint32_t v = rd32(src);
                dst[x] = v | am;
                any_alpha |= v >> 24;
            }
        } else {
            for (int x = 0; x < w; x++) {
                uint32_t v = bpp == 16 ? rd16(src + 2 * (size_t)x) : rd32(src + 4 * (size_t)x);
                uint32_t a = b->has_alpha ? chan_get(&b->ch[3], v) : 255;
                any_alpha |= a;
                dst[x] = a << 24 | chan_get(&b->ch[0], v) << 16 | chan_get(&b->ch[1], v) << 8 |
                         chan_get(&b->ch[2], v);
            }
        }
    }

    if (icon) {
        int use_alpha = b->has_alpha && any_alpha;
        if (b->has_alpha && !any_alpha)
            for (size_t i = 0; i < npix; i++)
                pix[i] |= 0xFF000000u;
        uint64_t mstride = (((uint64_t)w + 31) / 32) * 4, mrow = ((uint64_t)w + 7) / 8;
        uint64_t xor_size = stride * (uint64_t)h;
        if (!use_alpha && xor_size <= blen && mstride * (uint64_t)(h - 1) + mrow <= blen - xor_size) {
            const uint8_t *mk = bits + xor_size;
            for (int y = 0; y < h; y++) {
                const uint8_t *src = mk + (size_t)mstride * (size_t)y;
                uint32_t *dst = pix + (b->top_down ? (size_t)y : (size_t)(h - 1 - y)) * (size_t)w;
                for (int x = 0; x < w; x++)
                    if ((src[x >> 3] >> (7 - (x & 7))) & 1)
                        dst[x] &= 0x00FFFFFFu;
            }
        }
    }
    o->pixels = pix;
    o->indices = ind;
    return GP_DEC_OK;
}

/* BI_RLE8 and BI_RLE4, always bottom-up. Undefined pixels stay 0 (transparent), index 0. */
static int bmp_decode_rle(const bmp_hdr *b, const uint8_t *bits, size_t blen, gp_decoded *o)
{
    size_t w = (size_t)b->w, h = (size_t)b->h;
    int rle4 = b->comp == BMP_RLE4;
    uint32_t *pix = calloc(w * h, 4);
    uint8_t *ind = calloc(w * h, 1);
    if (!pix || !ind) {
        free(pix);
        free(ind);
        return GP_DEC_NO_MEMORY;
    }
    size_t pos = 0, x = 0, row = 0; /* row counts up from the bottom */

#define PUT(val)                                                         \
    do {                                                                 \
        if (x < w && row < h) {                                          \
            size_t o_ = (h - 1 - row) * w + x;                           \
            ind[o_] = (uint8_t)(val);                                    \
            pix[o_] = b->pal[val];                                       \
        }                                                                \
        x++;                                                             \
    } while (0)

    while (row < h && pos + 2 <= blen) {
        unsigned n = bits[pos], v = bits[pos + 1];
        pos += 2;
        if (n) { /* encoded run */
            for (unsigned i = 0; i < n; i++) {
                unsigned val = rle4 ? ((i & 1) ? v & 15 : v >> 4) : v;
                PUT(val);
            }
        } else if (v == 0) { /* end of line */
            x = 0;
            row++;
        } else if (v == 1) { /* end of bitmap */
            break;
        } else if (v == 2) { /* delta */
            if (pos + 2 > blen)
                break;
            x += bits[pos];
            row += bits[pos + 1];
            pos += 2;
        } else { /* absolute run of v pixels, padded to a 16 bit boundary */
            size_t nbytes = rle4 ? (v + 1) / 2 : v;
            if (pos + nbytes > blen)
                break;
            for (unsigned i = 0; i < v; i++) {
                unsigned val = rle4 ? ((i & 1) ? bits[pos + i / 2] & 15 : bits[pos + i / 2] >> 4)
                                    : bits[pos + i];
                PUT(val);
            }
            pos += nbytes + (nbytes & 1);
            if (pos > blen)
                pos = blen;
        }
    }
#undef PUT
    o->pixels = pix;
    o->indices = ind;
    return GP_DEC_OK;
}

/* dib: the BITMAPINFOHEADER (or core, V4, V5) of a file or a packed DIB. offbits: where the pixel
 * data starts relative to dib, or -1 for the implicit position. */
static int bmp_decode(const uint8_t *dib, size_t len, int64_t offbits, int icon, gp_decoded *out)
{
    memset(out, 0, sizeof *out);
    bmp_hdr *b = malloc(sizeof *b);
    if (!b)
        return GP_DEC_NO_MEMORY;
    int rc = bmp_parse(dib, len, icon, b);
    if (rc != GP_DEC_OK) {
        free(b);
        return rc;
    }
    size_t off = b->implicit_off;
    if (offbits >= 0 && (uint64_t)offbits >= b->hdr_end && (uint64_t)offbits <= len)
        off = (size_t)offbits;
    if (off > len) {
        free(b);
        return GP_DEC_BAD_DATA;
    }
    const uint8_t *bits = dib + off;
    size_t blen = len - off;

    if (b->comp == BMP_RLE8 || b->comp == BMP_RLE4)
        rc = bmp_decode_rle(b, bits, blen, out);
    else
        rc = bmp_decode_rows(b, bits, blen, icon, out);
    if (rc != GP_DEC_OK) {
        free(b);
        memset(out, 0, sizeof *out);
        return rc;
    }

    out->format = GP_IMG_BMP;
    out->width = b->w;
    out->height = b->h;
    out->pixel_format = b->pixel_format;
    out->dpi_x = b->dpi_x;
    out->dpi_y = b->dpi_y;
    out->frame_count = 1;
    if (b->bpp <= 8) {
        out->palette_count = b->nmax;
        memcpy(out->palette, b->pal, (size_t)b->nmax * sizeof b->pal[0]);
    } else {
        free(out->indices);
        out->indices = NULL;
    }
    free(b);
    return GP_DEC_OK;
}

int gp_decode_bmp(const uint8_t *data, size_t len, gp_decoded *out)
{
    memset(out, 0, sizeof *out);
    /* BITMAPFILEHEADER (14 bytes) plus at least the smallest info header */
    if (len < 14 + 12 || data[0] != 'B' || data[1] != 'M')
        return GP_DEC_BAD_DATA;
    uint32_t off = rd32(data + 10);
    /* bfOffBits counts from the start of the file, the DIB starts 14 bytes in */
    return bmp_decode(data + 14, len - 14, off >= 14 ? (int64_t)off - 14 : -1, 0, out);
}

int gp_decode_dib(const uint8_t *data, size_t len, int icon, gp_decoded *out)
{
    return bmp_decode(data, len, -1, icon, out);
}
