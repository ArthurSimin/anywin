/* GDI+ png decoder: PNG (RFC 2083, PNG 1.2 chunk rules) on top of a private inflate (RFC 1950 and
 * 1951), with no zlib and no libpng. Only the C standard library is used, so the file can be
 * compiled and tested natively on its own (see gdiplus_codec.h).
 *
 * What is decoded: all five color types (0 gray, 2 RGB, 3 palette, 4 gray+alpha, 6 RGBA), every
 * legal bit depth (1, 2, 4, 8, 16), the five scanline filters, Adam7 interlacing, PLTE, tRNS (palette
 * alpha, gray and RGB color keys) and pHYs. Every critical chunk and every ancillary chunk that is
 * used has its CRC-32 checked, and the zlib stream its Adler-32. Other ancillary chunks (gAMA,
 * iCCP, sRGB, bKGD, acTL/fcTL/fdAT of an animated PNG, ...) are skipped: GDI+ returns the stored
 * sample values without color management, and an APNG shows its default image. An unknown critical
 * chunk gives GP_DEC_UNSUPPORTED; anything corrupt or truncated gives GP_DEC_BAD_DATA.
 *
 * pixel_format follows what GDI+ on Windows reports for a PNG:
 *   palette 8 bit -> 8bppIndexed, palette 1 bit -> 1bppIndexed, palette 2 and 4 bit -> 4bppIndexed
 *   gray without alpha or tRNS (any depth) -> 8bppIndexed with a 256 entry gray ramp, indices = gray
 *   RGB 8 -> 24bppRGB, RGB 16 -> 48bppRGB, RGBA 16 -> 64bppARGB
 *   RGBA 8, gray+alpha and any image with tRNS (gray or RGB) -> 32bppARGB
 * Choices GDI+ may make differently (not verifiable here): 16-bit gray+alpha and 16-bit images with
 * a tRNS color key are reported as 32bppARGB, not 64bppARGB; a 1/2/4-bit gray image is reported as
 * 8bppIndexed with indices rescaled to 0..255 rather than as 1/4bppIndexed; the palette_count of a
 * palette image is the number of PLTE entries. A pixel whose index is beyond PLTE is opaque black.
 * 16-bit samples are reduced to 8 bit with libpng's rounding, (v * 255 + 32895) >> 16. */
#include "gdiplus_codec.h"
#include <stdlib.h>
#include <string.h>

/* Images above 2^28 pixels (1 GiB of ARGB) are refused so that no size computation can overflow. */
#define PNG_MAX_PIXELS ((uint64_t)1 << 28)

/* ---------------------------------------------------------------- checksums */

/* CRC-32 (ISO 3309, as PNG), a nibble table so that no table needs to be built at run time. */
static uint32_t png_crc32(const uint8_t *p, size_t n)
{
    static const uint32_t tab[16] = {
        0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
        0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C};
    uint32_t c = 0xFFFFFFFFu;
    while (n--) {
        c ^= *p++;
        c = (c >> 4) ^ tab[c & 15];
        c = (c >> 4) ^ tab[c & 15];
    }
    return ~c;
}

/* Adler-32 (RFC 1950); the modulo is taken once per 5552 bytes, the most that cannot overflow. */
static uint32_t png_adler32(const uint8_t *p, size_t n)
{
    uint32_t a = 1, b = 0;
    while (n) {
        size_t k = n < 5552 ? n : 5552;
        n -= k;
        while (k--) {
            a += *p++;
            b += a;
        }
        a %= 65521;
        b %= 65521;
    }
    return (b << 16) | a;
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static unsigned be16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }

/* ------------------------------------------------------------------ inflate */

#define FAST_BITS 10 /* codes up to this long are decoded with one table lookup */

/* A canonical Huffman code. fast[] is indexed by the next FAST_BITS stream bits (LSB first, so the
 * code is bit-reversed) and holds (symbol << 4) | length, 0 when the code is longer or invalid; the
 * rare long codes go through the count/symbol arrays, as in zlib's puff. */
