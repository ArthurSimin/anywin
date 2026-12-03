/* Native unit test for runtime/gdiplus_ico.c (the GDI+ ico/cur decoder).
 * Built by tests/gdiplus_ico.sh with ASan + UBSan against the real codec sources.
 *
 * Usage: gdiplus_ico_unit [fixture-dir]
 *  - without an argument: directory-level tests on crafted files (entry ranking, bounds, cursor
 *    type, "0 means 256") that need no PNG or DIB decoder, and robustness runs on crafted files;
 *  - with a directory: also pixel tests against ImageMagick's decode of the same entries
 *    (<name>.ico, <name>.<N>.rgba, <name>.<N>.dim, written by the script) and robustness runs on the
 *    fixtures. Checks that need gp_decode_png or gp_decode_dib print "skip" while that decoder is
 *    still a placeholder (answers GP_DEC_UNSUPPORTED for valid input).
 * Output: one "ok", "FAIL" or "skip" line per check, then "PASS" or "FAIL". Exit 0 only without FAIL. */
#include "gdiplus_codec.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* must match gdiplus_ico.c: the ranking helper is exported for this test */
typedef struct gp_ico_cand {
    uint32_t off, size;
    int width, height, bpp, index, is_png;
} gp_ico_cand;
int gp_ico_candidates(const uint8_t *d, size_t n, gp_ico_cand **out, int *count);

static int n_ok, n_fail, n_skip;

