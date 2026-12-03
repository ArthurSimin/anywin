/* GDI+ JPEG decoder: baseline, extended sequential (8-bit) and progressive Huffman JPEG, written
 * from the ITU T.81 description with the same arithmetic as libjpeg so the output matches it
 * closely: the accurate integer IDCT of jidctint.c, the triangle ("fancy") chroma upsampling of
 * jdsample.c and the fixed-point YCbCr conversion of jdcolor.c.
 *
 * What it handles: SOF0, SOF1 and SOF2; DHT, DQT (8 and 16 bit), DRI with RSTn; JFIF density,
 * Adobe APP14 colour transform, any other marker segment is skipped by its length (EXIF included);
 * 1 component (grayscale), 3 (YCbCr or RGB) and 4 (CMYK or YCCK); every sampling factor from 1 to 4
 * per component; image sizes that are not a multiple of the MCU.
 * What it rejects with GP_DEC_UNSUPPORTED: arithmetic coding (SOF9 and up, DAC), lossless and
 * hierarchical frames (SOF3, SOF5 to SOF7), 12-bit precision, two-component frames and a height
 * that is only given by a DNL marker.
 *
 * Damaged input never crashes and never reads out of bounds. Once the frame header and the start of
 * at least one scan have been read, a file that is cut short or whose entropy data is corrupt
 * yields the image decoded so far (a scan stops at the damage and resumes at the next restart
 * marker when there is one; undecoded blocks stay mid gray, and for a progressive file the
 * coefficients of the scans that did complete are used, so a truncated progressive file shows a
 * coarser picture). A damaged header, or damage before any scan started, gives GP_DEC_BAD_DATA.
 *
 * Output follows gdiplus_codec.h: ARGB with alpha 255, top-down. Grayscale is reported as
 * 8bppIndexed with a 256-entry gray palette. CMYK and YCCK are converted to RGB and reported as
 * 24bppRgb; Windows reports PixelFormat32bppCMYK for those, but every consumer of this decoder
 * works on RGB. The EXIF orientation is not applied (GDI+ does not apply it either). */
#include "gdiplus_codec.h"
#include <stdlib.h>
#include <string.h>

/* upper bound of width * height, so the ARGB output stays under 1 GiB */
#define JPEG_MAX_PIXELS ((uint64_t)1 << 28)

static const uint8_t zz[64] = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
    41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
    30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

/* ---- Huffman tables ---------------------------------------------------------------------- */

typedef struct {
    int valid;
    uint16_t fast[512];  /* (length << 8) | symbol for codes of up to 9 bits, 0 for longer ones */
    int32_t maxcode[17]; /* largest code of each length, -1 when there is none */
    int32_t valoff[17];  /* vals index of a code of that length = valoff[length] + code */
    uint8_t vals[256];
} huff;

/* Builds the canonical code of ITU T.81 Annex C. A set of lengths that does not fit in the code
 * space is a bad table. */
static int huff_build(huff *h, const uint8_t counts[16], const uint8_t *syms)
{
    int code = 0, k = 0, l;
    memset(h, 0, sizeof *h);
    for (l = 1; l <= 16; l++) {
        int c = counts[l - 1], i;
        h->valoff[l] = k - code;
        h->maxcode[l] = -1;
        if (c) {
            if (code + c > (1 << l))
                return -1;
            for (i = 0; i < c; i++) {
                h->vals[k + i] = syms[k + i];
                if (l <= 9) {
                    int first = (code + i) << (9 - l), n = 1 << (9 - l), j;
                    for (j = 0; j < n; j++)
                        h->fast[first + j] = (uint16_t)((l << 8) | syms[k + i]);
                }
            }
            h->maxcode[l] = code + c - 1;
        }
        code = (code + c) << 1;
        k += c;
    }
    h->valid = 1;
    return 0;
}

/* ---- bit reader over the entropy-coded segment -------------------------------------------- */

typedef struct {
    const uint8_t *p, *end;
    uint64_t buf; /* the next bits, most significant first */
    int cnt;      /* valid bits in buf */
    int padded;   /* how many of the lowest valid bits are padding added after the data ended */
    int eof;      /* a marker or the end of the data was reached: only padding follows */
    int starved;  /* bits of padding were consumed, or the data was found to be corrupt */
} bits;

static void bits_fill(bits *b)
{
    while (b->cnt <= 56) {
        unsigned c = 0;
        if (!b->eof) {
            if (b->p >= b->end) {
                b->eof = 1;
            } else if (*b->p == 0xFF) {
                /* FF 00 is a stuffed data byte, FF FF is fill, FF xx is a marker */
                const uint8_t *q = b->p + 1;
                while (q < b->end && *q == 0xFF)
                    q++;
                if (q >= b->end) {
                    b->eof = 1;
                } else if (*q == 0) {
                    c = 0xFF;
                    b->p = q + 1;
                } else {
                    b->eof = 1;
                    b->p = q - 1; /* leave the marker for the caller */
                }
            } else {
                c = *b->p++;
            }
        }
        if (b->eof)
            b->padded += 8;
        b->buf |= (uint64_t)c << (56 - b->cnt);
        b->cnt += 8;
    }
}

