/* Native unit test of runtime/gdiplus_gif.c (see tests/gdiplus_gif.sh, which builds it with ASan and
 * UBSan together with the other decoders, for their symbols only).
 *
 * usage: gdiplus_gif_unit MANIFEST
 *
 * The manifest is written by the shell script. Each line describes a fixture made with ImageMagick:
 *   still NAME file.gif ref.rgba PALETTE_COUNT HAS_ALPHA   one frame, magick's rgba as reference
 *   anim  NAME file.gif refprefix NFRAMES LOOP D0,D1,...   each refprefixN.rgba is a coalesced frame
 * Besides those, the test builds its own GIFs with a small encoder (below), which can make what
 * ImageMagick does not: an LZW stream that defers the clear code, frames outside the screen, an
 * unknown extension, a screen of 0 x 0. Their expected pixels come from a naive composer.
 *
 * Composition differences from ImageMagick that are intended (gdiplus_gif.c documents them):
 * the canvas starts transparent, not in the background color, so fixtures here always have a first
 * frame that covers the whole screen; disposal 2 clears to transparent, which is also what
 * ImageMagick's coalesce does inside a frame's rectangle. Pixels with alpha 0 compare equal
 * whatever their RGB. */
#include "gdiplus_codec.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;
static volatile unsigned long sink; /* keeps the touched output from being optimized away */