static void check(int cond, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    printf(cond ? "ok " : "FAIL ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
    cond ? n_ok++ : n_fail++;
}

static void skip(const char *why, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    printf("skip ");
    vprintf(fmt, ap);
    printf(" (%s)\n", why);
    va_end(ap);
    n_skip++;
}

/* ---- crafted files ---- */

static void p16(uint8_t *p, unsigned v) { p[0] = v, p[1] = v >> 8; }
static void p32(uint8_t *p, uint32_t v) { p16(p, v & 0xffff), p16(p + 2, v >> 16); }

/* One directory entry plus its payload. off_set/size_set >= 0 override the field written to the
 * directory (the payload is still laid out sequentially after the directory). */
typedef struct {
    int w, h, colors, planes, bits; /* directory bytes/words as written */
    const uint8_t *payload;
    uint32_t payload_len;
    int64_t off_set, size_set;
} ent;

static size_t build(uint8_t *buf, int type, int count, const ent *e)
{
    size_t pos = 6 + (size_t)count * 16;
    p16(buf, 0), p16(buf + 2, type), p16(buf + 4, count);
    for (int i = 0; i < count; i++) {
        uint8_t *d = buf + 6 + i * 16;
        d[0] = e[i].w, d[1] = e[i].h, d[2] = e[i].colors, d[3] = 0;
        p16(d + 4, e[i].planes), p16(d + 6, e[i].bits);
        p32(d + 8, e[i].size_set >= 0 ? (uint32_t)e[i].size_set : e[i].payload_len);
        p32(d + 12, e[i].off_set >= 0 ? (uint32_t)e[i].off_set : (uint32_t)pos);
        memcpy(buf + pos, e[i].payload, e[i].payload_len);
        pos += e[i].payload_len;
    }
    return pos;
}

/* fake entry payloads: only the headers are real, which is all the ranking reads */
static uint8_t blobs[16][256];
static int nblob;

static const uint8_t *dib_blob(int w, int h2, int bpp, uint32_t *len)
{
    uint8_t *b = blobs[nblob++];
    memset(b, 0, 256);
    p32(b, 40), p32(b + 4, (uint32_t)w), p32(b + 8, (uint32_t)h2), p16(b + 12, 1), p16(b + 14, bpp);
    *len = 120;
    return b;
}

static const uint8_t *core_blob(int w, int h2, int bpp, uint32_t *len)
{
    uint8_t *b = blobs[nblob++];
    memset(b, 0, 256);
    p32(b, 12), p16(b + 4, w), p16(b + 6, h2), p16(b + 8, 1), p16(b + 10, bpp);
    *len = 64;
    return b;
}

static const uint8_t *png_blob(uint32_t w, uint32_t h, int depth, int ctype, uint32_t *len)
{
    uint8_t *b = blobs[nblob++];
    memset(b, 0, 256);
    memcpy(b, "\x89PNG\r\n\x1a\n", 8);
    p32(b + 8, 0x0d000000); /* length 13, big endian */
    memcpy(b + 12, "IHDR", 4);
    for (int i = 0; i < 4; i++)
        b[16 + i] = w >> (24 - 8 * i), b[20 + i] = h >> (24 - 8 * i);
    b[24] = depth, b[25] = ctype;
    *len = 100;
    return b;
}

static const uint8_t *junk_blob(uint32_t *len)
{
    uint8_t *b = blobs[nblob++];
    memset(b, 0xA5, 256);
    *len = 80;
    return b;
}

static ent mk(int w, int h, int planes, int bits, const uint8_t *pl, uint32_t len)
{
    ent e = {w, h, 0, planes, bits, pl, len, -1, -1};
    return e;
}

static uint8_t file[4096];

/* the rank of the entries as the directory indices, best first, e.g. "2,0,1" */
static void order_str(const uint8_t *f, size_t n, char *s, size_t cap, int *rc_out)
{
    gp_ico_cand *c;
    int cnt;
    int rc = gp_ico_candidates(f, n, &c, &cnt);
    s[0] = 0;
    if (rc_out)
        *rc_out = rc;
    for (int i = 0; rc == GP_DEC_OK && i < cnt; i++)
        snprintf(s + strlen(s), cap - strlen(s), "%s%d", i ? "," : "", c[i].index);
    free(c);
}

static void dir_tests(void)
{
    char s[128];
    int rc;
    uint32_t l1, l2, l3, l4;
    size_t n;

    /* largest area first; the directory is deliberately wrong (the smallest claims 255x255, the
     * largest 1x1), so the data header must win */
    nblob = 0;
    const uint8_t *a = dib_blob(16, 32, 32, &l1), *b = dib_blob(48, 96, 32, &l2), *c = dib_blob(32, 64, 32, &l3);
    ent e1[3] = {mk(255, 255, 1, 32, a, l1), mk(1, 1, 1, 32, b, l2), mk(32, 32, 1, 32, c, l3)};
    n = build(file, 1, 3, e1);
    order_str(file, n, s, sizeof s, &rc);
    check(rc == GP_DEC_OK && !strcmp(s, "1,2,0"), "rank by data area, not directory (got %s)", s);

    /* non-square: 64x8 (512) beats 20x20 (400) */
    nblob = 0;
    a = dib_blob(64, 16, 8, &l1), b = dib_blob(20, 40, 32, &l2);
    ent e2[2] = {mk(20, 20, 1, 32, b, l2), mk(64, 8, 1, 8, a, l1)};
    n = build(file, 1, 2, e2);
    order_str(file, n, s, sizeof s, 0);
    check(!strcmp(s, "1,0"), "rank by area, not by the larger side (got %s)", s);

    /* equal area: highest depth from the data, the directory's wBitCount lies (0 for the 32 bpp one) */
    nblob = 0;
    a = dib_blob(32, 64, 4, &l1), b = dib_blob(32, 64, 32, &l2), c = dib_blob(32, 64, 8, &l3);
    ent e3[3] = {mk(32, 32, 1, 32, a, l1), mk(32, 32, 0, 0, b, l2), mk(32, 32, 1, 1, c, l3)};
    n = build(file, 1, 3, e3);
    order_str(file, n, s, sizeof s, 0);
    check(!strcmp(s, "1,2,0"), "equal size: highest depth from the DIB header (got %s)", s);

    /* area beats depth */
    nblob = 0;
    a = dib_blob(32, 64, 32, &l1), b = dib_blob(48, 96, 4, &l2);
    ent e4[2] = {mk(32, 32, 1, 32, a, l1), mk(48, 48, 1, 4, b, l2)};
    n = build(file, 1, 2, e4);
    order_str(file, n, s, sizeof s, 0);
    check(!strcmp(s, "1,0"), "area outranks depth (got %s)", s);

    /* fully equal: the first in the directory */
    nblob = 0;
    a = dib_blob(16, 32, 32, &l1), b = dib_blob(16, 32, 32, &l2), c = dib_blob(16, 32, 32, &l3);
    ent e5[3] = {mk(16, 16, 1, 32, a, l1), mk(16, 16, 1, 32, b, l2), mk(16, 16, 1, 32, c, l3)};
    n = build(file, 1, 3, e5);
    order_str(file, n, s, sizeof s, 0);
    check(!strcmp(s, "0,1,2"), "full tie keeps directory order (got %s)", s);

    /* PNG entries: IHDR size and depth (RGBA8 = 32, RGB8 = 24, palette 4 = 4, gray alpha 16 = 32) */
    nblob = 0;
    a = png_blob(256, 256, 8, 6, &l1), b = png_blob(256, 256, 8, 2, &l2), c = png_blob(256, 256, 4, 3, &l3);
    const uint8_t *d4 = png_blob(256, 256, 16, 4, &l4);
    ent e6[4] = {mk(0, 0, 1, 4, c, l3), mk(0, 0, 1, 24, b, l2), mk(0, 0, 0, 0, a, l1), mk(0, 0, 0, 0, d4, l4)};
    n = build(file, 1, 4, e6);
    gp_ico_cand *cand;
    int cnt;
    rc = gp_ico_candidates(file, n, &cand, &cnt);
    check(rc == GP_DEC_OK && cnt == 4 && cand[0].is_png && cand[0].width == 256 && cand[0].height == 256 &&
              cand[0].bpp == 32 && cand[3].bpp == 4 && cand[1].bpp == 32 && cand[2].bpp == 24,
          "PNG entries: IHDR dimensions and depth (bpp %d %d %d %d)", cnt > 3 ? cand[0].bpp : -1,
          cnt > 3 ? cand[1].bpp : -1, cnt > 3 ? cand[2].bpp : -1, cnt > 3 ? cand[3].bpp : -1);
    free(cand);

    /* a PNG larger than 256 in a directory that says 0 (= 256): the data wins */
    nblob = 0;
    a = png_blob(512, 512, 8, 6, &l1), b = png_blob(256, 256, 8, 6, &l2);
    ent e7[2] = {mk(0, 0, 1, 32, b, l2), mk(0, 0, 1, 32, a, l1)};
    n = build(file, 1, 2, e7);
    rc = gp_ico_candidates(file, n, &cand, &cnt);
    check(rc == GP_DEC_OK && cand[0].index == 1 && cand[0].width == 512, "PNG data size beats the directory's 0 = 256");
    free(cand);

    /* "0 means 256": for entries whose data header cannot be read the directory is used */
    nblob = 0;
    a = junk_blob(&l1), b = junk_blob(&l2), c = junk_blob(&l3);
    const uint8_t *j4 = junk_blob(&l4);
    ent e8[4] = {mk(0, 0, 1, 32, a, l1), mk(0, 16, 1, 32, b, l2), mk(255, 0, 1, 32, c, l3), mk(16, 16, 1, 32, j4, l4)};
    n = build(file, 1, 4, e8);
    rc = gp_ico_candidates(file, n, &cand, &cnt);
    check(rc == GP_DEC_OK && cnt == 4 && cand[0].index == 0 && cand[0].width == 256 && cand[0].height == 256,
          "directory 0x0 means 256x256 when the data is unreadable");
    check(rc == GP_DEC_OK && cand[1].index == 2 && cand[1].width == 255 && cand[1].height == 256,
          "directory 255x0 is 255x256");
    check(rc == GP_DEC_OK && cand[2].index == 1 && cand[2].width == 256 && cand[2].height == 16,
          "directory 0x16 is 256x16");
    free(cand);

    /* DIB header variants: core header (12 bytes, 16 bit fields), negative height, odd sizes */
    nblob = 0;
    a = core_blob(8, 16, 4, &l1), b = dib_blob(12, -48, 24, &l2);
    ent e9[2] = {mk(8, 8, 1, 4, a, l1), mk(12, 24, 1, 24, b, l2)};
    n = build(file, 1, 2, e9);
    rc = gp_ico_candidates(file, n, &cand, &cnt);
    check(rc == GP_DEC_OK && cnt == 2 && cand[0].index == 1 && cand[0].width == 12 && cand[0].height == 24 &&
              cand[0].bpp == 24 && cand[1].width == 8 && cand[1].height == 8 && cand[1].bpp == 4,
          "core header and negative height: image height is half the DIB height");
    free(cand);

    /* cursor: type 2 is accepted, the hotspot in planes/bitcount is no depth; same ranking */
    nblob = 0;
    a = dib_blob(32, 64, 1, &l1), b = dib_blob(32, 64, 8, &l2), c = junk_blob(&l3);
    ent e10[3] = {mk(32, 32, 0xFFFF, 0xFFFF, a, l1), mk(32, 32, 3, 5, b, l2), mk(32, 32, 0x7777, 0x7777, c, l3)};
    n = build(file, 2, 3, e10);
    order_str(file, n, s, sizeof s, &rc);
    check(rc == GP_DEC_OK && !strcmp(s, "1,0,2"), "cursor file: ranked by data depth, hotspot ignored (got %s)", s);
    file[2] = 3;
    order_str(file, n, s, sizeof s, &rc);
    check(rc == GP_DEC_BAD_DATA, "type 3 is not an icon directory");
    file[2] = 0;
    order_str(file, n, s, sizeof s, &rc);
    check(rc == GP_DEC_BAD_DATA, "type 0 is not an icon directory");
    file[2] = 1, file[0] = 1;
    order_str(file, n, s, sizeof s, &rc);
    check(rc == GP_DEC_BAD_DATA, "reserved word must be 0");
    file[0] = 0, p16(file + 4, 0);
    order_str(file, n, s, sizeof s, &rc);
    check(rc == GP_DEC_BAD_DATA, "zero entries");

    /* bounds: each bad entry is ignored, the good one is still found */
    nblob = 0;
    a = dib_blob(16, 32, 32, &l1), b = dib_blob(48, 96, 32, &l2);
    ent e11[2] = {mk(16, 16, 1, 32, a, l1), mk(48, 48, 1, 32, b, l2)};
    struct {
        const char *what;
        int64_t off, size;
    } bad[] = {
        {"size larger than the file", -1, 100000},
        {"offset past the end", 100000, 120},
        {"offset + size ends one byte past the end", 0, 0}, /* patched below */
        {"32-bit wraparound of offset + size", 0xFFFFFFF0, 0x40},
        {"offset 0xFFFFFFFF", 0xFFFFFFFFLL, 1},
        {"size 0", -1, 0},
        {"offset inside the directory", 6, 120},
        {"offset 0", 0, 120},
        {"size 0xFFFFFFFF", -1, 0xFFFFFFFFLL},
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        ent e[2] = {e11[0], e11[1]};
        n = build(file, 1, 2, e);
        if (i == 2)
            e[1].off_set = (int64_t)(n - e[1].payload_len + 1), e[1].size_set = -1;
        else
            e[1].off_set = bad[i].off, e[1].size_set = bad[i].size;
        n = build(file, 1, 2, e);
        order_str(file, n, s, sizeof s, &rc);
        check(rc == GP_DEC_OK && !strcmp(s, "0"), "bounds: %s -> entry skipped (got %s)", bad[i].what, s);
    }

    /* no usable entry at all: BAD_DATA, nothing to free */
    {
        ent e[1] = {e11[0]};
        e[0].off_set = 5000, e[0].size_set = -1;
        n = build(file, 1, 1, e);
        gp_decoded d;
        memset(&d, 0x55, sizeof d);
        rc = gp_decode_ico(file, n, &d);
        check(rc == GP_DEC_BAD_DATA && d.pixels == NULL && d.indices == NULL && d.frames == NULL,
              "only out-of-range entries: BAD_DATA, nothing allocated");
    }

    /* truncated directory: 5 entries announced, room for 2 */
    nblob = 0;
    a = dib_blob(16, 32, 32, &l1);
    ent e12[1] = {mk(16, 16, 1, 32, a, l1)};
    n = build(file, 1, 1, e12);
    p16(file + 4, 5);
    rc = gp_decode_ico(file, 6 + 32, &(gp_decoded){0});
    check(rc == GP_DEC_BAD_DATA, "directory announcing more entries than the file holds");
    rc = gp_decode_ico(file, 0, &(gp_decoded){0});
    check(rc == GP_DEC_BAD_DATA, "empty input");
    rc = gp_decode_ico(file, 5, &(gp_decoded){0});
    check(rc == GP_DEC_BAD_DATA, "5 byte input");
    rc = gp_decode_ico(NULL, 100, &(gp_decoded){0});
    check(rc == GP_DEC_BAD_DATA, "NULL input");

    /* overlapping entries are legal (shared data) and stay inside the file */
    nblob = 0;
    a = dib_blob(16, 32, 32, &l1);
    ent e13[2] = {mk(16, 16, 1, 32, a, l1), mk(16, 16, 1, 32, a, l1)};
    e13[1].off_set = 6 + 32, e13[1].size_set = 60;
    n = build(file, 1, 2, e13);
    order_str(file, n, s, sizeof s, &rc);
    check(rc == GP_DEC_OK && !strcmp(s, "0,1"), "overlapping entries are accepted (got %s)", s);

    /* the maximum directory: 65535 entries, none usable, must be quick and clean */
    {
        size_t big = 6 + 65535u * 16;
        uint8_t *f = calloc(1, big);
        p16(f + 2, 1), p16(f + 4, 65535);
        for (int i = 0; i < 65535; i++)
            p32(f + 6 + i * 16 + 8, 10), p32(f + 6 + i * 16 + 12, (uint32_t)big + 1);
        rc = gp_decode_ico(f, big, &(gp_decoded){0});
        check(rc == GP_DEC_BAD_DATA, "65535 entries, all outside the file");
        /* now all usable (point into the directory-free tail): sorting 65535 candidates */
        f = realloc(f, big + 256);
        memset(f + big, 0, 256);
        p32(f + big, 40), p32(f + big + 4, 16), p32(f + big + 8, 32), p16(f + big + 14, 32);
        for (int i = 0; i < 65535; i++)
            p32(f + 6 + i * 16 + 8, 60), p32(f + 6 + i * 16 + 12, (uint32_t)big);
        gp_decoded d;
        rc = gp_decode_ico(f, big + 256, &d);
        if (rc == GP_DEC_OK)
            gp_decoded_free(&d);
        check(rc != GP_DEC_NO_MEMORY, "65535 usable entries are ranked without trouble (rc %d)", rc);
        free(f);
    }
}

/* ---- files ---- */

static uint8_t *slurp(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(sz ? (size_t)sz : 1);
    if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) {
        free(b), fclose(f);
        return NULL;
    }
    fclose(f);
    *n = (size_t)sz;
    return b;
}