static inline void bits_drop(bits *b, int n)
{
    b->buf <<= n;
    b->cnt -= n;
    if (b->cnt < b->padded) {
        b->starved = 1;
        b->padded = b->cnt;
    }
}

static inline int bits_get(bits *b, int n) /* 0 <= n <= 16 */
{
    int v;
    if (!n)
        return 0;
    if (b->cnt < n)
        bits_fill(b);
    v = (int)(b->buf >> (64 - n));
    bits_drop(b, n);
    return v;
}

/* the EXTEND procedure: an n-bit value read as a signed magnitude */
static inline int bits_extend(bits *b, int n)
{
    int v = bits_get(b, n);
    if (v < (1 << (n - 1)))
        v -= (1 << n) - 1;
    return v;
}

static inline int huff_decode(bits *b, const huff *h)
{
    unsigned e;
    int l;
    if (b->cnt < 16)
        bits_fill(b);
    e = h->fast[b->buf >> 55];
    if (e) {
        bits_drop(b, (int)(e >> 8));
        return (int)(e & 255);
    }
    for (l = 10; l <= 16; l++) {
        int32_t code = (int32_t)(b->buf >> (64 - l));
        if (code <= h->maxcode[l]) {
            bits_drop(b, l);
            return h->vals[(h->valoff[l] + code) & 255];
        }
    }
    return -1;
}

/* ---- decoder state ------------------------------------------------------------------------ */

typedef struct {
    int id, h, v, tq;
    int bw, bh;     /* blocks per row / column of the plane, padded to whole MCUs */
    int cw, ch;     /* samples that belong to the image, ceil(size * sampling / max sampling) */
    int sbw, sbh;   /* blocks that cover cw x ch: a single-component scan is that big */
    uint8_t *plane; /* bw * 8 x bh * 8 decoded samples */
    size_t stride;
    int16_t *coef;  /* progressive only: bw * bh blocks of 64 coefficients, natural order */
    uint16_t q[64]; /* the quantisation table, natural order, latched at the component's first scan */
    int have_q;
    const huff *dc, *ac; /* tables of the scan being decoded */
    int pred;            /* DC predictor */
    int used;            /* claimed by a component of the current SOS */
} comp;

typedef struct {
    const uint8_t *data, *end;
    uint16_t qt[4][64];
    int qt_ok[4];
    huff dc[4], ac[4];
    int width, height, ncomp, progressive;
    int hmax, vmax, mcux, mcuy;
    comp c[4];
    int have_frame, scans, restart;
    int jfif, units, xd, yd;
    int adobe, transform;
    int crr[256], cbb[256], crg[256], cbg[256];
} jd;

typedef struct {
    bits b;
    int ss, se, al, ah;
    int mode; /* 0 sequential, 1 DC first, 2 DC refine, 3 AC first, 4 AC refine */
    int eobrun;
} scanst;

static inline int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static inline int16_t sat16(int v)
{
    return (int16_t)clampi(v, -32768, 32767);
}