typedef struct {
    uint16_t fast[1 << FAST_BITS];
    uint16_t count[16];
    uint16_t symbol[288];
} huff;

/* Builds the code from n code lengths. Over-subscribed sets are refused; incomplete ones are kept
 * (a code that was never assigned fails when it is actually met in the stream). */
static int huff_build(huff *h, const uint8_t *len, int n)
{
    uint16_t offs[16];
    unsigned next[16];
    int i, left = 1;
    memset(h->count, 0, sizeof h->count);
    memset(h->fast, 0, sizeof h->fast);
    for (i = 0; i < n; i++)
        h->count[len[i]]++;
    h->count[0] = 0; /* length 0 symbols are not in the code */
    for (i = 1; i < 16; i++) {
        left = (left << 1) - h->count[i];
        if (left < 0)
            return -1;
    }
    offs[1] = 0;
    next[1] = 0;
    for (i = 1; i < 15; i++) {
        offs[i + 1] = offs[i] + h->count[i];
        next[i + 1] = (next[i] + h->count[i]) << 1;
    }
    for (i = 0; i < n; i++) {
        unsigned l = len[i], code, rev = 0;
        if (!l)
            continue;
        h->symbol[offs[l]++] = (uint16_t)i;
        code = next[l]++;
        if (l <= FAST_BITS) {
            for (unsigned b = 0; b < l; b++)
                rev |= ((code >> b) & 1u) << (l - 1 - b);
            for (unsigned k = rev; k < (1u << FAST_BITS); k += 1u << l)
                h->fast[k] = (uint16_t)(i << 4 | l);
        }
    }
    return 0;
}

typedef struct {
    const uint8_t *in, *end;
    uint64_t bits;
    int nbits;
    uint8_t *out;
    size_t pos, cap;
    int err;
} inflater;

static void inf_refill(inflater *s)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if (s->end - s->in >= 8) {
        uint64_t v;
        memcpy(&v, s->in, 8);
        s->bits |= v << s->nbits;
        s->in += (63 - s->nbits) >> 3;
        s->nbits |= 56;
        return;
    }
#endif
    while (s->nbits <= 56 && s->in < s->end) {
        s->bits |= (uint64_t)*s->in++ << s->nbits;
        s->nbits += 8;
    }
}

/* n <= 16 bits, LSB first. Running out of input sets the sticky error flag. */
static unsigned inf_bits(inflater *s, int n)
{
    unsigned v;
    if (s->nbits < n) {
        inf_refill(s);
        if (s->nbits < n) {
            s->err = 1;
            return 0;
        }
    }
    v = (unsigned)(s->bits & ((1u << n) - 1));
    s->bits >>= n;
    s->nbits -= n;
    return v;
}

/* Next symbol, or -1 on a bad code or truncated input. */
static int inf_sym(inflater *s, const huff *h)
{
    int len, sym;
    unsigned e;
    if (s->nbits < 15)
        inf_refill(s);
    e = h->fast[s->bits & ((1u << FAST_BITS) - 1)];
    if (e) {
        len = e & 15;
        sym = e >> 4;
    } else {
        int code = 0, first = 0, index = 0;
        for (len = 1;; len++) {
            int cnt;
            if (len > 15)
                return -1;
            code |= (int)((s->bits >> (len - 1)) & 1);
            cnt = h->count[len];
            if (code - cnt < first) {
                sym = h->symbol[index + (code - first)];
                break;
            }
            index += cnt;
            first += cnt;
            first <<= 1;
            code <<= 1;
        }
    }
    if (len > s->nbits)
        return -1; /* the code ran into the zero padding past the end of the input */
    s->bits >>= len;
    s->nbits -= len;
    return sym;
}