static const char *fixdir;

/* Everything a successful decode promises, and a read of every pixel so ASan sees the buffer. */
static int result_sane(const gp_decoded *d)
{
    if (d->format != GP_IMG_ICO || d->pixel_format != GP_PF_32BPP_ARGB || d->width <= 0 || d->height <= 0 ||
        !d->pixels || d->palette_count != 0 || d->indices || d->frame_count != 1 || d->frames || d->delays ||
        d->dpi_x != 0 || d->dpi_y != 0 || d->palette_has_alpha)
        return 0;
    volatile uint32_t x = 0;
    for (size_t i = 0; i < (size_t)d->width * (size_t)d->height; i++)
        x ^= d->pixels[i];
    (void)x;
    return 1;
}

static unsigned long long rng_state = 88172645463325252ULL;
static unsigned rnd(void)
{
    rng_state ^= rng_state << 13, rng_state ^= rng_state >> 7, rng_state ^= rng_state << 17;
    return (unsigned)(rng_state >> 16);
}

/* decode, accept an error or a sane image, never anything else */
static int decode_once(const uint8_t *buf, size_t n)
{
    gp_decoded d;
    int rc = gp_decode_ico(buf, n, &d);
    if (rc == GP_DEC_OK) {
        int s = result_sane(&d);
        gp_decoded_free(&d);
        return s;
    }
    return rc == GP_DEC_BAD_DATA || rc == GP_DEC_UNSUPPORTED || rc == GP_DEC_NO_MEMORY;
}