static inline uint8_t clamp8(int v)
{
    return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

/* ---- inverse DCT (libjpeg's jidctint.c, 13 bit constants) --------------------------------- */

#define IDCT_CB 13
#define IDCT_P1 2
#define SHL(x, n) ((x) * ((int64_t)1 << (n)))
#define DESCALE(x, n) (((x) + ((int64_t)1 << ((n) - 1))) >> (n))

/* One 8-point pass; o receives the results scaled by 2^IDCT_CB (and the input scale). */
static inline void idct8(const int64_t *v, int64_t *o)
{
    int64_t z1, z2, z3, z4, z5, t0, t1, t2, t3, t10, t11, t12, t13;
    z2 = v[2];
    z3 = v[6];
    z1 = (z2 + z3) * 4433;
    t2 = z1 + z3 * -15137;
    t3 = z1 + z2 * 6270;
    t0 = SHL(v[0] + v[4], IDCT_CB);
    t1 = SHL(v[0] - v[4], IDCT_CB);
    t10 = t0 + t3;
    t13 = t0 - t3;
    t11 = t1 + t2;
    t12 = t1 - t2;
    t0 = v[7];
    t1 = v[5];
    t2 = v[3];
    t3 = v[1];
    z1 = t0 + t3;
    z2 = t1 + t2;
    z3 = t0 + t2;
    z4 = t1 + t3;
    z5 = (z3 + z4) * 9633;
    t0 *= 2446;
    t1 *= 16819;
    t2 *= 25172;
    t3 *= 12299;
    z1 *= -7373;
    z2 *= -20995;
    z3 *= -16069;
    z4 *= -3196;
    z3 += z5;
    z4 += z5;
    t0 += z1 + z3;
    t1 += z2 + z4;
    t2 += z2 + z3;
    t3 += z1 + z4;
    o[0] = t10 + t3;
    o[7] = t10 - t3;
    o[1] = t11 + t2;
    o[6] = t11 - t2;
    o[2] = t12 + t1;
    o[5] = t12 - t1;
    o[3] = t13 + t0;
    o[4] = t13 - t0;
}

/* Dequantises and transforms one block into 8x8 samples (level shift and clamping included).
 * 64-bit intermediates: the coefficients of a corrupt file can be as large as 2^31 after
 * dequantisation, which would overflow 32-bit arithmetic. */
static void idct_block(const int16_t *in, const uint16_t *q, uint8_t *out, size_t stride)
{
    int64_t ws[64], v[8], o[8], ac = 0;
    int c, r, k;
    for (k = 1; k < 64; k++)
        ac |= in[k];
    if (!ac) {
        /* DC only: every output sample is the same, and the full transform gives that value */
        int64_t x = DESCALE(SHL((int64_t)in[0] * q[0], IDCT_P1), IDCT_P1 + 3) + 128;
        uint8_t s = (uint8_t)(x < 0 ? 0 : x > 255 ? 255 : x);
        for (r = 0; r < 8; r++)
            memset(out + (size_t)r * stride, s, 8);
        return;
    }
    for (c = 0; c < 8; c++) {
        for (k = 0; k < 8; k++)
            v[k] = (int64_t)in[k * 8 + c] * q[k * 8 + c];
        idct8(v, o);
        for (k = 0; k < 8; k++)
            ws[k * 8 + c] = DESCALE(o[k], IDCT_CB - IDCT_P1);
    }
    for (r = 0; r < 8; r++) {
        idct8(ws + r * 8, o);
        for (k = 0; k < 8; k++) {
            int64_t x = DESCALE(o[k], IDCT_CB + IDCT_P1 + 3) + 128;
            out[(size_t)r * stride + k] = (uint8_t)(x < 0 ? 0 : x > 255 ? 255 : x);
        }
    }
}

/* ---- entropy decoding of one scan --------------------------------------------------------- */

static int seq_block(scanst *s, comp *c, int16_t *blk)
{
    int t = huff_decode(&s->b, c->dc), k;
    if (t < 0 || t > 15)
        return -1;
    c->pred = clampi(c->pred + (t ? bits_extend(&s->b, t) : 0), -32768, 32767);
    blk[0] = (int16_t)c->pred;
    for (k = 1; k < 64; k++) {
        int rs = huff_decode(&s->b, c->ac), r;
        if (rs < 0)
            return -1;
        r = rs >> 4;
        t = rs & 15;
        if (t) {
            k += r;
            if (k > 63)
                return -1;
            blk[zz[k]] = (int16_t)bits_extend(&s->b, t);
        } else if (r == 15) {
            k += 15;
        } else {
            break;
        }
    }
    return 0;
}

static int dc_first(scanst *s, comp *c, int16_t *blk)
{
    int t = huff_decode(&s->b, c->dc);
    if (t < 0 || t > 15)
        return -1;
    c->pred = clampi(c->pred + (t ? bits_extend(&s->b, t) : 0), -32768, 32767);
    blk[0] = sat16(c->pred * (1 << s->al));
    return 0;
}

static int dc_refine(scanst *s, int16_t *blk)
{
    if (bits_get(&s->b, 1))
        blk[0] = (int16_t)(blk[0] | (1 << s->al));
    return 0;
}

static int ac_first(scanst *s, comp *c, int16_t *blk)
{
    int k;
    if (s->eobrun > 0) {
        s->eobrun--;
        return 0;
    }
    for (k = s->ss; k <= s->se; k++) {
        int rs = huff_decode(&s->b, c->ac), r, t;
        if (rs < 0)
            return -1;
        r = rs >> 4;
        t = rs & 15;
        if (t) {
            k += r;
            if (k > s->se)
                return -1;
            blk[zz[k]] = sat16(bits_extend(&s->b, t) * (1 << s->al));
        } else if (r == 15) {
            k += 15;
        } else {
            s->eobrun = 1 << r;
            if (r)
                s->eobrun += bits_get(&s->b, r);
            s->eobrun--;
            break;
        }
    }
    return 0;
}

/* Adds the next bit of precision to an already nonzero coefficient (jdphuff.c). */
static void refine_one(bits *b, int16_t *cf, int p1)
{
    if (bits_get(b, 1) && !(*cf & p1))
        *cf = sat16(*cf >= 0 ? *cf + p1 : *cf - p1);
}

/* Refines the already nonzero coefficients of the band by one bit and places the new ones
 * (jdphuff.c decode_mcu_AC_refine). */
static int ac_refine(scanst *s, comp *c, int16_t *blk)
{
    int p1 = 1 << s->al, k = s->ss, se = s->se;
    if (s->eobrun == 0) {
        for (; k <= se; k++) {
            int rs = huff_decode(&s->b, c->ac), r, t, val = 0;
            if (rs < 0)
                return -1;
            r = rs >> 4;
            t = rs & 15;
            if (t) {
                if (t != 1)
                    return -1;
                val = bits_get(&s->b, 1) ? p1 : -p1;
            } else if (r != 15) {
                s->eobrun = 1 << r;
                if (r)
                    s->eobrun += bits_get(&s->b, r);
                break;
            }
            do {
                int16_t *cf = &blk[zz[k]];
                if (*cf)
                    refine_one(&s->b, cf, p1);
                else if (--r < 0)
                    break;
                k++;
            } while (k <= se);
            if (val && k <= se)
                blk[zz[k]] = (int16_t)val;
        }
    }
    if (s->eobrun > 0) {
        for (; k <= se; k++)
            if (blk[zz[k]])
                refine_one(&s->b, &blk[zz[k]], p1);
        s->eobrun--;
    }
    return 0;
}

/* The next marker at or after p (pointing at its 0xFF), or end. */
static const uint8_t *find_marker(const uint8_t *p, const uint8_t *end)
{
    while (p + 1 < end) {
        if (p[0] == 0xFF && p[1] != 0 && p[1] != 0xFF)
            return p;
        p++;
    }
    return end;
}

/* Between restart intervals: skips to the RSTn marker and restarts the bit reader after it.
 * Returns 0 when the next marker is something else (the scan is over there). */
static int restart_sync(scanst *s)
{
    const uint8_t *p = find_marker(s->b.p, s->b.end);
    s->b.p = p;
    if (p + 1 >= s->b.end || p[1] < 0xD0 || p[1] > 0xD7)
        return 0;
    s->b.p = p + 2;
    s->b.buf = 0;
    s->b.cnt = s->b.padded = s->b.eof = s->b.starved = 0;
    return 1;
}

/* Decodes the scan whose entropy data starts at p. Returns the position of the marker that ends
 * it. Damage stops the decoding of the current restart interval and the rest of it is skipped. */
static const uint8_t *decode_scan(jd *d, const uint8_t *p, comp **sc, int ns, int ss, int se, int ah,
                                  int al)
{
    scanst s;
    int mx, my, mcus_x, mcus_y, ri = d->restart, i;
    uint64_t idx = 0;
    memset(&s, 0, sizeof s);
    s.b.p = p;
    s.b.end = d->end;
    s.ss = ss;
    s.se = se;
    s.ah = ah;
    s.al = al;
    if (!d->progressive)
        s.mode = 0;
    else if (ss == 0)
        s.mode = ah == 0 ? 1 : 2;
    else
        s.mode = ah == 0 ? 3 : 4;
    for (i = 0; i < ns; i++)
        sc[i]->pred = 0;
    if (ns == 1) {
        mcus_x = sc[0]->sbw;
        mcus_y = sc[0]->sbh;
    } else {
        mcus_x = d->mcux;
        mcus_y = d->mcuy;
    }
    for (my = 0; my < mcus_y; my++) {
        for (mx = 0; mx < mcus_x; mx++, idx++) {
            if (ri && idx && idx % (uint64_t)ri == 0) {
                if (!restart_sync(&s))
                    goto done;
                s.eobrun = 0;
                for (i = 0; i < ns; i++)
                    sc[i]->pred = 0;
            }
            if (s.b.starved) {
                if (!ri)
                    goto done;
                continue;
            }
            for (i = 0; i < ns && !s.b.starved; i++) {
                comp *c = sc[i];
                int hh = ns == 1 ? 1 : c->h, vv = ns == 1 ? 1 : c->v, bx, by;
                for (by = 0; by < vv && !s.b.starved; by++) {
                    for (bx = 0; bx < hh; bx++) {
                        size_t col = (size_t)mx * hh + bx, row = (size_t)my * vv + by;
                        int rc;
                        if (s.mode == 0) {
                            int16_t blk[64];
                            memset(blk, 0, sizeof blk);
                            rc = seq_block(&s, c, blk);
                            idct_block(blk, c->q, c->plane + row * 8 * c->stride + col * 8, c->stride);
                        } else {
                            int16_t *blk = c->coef + (row * c->bw + col) * 64;
                            rc = s.mode == 1   ? dc_first(&s, c, blk)
                                 : s.mode == 2 ? dc_refine(&s, blk)
                                 : s.mode == 3 ? ac_first(&s, c, blk)
                                               : ac_refine(&s, c, blk);
                        }
                        if (rc < 0) {
                            s.b.starved = 1;
                            break;
                        }
                    }
                }
            }
        }
    }
done:
    return find_marker(s.b.p, d->end);
}

/* ---- output stage: upsampling and colour conversion --------------------------------------- */

/* libjpeg h2v1_fancy_upsample: n input samples (n > 2) give 2n */
static void up_h2v1(const uint8_t *in, int n, uint8_t *out)
{
    int i;
    out[0] = in[0];
    out[1] = (uint8_t)((in[0] * 3 + in[1] + 2) >> 2);
    for (i = 1; i < n - 1; i++) {
        int v = in[i] * 3;
        out[2 * i] = (uint8_t)((v + in[i - 1] + 1) >> 2);
        out[2 * i + 1] = (uint8_t)((v + in[i + 1] + 2) >> 2);
    }
    out[2 * n - 2] = (uint8_t)((in[n - 1] * 3 + in[n - 2] + 1) >> 2);
    out[2 * n - 1] = in[n - 1];
}

/* libjpeg h2v2_fancy_upsample for one output row: r0 is the nearer input row, r1 the farther */
static void up_h2v2(const uint8_t *r0, const uint8_t *r1, int n, uint8_t *out)
{
    int i, last, cur = r0[0] * 3 + r1[0], next = r0[1] * 3 + r1[1];
    out[0] = (uint8_t)((cur * 4 + 8) >> 4);
    out[1] = (uint8_t)((cur * 3 + next + 7) >> 4);
    last = cur;
    cur = next;
    for (i = 1; i < n - 1; i++) {
        next = r0[i + 1] * 3 + r1[i + 1];
        out[2 * i] = (uint8_t)((cur * 3 + last + 8) >> 4);
        out[2 * i + 1] = (uint8_t)((cur * 3 + next + 7) >> 4);
        last = cur;
        cur = next;
    }
    out[2 * n - 2] = (uint8_t)((cur * 3 + last + 8) >> 4);
    out[2 * n - 1] = (uint8_t)((cur * 4 + 7) >> 4);
}

/* One full-resolution row (width samples; dst has room for width + 16) of a component. The
 * triangle filters are used for the 2:1 ratios libjpeg filters (h2v1, h2v2, h1v2), the rest is
 * replicated, like libjpeg. Rows outside the component repeat its first or last row. */
static void comp_row(const jd *d, const comp *c, int y, uint8_t *dst)
{
    int W = d->width, hmax = d->hmax, vmax = d->vmax;
    if (c->h == hmax && c->v == vmax) {
        memcpy(dst, c->plane + (size_t)y * c->stride, (size_t)W);
    } else if (c->h * 2 == hmax && c->v == vmax && c->cw > 2) {
        up_h2v1(c->plane + (size_t)y * c->stride, c->cw, dst);
    } else if (c->h == hmax && c->v * 2 == vmax) {
        int r = y >> 1, r1 = (y & 1) ? r + 1 : r - 1, bias = (y & 1) ? 2 : 1, x;
        const uint8_t *a, *b;
        r1 = clampi(r1, 0, c->ch - 1);
        a = c->plane + (size_t)r * c->stride;
        b = c->plane + (size_t)r1 * c->stride;
        for (x = 0; x < W; x++)
            dst[x] = (uint8_t)((a[x] * 3 + b[x] + bias) >> 2);
    } else if (c->h * 2 == hmax && c->v * 2 == vmax && c->cw > 2) {
        int r = y >> 1, r1 = (y & 1) ? r + 1 : r - 1;
        r1 = clampi(r1, 0, c->ch - 1);
        up_h2v2(c->plane + (size_t)r * c->stride, c->plane + (size_t)r1 * c->stride, c->cw, dst);
    } else {
        /* replication; the source index is floor(x * h / hmax), stepped without a division */
        const uint8_t *row = c->plane + (size_t)((int64_t)y * c->v / vmax) * c->stride;
        int x, xs = 0, acc = 0;
        for (x = 0; x < W; x++) {
            dst[x] = row[xs];
            acc += c->h;
            if (acc >= hmax) {
                acc -= hmax;
                xs++;
            }
        }
    }
}

static void init_ycc_tables(jd *d)
{
    int i;
    for (i = 0; i < 256; i++) {
        int x = i - 128;
        d->crr[i] = (91881 * x + 32768) >> 16;
        d->cbb[i] = (116130 * x + 32768) >> 16;
        d->crg[i] = -46802 * x;
        d->cbg[i] = -22554 * x + 32768;
    }
}

static inline int div255(int x) /* rounded x / 255 for 0 <= x <= 65025 */
{
    x += 128;
    return (x + (x >> 8)) >> 8;
}

enum { CS_GRAY, CS_YCC, CS_RGB, CS_CMYK, CS_YCCK };

static int pick_colorspace(const jd *d)
{
    if (d->ncomp == 1)
        return CS_GRAY;
    if (d->ncomp == 3) {
        if (d->adobe)
            return d->transform == 0 ? CS_RGB : CS_YCC;
        if (d->jfif)
            return CS_YCC;
        if (d->c[0].id == 'R' && d->c[1].id == 'G' && d->c[2].id == 'B')
            return CS_RGB;
        return CS_YCC;
    }
    /* 4 components: Adobe says CMYK (0) or YCCK (2); without the marker libjpeg assumes CMYK */
    if (d->adobe && d->transform != 0)
        return CS_YCCK;
    return CS_CMYK;
}

static void convert_row(const jd *d, int cs, uint8_t *const *ln, uint32_t *out, int W)
{
    int x;
    switch (cs) {
    case CS_YCC:
        for (x = 0; x < W; x++) {
            int y = ln[0][x], cb = ln[1][x], cr = ln[2][x];
            out[x] = 0xFF000000u | (uint32_t)clamp8(y + d->crr[cr]) << 16 |
                     (uint32_t)clamp8(y + ((d->cbg[cb] + d->crg[cr]) >> 16)) << 8 |
                     clamp8(y + d->cbb[cb]);
        }
        break;
    case CS_RGB:
        for (x = 0; x < W; x++)
            out[x] = 0xFF000000u | (uint32_t)ln[0][x] << 16 | (uint32_t)ln[1][x] << 8 | ln[2][x];
        break;
    default: /* CS_CMYK, CS_YCCK */
        for (x = 0; x < W; x++) {
            int c, m, y, k = ln[3][x], r, g, b;
            if (cs == CS_YCCK) {
                /* libjpeg ycck_cmyk_convert: the YCC part gives RGB, the inks are 255 - RGB */
                int yy = ln[0][x], cb = ln[1][x], cr = ln[2][x];
                c = 255 - clamp8(yy + d->crr[cr]);
                m = 255 - clamp8(yy + ((d->cbg[cb] + d->crg[cr]) >> 16));
                y = 255 - clamp8(yy + d->cbb[cb]);
            } else {
                c = ln[0][x];
                m = ln[1][x];
                y = ln[2][x];
            }
            /* CMYK JPEGs are stored inverted (255 = no ink), whether or not an Adobe marker says
             * so: Photoshop, ImageMagick, browsers and libjpeg based tools all read them that way,
             * and the files without the marker are rare enough not to be worth a second rule. The
             * stored values already are "amount of light", so R = C * K / 255. */
            r = div255(c * k);
            g = div255(m * k);
            b = div255(y * k);
            out[x] = 0xFF000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
        }
        break;
    }
}

/* ---- frame set-up and marker parsing ------------------------------------------------------ */

static int alloc_planes(jd *d)
{
    int i;
    for (i = 0; i < d->ncomp; i++) {
        comp *c = &d->c[i];
        uint64_t stride = (uint64_t)c->bw * 8, rows = (uint64_t)c->bh * 8;
        uint64_t n = stride * rows, nc = (uint64_t)c->bw * c->bh * 64 * sizeof(int16_t);
        if (n > (uint64_t)SIZE_MAX / 2 || nc > (uint64_t)SIZE_MAX / 2)
            return GP_DEC_NO_MEMORY;
        c->stride = (size_t)stride;
        c->plane = malloc((size_t)n);
        if (!c->plane)
            return GP_DEC_NO_MEMORY;
        memset(c->plane, 128, (size_t)n); /* what an undecoded block looks like */
        if (d->progressive) {
            c->coef = calloc(1, (size_t)nc);
            if (!c->coef)
                return GP_DEC_NO_MEMORY;
        }
    }
    return 0;
}

static int parse_sof(jd *d, int m, const uint8_t *s, size_t n)
{
    int i;
    if (m == 0xC3 || (m >= 0xC5 && m <= 0xC7) || m >= 0xC9)
        return GP_DEC_UNSUPPORTED; /* lossless, hierarchical, arithmetic coded */
    if (d->have_frame || n < 6)
        return GP_DEC_BAD_DATA;
    if (s[0] == 12)
        return GP_DEC_UNSUPPORTED;
    if (s[0] != 8)
        return GP_DEC_BAD_DATA;
    d->height = s[1] << 8 | s[2];
    d->width = s[3] << 8 | s[4];
    d->ncomp = s[5];
    if (!d->width)
        return GP_DEC_BAD_DATA;
    if (!d->height)
        return GP_DEC_UNSUPPORTED; /* the height would come in a DNL marker after the first scan */
    if (d->ncomp == 2)
        return GP_DEC_UNSUPPORTED;
    if (d->ncomp != 1 && d->ncomp != 3 && d->ncomp != 4)
        return GP_DEC_BAD_DATA;
    if (n < 6 + (size_t)d->ncomp * 3)
        return GP_DEC_BAD_DATA;
    if ((uint64_t)d->width * (uint64_t)d->height > JPEG_MAX_PIXELS)
        return GP_DEC_UNSUPPORTED;
    d->progressive = m == 0xC2;
    d->hmax = d->vmax = 1;
    for (i = 0; i < d->ncomp; i++) {
        comp *c = &d->c[i];
        c->id = s[6 + i * 3];
        c->h = s[7 + i * 3] >> 4;
        c->v = s[7 + i * 3] & 15;
        c->tq = s[8 + i * 3];
        if (c->h < 1 || c->h > 4 || c->v < 1 || c->v > 4 || c->tq > 3)
            return GP_DEC_BAD_DATA;
        if (c->h > d->hmax)
            d->hmax = c->h;
        if (c->v > d->vmax)
            d->vmax = c->v;
    }
    d->mcux = (d->width + 8 * d->hmax - 1) / (8 * d->hmax);
    d->mcuy = (d->height + 8 * d->vmax - 1) / (8 * d->vmax);
    for (i = 0; i < d->ncomp; i++) {
        comp *c = &d->c[i];
        c->cw = (d->width * c->h + d->hmax - 1) / d->hmax;
        c->ch = (d->height * c->v + d->vmax - 1) / d->vmax;
        c->sbw = (c->cw + 7) / 8;
        c->sbh = (c->ch + 7) / 8;
        c->bw = d->mcux * c->h;
        c->bh = d->mcuy * c->v;
    }
    d->have_frame = 1;
    return 0;
}

static int parse_dqt(jd *d, const uint8_t *s, size_t n)
{
    while (n) {
        int pq = s[0] >> 4, tq = s[0] & 15, i;
        size_t need = 1 + (pq ? 128 : 64);
        if (pq > 1 || tq > 3 || n < need)
            return GP_DEC_BAD_DATA;
        for (i = 0; i < 64; i++)
            d->qt[tq][zz[i]] = pq ? (uint16_t)(s[1 + 2 * i] << 8 | s[2 + 2 * i]) : s[1 + i];
        d->qt_ok[tq] = 1;
        s += need;
        n -= need;
    }
    return 0;
}

static int parse_dht(jd *d, const uint8_t *s, size_t n)
{
    while (n) {
        int tc = s[0] >> 4, th = s[0] & 15, i, total = 0;
        if (tc > 1 || th > 3 || n < 17)
            return GP_DEC_BAD_DATA;
        for (i = 0; i < 16; i++)
            total += s[1 + i];
        if (total > 256 || n < 17 + (size_t)total)
            return GP_DEC_BAD_DATA;
        if (huff_build(tc ? &d->ac[th] : &d->dc[th], s + 1, s + 17) < 0)
            return GP_DEC_BAD_DATA;
        s += 17 + total;
        n -= 17 + total;
    }
    return 0;
}

/* Reads an SOS header at s, decodes the scan that follows and stores in *pp where it ended. */
static int parse_sos(jd *d, const uint8_t *s, size_t n, const uint8_t **pp)
{
    comp *sc[4];
    int ns, i, j, ss, se, ah, al, rc;
    if (!d->have_frame || n < 1)
        return GP_DEC_BAD_DATA;
    ns = s[0];
    if (ns < 1 || ns > d->ncomp || n < 1 + (size_t)ns * 2 + 3)
        return GP_DEC_BAD_DATA;
    for (i = 0; i < d->ncomp; i++)
        d->c[i].used = 0;
    for (i = 0; i < ns; i++) {
        int id = s[1 + 2 * i], td = s[2 + 2 * i] >> 4, ta = s[2 + 2 * i] & 15;
        comp *c = NULL;
        /* first not yet claimed component with that id, which copes with duplicate ids */
        for (j = 0; j < d->ncomp; j++)
            if (!d->c[j].used && d->c[j].id == id) {
                c = &d->c[j];
                break;
            }
        if (!c || td > 3 || ta > 3)
            return GP_DEC_BAD_DATA;
        c->used = 1;
        c->dc = &d->dc[td];
        c->ac = &d->ac[ta];
        sc[i] = c;
    }
    ss = s[1 + 2 * ns];
    se = s[2 + 2 * ns];
    ah = s[3 + 2 * ns] >> 4;
    al = s[3 + 2 * ns] & 15;
    if (d->progressive) {
        if (ss > se || se > 63 || al > 13 || ah > 13 || (ss == 0 && se != 0) || (ss > 0 && ns != 1) ||
            (ah && al != ah - 1))
            return GP_DEC_BAD_DATA;
        for (i = 0; i < ns; i++) {
            if (ss == 0 && ah == 0 && !sc[i]->dc->valid)
                return GP_DEC_BAD_DATA;
            if (ss > 0 && !sc[i]->ac->valid)
                return GP_DEC_BAD_DATA;
        }
    } else {
        ss = 0;
        se = 63;
        ah = al = 0;
        for (i = 0; i < ns; i++)
            if (!sc[i]->dc->valid || !sc[i]->ac->valid)
                return GP_DEC_BAD_DATA;
    }
    if (!d->c[0].plane && (rc = alloc_planes(d)) != 0)
        return rc;
    for (i = 0; i < ns; i++) {
        if (!sc[i]->have_q) {
            if (!d->qt_ok[sc[i]->tq])
                return GP_DEC_BAD_DATA;
            memcpy(sc[i]->q, d->qt[sc[i]->tq], sizeof sc[i]->q);
            sc[i]->have_q = 1;
        }
    }
    *pp = decode_scan(d, *pp, sc, ns, ss, se, ah, al);
    d->scans++;
    return 0;
}

static void free_jd(jd *d)
{
    int i;
    for (i = 0; i < 4; i++) {
        free(d->c[i].plane);
        free(d->c[i].coef);
    }
    free(d);
}

int gp_decode_jpeg(const uint8_t *data, size_t len, gp_decoded *out)
{
    jd *d;
    const uint8_t *p, *end;
    int rc, i, cs, y, W, H;
    uint8_t *lines, *ln[4], *idx = NULL;
    uint32_t *px;

    if (out)
        memset(out, 0, sizeof *out);
    if (!data || !out || len < 4 || data[0] != 0xFF || data[1] != 0xD8)
        return GP_DEC_BAD_DATA;
    d = calloc(1, sizeof *d);
    if (!d)
        return GP_DEC_NO_MEMORY;
    end = data + len;
    d->data = data;
    d->end = end;
    p = data + 2;

    for (;;) {
        int m;
        size_t sl;
        const uint8_t *s;
        while (p < end && *p != 0xFF)
            p++;
        while (p < end && *p == 0xFF)
            p++;
        if (p >= end)
            break; /* no EOI: the file is cut short */
        m = *p++;
        if (m == 0 || m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7))
            continue;
        if (m == 0xD9)
            break;
        if (end - p < 2)
            break;
        sl = (size_t)p[0] << 8 | p[1];
        if (sl < 2 || sl > (size_t)(end - p))
            break;
        s = p + 2;
        p += sl;
        sl -= 2;
        rc = 0;
        switch (m) {
        case 0xC0: case 0xC1: case 0xC2: case 0xC3: case 0xC5: case 0xC6: case 0xC7:
        case 0xC9: case 0xCA: case 0xCB: case 0xCD: case 0xCE: case 0xCF:
            rc = parse_sof(d, m, s, sl);
            break;
        case 0xCC: /* DAC: arithmetic coding conditioning */
            rc = GP_DEC_UNSUPPORTED;
            break;
        case 0xC4:
            rc = parse_dht(d, s, sl);
            break;
        case 0xDB:
            rc = parse_dqt(d, s, sl);
            break;
        case 0xDD:
            if (sl >= 2)
                d->restart = s[0] << 8 | s[1];
            else
                rc = GP_DEC_BAD_DATA;
            break;
        case 0xDC: /* DNL */
            rc = GP_DEC_UNSUPPORTED;
            break;
        case 0xDA:
            rc = parse_sos(d, s, sl, &p);
            break;
        case 0xE0:
            if (!d->jfif && sl >= 12 && !memcmp(s, "JFIF", 5)) {
                d->jfif = 1;
                d->units = s[7];
                d->xd = s[8] << 8 | s[9];
                d->yd = s[10] << 8 | s[11];
            }
            break;
        case 0xEE:
            if (sl >= 12 && !memcmp(s, "Adobe", 5)) {
                d->adobe = 1;
                d->transform = s[11];
            }
            break;
        default: /* APPn (EXIF, ICC, ...), COM and unknown segments are skipped by length */
            break;
        }
        if (rc < 0) {
            /* a damaged segment after decoded data keeps what was decoded, anything else fails */
            if (rc == GP_DEC_BAD_DATA && d->scans)
                break;
            free_jd(d);
            return rc;
        }
    }
    if (!d->have_frame || !d->scans) {
        free_jd(d);
        return GP_DEC_BAD_DATA;
    }

    /* the progressive coefficients are complete now (or as complete as the file got): transform */
    for (i = 0; i < d->ncomp; i++) {
        comp *c = &d->c[i];
        int bx, by;
        if (!c->have_q && d->qt_ok[c->tq]) {
            memcpy(c->q, d->qt[c->tq], sizeof c->q);
            c->have_q = 1;
        }
        if (!d->progressive || !c->have_q)
            continue;
        for (by = 0; by < c->sbh; by++)
            for (bx = 0; bx < c->sbw; bx++)
                idct_block(c->coef + ((size_t)by * c->bw + bx) * 64, c->q,
                           c->plane + (size_t)by * 8 * c->stride + (size_t)bx * 8, c->stride);
        free(c->coef);
        c->coef = NULL;
    }

    W = d->width;
    H = d->height;
    cs = pick_colorspace(d);
    init_ycc_tables(d);
    px = malloc((size_t)W * H * sizeof *px);
    lines = malloc((size_t)(W + 16) * 4);
    if (cs == CS_GRAY)
        idx = malloc((size_t)W * H);
    if (!px || !lines || (cs == CS_GRAY && !idx)) {
        free(px);
        free(lines);
        free(idx);
        free_jd(d);
        return GP_DEC_NO_MEMORY;
    }
    for (i = 0; i < 4; i++)
        ln[i] = lines + (size_t)i * (W + 16);
    for (y = 0; y < H; y++) {
        for (i = 0; i < d->ncomp; i++)
            comp_row(d, &d->c[i], y, ln[i]);
        if (cs == CS_GRAY) {
            int x;
            memcpy(idx + (size_t)y * W, ln[0], (size_t)W);
            for (x = 0; x < W; x++)
                px[(size_t)y * W + x] = 0xFF000000u | ln[0][x] * 0x010101u;
        } else {
            convert_row(d, cs, ln, px + (size_t)y * W, W);
        }
    }
    free(lines);

    out->format = GP_IMG_JPEG;
    out->width = W;
    out->height = H;
    out->pixels = px;
    out->frame_count = 1;
    if (cs == CS_GRAY) {
        out->pixel_format = GP_PF_8BPP_INDEXED;
        for (i = 0; i < 256; i++)
            out->palette[i] = 0xFF000000u | (uint32_t)i * 0x010101u;
        out->palette_count = 256;
        out->indices = idx;
    } else {
        out->pixel_format = GP_PF_24BPP_RGB;
    }
    /* JFIF density: units 1 is dots per inch, 2 dots per centimetre, 0 only an aspect ratio */
    if (d->jfif && (d->units == 1 || d->units == 2)) {
        double k = d->units == 2 ? 2.54 : 1.0;
        out->dpi_x = d->xd * k;
        out->dpi_y = d->yd * k;
    }
    free_jd(d);
    return GP_DEC_OK;
}