static void check(int cond, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#include <stdarg.h>
static void check(int cond, const char *fmt, ...)
{
    va_list ap;
    checks++;
    printf(cond ? "ok " : "FAIL ");
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    if (!cond)
        failures++;
}

static uint8_t *slurp(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    uint8_t *b;
    long sz;
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    b = malloc(sz ? (size_t)sz : 1);
    if (b && fread(b, 1, (size_t)sz, f) != (size_t)sz) {
        free(b);
        b = NULL;
    }
    fclose(f);
    *n = (size_t)sz;
    return b;
}

static uint32_t rng_state = 0x1234567u;
static uint32_t rnd(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

/* ---- comparing against magick's rgba (R G B A bytes, non-premultiplied) ---- */

/* returns -1 when equal, else the index of the first different pixel */
static long cmp_rgba(const uint32_t *px, const uint8_t *ref, size_t npx)
{
    for (size_t i = 0; i < npx; i++) {
        const uint8_t *q = ref + i * 4;
        uint32_t want = (uint32_t)q[3] << 24 | (uint32_t)q[0] << 16 | (uint32_t)q[1] << 8 | q[2];
        if ((px[i] >> 24) == 0 && q[3] == 0)
            continue;
        if (px[i] != want)
            return (long)i;
    }
    return -1;
}

/* a result that decoded must be internally consistent, whatever the input */
static int sane(const gp_decoded *d)
{
    if (d->format != GP_IMG_GIF || d->width <= 0 || d->height <= 0 || !d->pixels || !d->indices)
        return 0;
    if (d->pixel_format != GP_PF_8BPP_INDEXED || d->palette_count < 2 || d->palette_count > 256)
        return 0;
    if (d->frame_count < 1)
        return 0;
    if (d->frame_count == 1)
        return !d->frames && !d->delays;
    if (!d->frames || !d->delays || d->frames[0] != d->pixels)
        return 0;
    for (int i = 0; i < d->frame_count; i++)
        if (!d->frames[i])
            return 0;
    return 1;
}

/* touch every output byte so that ASan sees a short allocation */
static unsigned long touch(const gp_decoded *d)
{
    unsigned long h = 0;
    size_t n = (size_t)d->width * d->height;
    for (int f = 0; f < d->frame_count; f++) {
        const uint32_t *p = f ? d->frames[f] : d->pixels;
        for (size_t i = 0; i < n; i++)
            h += p[i];
    }
    for (size_t i = 0; i < n; i++)
        h += d->indices[i];
    return h;
}

/* truncations at a coarse step plus every length near the header, then random byte flips */
static void fuzz(const char *name, const uint8_t *data, size_t len)
{
    int bad = 0, n = 0;
    size_t step = len / 48 ? len / 48 : 1;
    for (size_t cut = 0; cut < len; cut += (cut < 40 ? 1 : step)) {
        gp_decoded d;
        int rc = gp_decode_gif(data, cut, &d);
        n++;
        if (rc == GP_DEC_OK) {
            if (!sane(&d))
                bad++;
            sink += touch(&d);
            gp_decoded_free(&d);
        }
    }
    check(!bad, "%s truncations (%d lengths)", name, n);
    uint8_t *m = malloc(len);
    bad = 0;
    for (int it = 0; it < 400; it++) {
        gp_decoded d;
        memcpy(m, data, len);
        int flips = 1 + (int)(rnd() % 3);
        for (int k = 0; k < flips; k++)
            m[rnd() % len] ^= (uint8_t)(1u << (rnd() % 8)) | (uint8_t)(rnd() % 3 == 0 ? rnd() : 0);
        int rc = gp_decode_gif(m, len, &d);
        if (rc == GP_DEC_OK) {
            if (!sane(&d))
                bad++;
            sink += touch(&d);
            gp_decoded_free(&d);
        } else if (rc != GP_DEC_BAD_DATA && rc != GP_DEC_NO_MEMORY && rc != GP_DEC_UNSUPPORTED)
            bad++;
    }
    check(!bad, "%s random byte flips (400 files)", name);
    free(m);
}

/* ---- a small GIF encoder, for the cases ImageMagick cannot make ---- */

typedef struct {
    uint8_t *b;
    size_t n, cap;
} buf;

static void put(buf *o, int c)
{
    if (o->n == o->cap) {
        o->cap = o->cap ? o->cap * 2 : 256;
        o->b = realloc(o->b, o->cap);
    }
    o->b[o->n++] = (uint8_t)c;
}
static void put16(buf *o, int v)
{
    put(o, v & 255);
    put(o, v >> 8);
}

typedef struct {
    int x, y, w, h;
    int interlace;
    int tidx;     /* -1: no transparent index */
    int disp;     /* 0..3 */
    int delay;
    int mc;       /* LZW minimum code size */
    int defer;    /* never emit a clear code when the table fills */
    int npal;     /* local table entries, 0: none */
    uint32_t pal[256]; /* 0xRRGGBB */
    const uint8_t *idx; /* w * h indices, top-down */
    int gce;      /* write a graphic control extension */
} tframe;

static int table_bits(int n)
{
    int b = 1;
    while ((1 << b) < n)
        b++;
    return b;
}

static void put_table(buf *o, const uint32_t *pal, int n)
{
    int sz = 1 << table_bits(n);
    for (int i = 0; i < sz; i++) {
        uint32_t c = i < n ? pal[i] : 0;
        put(o, c >> 16 & 255);
        put(o, c >> 8 & 255);
        put(o, c & 255);
    }
}

static void gb_header(buf *o, int sw, int sh, const uint32_t *gpal, int gn, int bg)
{
    memcpy(o->b = realloc(o->b, 16), "GIF89a", 6), o->n = 6, o->cap = 16;
    put16(o, sw);
    put16(o, sh);
    put(o, (gn ? 0x80 | 0x70 | (table_bits(gn) - 1) : 0x70));
    put(o, bg);
    put(o, 0);
    if (gn)
        put_table(o, gpal, gn);
}

static void gb_loop(buf *o, int loops, const char *id)
{
    put(o, 0x21);
    put(o, 0xFF);
    put(o, 11);
    for (int i = 0; i < 11; i++)
        put(o, id[i]);
    put(o, 3);
    put(o, 1);
    put16(o, loops);
    put(o, 0);
}

/* LZW: the bit stream is collected, then cut into sub-blocks */
typedef struct {
    buf bits;
    uint32_t acc;
    int nacc;
} bw;

static void bw_put(bw *w, int code, int width)
{
    w->acc |= (uint32_t)code << w->nacc;
    w->nacc += width;
    while (w->nacc >= 8) {
        put(&w->bits, w->acc & 255);
        w->acc >>= 8;
        w->nacc -= 8;
    }
}

static void lzw_encode(buf *o, const uint8_t *px, size_t n, int mc, int defer)
{
    int clear = 1 << mc, eoi = clear + 1, next, width;
    int16_t (*tab)[256] = malloc(4096 * sizeof *tab);
    bw w = {{0, 0, 0}, 0, 0};
    int cur = -1;

    next = eoi + 1;
    width = mc + 1;
    memset(tab, 0xFF, 4096 * sizeof *tab);
    bw_put(&w, clear, width);
    for (size_t i = 0; i < n; i++) {
        int p = px[i], k;
        if (cur < 0) {
            cur = p;
            continue;
        }
        k = tab[cur][p];
        if (k >= 0) {
            cur = k;
            continue;
        }
        bw_put(&w, cur, width);
        if (next < 4096) {
            tab[cur][p] = (int16_t)next++;
            if (next > (1 << width) && width < 12)
                width++;
        } else if (!defer) {
            bw_put(&w, clear, width);
            memset(tab, 0xFF, 4096 * sizeof *tab);
            next = eoi + 1;
            width = mc + 1;
        }
        cur = p;
    }
    if (cur >= 0) {
        bw_put(&w, cur, width);
        if (next < 4096) {
            next++;
            if (next > (1 << width) && width < 12)
                width++;
        }
    }
    bw_put(&w, eoi, width);
    if (w.nacc)
        bw_put(&w, 0, 8 - w.nacc);
    put(o, mc);
    for (size_t i = 0; i < w.bits.n; i += 255) {
        size_t c = w.bits.n - i < 255 ? w.bits.n - i : 255;
        put(o, (int)c);
        for (size_t k = 0; k < c; k++)
            put(o, w.bits.b[i + k]);
    }
    put(o, 0);
    free(w.bits.b);
    free(tab);
}

static void gb_frame(buf *o, const tframe *f)
{
    uint8_t *rows = malloc((size_t)f->w * f->h);
    if (f->gce) {
        put(o, 0x21);
        put(o, 0xF9);
        put(o, 4);
        put(o, f->disp << 2 | (f->tidx >= 0));
        put16(o, f->delay);
        put(o, f->tidx >= 0 ? f->tidx : 0);
        put(o, 0);
    }
    put(o, 0x2C);
    put16(o, f->x);
    put16(o, f->y);
    put16(o, f->w);
    put16(o, f->h);
    put(o, (f->npal ? 0x80 | (table_bits(f->npal) - 1) : 0) | (f->interlace ? 0x40 : 0));
    if (f->npal)
        put_table(o, f->pal, f->npal);
    if (f->interlace) {
        static const int st[4] = {0, 4, 2, 1}, sp[4] = {8, 8, 4, 2};
        int k = 0;
        for (int p = 0; p < 4; p++)
            for (int y = st[p]; y < f->h; y += sp[p])
                memcpy(rows + (size_t)k++ * f->w, f->idx + (size_t)y * f->w, f->w);
    } else {
        memcpy(rows, f->idx, (size_t)f->w * f->h);
    }
    lzw_encode(o, rows, (size_t)f->w * f->h, f->mc, f->defer);
    free(rows);
}

/* ---- naive reference composer for gb_* built files ---- */

static void compose(uint32_t **out, int sw, int sh, const uint32_t *gpal, int gn, const tframe *fr, int nf)
{
    uint32_t *cv = calloc((size_t)sw * sh, 4), *keep = calloc((size_t)sw * sh, 4);
    for (int i = 0; i < nf; i++) {
        const tframe *f = &fr[i];
        const uint32_t *pal = f->npal ? f->pal : gpal;
        (void)gn;
        if (i) {
            const tframe *p = &fr[i - 1];
            for (int y = p->y; y < p->y + p->h; y++)
                for (int x = p->x; x < p->x + p->w; x++)
                    if (x < sw && y < sh) {
                        if (p->disp == 2)
                            cv[y * sw + x] = 0;
                        else if (p->disp == 3)
                            cv[y * sw + x] = keep[y * sw + x];
                    }
        }
        memcpy(keep, cv, (size_t)sw * sh * 4);
        for (int y = 0; y < f->h; y++)
            for (int x = 0; x < f->w; x++) {
                int v = f->idx[y * f->w + x], cx = f->x + x, cy = f->y + y;
                if (cx < sw && cy < sh && v != f->tidx)
                    cv[cy * sw + cx] = 0xFF000000u | pal[v];
            }
        out[i] = malloc((size_t)sw * sh * 4);
        memcpy(out[i], cv, (size_t)sw * sh * 4);
    }
    free(cv);
    free(keep);
}

static void random_palette(uint32_t *pal, int n)
{
    for (int i = 0; i < n; i++)
        pal[i] = rnd() & 0xFFFFFF;
}

/* decode a built file and compare every frame with the composer's */
static int decode_and_compare(const char *name, const buf *o, int sw, int sh, const uint32_t *gpal, int gn,
                              const tframe *fr, int nf)
{
    gp_decoded d;
    uint32_t **want = calloc(nf, sizeof *want);
    int ok = 1;
    int rc = gp_decode_gif(o->b, o->n, &d);
    if (rc != GP_DEC_OK) {
        check(0, "%s decodes (rc %d)", name, rc);
        free(want);
        return 0;
    }
    compose(want, sw, sh, gpal, gn, fr, nf);
    if (d.width != sw || d.height != sh || d.frame_count != nf || !sane(&d)) {
        check(0, "%s geometry %dx%d frames %d (want %dx%d, %d)", name, d.width, d.height, d.frame_count, sw, sh, nf);
        ok = 0;
    } else {
        for (int i = 0; i < nf && ok; i++) {
            const uint32_t *got = i ? d.frames[i] : d.pixels;
            if (memcmp(got, want[i], (size_t)sw * sh * 4)) {
                size_t k = 0;
                while (got[k] == want[i][k])
                    k++;
                check(0, "%s frame %d pixel %zu: %08x want %08x", name, i, k, got[k], want[i][k]);
                ok = 0;
            }
            if (nf > 1 && d.delays[i] != fr[i].delay) {
                check(0, "%s delay %d: %d want %d", name, i, d.delays[i], fr[i].delay);
                ok = 0;
            }
        }
    }
    if (ok)
        check(1, "%s: %d frame(s) %dx%d match the reference composition", name, nf, sw, sh);
    gp_decoded_free(&d);
    for (int i = 0; i < nf; i++)
        free(want[i]);
    free(want);
    return ok;
}

static uint8_t *random_indices(int n, int range)
{
    uint8_t *p = malloc(n);
    for (int i = 0; i < n; i++)
        p[i] = (uint8_t)(rnd() % range);
    return p;
}

/* ---- tests on built files ---- */

static void test_code_sizes(void)
{
    /* every minimum code size, with and without deferred clear, enough data to fill the table */
    for (int mc = 2; mc <= 8; mc++)
        for (int defer = 0; defer < 2; defer++) {
            int w = 90, h = 70, ncol = 1 << mc;
            uint32_t pal[256];
            tframe f;
            buf o = {0, 0, 0};
            char name[64];
            random_palette(pal, ncol);
            memset(&f, 0, sizeof f);
            f.w = w;
            f.h = h;
            f.tidx = -1;
            f.mc = mc;
            f.defer = defer;
            f.idx = random_indices(w * h, ncol);
            gb_header(&o, w, h, pal, ncol, 0);
            gb_frame(&o, &f);
            put(&o, 0x3B);
            snprintf(name, sizeof name, "lzw min code size %d%s", mc, defer ? ", clear deferred" : "");
            decode_and_compare(name, &o, w, h, pal, ncol, &f, 1);
            if (mc == 8 && defer) {
                gp_decoded d;
                gp_decode_gif(o.b, o.n, &d);
                check(d.palette_count == 256 && !memcmp(d.indices, f.idx, (size_t)w * h), "indices of frame 0 are the file's");
                gp_decoded_free(&d);
                fuzz("lzw 8 bit deferred", o.b, o.n);
            }
            free((void *)f.idx);
            free(o.b);
        }
}

static void test_kwkwk_and_runs(void)
{
    /* long runs make every code the KwKwK case */
    uint8_t px[3000];
    uint32_t pal[4] = {0x000000, 0xFF0000, 0x00FF00, 0x0000FF};
    tframe f;
    buf o = {0, 0, 0};
    for (int i = 0; i < 3000; i++)
        px[i] = i < 1500 ? 1 : (i < 2000 ? 2 : (i % 7 ? 3 : 0));
    memset(&f, 0, sizeof f);
    f.w = 60;
    f.h = 50;
    f.tidx = -1;
    f.mc = 2;
    f.idx = px;
    gb_header(&o, 60, 50, pal, 4, 0);
    gb_frame(&o, &f);
    put(&o, 0x3B);
    decode_and_compare("lzw runs (KwKwK)", &o, 60, 50, pal, 4, &f, 1);
    free(o.b);
}

static void test_interlace_sizes(void)
{
    int bad = 0;
    for (int h = 1; h <= 20; h++)
        for (int w = 1; w <= 5; w += 2) {
            uint32_t pal[256];
            tframe f;
            buf o = {0, 0, 0};
            gp_decoded d;
            random_palette(pal, 256);
            memset(&f, 0, sizeof f);
            f.w = w;
            f.h = h;
            f.tidx = -1;
            f.mc = 8;
            f.interlace = 1;
            f.idx = random_indices(w * h, 256);
            gb_header(&o, w, h, pal, 256, 0);
            gb_frame(&o, &f);
            put(&o, 0x3B);
            if (gp_decode_gif(o.b, o.n, &d) != GP_DEC_OK || memcmp(d.indices, f.idx, (size_t)w * h))
                bad++;
            else
                gp_decoded_free(&d);
            free((void *)f.idx);
            free(o.b);
        }
    check(!bad, "interlaced images of every height 1..20 keep their rows");
}

static void test_random_animations(void)
{
    int bad = 0;
    for (int it = 0; it < 60; it++) {
        int sw = 1 + rnd() % 40, sh = 1 + rnd() % 40, nf = 1 + rnd() % 6;
        int gn = rnd() % 4 ? 2 << (rnd() % 8) : 0;
        uint32_t gpal[256];
        tframe fr[6];
        buf o = {0, 0, 0};
        char name[64];
        random_palette(gpal, 256);
        gb_header(&o, sw, sh, gpal, gn, gn ? (int)(rnd() % gn) : 0);
        if (it & 1)
            gb_loop(&o, 5, "NETSCAPE2.0");
        for (int i = 0; i < nf; i++) {
            tframe *f = &fr[i];
            int maxc;
            memset(f, 0, sizeof *f);
            f->npal = (!gn || rnd() % 3 == 0) ? 2 << (rnd() % 8) : 0;
            maxc = f->npal ? f->npal : gn;
            random_palette(f->pal, 256);
            /* the first frame covers the screen (the canvas starts transparent, see the header) */
            f->w = i ? 1 + (int)(rnd() % (sw + 8)) : sw;
            f->h = i ? 1 + (int)(rnd() % (sh + 8)) : sh;
            f->x = i ? (int)(rnd() % (sw + 10)) : 0;
            f->y = i ? (int)(rnd() % (sh + 10)) : 0;
            f->tidx = rnd() % 2 ? (int)(rnd() % maxc) : -1;
            f->disp = (int)(rnd() % 4);
            f->delay = (int)(rnd() % 500);
            f->gce = 1;
            f->mc = table_bits(maxc) < 2 ? 2 : table_bits(maxc);
            f->interlace = (int)(rnd() % 2);
            f->defer = (int)(rnd() % 2);
            f->idx = random_indices(f->w * f->h, maxc);
            gb_frame(&o, f);
        }
        put(&o, 0x3B);
        snprintf(name, sizeof name, "random animation %d", it);
        {
            /* only print the failures of the 60 random cases, one summary line for the rest */
            gp_decoded d;
            uint32_t **want = calloc(nf, sizeof *want);
            int good = gp_decode_gif(o.b, o.n, &d) == GP_DEC_OK;
            if (good) {
                compose(want, sw, sh, gpal, gn, fr, nf);
                good = d.width == sw && d.height == sh && d.frame_count == nf && sane(&d);
                for (int i = 0; good && i < nf; i++) {
                    const uint32_t *got = i ? d.frames[i] : d.pixels;
                    good = !memcmp(got, want[i], (size_t)sw * sh * 4);
                    if (nf > 1 && good)
                        good = d.delays[i] == fr[i].delay;
                }
                if (good && nf > 1 && (it & 1))
                    good = d.loop_count == 5;
                gp_decoded_free(&d);
                for (int i = 0; i < nf; i++)
                    free(want[i]);
            }
            free(want);
            if (!good) {
                bad++;
                printf("  random animation %d differs (%dx%d, %d frames, global %d)\n", it, sw, sh, nf, gn);
            }
        }
        if (it < 3)
            fuzz(name, o.b, o.n);
        for (int i = 0; i < nf; i++)
            free((void *)fr[i].idx);
        free(o.b);
    }
    check(!bad, "60 random animations (clipped, offset, local tables, all disposals, transparency) compose like the naive reference");
}

static void test_structure(void)
{
    uint32_t pal[4] = {0x102030, 0x405060, 0x708090, 0xA0B0C0};
    uint32_t pal2[2] = {0xFF0000, 0x00FF00};
    uint8_t px[4] = {0, 1, 2, 3}, px2[4] = {1, 0, 0, 1};
    tframe f;
    buf o = {0, 0, 0};
    gp_decoded d;

    /* screen 0 x 0 takes the first frame's size; the palette is that of the frame, with the
     * transparent entry at alpha 0; a local table wins over the global one for frame 0 */
    memset(&f, 0, sizeof f);
    f.w = 2;
    f.h = 2;
    f.mc = 2;
    f.tidx = 1;
    f.gce = 1;
    f.idx = px2;
    f.npal = 2;
    memcpy(f.pal, pal2, sizeof pal2);
    gb_header(&o, 0, 0, pal, 4, 3);
    gb_frame(&o, &f);
    put(&o, 0x3B);
    check(gp_decode_gif(o.b, o.n, &d) == GP_DEC_OK && d.width == 2 && d.height == 2 && d.frame_count == 1,
          "screen 0 x 0 takes the size of the first frame");
    check(d.palette_count == 2 && d.palette[0] == 0xFFFF0000u && d.palette[1] == 0x0000FF00u && d.palette_has_alpha,
          "palette of frame 0 (local table), transparent entry alpha 0");
    check(d.pixels[0] == 0 && d.pixels[1] == 0xFFFF0000u && d.indices[0] == 1 && d.indices[1] == 0,
          "transparent index leaves the canvas transparent, indices kept");
    check(d.pixel_format == GP_PF_8BPP_INDEXED && d.format == GP_IMG_GIF && d.dpi_x == 0 && d.dpi_y == 0 &&
              !d.frames && !d.delays,
          "8bppIndexed GIF, no dpi, no frames[] for one frame");
    gp_decoded_free(&d);
    free(o.b);
    o.b = NULL;
    o.n = o.cap = 0;

    /* a frame smaller than the screen without transparency: pixels transparent outside it,
     * indices hold the background index there; unknown extensions are skipped; ANIMEXTS1.0 */
    memset(&f, 0, sizeof f);
    f.x = 1;
    f.y = 1;
    f.w = 2;
    f.h = 2;
    f.mc = 2;
    f.tidx = -1;
    f.idx = px;
    gb_header(&o, 4, 3, pal, 4, 2);
    gb_loop(&o, 9, "ANIMEXTS1.0");
    put(&o, 0x21), put(&o, 0xFE), put(&o, 3), put(&o, 'a'), put(&o, 'b'), put(&o, 'c'), put(&o, 2), put(&o, 'd'), put(&o, 'e'), put(&o, 0);
    put(&o, 0x21), put(&o, 0x01), put(&o, 12);
    for (int i = 0; i < 12; i++)
        put(&o, i);
    put(&o, 1), put(&o, 'x'), put(&o, 0);
    gb_frame(&o, &f);
    put(&o, 0x3B);
    check(gp_decode_gif(o.b, o.n, &d) == GP_DEC_OK && d.width == 4 && d.height == 3, "unknown extensions are skipped");
    check(d.loop_count == 9, "ANIMEXTS1.0 loop count");
    check(d.pixels[0] == 0 && d.pixels[5] == 0xFF102030u && d.pixels[6] == 0xFF405060u && d.pixels[9] == 0xFF708090u,
          "frame placed at its offset, rest of the screen transparent");
    check(d.indices[0] == 2 && d.indices[5] == 0 && d.indices[10] == 3 && d.palette_count == 4 && !d.palette_has_alpha,
          "indices outside the frame hold the background index");
    gp_decoded_free(&d);
    fuzz("structure", o.b, o.n);
    free(o.b);
    o.b = NULL;
    o.n = o.cap = 0;

    /* two frames and no loop extension: the animation plays once */
    gb_header(&o, 4, 3, pal, 4, 2);
    gb_frame(&o, &f);
    gb_frame(&o, &f);
    put(&o, 0x3B);
    check(gp_decode_gif(o.b, o.n, &d) == GP_DEC_OK && d.frame_count == 2 && d.loop_count == -1,
          "no loop extension: loop_count -1 (play once)");
    gp_decoded_free(&d);
    free(o.b);
}

/* three solid frames built by hand to check what comes back from damaged files */
static void test_damage(void)
{
    uint32_t pal[4] = {0x000000, 0xFF0000, 0x00FF00, 0x0000FF};
    uint8_t *px[3];
    tframe f[3];
    buf o = {0, 0, 0};
    size_t end[4]; /* file length after the header and after each frame */
    gp_decoded d;
    gb_header(&o, 16, 16, pal, 4, 0);
    end[0] = o.n;
    for (int i = 0; i < 3; i++) {
        memset(&f[i], 0, sizeof f[i]);
        px[i] = random_indices(256, 4);
        f[i].w = f[i].h = 16;
        f[i].mc = 2;
        f[i].tidx = -1;
        f[i].gce = 1;
        f[i].delay = 10 * (i + 1);
        f[i].idx = px[i];
        gb_frame(&o, &f[i]);
        end[i + 1] = o.n;
    }
    put(&o, 0x3B);
    check(gp_decode_gif(o.b, o.n, &d) == GP_DEC_OK && d.frame_count == 3 && d.delays[2] == 30, "three frames, delays 10 20 30");
    gp_decoded_free(&d);
    check(gp_decode_gif(o.b, end[3], &d) == GP_DEC_OK && d.frame_count == 3, "no trailer: all three frames kept");
    gp_decoded_free(&d);
    check(gp_decode_gif(o.b, end[3] - 1, &d) == GP_DEC_OK && d.frame_count == 3,
          "last frame complete but its block terminator is missing: frame kept");
    gp_decoded_free(&d);
    check(gp_decode_gif(o.b, (end[2] + end[3]) / 2, &d) == GP_DEC_OK && d.frame_count == 2,
          "cut inside the third frame: the two complete frames are returned");
    gp_decoded_free(&d);
    check(gp_decode_gif(o.b, end[1] - 3, &d) == GP_DEC_BAD_DATA, "cut inside the first frame: bad data");
    check(gp_decode_gif(o.b, end[0], &d) == GP_DEC_BAD_DATA, "header only: bad data");
    check(gp_decode_gif(o.b, 5, &d) == GP_DEC_BAD_DATA && gp_decode_gif(o.b, 0, &d) == GP_DEC_BAD_DATA &&
              gp_decode_gif(NULL, 0, &d) == GP_DEC_BAD_DATA,
          "tiny and empty input: bad data");
    {
        /* second frame's LZW stream made invalid: the first frame survives, a bad first fails */
        uint8_t *m = malloc(o.n);
        size_t mid = (end[1] + end[2]) / 2;
        memcpy(m, o.b, o.n);
        for (size_t i = mid; i < end[2] - 4; i++)
            m[i] = 0xFF;
        int rc = gp_decode_gif(m, o.n, &d);
        check(rc == GP_DEC_OK && d.frame_count >= 1 && sane(&d), "corrupt LZW inside frame 2: earlier frames kept (%d)", rc == 0 ? d.frame_count : -1);
        if (rc == GP_DEC_OK)
            gp_decoded_free(&d);
        for (size_t i = end[0] + 20; i < end[1] - 4; i++)
            m[i] = 0xFF;
        check(gp_decode_gif(m, o.n, &d) == GP_DEC_BAD_DATA, "corrupt LZW inside frame 1: bad data");
        free(m);
    }
    {
        /* a bad signature, and a screen too large */
        uint8_t *m = malloc(o.n);
        memcpy(m, o.b, o.n);
        m[3] = '9';
        check(gp_decode_gif(m, o.n, &d) == GP_DEC_BAD_DATA, "bad signature");
        memcpy(m, o.b, o.n);
        memcpy(m + 3, "87a", 3);
        check(gp_decode_gif(m, o.n, &d) == GP_DEC_OK, "GIF87a signature accepted");
        gp_decoded_free(&d);
        memcpy(m, o.b, o.n);
        m[6] = m[7] = m[8] = m[9] = 0xFF;
        check(gp_decode_gif(m, o.n, &d) == GP_DEC_BAD_DATA, "a 65535 x 65535 screen is refused");
        free(m);
    }
    fuzz("three frames", o.b, o.n);
    for (int i = 0; i < 3; i++)
        free(px[i]);
    free(o.b);
}

/* ---- the ImageMagick fixtures ---- */

static void test_still(const char *name, const char *gif, const char *ref, int pcount, int has_alpha)
{
    size_t n, rn;
    uint8_t *data = slurp(gif, &n), *rgba = slurp(ref, &rn);
    gp_decoded d;
    if (!data || !rgba) {
        check(0, "%s: fixture missing", name);
        free(data);
        free(rgba);
        return;
    }
    int rc = gp_decode_gif(data, n, &d);
    check(rc == GP_DEC_OK && sane(&d) && d.frame_count == 1, "%s decodes as one frame (rc %d)", name, rc);
    if (rc == GP_DEC_OK) {
        size_t npx = (size_t)d.width * d.height;
        long bad;
        check(rn == npx * 4, "%s size %dx%d matches the reference", name, d.width, d.height);
        bad = rn == npx * 4 ? cmp_rgba(d.pixels, rgba, npx) : 0;
        check(bad < 0, "%s pixels equal magick's (first difference at %ld)", name, bad);
        check(d.palette_count == pcount, "%s palette has %d entries (want %d)", name, d.palette_count, pcount);
        check(!!d.palette_has_alpha == has_alpha, "%s palette_has_alpha %d", name, d.palette_has_alpha);
        int inc = 0;
        for (size_t i = 0; i < npx; i++)
            if (d.indices[i] >= d.palette_count || d.palette[d.indices[i]] != d.pixels[i])
                inc++;
        check(!inc, "%s pixels are palette[indices] (%d differ)", name, inc);
        gp_decoded_free(&d);
    }
    fuzz(name, data, n);
    free(data);
    free(rgba);
}

static void test_anim(const char *name, const char *gif, const char *prefix, int nframes, int loop, const char *delays)
{
    size_t n;
    uint8_t *data = slurp(gif, &n);
    gp_decoded d;
    if (!data) {
        check(0, "%s: fixture missing", name);
        return;
    }
    int rc = gp_decode_gif(data, n, &d);
    check(rc == GP_DEC_OK && sane(&d), "%s decodes (rc %d)", name, rc);
    if (rc == GP_DEC_OK) {
        int fine = d.frame_count == nframes;
        check(fine, "%s has %d frames (want %d)", name, d.frame_count, nframes);
        check(d.loop_count == loop, "%s loop count %d (want %d)", name, d.loop_count, loop);
        if (fine) {
            const char *p = delays;
            int dok = 1, fok = 1;
            for (int i = 0; i < nframes; i++) {
                char path[600];
                size_t rn;
                uint8_t *ref;
                int want = (int)strtol(p, (char **)&p, 10);
                if (*p == ',')
                    p++;
                if (nframes > 1 && d.delays[i] != want)
                    dok = 0;
                snprintf(path, sizeof path, "%s%d.rgba", prefix, i);
                ref = slurp(path, &rn);
                if (!ref || rn != (size_t)d.width * d.height * 4) {
                    fok = 0;
                    printf("  frame %d: reference %s unusable\n", i, path);
                } else {
                    long bad = cmp_rgba(i ? d.frames[i] : d.pixels, ref, (size_t)d.width * d.height);
                    if (bad >= 0) {
                        fok = 0;
                        printf("  frame %d differs at pixel (%ld,%ld): %08x vs %02x%02x%02x%02x\n", i, bad % d.width, bad / d.width,
                               (i ? d.frames[i] : d.pixels)[bad], ref[bad * 4 + 3], ref[bad * 4], ref[bad * 4 + 1], ref[bad * 4 + 2]);
                    }
                }
                free(ref);
            }
            check(dok, "%s delays %s", name, delays);
            check(fok, "%s every composed frame equals magick -coalesce", name);
        }
        gp_decoded_free(&d);
    }
    fuzz(name, data, n);
    free(data);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s MANIFEST\n", argv[0]);
        return 2;
    }
    test_code_sizes();
    test_kwkwk_and_runs();
    test_interlace_sizes();
    test_structure();
    test_damage();
    test_random_animations();
    {
        FILE *m = fopen(argv[1], "r");
        char line[2048];
        if (!m) {
            fprintf(stderr, "cannot open %s\n", argv[1]);
            return 2;
        }
        while (fgets(line, sizeof line, m)) {
            char kind[16], name[64], gif[512], ref[512], delays[512];
            int a, b;
            int got = sscanf(line, "%15s %63s %511s %511s %d %d %511s", kind, name, gif, ref, &a, &b, delays);
            if (got >= 6 && !strcmp(kind, "still"))
                test_still(name, gif, ref, a, b);
            else if (got == 7 && !strcmp(kind, "anim"))
                test_anim(name, gif, ref, a, b, delays);
        }
        fclose(m);
    }
    printf("%s: %d checks, %d failed\n", failures ? "FAIL" : "PASS", checks, failures);
    return failures ? 1 : 0;
}