static void robustness(const char *name, const uint8_t *orig, size_t n)
{
    uint8_t *buf = malloc(n);
    int bad = 0;
    /* Every input is copied into an allocation of exactly its size, so a read past the end is an
     * ASan report. Truncations: every length up to 600, then about 300 spread over the rest. */
    size_t step = n > 600 ? (n - 600) / 300 + 1 : 1;
    for (size_t l = 0; l < n && !bad; l += l < 600 ? 1 : step) {
        uint8_t *tight = malloc(l ? l : 1);
        memcpy(tight, orig, l);
        if (!decode_once(tight, l))
            bad = 1;
        free(tight);
    }
    check(!bad, "%s: truncated at every length is an error or a valid image", name);
    /* random byte flips, half of them in the first 128 bytes (directory and the first headers) */
    bad = 0;
    for (int t = 0; t < 400 && !bad; t++) {
        memcpy(buf, orig, n);
        int flips = 1 + (int)(rnd() % 8);
        for (int k = 0; k < flips; k++) {
            size_t pos = (rnd() & 1) ? rnd() % (n < 128 ? n : 128) : rnd() % n;
            buf[pos] = (rnd() % 3 == 0) ? (uint8_t)(rnd() & 1 ? 0xFF : 0x00) : (uint8_t)rnd();
        }
        uint8_t *tight = malloc(n);
        memcpy(tight, buf, n);
        if (!decode_once(tight, n))
            bad = 1;
        free(tight);
    }
    check(!bad, "%s: 400 random byte-flip variants give an error or a valid image", name);
    free(buf);
}

