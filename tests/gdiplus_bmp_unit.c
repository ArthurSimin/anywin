/* Native unit test of the GDI+ BMP / packed DIB decoder (runtime/gdiplus_bmp.c).
 * Built and driven by tests/gdiplus_bmp.sh:  gdiplus_bmp_unit FIXTURE_DIR
 *
 * FIXTURE_DIR holds NAME.bmp files made by ImageMagick, the same pixels as NAME.rgba (8 bit RGBA,
 * top-down) and a manifest with one line per file:  NAME IGNORE_ALPHA PIXEL_FORMAT_HEX FLAGS
 *   IGNORE_ALPHA 1: the file's fourth byte is not alpha for GDI+ (32 bpp BI_RGB), compare with 255
 *   FLAGS (comma separated, "-" for none): td = also check the top-down variant (negated height,
 *   expected image flipped), rgb555 = also check the BI_RGB variant of a 16 bpp file, tol1 = allow a
 *   difference of 1 per channel (16 bpp: the reference rounds where GDI+ replicates bits).
 * On top of that the test builds files by hand for the cases ImageMagick cannot write (RLE4, OS/2
 * headers, 2 bpp, odd bitfields, icon DIBs, broken headers) and fuzzes every file: truncation and
 * random byte flips must return an error or a valid image and never fault (run under ASan/UBSan).
 * Prints "ok ..." or "FAIL ..." per check and a final PASS/FAIL line; exit 0 only on full pass. */
#include "gdiplus_codec.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, fails;

#define CHECK(cond, ...)                      \
    do {                                      \
        checks++;                             \
        if (cond) {                           \
            printf("ok   ");                  \
        } else {                              \
            printf("FAIL ");                  \
            fails++;                          \
        }                                     \
        printf(__VA_ARGS__);                  \
        printf("\n");                         \
    } while (0)

static uint8_t *slurp(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(sz > 0 ? (size_t)sz : 1);
    if (b && fread(b, 1, (size_t)sz, f) != (size_t)sz) {
        free(b);
        b = NULL;
    }
    fclose(f);
    *n = b ? (size_t)sz : 0;
    return b;
}

/* ---------- a tiny byte buffer to build files by hand ---------- */
typedef struct {
    uint8_t b[1 << 14];
    size_t n;
} buf;

static void p8(buf *x, unsigned v) { x->b[x->n++] = (uint8_t)v; }
static void p16(buf *x, unsigned v) { p8(x, v), p8(x, v >> 8); }
static void p32(buf *x, uint32_t v) { p16(x, v & 0xFFFF), p16(x, v >> 16); }
static void set32(buf *x, size_t off, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        x->b[off + i] = (uint8_t)(v >> (8 * i));
}
static void bytes(buf *x, const void *p, size_t n)
{
    memcpy(x->b + x->n, p, n);
    x->n += n;
}

/* BITMAPINFOHEADER-family header of hs bytes (the fields past 40 are zero; set masks with set32) */
static void info_header(buf *x, uint32_t hs, int32_t w, int32_t h, int bpp, uint32_t comp,
                        uint32_t used)
{
    size_t start = x->n;
    p32(x, hs);
    p32(x, (uint32_t)w);
    p32(x, (uint32_t)h);
    p16(x, 1);
    p16(x, (unsigned)bpp);
    p32(x, comp);
    p32(x, 0);
    p32(x, 0);
    p32(x, 0);
    p32(x, used);
    p32(x, 0);
    while (x->n < start + hs)
        p8(x, 0);
}

static void rgbquad(buf *x, unsigned r, unsigned g, unsigned b)
{
    p8(x, b), p8(x, g), p8(x, r), p8(x, 0);
}

/* a BMP file around a DIB; offbits 0 = right behind the DIB's header and table (caller passes it) */
static void wrap_file(buf *file, const buf *dib, uint32_t offbits)
{
    file->n = 0;
    p8(file, 'B'), p8(file, 'M');
    p32(file, (uint32_t)(14 + dib->n));
    p32(file, 0);
    p32(file, offbits);
    bytes(file, dib->b, dib->n);
}

static uint32_t argb(unsigned a, unsigned r, unsigned g, unsigned b)
{
    return (uint32_t)a << 24 | r << 16 | g << 8 | b;
}

/* decode and free-on-fail helpers */
static int dec_file(const buf *x, gp_decoded *d) { return gp_decode_bmp(x->b, x->n, d); }

/* Largest per-channel difference accepted by same(): 0 except for the 16 bpp ImageMagick files,
 * whose reference widens 5 bits by rounding (v * 255 / 31) where GDI+ replicates the bits; the
 * widening itself is checked exactly by test_widening(). */
static int g_tol;

static int same(const uint32_t *got, const uint32_t *want, size_t n, size_t *bad)
{
    for (size_t i = 0; i < n; i++) {
        for (int sh = 0; sh < 32; sh += 8) {
            int a = (int)(got[i] >> sh & 0xFF), b = (int)(want[i] >> sh & 0xFF);
            if (a - b > g_tol || b - a > g_tol) {
                *bad = i;
                return 0;
            }
        }
    }
    return 1;
}

static void check_pixels(const char *name, const gp_decoded *d, const uint32_t *want, int w, int h)
{
    size_t bad = 0;
    int ok = d->width == w && d->height == h && same(d->pixels, want, (size_t)w * h, &bad);
    CHECK(ok, "%s: pixels (%dx%d)", name, d->width, d->height);
    if (!ok && d->width == w && d->height == h)
        printf("     first difference at pixel %zu: got %08x want %08x\n", bad, d->pixels[bad],
               want[bad]);
}

/* indexed results: palette_count, and every pixel is its palette entry unless it is transparent */
static void check_indexed_consistent(const char *name, const gp_decoded *d)
{
    int ok = d->indices && d->palette_count > 0 && d->palette_count <= 256;
    for (long i = 0; ok && i < (long)d->width * d->height; i++) {
        uint32_t px = d->pixels[i];
        if (d->indices[i] >= d->palette_count)
            ok = 0;
        else if (px != 0 && px != d->palette[d->indices[i]])
            ok = 0;
    }
    CHECK(ok, "%s: indices agree with palette and pixels", name);
}

/* ---------- ImageMagick fixtures ---------- */
static void flip_rows(uint32_t *p, int w, int h)
{
    for (int y = 0; y < h / 2; y++)
        for (int x = 0; x < w; x++) {
            uint32_t t = p[(size_t)y * w + x];
            p[(size_t)y * w + x] = p[(size_t)(h - 1 - y) * w + x];
            p[(size_t)(h - 1 - y) * w + x] = t;
        }
}