static const uint16_t len_base[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                      31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t len_extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                      2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t dist_base[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,
                                       33,  49,  65,  97,  129, 193,  257,  385,  513,  769,
                                       1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const uint8_t dist_extra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                       6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

/* Decodes literal/length and distance symbols up to the end-of-block code. The output buffer has
 * the exact size the image needs, so output beyond it is an error rather than something to grow. */
static int inf_codes(inflater *s, const huff *lit, const huff *dist)
{
    for (;;) {
        int sym = inf_sym(s, lit);
        if (sym < 0)
            return -1;
        if (sym < 256) {
            if (s->pos >= s->cap)
                return -1;
            s->out[s->pos++] = (uint8_t)sym;
        } else if (sym == 256) {
            return 0;
        } else {
            size_t length, d;
            int ds;
            sym -= 257;
            if (sym >= 29)
                return -1;
            length = len_base[sym] + inf_bits(s, len_extra[sym]);
            ds = inf_sym(s, dist);
            if (ds < 0 || ds >= 30 || s->err)
                return -1;
            d = dist_base[ds] + inf_bits(s, dist_extra[ds]);
            if (s->err || d > s->pos || length > s->cap - s->pos)
                return -1;
            if (d >= length) {
                memcpy(s->out + s->pos, s->out + s->pos - d, length);
                s->pos += length;
            } else if (d == 1) {
                memset(s->out + s->pos, s->out[s->pos - 1], length);
                s->pos += length;
            } else {
                while (length--) {
                    s->out[s->pos] = s->out[s->pos - d];
                    s->pos++;
                }
            }
        }
    }
}

static int inf_stored(inflater *s)
{
    unsigned len, nlen;
    /* drop the bits up to a byte boundary and give the whole bytes still in the bit buffer back */
    s->bits = 0;
    s->in -= s->nbits >> 3;
    s->nbits = 0;
    if (s->end - s->in < 4)
        return -1;
    len = s->in[0] | s->in[1] << 8;
    nlen = s->in[2] | s->in[3] << 8;
    s->in += 4;
    if ((len ^ 0xFFFF) != nlen || (size_t)(s->end - s->in) < len || s->cap - s->pos < len)
        return -1;
    memcpy(s->out + s->pos, s->in, len);
    s->in += len;
    s->pos += len;
    return 0;
}

static int inf_dynamic(inflater *s, huff *lit, huff *dist)
{
    static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    uint8_t lens[286 + 30];
    huff cl;
    unsigned nlit = inf_bits(s, 5) + 257, ndist = inf_bits(s, 5) + 1, ncl = inf_bits(s, 4) + 4, i;
    if (s->err || nlit > 286 || ndist > 30)
        return -1;
    memset(lens, 0, 19);
    for (i = 0; i < ncl; i++)
        lens[order[i]] = (uint8_t)inf_bits(s, 3);
    if (s->err || huff_build(&cl, lens, 19))
        return -1;
    for (i = 0; i < nlit + ndist;) {
        int sym = inf_sym(s, &cl);
        unsigned rep, val = 0;
        if (sym < 0)
            return -1;
        if (sym < 16) {
            lens[i++] = (uint8_t)sym;
            continue;
        }
        if (sym == 16) {
            if (!i)
                return -1;
            val = lens[i - 1];
            rep = 3 + inf_bits(s, 2);
        } else if (sym == 17) {
            rep = 3 + inf_bits(s, 3);
        } else {
            rep = 11 + inf_bits(s, 7);
        }
        if (s->err || i + rep > nlit + ndist)
            return -1;
        while (rep--)
            lens[i++] = (uint8_t)val;
    }
    if (!lens[256]) /* a block without an end-of-block code can never end */
        return -1;
    if (huff_build(lit, lens, (int)nlit) || huff_build(dist, lens + nlit, (int)ndist))
        return -1;
    return inf_codes(s, lit, dist);
}

static int inf_fixed(inflater *s, huff *lit, huff *dist)
{
    uint8_t lens[288 + 30];
    int i;
    for (i = 0; i < 144; i++)
        lens[i] = 8;
    for (; i < 256; i++)
        lens[i] = 9;
    for (; i < 280; i++)
        lens[i] = 7;
    for (; i < 288; i++)
        lens[i] = 8;
    for (; i < 288 + 30; i++)
        lens[i] = 5;
    if (huff_build(lit, lens, 288) || huff_build(dist, lens + 288, 30))
        return -1;
    return inf_codes(s, lit, dist);
}

/* Inflates the zlib stream in[0..inlen) into out, which must come out exactly outcap bytes long.
 * 0 on success; -1 for a bad, truncated, too long or too short stream or a failed Adler-32. */
static int zlib_inflate(const uint8_t *in, size_t inlen, uint8_t *out, size_t outcap)
{
    inflater s;
    huff *lit, *dist;
    int last, rc = -1;
    if (inlen < 6 || (in[0] & 15) != 8 || (in[0] >> 4) > 7 || ((in[0] << 8) | in[1]) % 31 || (in[1] & 0x20))
        return -1; /* not deflate, window over 32K, bad header check or a preset dictionary */
    lit = malloc(sizeof *lit);
    dist = malloc(sizeof *dist);
    if (!lit || !dist)
        goto done;
    memset(&s, 0, sizeof s);
    s.in = in + 2;
    s.end = in + inlen;
    s.out = out;
    s.cap = outcap;
    do {
        unsigned type;
        last = (int)inf_bits(&s, 1);
        type = inf_bits(&s, 2);
        if (s.err)
            goto done;
        if (type == 0)
            rc = inf_stored(&s);
        else if (type == 1)
            rc = inf_fixed(&s, lit, dist);
        else if (type == 2)
            rc = inf_dynamic(&s, lit, dist);
        else
            rc = -1;
        if (rc || s.err) {
            rc = -1;
            goto done;
        }
    } while (!last);
    rc = -1;
    /* the Adler-32 follows on a byte boundary */
    s.in -= s.nbits >> 3;
    if (s.end - s.in < 4 || s.pos != outcap || be32(s.in) != png_adler32(out, outcap))
        goto done;
    rc = 0;
done:
    free(lit);
    free(dist);
    return rc;
}

/* ---------------------------------------------------------------------- PNG */

typedef struct {
    uint32_t w, h;
    int depth, ctype, interlace;
    int channels, bits_pp; /* samples per pixel, bits per pixel in the file */
    int has_key;           /* tRNS color key (gray, RGB) */
    unsigned key[3];
    int pal_n;
    uint32_t pal[256];
    int indexed_out; /* fill palette/indices (palette images and gray without alpha) */
} png_info;

static const uint8_t adam_x0[7] = {0, 4, 0, 2, 0, 1, 0}, adam_y0[7] = {0, 0, 4, 0, 2, 0, 1};
static const uint8_t adam_dx[7] = {8, 8, 4, 4, 2, 2, 1}, adam_dy[7] = {8, 8, 8, 4, 4, 2, 2};

/* Size of one pass (the whole image when not interlaced); false when the pass is empty. */
static int pass_size(const png_info *pi, int pass, uint32_t *pw, uint32_t *ph)
{
    if (!pi->interlace) {
        *pw = pi->w;
        *ph = pi->h;
        return 1;
    }
    if (pi->w <= adam_x0[pass] || pi->h <= adam_y0[pass])
        return 0;
    *pw = (pi->w - adam_x0[pass] + adam_dx[pass] - 1) / adam_dx[pass];
    *ph = (pi->h - adam_y0[pass] + adam_dy[pass] - 1) / adam_dy[pass];
    return 1;
}

static uint64_t row_bytes(const png_info *pi, uint32_t pw) { return ((uint64_t)pw * pi->bits_pp + 7) / 8; }

/* Undoes the scanline filter of one row in place. prev is the already unfiltered row above (a row
 * of zeros for the first row of a pass); bpp is the filter's byte distance to the left pixel. */
static int unfilter_row(uint8_t *row, const uint8_t *prev, size_t n, int ft, size_t bpp)
{
    size_t i;
    switch (ft) {
    case 0:
        break;
    case 1:
        for (i = bpp; i < n; i++)
            row[i] = (uint8_t)(row[i] + row[i - bpp]);
        break;
    case 2:
        for (i = 0; i < n; i++)
            row[i] = (uint8_t)(row[i] + prev[i]);
        break;
    case 3:
        for (i = 0; i < bpp && i < n; i++)
            row[i] = (uint8_t)(row[i] + (prev[i] >> 1));
        for (; i < n; i++)
            row[i] = (uint8_t)(row[i] + ((row[i - bpp] + prev[i]) >> 1));
        break;
    case 4:
        for (i = 0; i < bpp && i < n; i++)
            row[i] = (uint8_t)(row[i] + prev[i]); /* left and upper-left are 0: Paeth picks "up" */
        for (; i < n; i++) {
            int a = row[i - bpp], b = prev[i], c = prev[i - bpp];
            int p = a + b - c, pa = p > a ? p - a : a - p, pb = p > b ? p - b : b - p,
                pc = p > c ? p - c : c - p;
            int pr = (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
            row[i] = (uint8_t)(row[i] + pr);
        }
        break;
    default:
        return -1;
    }
    return 0;
}

static uint8_t to8(unsigned v16) { return (uint8_t)((v16 * 255u + 32895u) >> 16); }

/* Converts one unfiltered row of n pixels to ARGB (and palette indices when the output has them),
 * writing pixel i to dst[i * step]. */
static void convert_row(const png_info *pi, const uint8_t *r, uint32_t n, uint32_t *dst, uint8_t *idx, size_t step)
{
    uint32_t i;
    int d = pi->depth;
    switch (pi->ctype) {
    case 3: /* palette */
        for (i = 0; i < n; i++) {
            unsigned v;
            if (d == 8)
                v = r[i];
            else
                v = (r[(i * d) >> 3] >> (8 - d - ((i * d) & 7))) & ((1u << d) - 1);
            dst[i * step] = v < (unsigned)pi->pal_n ? pi->pal[v] : 0xFF000000u;
            idx[i * step] = (uint8_t)v;
        }
        break;
    case 0: /* gray */
        for (i = 0; i < n; i++) {
            unsigned v, g;
            if (d == 16) {
                v = be16(r + 2 * i);
                g = to8(v);
            } else if (d == 8) {
                v = g = r[i];
            } else {
                v = (r[(i * d) >> 3] >> (8 - d - ((i * d) & 7))) & ((1u << d) - 1);
                g = v * (255 / ((1u << d) - 1));
            }
            if (pi->has_key) {
                dst[i * step] = (v == pi->key[0] ? 0u : 0xFF000000u) | g * 0x010101u;
            } else {
                dst[i * step] = 0xFF000000u | g * 0x010101u;
                idx[i * step] = (uint8_t)g;
            }
        }
        break;
    case 4: /* gray + alpha */
        for (i = 0; i < n; i++) {
            unsigned g, a;
            if (d == 16) {
                g = to8(be16(r + 4 * i));
                a = to8(be16(r + 4 * i + 2));
            } else {
                g = r[2 * i];
                a = r[2 * i + 1];
            }
            dst[i * step] = a << 24 | g * 0x010101u;
        }
        break;
    case 2: /* RGB */
        for (i = 0; i < n; i++) {
            unsigned c[3];
            uint32_t a = 0xFF000000u;
            if (d == 16) {
                for (int k = 0; k < 3; k++)
                    c[k] = be16(r + 6 * i + 2 * k);
                if (pi->has_key && c[0] == pi->key[0] && c[1] == pi->key[1] && c[2] == pi->key[2])
                    a = 0;
                dst[i * step] = a | (uint32_t)to8(c[0]) << 16 | (uint32_t)to8(c[1]) << 8 | to8(c[2]);
            } else {
                for (int k = 0; k < 3; k++)
                    c[k] = r[3 * i + k];
                if (pi->has_key && c[0] == pi->key[0] && c[1] == pi->key[1] && c[2] == pi->key[2])
                    a = 0;
                dst[i * step] = a | c[0] << 16 | c[1] << 8 | c[2];
            }
        }
        break;
    default: /* 6: RGBA */
        for (i = 0; i < n; i++) {
            if (d == 16) {
                const uint8_t *p = r + 8 * i;
                dst[i * step] = (uint32_t)to8(be16(p + 6)) << 24 | (uint32_t)to8(be16(p)) << 16 |
                                (uint32_t)to8(be16(p + 2)) << 8 | to8(be16(p + 4));
            } else {
                const uint8_t *p = r + 4 * i;
                dst[i * step] = (uint32_t)p[3] << 24 | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
            }
        }
        break;
    }
}

/* Validates IHDR (13 bytes). */
static int parse_ihdr(const uint8_t *p, png_info *pi)
{
    static const uint8_t depths[7] = {0x1F, 0, 0x18, 0x0F, 0x18, 0, 0x18}; /* bit set = legal depth 1<<bit */
    uint32_t w = be32(p), h = be32(p + 4);
    int d = p[8], ct = p[9], bit;
    if (!w || !h || w > 0x7FFFFFFFu || h > 0x7FFFFFFFu || (uint64_t)w * h > PNG_MAX_PIXELS)
        return -1;
    if (ct > 6 || !depths[ct])
        return -1;
    for (bit = 0; bit < 5 && (1 << bit) != d; bit++)
        ;
    if (bit == 5 || !(depths[ct] & (1 << bit)))
        return -1;
    if (p[10] != 0 || p[11] != 0 || p[12] > 1)
        return -1; /* only deflate, only filter method 0, interlace none or Adam7 */
    memset(pi, 0, sizeof *pi);
    pi->w = w;
    pi->h = h;
    pi->depth = d;
    pi->ctype = ct;
    pi->interlace = p[12];
    pi->channels = ct == 0 || ct == 3 ? 1 : ct == 4 ? 2 : ct == 2 ? 3 : 4;
    pi->bits_pp = pi->channels * d;
    return 0;
}

int gp_decode_png(const uint8_t *data, size_t len, gp_decoded *out)
{
    png_info pi;
    const uint8_t *plte = NULL, *trns = NULL, *phys = NULL;
    size_t plte_len = 0, trns_len = 0, idat_first = 0, idat_total = 0, pos;
    int idat_chunks = 0, seen_iend = 0, seen_ihdr = 0, idat_open = 0;
    uint8_t *idat = NULL, *raw = NULL, *zero = NULL;
    uint64_t raw_size = 0;
    gp_decoded d;
    int rc = GP_DEC_BAD_DATA, pass, npass;

    memset(out, 0, sizeof *out);
    memset(&d, 0, sizeof d);
    memset(&pi, 0, sizeof pi);
    if (!data || len < 8 + 12 || memcmp(data, "\x89PNG\r\n\x1a\n", 8))
        return GP_DEC_BAD_DATA;

    /* first pass over the chunks: validate, CRC-check, remember where things are */
    for (pos = 8; pos + 12 <= len && !seen_iend;) {
        uint32_t clen = be32(data + pos);
        const uint8_t *type = data + pos + 4, *body = data + pos + 8;
        int critical, known = 1, isidat = 0;
        if (clen > 0x7FFFFFFFu || clen > len - pos - 12)
            return GP_DEC_BAD_DATA;
        for (int k = 0; k < 4; k++)
            if (!((type[k] | 0x20) >= 'a' && (type[k] | 0x20) <= 'z'))
                return GP_DEC_BAD_DATA;
        critical = !(type[0] & 0x20);
        if (!memcmp(type, "IHDR", 4) || !memcmp(type, "PLTE", 4) || !memcmp(type, "IDAT", 4) ||
            !memcmp(type, "IEND", 4) || !memcmp(type, "tRNS", 4) || !memcmp(type, "pHYs", 4)) {
            if (png_crc32(type, (size_t)clen + 4) != be32(body + clen)) {
                if (critical)
                    return GP_DEC_BAD_DATA;
                known = 0; /* a damaged ancillary chunk is ignored, as libpng does */
            }
        } else {
            if (critical)
                return GP_DEC_UNSUPPORTED;
            known = 0; /* ancillary and not needed: skipped without even a CRC */
        }
        if (!seen_ihdr && memcmp(type, "IHDR", 4))
            return GP_DEC_BAD_DATA;
        if (!memcmp(type, "IDAT", 4)) {
            isidat = 1;
            if (!idat_chunks) {
                idat_first = pos;
                idat_open = 1;
            } else if (!idat_open) {
                return GP_DEC_BAD_DATA; /* IDAT chunks must be consecutive */
            }
            idat_chunks++;
            if (idat_total + clen < idat_total)
                return GP_DEC_BAD_DATA;
            idat_total += clen;
        } else if (idat_chunks) {
            idat_open = 0;
        }
        if (known && !isidat) {
            if (!memcmp(type, "IHDR", 4)) {
                if (seen_ihdr || clen != 13 || parse_ihdr(body, &pi))
                    return GP_DEC_BAD_DATA;
                seen_ihdr = 1;
            } else if (!memcmp(type, "PLTE", 4)) {
                if (idat_chunks || plte || clen % 3 || clen == 0 || clen > 768)
                    return GP_DEC_BAD_DATA;
                if (pi.ctype == 0 || pi.ctype == 4) /* not allowed there, ignored */
                    plte = NULL;
                else {
                    plte = body;
                    plte_len = clen;
                }
            } else if (!memcmp(type, "tRNS", 4)) {
                if (!trns && !idat_chunks) {
                    trns = body;
                    trns_len = clen;
                }
            } else if (!memcmp(type, "pHYs", 4)) {
                if (!phys && clen == 9)
                    phys = body;
            } else if (!memcmp(type, "IEND", 4)) {
                seen_iend = 1;
            }
        }
        pos += 12 + (size_t)clen;
    }
    if (!seen_ihdr || !seen_iend || !idat_chunks)
        return GP_DEC_BAD_DATA;
    if (pi.ctype == 3 && !plte)
        return GP_DEC_BAD_DATA;

    /* palette, transparency */
    if (pi.ctype == 3) {
        int i;
        pi.pal_n = (int)(plte_len / 3);
        if (pi.pal_n > (1 << pi.depth))
            return GP_DEC_BAD_DATA;
        for (i = 0; i < pi.pal_n; i++)
            pi.pal[i] = 0xFF000000u | (uint32_t)plte[3 * i] << 16 | (uint32_t)plte[3 * i + 1] << 8 | plte[3 * i + 2];
        if (trns) {
            for (i = 0; i < pi.pal_n && (size_t)i < trns_len; i++) {
                pi.pal[i] = (pi.pal[i] & 0x00FFFFFFu) | (uint32_t)trns[i] << 24;
                if (trns[i] != 255)
                    d.palette_has_alpha = 1;
            }
        }
    } else if (trns && pi.ctype == 0 && trns_len == 2) {
        pi.has_key = 1;
        pi.key[0] = be16(trns) & ((1u << pi.depth) - 1);
        if (pi.depth == 16)
            pi.key[0] = be16(trns);
    } else if (trns && pi.ctype == 2 && trns_len == 6) {
        pi.has_key = 1;
        for (int k = 0; k < 3; k++)
            pi.key[k] = pi.depth == 16 ? be16(trns + 2 * k) : (be16(trns + 2 * k) & 0xFF);
    }
    pi.indexed_out = pi.ctype == 3 || (pi.ctype == 0 && !pi.has_key);

    /* pixel format, palette */
    switch (pi.ctype) {
    case 3:
        d.pixel_format = pi.depth == 8 ? GP_PF_8BPP_INDEXED : pi.depth == 1 ? GP_PF_1BPP_INDEXED : GP_PF_4BPP_INDEXED;
        break;
    case 0:
        d.pixel_format = pi.has_key ? GP_PF_32BPP_ARGB : GP_PF_8BPP_INDEXED;
        break;
    case 2:
        d.pixel_format = pi.has_key ? GP_PF_32BPP_ARGB : pi.depth == 16 ? GP_PF_48BPP_RGB : GP_PF_24BPP_RGB;
        break;
    case 4:
        d.pixel_format = GP_PF_32BPP_ARGB;
        break;
    default:
        d.pixel_format = pi.depth == 16 ? GP_PF_64BPP_ARGB : GP_PF_32BPP_ARGB;
        break;
    }
    if (pi.ctype == 3) {
        memcpy(d.palette, pi.pal, sizeof d.palette);
        d.palette_count = pi.pal_n;
    } else if (pi.indexed_out) {
        for (int i = 0; i < 256; i++)
            d.palette[i] = 0xFF000000u | (uint32_t)i * 0x010101u;
        d.palette_count = 256;
    }

    /* size of the filtered, decompressed data */
    npass = pi.interlace ? 7 : 1;
    for (pass = 0; pass < npass; pass++) {
        uint32_t pw, ph;
        if (pass_size(&pi, pass, &pw, &ph))
            raw_size += (row_bytes(&pi, pw) + 1) * ph;
    }
    /* deflate cannot expand more than about 1032 : 1, so a header that claims more is a lie that
     * would otherwise cost a huge allocation */
    if (raw_size > (uint64_t)idat_total * 1032 + 1032 || (size_t)raw_size != raw_size)
        return GP_DEC_BAD_DATA;

    /* the zlib stream: used in place when it is one chunk, else gathered */
    {
        const uint8_t *z;
        if (idat_chunks == 1) {
            z = data + idat_first + 8;
        } else {
            size_t o = 0;
            idat = malloc(idat_total);
            if (!idat)
                return GP_DEC_NO_MEMORY;
            for (pos = idat_first; o < idat_total;) {
                uint32_t clen = be32(data + pos);
                memcpy(idat + o, data + pos + 8, clen);
                o += clen;
                pos += 12 + (size_t)clen;
            }
            z = idat;
        }
        raw = malloc((size_t)raw_size);
        rc = GP_DEC_NO_MEMORY;
        if (!raw)
            goto fail;
        rc = GP_DEC_BAD_DATA;
        if (zlib_inflate(z, idat_total, raw, (size_t)raw_size))
            goto fail;
    }
    free(idat);
    idat = NULL;

    /* output */
    rc = GP_DEC_NO_MEMORY;
    d.format = GP_IMG_PNG;
    d.width = (int)pi.w;
    d.height = (int)pi.h;
    d.frame_count = 1;
    d.pixels = malloc((size_t)pi.w * pi.h * 4);
    if (pi.indexed_out)
        d.indices = malloc((size_t)pi.w * pi.h);
    zero = calloc((size_t)row_bytes(&pi, pi.w) + 1, 1);
    if (!d.pixels || (pi.indexed_out && !d.indices) || !zero)
        goto fail;
    rc = GP_DEC_BAD_DATA;

    {
        uint8_t *p = raw;
        size_t bpp = (size_t)(pi.bits_pp + 7) / 8;
        for (pass = 0; pass < npass; pass++) {
            uint32_t pw, ph, y;
            size_t rb;
            const uint8_t *prev = zero;
            if (!pass_size(&pi, pass, &pw, &ph))
                continue;
            rb = (size_t)row_bytes(&pi, pw);
            for (y = 0; y < ph; y++) {
                uint8_t *row = p + 1;
                size_t oy = pi.interlace ? adam_y0[pass] + (size_t)y * adam_dy[pass] : y;
                size_t ox = pi.interlace ? adam_x0[pass] : 0;
                size_t step = pi.interlace ? adam_dx[pass] : 1;
                if (unfilter_row(row, prev, rb, p[0], bpp))
                    goto fail;
                convert_row(&pi, row, pw, d.pixels + oy * pi.w + ox, d.indices ? d.indices + oy * pi.w + ox : NULL,
                            step);
                prev = row;
                p += rb + 1;
            }
        }
    }

    if (phys && phys[8] == 1) {
        d.dpi_x = be32(phys) * 0.0254;
        d.dpi_y = be32(phys + 4) * 0.0254;
    }
    free(raw);
    free(zero);
    *out = d;
    return GP_DEC_OK;

fail:
    free(idat);
    free(raw);
    free(zero);
    free(d.pixels);
    free(d.indices);
    return rc;
}