static void robustness_crafted(void)
{
    uint32_t l1, l2, l3;
    nblob = 0;
    const uint8_t *a = dib_blob(16, 32, 32, &l1), *b = png_blob(64, 64, 8, 6, &l2), *c = core_blob(8, 16, 4, &l3);
    ent e[3] = {mk(16, 16, 1, 32, a, l1), mk(64, 64, 1, 32, b, l2), mk(8, 8, 1, 4, c, l3)};
    size_t n = build(file, 1, 3, e);
    robustness("crafted entries", file, n);
}

/* ---- pixel tests ---- */

/* Decode FILE and compare with ImageMagick's decode of entry `want` (<name>.<want>.rgba). The
 * transparent pixels' color is not compared: a fully transparent pixel has no color. */
static void compare_entry(const char *label, const uint8_t *buf, size_t n, const char *name, int want_index)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s.%d.rgba", fixdir, name, want_index);
    size_t rn;
    uint8_t *rgba = slurp(path, &rn);
    snprintf(path, sizeof path, "%s/%s.%d.dim", fixdir, name, want_index);
    FILE *f = fopen(path, "r");
    int ew = 0, eh = 0;
    if (!rgba || !f || fscanf(f, "%d %d", &ew, &eh) != 2 || (size_t)ew * eh * 4 != rn) {
        check(0, "%s: expected data for entry %d missing or inconsistent", label, want_index);
        if (f)
            fclose(f);
        free(rgba);
        return;
    }
    fclose(f);

    gp_decoded d;
    int rc = gp_decode_ico(buf, n, &d);
    if (rc == GP_DEC_UNSUPPORTED) {
        skip("png/dib decoder not available yet", "%s: pixels of entry %d vs magick", label, want_index);
        free(rgba);
        return;
    }
    if (rc != GP_DEC_OK) {
        check(0, "%s: decode failed (%d)", label, rc);
        free(rgba);
        return;
    }
    int sane = result_sane(&d);
    check(sane, "%s: result is ICO, 32bppARGB, not indexed, one frame, no dpi", label);
    check(d.width == ew && d.height == eh, "%s: size %dx%d is entry %d's size %dx%d", label, d.width, d.height,
          want_index, ew, eh);
    long diff = 0, first = -1;
    if (d.width == ew && d.height == eh) {
        for (long i = 0; i < (long)ew * eh; i++) {
            const uint8_t *r = rgba + i * 4;
            uint32_t want = (uint32_t)r[3] << 24 | r[0] << 16 | r[1] << 8 | r[2];
            uint32_t got = d.pixels[i];
            if (!r[3] && (got >> 24) == 0)
                continue;
            if (got != want) {
                if (first < 0)
                    first = i;
                diff++;
            }
        }
    }
    if (diff)
        printf("  first mismatch at pixel %ld: got %08x, magick %02x%02x%02x%02x (r g b a)\n", first,
               d.pixels[first], rgba[first * 4], rgba[first * 4 + 1], rgba[first * 4 + 2], rgba[first * 4 + 3]);
    check(diff == 0, "%s: pixels of entry %d equal magick's (%ld differ)", label, want_index, diff);
    gp_decoded_free(&d);
    free(rgba);
}