static void one_variant(const char *label, const uint8_t *file, size_t len, const uint32_t *ref,
                        int rw, int rh, uint32_t pf, int indexed)
{
    gp_decoded d;
    int rc = gp_decode_bmp(file, len, &d);
    CHECK(rc == GP_DEC_OK, "%s: decodes", label);
    if (rc != GP_DEC_OK)
        return;
    CHECK(d.format == GP_IMG_BMP && d.frame_count == 1, "%s: format and frame count", label);
    CHECK(d.pixel_format == pf, "%s: pixel format %08x (want %08x)", label, d.pixel_format, pf);
    check_pixels(label, &d, ref, rw, rh);
    if (indexed)
        check_indexed_consistent(label, &d);
    else
        CHECK(d.indices == NULL && d.palette_count == 0, "%s: no palette for true color", label);
    gp_decoded_free(&d);
}

/* Throw damaged copies of a file at both entry points. The result does not matter, only that
 * nothing faults and every success is a coherent image. */
static uint32_t rng_state = 0x1234567u;
static uint32_t rng(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

static int fuzz_one(const uint8_t *data, size_t len)
{
    int coherent = 1;
    for (int mode = 0; mode < 3; mode++) {
        gp_decoded d;
        int rc = mode == 0   ? gp_decode_bmp(data, len, &d)
                 : mode == 1 ? (len > 14 ? gp_decode_dib(data + 14, len - 14, 0, &d) : -1)
                             : (len > 14 ? gp_decode_dib(data + 14, len - 14, 1, &d) : -1);
        if (rc == GP_DEC_OK) {
            if (d.width <= 0 || d.height <= 0 || !d.pixels || d.frame_count != 1)
                coherent = 0;
            if (d.indices && (d.palette_count <= 0 || d.palette_count > 256))
                coherent = 0;
            /* touch every pixel so ASan sees the whole allocation */
            uint32_t acc = 0;
            for (size_t i = 0; i < (size_t)d.width * (size_t)d.height; i++)
                acc ^= d.pixels[i];
            if (d.indices)
                for (size_t i = 0; i < (size_t)d.width * (size_t)d.height; i++)
                    acc ^= d.indices[i];
            (void)acc;
            gp_decoded_free(&d);
        }
    }
    return coherent;
}

static void fuzz(const char *name, const uint8_t *data, size_t len)
{
    int coherent = 1;
    long runs = 0;
    size_t step = len / 64 ? len / 64 : 1;
    for (size_t n = 0; n <= len; n += (n < 160 ? 1 : step), runs++)
        coherent &= fuzz_one(data, n);
    uint8_t *copy = malloc(len);
    for (int i = 0; i < 400; i++, runs++) {
        memcpy(copy, data, len);
        /* bias towards the header, where a flip changes the most */
        size_t pos = (i % 2) ? rng() % (len < 140 ? len : 140) : rng() % len;
        copy[pos] = (uint8_t)rng();
        if (i % 7 == 0)
            copy[rng() % len] ^= (uint8_t)(1u << (rng() % 8));
        coherent &= fuzz_one(copy, len);
    }
    free(copy);
    CHECK(coherent, "%s: fuzz (%ld damaged inputs, no fault)", name, runs);
}

static void fixture(const char *dir, const char *name, int ignore_alpha, uint32_t pf,
                    const char *flags)
{
    char path[512];
    size_t blen, rlen;
    snprintf(path, sizeof path, "%s/%s.bmp", dir, name);
    uint8_t *bmp = slurp(path, &blen);
    snprintf(path, sizeof path, "%s/%s.rgba", dir, name);
    uint8_t *rgba = slurp(path, &rlen);
    if (!bmp || !rgba || blen < 30) {
        CHECK(0, "%s: fixture files readable", name);
        free(bmp);
        free(rgba);
        return;
    }
    /* the height of the reference follows from its size and the width of the file */
    int w = (int)(bmp[18] | bmp[19] << 8 | (bmp[14] == 12 ? 0 : bmp[20] << 16));
    int h = w ? (int)(rlen / 4 / (size_t)w) : 0;
    uint32_t *ref = malloc((size_t)w * h * 4 + 4);
    for (size_t i = 0; i < (size_t)w * h; i++)
        ref[i] = argb(ignore_alpha ? 255 : rgba[i * 4 + 3], rgba[i * 4], rgba[i * 4 + 1],
                      rgba[i * 4 + 2]);
    int indexed = pf == GP_PF_1BPP_INDEXED || pf == GP_PF_4BPP_INDEXED || pf == GP_PF_8BPP_INDEXED;

    char label[128];
    g_tol = strstr(flags, "tol1") ? 1 : 0;
    one_variant(name, bmp, blen, ref, w, h, pf, indexed);

    /* the same image as a packed DIB */
    gp_decoded d;
    int rc = gp_decode_dib(bmp + 14, blen - 14, 0, &d);
    CHECK(rc == GP_DEC_OK, "%s: packed DIB decodes", name);
    if (rc == GP_DEC_OK) {
        check_pixels("packed DIB", &d, ref, w, h);
        gp_decoded_free(&d);
    }

    if (strstr(flags, "td")) { /* negative height: rows are stored top-down */
        uint8_t *td = malloc(blen);
        memcpy(td, bmp, blen);
        uint32_t hh = td[22] | td[23] << 8 | td[24] << 16 | (uint32_t)td[25] << 24;
        if (bmp[14] == 12) { /* core header: no negative heights exist */
            free(td);
        } else {
            uint32_t neg = (uint32_t)(-(int32_t)hh);
            td[22] = (uint8_t)neg, td[23] = (uint8_t)(neg >> 8), td[24] = (uint8_t)(neg >> 16),
            td[25] = (uint8_t)(neg >> 24);
            uint32_t *fl = malloc((size_t)w * h * 4);
            memcpy(fl, ref, (size_t)w * h * 4);
            flip_rows(fl, w, h);
            snprintf(label, sizeof label, "%s top-down", name);
            one_variant(label, td, blen, fl, w, h, pf, indexed);
            free(fl);
            free(td);
        }
    }
    if (strstr(flags, "rgb555")) { /* BI_RGB 16 bpp is 5-5-5 whatever the V5 masks say */
        uint8_t *c = malloc(blen);
        memcpy(c, bmp, blen);
        c[30] = c[31] = c[32] = c[33] = 0; /* biCompression = BI_RGB */
        snprintf(label, sizeof label, "%s as BI_RGB", name);
        one_variant(label, c, blen, ref, w, h, GP_PF_16BPP_RGB555, 0);
        free(c);
    }
    g_tol = 0;
    fuzz(name, bmp, blen);
    free(ref);
    free(bmp);
    free(rgba);
}

/* ---------- hand-built cases ---------- */
static void test_rle8(void)
{
    /* 6x3, palette: 0 white, 1 red, 2 green, 3 blue. Bottom row first.
     * row 0: run 2 of idx1, absolute run 2 3 1 (+pad), run 1 of idx3        -> 1 1 2 3 1 3
     * row 1: delta right 2, run 3 of idx2, end of line                      -> . . 2 2 2 .
     * row 2: run 6 of idx0, end of bitmap                                    -> 0 0 0 0 0 0 */
    buf dib = {0}, file = {0};
    info_header(&dib, 40, 6, 3, 8, 1, 4);
    rgbquad(&dib, 255, 255, 255), rgbquad(&dib, 255, 0, 0), rgbquad(&dib, 0, 255, 0),
        rgbquad(&dib, 0, 0, 255);
    const uint8_t s[] = {2, 1, 0, 3, 2, 3, 1, 0, 1, 3, 0, 0, 0, 2, 2, 0, 3, 2, 0, 0, 6, 0, 0, 1};
    bytes(&dib, s, sizeof s);
    wrap_file(&file, &dib, 14 + 40 + 16);
    uint32_t W = argb(255, 255, 255, 255), R = argb(255, 255, 0, 0), G = argb(255, 0, 255, 0),
             B = argb(255, 0, 0, 255), U = 0;
    uint32_t want[18] = {W, W, W, W, W, W,  /* top row (last stream row) */
                         U, U, G, G, G, U,  /* middle: undefined stays transparent */
                         R, R, G, B, R, B}; /* bottom */
    gp_decoded d;
    int rc = dec_file(&file, &d);
    CHECK(rc == GP_DEC_OK, "rle8: decodes");
    if (rc == GP_DEC_OK) {
        check_pixels("rle8", &d, want, 6, 3);
        CHECK(d.pixel_format == GP_PF_8BPP_INDEXED && d.palette_count == 256, "rle8: indexed format");
        CHECK(d.indices[6] == 0 && d.indices[8] == 2, "rle8: indices of defined and undefined pixels");
        gp_decoded_free(&d);
    }
    fuzz("rle8 hand-built", file.b, file.n);

    /* delta across rows, stream cut off without an end-of-bitmap code: top row x=1,2 green only */
    buf d2 = {0}, f2 = {0};
    info_header(&d2, 40, 6, 3, 8, 1, 4);
    rgbquad(&d2, 255, 255, 255), rgbquad(&d2, 255, 0, 0), rgbquad(&d2, 0, 255, 0),
        rgbquad(&d2, 0, 0, 255);
    const uint8_t s2[] = {0, 2, 1, 2, 2, 2, 7}; /* delta (1,2), run 2 of idx2, one stray byte */
    bytes(&d2, s2, sizeof s2);
    wrap_file(&f2, &d2, 14 + 40 + 16);
    uint32_t want2[18] = {U, G, G, U, U, U, U, U, U, U, U, U, U, U, U, U, U, U};
    rc = dec_file(&f2, &d);
    CHECK(rc == GP_DEC_OK, "rle8: truncated stream decodes");
    if (rc == GP_DEC_OK) {
        check_pixels("rle8 truncated", &d, want2, 6, 3);
        gp_decoded_free(&d);
    }
    /* a run past the right edge and a delta past the top are clipped, not written elsewhere */
    buf d3 = {0}, f3 = {0};
    info_header(&d3, 40, 2, 1, 8, 1, 4);
    rgbquad(&d3, 255, 255, 255), rgbquad(&d3, 255, 0, 0), rgbquad(&d3, 0, 255, 0),
        rgbquad(&d3, 0, 0, 255);
    const uint8_t s3[] = {5, 3, 0, 0, 0, 2, 0, 9, 4, 1, 0, 1};
    bytes(&d3, s3, sizeof s3);
    wrap_file(&f3, &d3, 14 + 40 + 16);
    rc = dec_file(&f3, &d);
    CHECK(rc == GP_DEC_OK, "rle8: overlong runs and deltas decode");
    if (rc == GP_DEC_OK) {
        uint32_t want3[2] = {B, B};
        check_pixels("rle8 clipped", &d, want3, 2, 1);
        gp_decoded_free(&d);
    }
}

static void test_rle4(void)
{
    /* 7x2, 16 entry palette: 0 white, 1 red, 2 green, 3 blue.
     * bottom row: run of 4 (nibbles 1 2), absolute 3 (3 1 2), end of line      -> 1 2 1 2 3 1 2
     * top row:    run of 2 (nibbles 2 1), absolute 5 (1 1 2 2 3, padded)        -> 2 1 1 1 2 2 3 */
    buf dib = {0}, file = {0};
    info_header(&dib, 40, 7, 2, 4, 2, 4);
    rgbquad(&dib, 255, 255, 255), rgbquad(&dib, 255, 0, 0), rgbquad(&dib, 0, 255, 0),
        rgbquad(&dib, 0, 0, 255);
    const uint8_t s[] = {4, 0x12, 0, 3, 0x31, 0x20, 0, 0, 2, 0x21, 0, 5, 0x11, 0x22, 0x30, 0, 0, 1};
    bytes(&dib, s, sizeof s);
    wrap_file(&file, &dib, 14 + 40 + 16);
    uint32_t R = argb(255, 255, 0, 0), G = argb(255, 0, 255, 0), B = argb(255, 0, 0, 255);
    uint32_t want[14] = {G, R, R, R, G, G, B, R, G, R, G, B, R, G};
    gp_decoded d;
    int rc = dec_file(&file, &d);
    CHECK(rc == GP_DEC_OK, "rle4: decodes");
    if (rc == GP_DEC_OK) {
        check_pixels("rle4", &d, want, 7, 2);
        CHECK(d.pixel_format == GP_PF_4BPP_INDEXED && d.palette_count == 16, "rle4: indexed format");
        check_indexed_consistent("rle4", &d);
        gp_decoded_free(&d);
    }
    fuzz("rle4 hand-built", file.b, file.n);

    /* RLE4 with a delta and an end of line; the skipped pixels stay transparent */
    buf d2 = {0}, f2 = {0};
    info_header(&d2, 40, 4, 2, 4, 2, 4);
    rgbquad(&d2, 255, 255, 255), rgbquad(&d2, 255, 0, 0), rgbquad(&d2, 0, 255, 0),
        rgbquad(&d2, 0, 0, 255);
    const uint8_t s2[] = {2, 0x33, 0, 0, 0, 2, 1, 0, 2, 0x22, 0, 1}; /* row0: B B . . ; row1: . R? */
    bytes(&d2, s2, sizeof s2);
    wrap_file(&f2, &d2, 14 + 40 + 16);
    /* bottom: B B . .   then EOL (row1), delta right 1 up 0, run of 2 nibbles 2,2 -> . G G . */
    uint32_t want2[8] = {0, G, G, 0, B, B, 0, 0};
    rc = dec_file(&f2, &d);
    CHECK(rc == GP_DEC_OK, "rle4: delta decodes");
    if (rc == GP_DEC_OK) {
        check_pixels("rle4 delta", &d, want2, 4, 2);
        gp_decoded_free(&d);
    }
}

static void test_core_and_os2(void)
{
    gp_decoded d;
    buf dib = {0}, file = {0};
    /* OS/2 1.x core header, 24 bpp, 3x2: stride 12; bottom row first */
    p32(&dib, 12), p16(&dib, 3), p16(&dib, 2), p16(&dib, 1), p16(&dib, 24);
    const uint8_t px[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 0, 0, 0,   /* bottom: BGR triples */
                          10, 11, 12, 13, 14, 15, 16, 17, 18, 0, 0, 0};
    bytes(&dib, px, sizeof px);
    wrap_file(&file, &dib, 14 + 12);
    uint32_t want[6] = {argb(255, 12, 11, 10), argb(255, 15, 14, 13), argb(255, 18, 17, 16),
                        argb(255, 3, 2, 1),    argb(255, 6, 5, 4),    argb(255, 9, 8, 7)};
    int rc = dec_file(&file, &d);
    CHECK(rc == GP_DEC_OK, "core 24 bpp: decodes");
    if (rc == GP_DEC_OK) {
        check_pixels("core 24 bpp", &d, want, 3, 2);
        CHECK(d.pixel_format == GP_PF_24BPP_RGB, "core 24 bpp: pixel format");
        CHECK(d.dpi_x == 0 && d.dpi_y == 0, "core: no dpi");
        gp_decoded_free(&d);
    }

    /* core header, 8 bpp with a 256 entry RGBTRIPLE palette (B G R), 3x2 (stride 4) */
    buf d8 = {0}, f8 = {0};
    p32(&d8, 12), p16(&d8, 3), p16(&d8, 2), p16(&d8, 1), p16(&d8, 8);
    for (int i = 0; i < 256; i++)
        p8(&d8, i), p8(&d8, 255 - i), p8(&d8, i / 2); /* B=i G=255-i R=i/2 */
    const uint8_t ix[] = {0, 1, 255, 0, 7, 8, 9, 0};
    bytes(&d8, ix, sizeof ix);
    wrap_file(&f8, &d8, 14 + 12 + 768);
    rc = dec_file(&f8, &d);
    CHECK(rc == GP_DEC_OK, "core 8 bpp: decodes");
    if (rc == GP_DEC_OK) {
        uint32_t w8[6] = {argb(255, 3, 248, 7), argb(255, 4, 247, 8), argb(255, 4, 246, 9),
                          argb(255, 0, 255, 0), argb(255, 0, 254, 1), argb(255, 127, 0, 255)};
        check_pixels("core 8 bpp", &d, w8, 3, 2);
        CHECK(d.palette_count == 256 && d.palette[255] == argb(255, 127, 0, 255),
              "core 8 bpp: palette");
        gp_decoded_free(&d);
    }
    fuzz("core 8 bpp", f8.b, f8.n);

    /* OS/2 2.x 16 byte header (the rest implied zero), 8 bpp, RGBQUAD palette of 256 */
    buf d16 = {0}, f16 = {0};
    p32(&d16, 16), p32(&d16, 2), p32(&d16, 1), p16(&d16, 1), p16(&d16, 8);
    for (int i = 0; i < 256; i++)
        rgbquad(&d16, i, 0, 255 - i);
    p8(&d16, 5), p8(&d16, 6), p8(&d16, 0), p8(&d16, 0);
    wrap_file(&f16, &d16, 14 + 16 + 1024);
    rc = dec_file(&f16, &d);
    CHECK(rc == GP_DEC_OK, "os/2 16 byte header: decodes");
    if (rc == GP_DEC_OK) {
        uint32_t w16[2] = {argb(255, 5, 0, 250), argb(255, 6, 0, 249)};
        check_pixels("os/2 16 byte header", &d, w16, 2, 1);
        gp_decoded_free(&d);
    }

    /* the 64 byte OS/2 2.x header with Huffman 1D or RLE24 is recognised but not decoded */
    buf d64 = {0}, f64 = {0};
    info_header(&d64, 64, 2, 1, 1, 3, 0);
    p32(&d64, 0), p32(&d64, 0);
    wrap_file(&f64, &d64, 14 + 64);
    rc = dec_file(&f64, &d);
    CHECK(rc == GP_DEC_UNSUPPORTED, "os/2 64 byte header, Huffman 1D: unsupported (%d)", rc);
    /* the same header with BI_RGB 1 bpp decodes (RGBQUAD palette of 2) */
    buf e64 = {0}, g64 = {0};
    info_header(&e64, 64, 3, 1, 1, 0, 2);
    rgbquad(&e64, 0, 0, 0), rgbquad(&e64, 255, 255, 255);
    p8(&e64, 0xA0), p8(&e64, 0), p8(&e64, 0), p8(&e64, 0);
    wrap_file(&g64, &e64, 0);
    rc = dec_file(&g64, &d);
    CHECK(rc == GP_DEC_OK, "os/2 64 byte header, BI_RGB: decodes");
    if (rc == GP_DEC_OK) {
        uint32_t w[3] = {argb(255, 255, 255, 255), argb(255, 0, 0, 0), argb(255, 255, 255, 255)};
        check_pixels("os/2 64 byte header", &d, w, 3, 1);
        gp_decoded_free(&d);
    }
}

static void test_bit_depths(void)
{
    gp_decoded d;
    int rc;

    /* 2 bpp: indices 0 1 2 3 1 in a 4 entry palette */
    buf d2 = {0}, f2 = {0};
    info_header(&d2, 40, 5, 1, 2, 0, 4);
    rgbquad(&d2, 10, 0, 0), rgbquad(&d2, 0, 20, 0), rgbquad(&d2, 0, 0, 30), rgbquad(&d2, 40, 40, 40);
    p8(&d2, 0x1B), p8(&d2, 0x40), p8(&d2, 0), p8(&d2, 0);
    wrap_file(&f2, &d2, 14 + 40 + 16);
    rc = dec_file(&f2, &d);
    CHECK(rc == GP_DEC_OK, "2 bpp: decodes");
    if (rc == GP_DEC_OK) {
        uint32_t w[5] = {argb(255, 10, 0, 0), argb(255, 0, 20, 0), argb(255, 0, 0, 30),
                         argb(255, 40, 40, 40), argb(255, 0, 20, 0)};
        check_pixels("2 bpp", &d, w, 5, 1);
        CHECK(d.palette_count == 4 && d.pixel_format == GP_PF_4BPP_INDEXED, "2 bpp: reported as 4bppIndexed");
        gp_decoded_free(&d);
    }

    /* a short color table: index 3 is not stored and reads as opaque black */
    buf ds = {0}, fs = {0};
    info_header(&ds, 40, 4, 1, 8, 0, 2);
    rgbquad(&ds, 1, 2, 3), rgbquad(&ds, 4, 5, 6);
    p8(&ds, 0), p8(&ds, 1), p8(&ds, 3), p8(&ds, 200);
    wrap_file(&fs, &ds, 14 + 40 + 8);
    rc = dec_file(&fs, &d);
    CHECK(rc == GP_DEC_OK, "8 bpp with clrused 2: decodes");
    if (rc == GP_DEC_OK) {
        uint32_t w[4] = {argb(255, 1, 2, 3), argb(255, 4, 5, 6), argb(255, 0, 0, 0), argb(255, 0, 0, 0)};
        check_pixels("8 bpp with clrused 2", &d, w, 4, 1);
        gp_decoded_free(&d);
    }

    /* 16 bpp, V4 header, 4-4-4-4 masks: channels widen by bit replication */
    buf d4 = {0}, f4 = {0};
    info_header(&d4, 108, 2, 1, 16, 3, 0);
    set32(&d4, 40, 0x0F00), set32(&d4, 44, 0x00F0), set32(&d4, 48, 0x000F), set32(&d4, 52, 0xF000);
    p16(&d4, 0xF123), p16(&d4, 0x8F0A);
    wrap_file(&f4, &d4, 14 + 108);
    rc = dec_file(&f4, &d);
    CHECK(rc == GP_DEC_OK, "16 bpp 4444 V4: decodes");
    if (rc == GP_DEC_OK) {
        uint32_t w[2] = {argb(255, 0x11, 0x22, 0x33), argb(0x88, 0xFF, 0x00, 0xAA)};
        check_pixels("16 bpp 4444 V4", &d, w, 2, 1);
        CHECK(d.pixel_format == GP_PF_32BPP_ARGB, "16 bpp 4444: reported as 32bppArgb");
        gp_decoded_free(&d);
    }
    fuzz("16 bpp 4444 V4", f4.b, f4.n);

    /* 16 bpp 1-5-5-5 alpha: ARGB1555 */
    buf d5 = {0}, f5 = {0};
    info_header(&d5, 56, 2, 1, 16, 6, 0);
    set32(&d5, 40, 0x7C00), set32(&d5, 44, 0x03E0), set32(&d5, 48, 0x001F), set32(&d5, 52, 0x8000);
    p16(&d5, 0xFC1F), p16(&d5, 0x03E0);
    wrap_file(&f5, &d5, 14 + 56);
    rc = dec_file(&f5, &d);
    CHECK(rc == GP_DEC_OK, "16 bpp 1555 alphabitfields: decodes");
    if (rc == GP_DEC_OK) {
        uint32_t w[2] = {argb(255, 255, 0, 255), argb(0, 0, 255, 0)};
        check_pixels("16 bpp 1555", &d, w, 2, 1);
        CHECK(d.pixel_format == GP_PF_16BPP_ARGB1555, "16 bpp 1555: pixel format");
        gp_decoded_free(&d);
    }

    /* 32 bpp 10-10-10-2 behind a 40 byte header with BI_ALPHABITFIELDS (4 masks follow) */
    buf d3 = {0}, f3 = {0};
    info_header(&d3, 40, 1, 1, 32, 6, 0);
    p32(&d3, 0x000003FF), p32(&d3, 0x000FFC00), p32(&d3, 0x3FF00000), p32(&d3, 0xC0000000);
    p32(&d3, 0x80000000u | 0x200u << 20 | 0x3FFu << 10 | 0x100u);
    wrap_file(&f3, &d3, 14 + 40 + 16);
    rc = dec_file(&f3, &d);
    CHECK(rc == GP_DEC_OK, "32 bpp 10-10-10-2: decodes");
    if (rc == GP_DEC_OK) {
        uint32_t w[1] = {argb(0xAA, 0x40, 0xFF, 0x80)};
        check_pixels("32 bpp 10-10-10-2", &d, w, 1, 1);
        CHECK(d.pixel_format == GP_PF_32BPP_ARGB, "32 bpp 10-10-10-2: pixel format");
        gp_decoded_free(&d);
    }

    /* 16 bpp BI_BITFIELDS with the 565 masks behind a 40 byte header; and with no masks at all */
    buf d6 = {0}, f6 = {0};
    info_header(&d6, 40, 1, 1, 16, 3, 0);
    p32(&d6, 0xF800), p32(&d6, 0x07E0), p32(&d6, 0x001F);
    p16(&d6, 0xF81F), p16(&d6, 0);
    wrap_file(&f6, &d6, 14 + 40 + 12);
    rc = dec_file(&f6, &d);
    CHECK(rc == GP_DEC_OK, "16 bpp 565 (40 byte header): decodes");
    if (rc == GP_DEC_OK) {
        uint32_t w[1] = {argb(255, 255, 0, 255)};
        check_pixels("16 bpp 565", &d, w, 1, 1);
        CHECK(d.pixel_format == GP_PF_16BPP_RGB565, "16 bpp 565: pixel format");
        gp_decoded_free(&d);
    }

    /* 32 bpp BI_RGB: the fourth byte is not alpha */
    buf d7 = {0}, f7 = {0};
    info_header(&d7, 40, 1, 1, 32, 0, 0);
    p8(&d7, 0x10), p8(&d7, 0x20), p8(&d7, 0x30), p8(&d7, 0x40);
    wrap_file(&f7, &d7, 14 + 40);
    rc = dec_file(&f7, &d);
    CHECK(rc == GP_DEC_OK, "32 bpp BI_RGB: decodes");
    if (rc == GP_DEC_OK) {
        uint32_t w[1] = {argb(255, 0x30, 0x20, 0x10)};
        check_pixels("32 bpp BI_RGB", &d, w, 1, 1);
        CHECK(d.pixel_format == GP_PF_32BPP_RGB, "32 bpp BI_RGB: pixel format 32bppRgb");
        gp_decoded_free(&d);
    }

    /* 32 bpp BI_BITFIELDS with the standard masks and an alpha mask */
    buf d8 = {0}, f8 = {0};
    info_header(&d8, 124, 1, 1, 32, 3, 0);
    set32(&d8, 40, 0x00FF0000), set32(&d8, 44, 0x0000FF00), set32(&d8, 48, 0x000000FF),
        set32(&d8, 52, 0xFF000000u);
    p8(&d8, 0x10), p8(&d8, 0x20), p8(&d8, 0x30), p8(&d8, 0x40);
    wrap_file(&f8, &d8, 14 + 124);
    rc = dec_file(&f8, &d);
    CHECK(rc == GP_DEC_OK, "32 bpp bitfields with alpha: decodes");
    if (rc == GP_DEC_OK) {
        uint32_t w[1] = {argb(0x40, 0x30, 0x20, 0x10)};
        check_pixels("32 bpp bitfields with alpha", &d, w, 1, 1);
        CHECK(d.pixel_format == GP_PF_32BPP_ARGB, "32 bpp with alpha mask: 32bppArgb");
        gp_decoded_free(&d);
    }

    /* bfOffBits: a gap before the bits is skipped, a zero offset means "right behind the table" */
    buf dg = {0}, fg = {0};
    info_header(&dg, 40, 2, 1, 24, 0, 0);
    for (int i = 0; i < 8; i++)
        p8(&dg, 0xEE);
    const uint8_t gp[] = {1, 2, 3, 4, 5, 6, 0, 0};
    bytes(&dg, gp, sizeof gp);
    wrap_file(&fg, &dg, 14 + 40 + 8);
    uint32_t wg[2] = {argb(255, 3, 2, 1), argb(255, 6, 5, 4)};
    rc = dec_file(&fg, &d);
    CHECK(rc == GP_DEC_OK, "bfOffBits with a gap: decodes");
    if (rc == GP_DEC_OK) {
        check_pixels("bfOffBits with a gap", &d, wg, 2, 1);
        gp_decoded_free(&d);
    }
    buf dn = {0}, fn = {0};
    info_header(&dn, 40, 2, 1, 24, 0, 0);
    bytes(&dn, gp, sizeof gp);
    wrap_file(&fn, &dn, 0);
    rc = dec_file(&fn, &d);
    CHECK(rc == GP_DEC_OK, "bfOffBits 0: implicit offset");
    if (rc == GP_DEC_OK) {
        check_pixels("bfOffBits 0", &d, wg, 2, 1);
        gp_decoded_free(&d);
    }
    /* the padding of the last row may be absent */
    buf dp = {0}, fp = {0};
    info_header(&dp, 40, 2, 1, 24, 0, 0);
    bytes(&dp, gp, 6);
    wrap_file(&fp, &dp, 14 + 40);
    rc = dec_file(&fp, &d);
    CHECK(rc == GP_DEC_OK, "missing padding of the last row: decodes");
    if (rc == GP_DEC_OK)
        gp_decoded_free(&d);

    /* resolution */
    buf dr = {0}, fr = {0};
    info_header(&dr, 40, 1, 1, 24, 0, 0);
    set32(&dr, 24, 2835), set32(&dr, 28, 5670);
    p8(&dr, 1), p8(&dr, 2), p8(&dr, 3), p8(&dr, 0);
    wrap_file(&fr, &dr, 14 + 40);
    rc = dec_file(&fr, &d);
    CHECK(rc == GP_DEC_OK, "dpi: decodes");
    if (rc == GP_DEC_OK) {
        CHECK(d.dpi_x > 72.0 && d.dpi_x < 72.02 && d.dpi_y > 144.0 && d.dpi_y < 144.03,
              "dpi from pixels per meter (%.3f, %.3f)", d.dpi_x, d.dpi_y);
        gp_decoded_free(&d);
    }
}

static void test_errors(void)
{
    gp_decoded d;
    buf dib = {0}, file = {0};
    int rc;

    rc = gp_decode_bmp((const uint8_t *)"", 0, &d);
    CHECK(rc == GP_DEC_BAD_DATA, "empty input: bad data");
    rc = gp_decode_bmp((const uint8_t *)"PK\3\4................................", 34, &d);
    CHECK(rc == GP_DEC_BAD_DATA, "not a BMP: bad data");

    info_header(&dib, 40, 0, 1, 24, 0, 0);
    wrap_file(&file, &dib, 54);
    CHECK(dec_file(&file, &d) == GP_DEC_BAD_DATA, "width 0: bad data");
    dib.n = 0;
    info_header(&dib, 40, 1, 0, 24, 0, 0);
    wrap_file(&file, &dib, 54);
    CHECK(dec_file(&file, &d) == GP_DEC_BAD_DATA, "height 0: bad data");
    dib.n = 0;
    info_header(&dib, 40, 1, (int32_t)0x80000000, 24, 0, 0);
    wrap_file(&file, &dib, 54);
    CHECK(dec_file(&file, &d) == GP_DEC_BAD_DATA, "height INT_MIN: bad data");
    dib.n = 0;
    info_header(&dib, 40, 3, 1, 12, 0, 0);
    wrap_file(&file, &dib, 54);
    CHECK(dec_file(&file, &d) == GP_DEC_BAD_DATA, "12 bpp: bad data");
    dib.n = 0;
    info_header(&dib, 40, 100000, 100000, 24, 0, 0);
    wrap_file(&file, &dib, 54);
    CHECK(dec_file(&file, &d) == GP_DEC_BAD_DATA, "100000x100000: bad data, no allocation");
    dib.n = 0;
    info_header(&dib, 40, 0x7FFFFFFF, 0x7FFFFFFF, 32, 0, 0);
    wrap_file(&file, &dib, 54);
    CHECK(dec_file(&file, &d) == GP_DEC_BAD_DATA, "INT_MAX x INT_MAX: bad data");
    dib.n = 0;
    info_header(&dib, 40, 4, 4, 24, 0, 0);
    for (int i = 0; i < 30; i++)
        p8(&dib, 0);
    wrap_file(&file, &dib, 54);
    CHECK(dec_file(&file, &d) == GP_DEC_BAD_DATA, "truncated pixel data: bad data");
    dib.n = 0;
    info_header(&dib, 40, 4, -4, 8, 1, 0);
    wrap_file(&file, &dib, 54);
    CHECK(dec_file(&file, &d) == GP_DEC_BAD_DATA, "top-down RLE: bad data");
    dib.n = 0;
    info_header(&dib, 40, 4, 4, 24, 1, 0);
    wrap_file(&file, &dib, 54);
    CHECK(dec_file(&file, &d) == GP_DEC_BAD_DATA, "RLE8 at 24 bpp: bad data");
    dib.n = 0;
    info_header(&dib, 40, 4, 4, 24, 3, 0);
    wrap_file(&file, &dib, 54);
    CHECK(dec_file(&file, &d) == GP_DEC_BAD_DATA, "bitfields at 24 bpp: bad data");
    dib.n = 0;
    info_header(&dib, 40, 4, 4, 32, 42, 0);
    wrap_file(&file, &dib, 54);
    CHECK(dec_file(&file, &d) == GP_DEC_BAD_DATA, "unknown compression: bad data");
    dib.n = 0;
    info_header(&dib, 40, 1, 1, 32, 5, 0);
    wrap_file(&file, &dib, 54);
    CHECK(dec_file(&file, &d) == GP_DEC_UNSUPPORTED, "BI_PNG: unsupported");
    dib.n = 0;
    info_header(&dib, 40, 1, 1, 32, 4, 0);
    wrap_file(&file, &dib, 54);
    CHECK(dec_file(&file, &d) == GP_DEC_UNSUPPORTED, "BI_JPEG: unsupported");
    dib.n = 0;
    info_header(&dib, 40, 1, 1, 16, 3, 0);
    p32(&dib, 0x0F0F), p32(&dib, 0x00F0), p32(&dib, 0x000F);
    p32(&dib, 0);
    wrap_file(&file, &dib, 14 + 52);
    CHECK(dec_file(&file, &d) == GP_DEC_BAD_DATA, "mask with a hole: bad data");
    dib.n = 0;
    info_header(&dib, 40, 1, 1, 16, 3, 0);
    p32(&dib, 0x1F0000), p32(&dib, 0x07E0), p32(&dib, 0x1F);
    p32(&dib, 0);
    wrap_file(&file, &dib, 14 + 52);
    CHECK(dec_file(&file, &d) == GP_DEC_BAD_DATA, "16 bpp mask above bit 15: bad data");
    dib.n = 0;
    info_header(&dib, 41, 1, 1, 24, 0, 0);
    wrap_file(&file, &dib, 14 + 41);
    CHECK(dec_file(&file, &d) == GP_DEC_BAD_DATA, "header size 41: bad data");
    dib.n = 0;
    info_header(&dib, 40, 4, 4, 8, 0, 0);
    wrap_file(&file, &dib, 54);
    file.n = 14 + 40 + 100; /* palette cut short */
    CHECK(dec_file(&file, &d) == GP_DEC_BAD_DATA, "color table cut short: bad data");
    /* errors leave the result with nothing to free */
    d.pixels = (uint32_t *)1;
    d.indices = (uint8_t *)1;
    dib.n = 0;
    info_header(&dib, 40, 4, 4, 24, 0, 0);
    wrap_file(&file, &dib, 54);
    rc = dec_file(&file, &d);
    CHECK(rc != GP_DEC_OK && d.pixels == NULL && d.indices == NULL, "error: result zeroed");
}

/* A 32x32 icon DIB: header height 64, XOR bits then a 1 bpp AND mask. Pixel (x, r) where r is the
 * file row (the bottom image row first). */
static void test_icon(void)
{
    gp_decoded d;
    int rc;
    uint32_t want[32 * 32];

    /* 4 bpp: index (x + r) % 4; AND bit set where x % 3 == 0 */
    buf dib = {0};
    info_header(&dib, 40, 32, 64, 4, 0, 4);
    rgbquad(&dib, 0, 0, 0), rgbquad(&dib, 255, 0, 0), rgbquad(&dib, 0, 255, 0), rgbquad(&dib, 0, 0, 255);
    for (int r = 0; r < 32; r++)
        for (int x = 0; x < 32; x += 2)
            p8(&dib, ((x + r) % 4) << 4 | ((x + 1 + r) % 4));
    for (int r = 0; r < 32; r++) {
        uint32_t m = 0;
        for (int x = 0; x < 32; x++)
            if (x % 3 == 0)
                m |= 0x80u >> (x & 7) << (8 * (x >> 3)); /* byte x/8, bit 7 - x%8 */
        p32(&dib, m);
    }
    const uint32_t pal[4] = {argb(255, 0, 0, 0), argb(255, 255, 0, 0), argb(255, 0, 255, 0),
                             argb(255, 0, 0, 255)};
    for (int oy = 0; oy < 32; oy++)
        for (int x = 0; x < 32; x++) {
            uint32_t c = pal[(x + (31 - oy)) % 4];
            want[oy * 32 + x] = x % 3 == 0 ? c & 0x00FFFFFFu : c;
        }
    rc = gp_decode_dib(dib.b, dib.n, 1, &d);
    CHECK(rc == GP_DEC_OK, "icon 4 bpp: decodes");
    if (rc == GP_DEC_OK) {
        check_pixels("icon 4 bpp with AND mask", &d, want, 32, 32);
        CHECK(d.pixel_format == GP_PF_32BPP_ARGB, "icon 4 bpp: 32bppArgb");
        CHECK(d.palette_count == 16 && d.indices && d.indices[0] == (uint8_t)((0 + 31) % 4),
              "icon 4 bpp: palette and indices kept");
        gp_decoded_free(&d);
    }
    /* the same bytes as a plain DIB: the header height is the image height of 64 and the data too short */
    rc = gp_decode_dib(dib.b, dib.n, 0, &d);
    CHECK(rc == GP_DEC_BAD_DATA, "plain 32x64 DIB with too little data: bad data");
    fuzz_one(dib.b, dib.n);
    {
        buf f = {0};
        wrap_file(&f, &dib, 14 + 40 + 16);
        fuzz("icon 4 bpp DIB", f.b, f.n);
    }
    /* the AND mask is missing: ignored, the image decodes opaque */
    rc = gp_decode_dib(dib.b, dib.n - 100, 1, &d);
    CHECK(rc == GP_DEC_OK, "icon with the AND mask cut short: decodes");
    if (rc == GP_DEC_OK) {
        int opaque = 1;
        for (int i = 0; i < 32 * 32; i++)
            opaque &= d.pixels[i] >> 24 == 255;
        CHECK(opaque, "icon with a cut AND mask: image is opaque");
        gp_decoded_free(&d);
    }

    /* 32 bpp with real alpha: the AND mask (all set) is ignored */
    buf a = {0};
    info_header(&a, 40, 32, 64, 32, 0, 0);
    for (int r = 0; r < 32; r++)
        for (int x = 0; x < 32; x++)
            p32(&a, argb(x == 0 ? 0 : x * 8, r, x, 7));
    for (int i = 0; i < 32; i++)
        p32(&a, 0xFFFFFFFFu);
    for (int oy = 0; oy < 32; oy++)
        for (int x = 0; x < 32; x++)
            want[oy * 32 + x] = argb(x == 0 ? 0 : x * 8, 31 - oy, x, 7);
    rc = gp_decode_dib(a.b, a.n, 1, &d);
    CHECK(rc == GP_DEC_OK, "icon 32 bpp with alpha: decodes");
    if (rc == GP_DEC_OK) {
        check_pixels("icon 32 bpp alpha wins over the mask", &d, want, 32, 32);
        CHECK(d.indices == NULL && d.palette_count == 0, "icon 32 bpp: no palette");
        gp_decoded_free(&d);
    }

    /* 32 bpp with an all-zero alpha channel: opaque, the AND mask makes odd columns transparent */
    buf z = {0};
    info_header(&z, 40, 32, 64, 32, 0, 0);
    for (int r = 0; r < 32; r++)
        for (int x = 0; x < 32; x++)
            p32(&z, argb(0, r, x, 9));
    for (int r = 0; r < 32; r++)
        p32(&z, 0x55555555u); /* bit 7 - x%8 of each byte: set for odd x */
    for (int oy = 0; oy < 32; oy++)
        for (int x = 0; x < 32; x++)
            want[oy * 32 + x] = argb(x % 2 ? 0 : 255, 31 - oy, x, 9);
    rc = gp_decode_dib(z.b, z.n, 1, &d);
    CHECK(rc == GP_DEC_OK, "icon 32 bpp without alpha: decodes");
    if (rc == GP_DEC_OK) {
        check_pixels("icon 32 bpp zero alpha uses the mask", &d, want, 32, 32);
        gp_decoded_free(&d);
    }

    /* 1 bpp icon, odd size 9x5: mask rows are padded to 4 bytes too */
    buf o = {0};
    info_header(&o, 40, 9, 10, 1, 0, 2);
    rgbquad(&o, 0, 0, 0), rgbquad(&o, 255, 255, 255);
    for (int r = 0; r < 5; r++)
        p32(&o, 0x000080FFu); /* bytes FF 80 00 00: all nine pixels set */
    for (int r = 0; r < 5; r++)
        p32(&o, 0); /* nothing transparent */
    rc = gp_decode_dib(o.b, o.n, 1, &d);
    CHECK(rc == GP_DEC_OK, "icon 1 bpp 9x5: decodes");
    if (rc == GP_DEC_OK) {
        int ok = d.width == 9 && d.height == 5;
        for (int i = 0; ok && i < 45; i++)
            ok = d.pixels[i] == argb(255, 255, 255, 255);
        CHECK(ok, "icon 1 bpp 9x5: pixels");
        gp_decoded_free(&d);
    }
    /* RLE in an icon makes no sense */
    buf rl = {0};
    info_header(&rl, 40, 2, 4, 8, 1, 0);
    CHECK(gp_decode_dib(rl.b, rl.n, 1, &d) == GP_DEC_BAD_DATA, "icon RLE: bad data");
}

/* Every 16 bit value of a 5-5-5 and a 5-6-5 image widens by bit replication: a full channel is 255
 * and 5 bits abcde become abcdeabc. 256x256 pixels cover all 65536 values. */
static void test_widening(void)
{
    for (int variant = 0; variant < 2; variant++) {
        size_t total = 124 + 256 * 256 * 2;
        uint8_t *f = malloc(14 + total);
        memset(f, 0, 14 + total);
        f[0] = 'B', f[1] = 'M';
        f[10] = 14 + 124;
        uint8_t *h = f + 14;
        h[0] = 124, h[4] = 0, h[5] = 1, h[8] = 0, h[9] = 1; /* 256 x 256 */
        h[12] = 1, h[14] = 16;
        h[16] = 3;
        uint32_t m[3] = {variant ? 0xF800 : 0x7C00, variant ? 0x07E0 : 0x03E0, 0x001F};
        for (int i = 0; i < 3; i++)
            for (int k = 0; k < 4; k++)
                h[40 + 4 * i + k] = (uint8_t)(m[i] >> (8 * k));
        for (int i = 0; i < 65536; i++)
            f[14 + 124 + 2 * i] = (uint8_t)i, f[14 + 124 + 2 * i + 1] = (uint8_t)(i >> 8);
        gp_decoded d;
        int rc = gp_decode_bmp(f, 14 + total, &d);
        int ok = rc == GP_DEC_OK && d.width == 256 && d.height == 256;
        for (int i = 0; ok && i < 65536; i++) {
            unsigned r5 = variant ? i >> 11 : i >> 10 & 31, g = variant ? i >> 5 & 63 : i >> 5 & 31,
                     b5 = i & 31;
            unsigned rr = r5 << 3 | r5 >> 2, bb = b5 << 3 | b5 >> 2;
            unsigned gg = variant ? g << 2 | g >> 4 : g << 3 | g >> 2;
            /* bottom-up: pixel i is stored in file row i / 256 */
            uint32_t got = d.pixels[(size_t)(255 - i / 256) * 256 + i % 256];
            ok = got == argb(255, rr, gg, bb);
        }
        CHECK(ok, "16 bpp %s: all 65536 values widen by bit replication", variant ? "565" : "555");
        if (rc == GP_DEC_OK)
            gp_decoded_free(&d);
        free(f);
    }
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s FIXTURE_DIR\n", argv[0]);
        return 2;
    }
    char path[512];
    setvbuf(stdout, NULL, _IOLBF, 0); /* a crash must not swallow the lines before it */
    snprintf(path, sizeof path, "%s/manifest", argv[1]);
    FILE *m = fopen(path, "r");
    if (!m) {
        fprintf(stderr, "no manifest in %s\n", argv[1]);
        return 2;
    }
    char name[128], flags[128];
    int ia;
    unsigned pf;
    while (fscanf(m, "%127s %d %x %127s", name, &ia, &pf, flags) == 4)
        fixture(argv[1], name, ia, pf, flags);
    fclose(m);

    test_rle8();
    test_rle4();
    test_core_and_os2();
    test_bit_depths();
    test_errors();
    test_icon();
    test_widening();

    printf("%s: %d checks, %d failed\n", fails ? "FAIL" : "PASS", checks, fails);
    return fails ? 1 : 0;
}