/* the picked directory index must be `want` and carry the expected depth, then compare pixels */
static void pixel_case(const char *name, int want_index, int want_bpp, int want_png)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s.ico", fixdir, name);
    size_t n;
    uint8_t *buf = slurp(path, &n);
    if (!buf) {
        check(0, "%s: fixture missing", name);
        return;
    }
    gp_ico_cand *c;
    int cnt;
    int rc = gp_ico_candidates(buf, n, &c, &cnt);
    check(rc == GP_DEC_OK && c[0].index == want_index && c[0].bpp == want_bpp && !!c[0].is_png == want_png,
          "%s: selects entry %d (%d bpp, %s) (got entry %d, %d bpp)", name, want_index, want_bpp,
          want_png ? "PNG" : "DIB", rc == GP_DEC_OK ? c[0].index : -1, rc == GP_DEC_OK ? c[0].bpp : -1);
    free(c);
    compare_entry(name, buf, n, name, want_index);
    robustness(name, buf, n);
    free(buf);
}

/* multi.ico with the directory entries in reverse order must still pick the largest (and decode
 * the same pixels); and with the largest entry's data damaged it must fall back to the next best */
static void multi_variants(void)
{
    char path[512];
    snprintf(path, sizeof path, "%s/multi.ico", fixdir);
    size_t n;
    uint8_t *buf = slurp(path, &n);
    if (!buf || n < 6 + 4 * 16) {
        check(0, "multi.ico fixture missing");
        free(buf);
        return;
    }
    unsigned num = buf[4] | buf[5] << 8;
    uint8_t *rev = malloc(n);
    memcpy(rev, buf, n);
    for (unsigned i = 0; i < num; i++)
        memcpy(rev + 6 + i * 16, buf + 6 + (num - 1 - i) * 16, 16);
    compare_entry("multi.ico, directory reversed", rev, n, "multi", 0);

    /* break the PNG signature of the 256 entry: it is no PNG any more and no DIB either */
    uint32_t off = buf[6 + 12] | buf[6 + 13] << 8 | buf[6 + 14] << 16 | (uint32_t)buf[6 + 15] << 24;
    memcpy(rev, buf, n);
    if (off < n)
        rev[off] = 0x00;
    gp_decoded d;
    int rc = gp_decode_ico(rev, n, &d);
    if (rc == GP_DEC_UNSUPPORTED)
        skip("png/dib decoder not available yet", "multi.ico, best entry damaged: falls back to the next");
    else {
        check(rc == GP_DEC_OK && d.width == 48 && d.height == 48,
              "multi.ico, best entry damaged: falls back to the next best (48x48; rc %d, %dx%d)", rc,
              rc == GP_DEC_OK ? d.width : 0, rc == GP_DEC_OK ? d.height : 0);
        if (rc == GP_DEC_OK)
            gp_decoded_free(&d);
        compare_entry("multi.ico, best entry damaged", rev, n, "multi", 1);
    }
    free(rev);
    free(buf);
}

int main(int argc, char **argv)
{
    dir_tests();
    robustness_crafted();
    if (argc > 1) {
        fixdir = argv[1];
        pixel_case("multi", 0, 32, 1);     /* 256 (PNG), 48, 32, 16 */
        multi_variants();
        pixel_case("bmponly", 0, 32, 0);   /* 48, 32, 16, all DIB */
        pixel_case("bmp4", 0, 4, 0);       /* one 32x32 4 bpp entry with transparency */
        pixel_case("bmp8", 0, 8, 0);       /* 8 bpp */
        pixel_case("bmp1", 0, 1, 0);       /* 1 bpp */
        pixel_case("bmp32", 0, 32, 0);     /* 32 bpp with an alpha channel */
        pixel_case("mixed", 2, 32, 0);     /* 32x32 at 4, 8 and 32 bpp: the deepest */
        pixel_case("cursor", 0, 32, 0);    /* .cur */
    }
    printf("%s: %d ok, %d skipped, %d failed\n", n_fail ? "FAIL" : "PASS", n_ok, n_skip, n_fail);
    return n_fail ? 1 : 0;
}
