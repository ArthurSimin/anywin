/* Native unit test of runtime/gdiplus_png.c (driven by tests/gdiplus_png.sh).
 *
 *   gdiplus_png_unit NAME FILE.png FILE.rgba ctype depth pixel_format palette_count dpi_x dpi_y
 *
 * FILE.rgba is what `magick FILE.png -depth 8 rgba:FILE.rgba` wrote: the reference for every pixel.
 * ctype/depth are the IHDR values the fixture is meant to have (checked, so that ImageMagick
 * silently choosing another encoding cannot turn a test into a different one); pixel_format is the
 * expected GP_PF_* in hex, palette_count -1 means "do not care" and dpi < 0 means "none".
 *
 * After the exact comparison the same file is damaged in many ways (truncation at every length of
 * a coarse grid, random byte flips with and without the chunk CRC repaired, chunk rule violations)
 * and must never crash or trip ASan/UBSan; a truncated file must never decode.
 * One "ok ..." or "FAIL ..." line per check; exit 0 when nothing failed. */
#include "gdiplus_codec.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static const char *name;

#define FAIL(...)                                                                                  \
    do {                                                                                           \
        printf("FAIL %s: ", name);                                                                 \
        printf(__VA_ARGS__);                                                                       \
        printf("\n");                                                                              \
        failures++;                                                                                \
    } while (0)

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

static uint32_t crc32_ref(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++)
            c = (c >> 1) ^ (0xEDB88320u & -(c & 1));
    }
    return ~c;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24), p[1] = (uint8_t)(v >> 16), p[2] = (uint8_t)(v >> 8), p[3] = (uint8_t)v;
}

static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

/* Rewrites the CRC of every chunk that fits in the buffer, so that a mutation reaches the parser
 * behind the checksum. */
static void fix_crcs(uint8_t *d, size_t n)
{
    size_t pos = 8;
    while (pos + 12 <= n) {
        uint32_t len = get32(d + pos);
        if (len > n - pos - 12)
            break;
        put32(d + pos + 8 + len, crc32_ref(d + pos + 4, (size_t)len + 4));
        pos += 12 + (size_t)len;
    }
}

static uint32_t rng_state = 12345;
static uint32_t rnd(void)
{
    rng_state = rng_state * 1664525u + 1013904223u;
    return rng_state >> 8;
}

/* One damaged input: must not crash; when it decodes, the result must be self-consistent. */
static int try_decode(const uint8_t *d, size_t n)
{
    gp_decoded g;
    int rc = gp_decode_png(d, n, &g);
    if (rc == GP_DEC_OK) {
        /* touch every output byte so that ASan sees an undersized buffer */
        uint32_t x = 0;
        for (size_t i = 0; i < (size_t)g.width * g.height; i++)
            x ^= g.pixels[i] ^ (g.indices ? g.indices[i] : 0u);
        (void)x;
        if (g.width <= 0 || g.height <= 0 || g.frame_count != 1 || g.format != GP_IMG_PNG)
            FAIL("inconsistent result of a damaged file");
        gp_decoded_free(&g);
    } else if (rc != GP_DEC_BAD_DATA && rc != GP_DEC_UNSUPPORTED && rc != GP_DEC_NO_MEMORY) {
        FAIL("odd return code %d", rc);
    }
    return rc;
}

/* A copy of the file with a chunk of the given type and body inserted right after IHDR. */
static uint8_t *insert_chunk(const uint8_t *d, size_t n, const char *type, size_t blen, int good_crc, size_t *outn)
{
    size_t at = 8 + 12 + 13;
    uint8_t *o = malloc(n + 12 + blen);
    memcpy(o, d, at);
    put32(o + at, (uint32_t)blen);
    memcpy(o + at + 4, type, 4);
    memset(o + at + 8, 0x5A, blen);
    put32(o + at + 8 + blen, good_crc ? crc32_ref(o + at + 4, blen + 4) : 0xDEADBEEFu);
    memcpy(o + at + 12 + blen, d + at, n - at);
    *outn = n + 12 + blen;
    return o;
}

static int count_chunks(const uint8_t *d, size_t n, const char *type)
{
    size_t pos = 8;
    int c = 0;
    while (pos + 12 <= n) {
        uint32_t len = get32(d + pos);
        if (len > n - pos - 12)
            break;
        if (!memcmp(d + pos + 4, type, 4))
            c++;
        pos += 12 + (size_t)len;
    }
    return c;
}

int main(int argc, char **argv)
{
    size_t n, rn;
    uint8_t *file, *ref;
    gp_decoded g;
    unsigned want_pf;
    int want_ctype, want_depth, want_pal, rc;
    double want_dx, want_dy;
    int before;

    if (argc != 10) {
        fprintf(stderr, "usage: %s NAME PNG RGBA ctype depth pf palcount dpix dpiy\n", argv[0]);
        return 2;
    }
    name = argv[1];
    setvbuf(stdout, NULL, _IOLBF, 0);
    file = slurp(argv[2], &n);
    ref = slurp(argv[3], &rn);
    want_ctype = atoi(argv[4]);
    want_depth = atoi(argv[5]);
    want_pf = (unsigned)strtoul(argv[6], NULL, 16);
    want_pal = atoi(argv[7]);
    want_dx = atof(argv[8]);
    want_dy = atof(argv[9]);
    if (!file || !ref) {
        FAIL("cannot read the fixture");
        free(file);
        free(ref);
        return 1;
    }

    /* the fixture is what it is meant to be */
    if (n < 33 || file[24] != want_depth || file[25] != want_ctype) {
        FAIL("fixture IHDR is depth %d color type %d, wanted %d/%d", n < 33 ? -1 : file[24],
             n < 33 ? -1 : file[25], want_depth, want_ctype);
        free(file);
        free(ref);
        return 1;
    }

    /* exact pixels against ImageMagick */
    before = failures;
    rc = gp_decode_png(file, n, &g);
    if (rc != GP_DEC_OK) {
        FAIL("decode returned %d", rc);
        free(file);
        free(ref);
        return 1;
    }
    if (g.format != GP_IMG_PNG || g.frame_count != 1 || g.frames || g.delays)
        FAIL("format %d frame_count %d", g.format, g.frame_count);
    if ((size_t)g.width * g.height * 4 != rn) {
        FAIL("size %dx%d but the reference has %zu bytes", g.width, g.height, rn);
    } else {
        size_t bad = 0, first = 0;
        for (size_t i = 0; i < rn / 4; i++) {
            const uint8_t *p = ref + 4 * i;
            uint32_t e = (uint32_t)p[3] << 24 | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
            if (g.pixels[i] != e) {
                if (!bad)
                    first = i;
                bad++;
            }
        }
        if (bad)
            FAIL("%zu of %zu pixels differ, first at %zu: got %08X want %08X", bad, rn / 4, first,
                 g.pixels[first], (unsigned)((uint32_t)ref[4 * first + 3] << 24 | (uint32_t)ref[4 * first] << 16 |
                                             (uint32_t)ref[4 * first + 1] << 8 | ref[4 * first + 2]));
    }
    if (g.pixel_format != want_pf)
        FAIL("pixel_format %08X, wanted %08X", g.pixel_format, want_pf);
    if (want_pal >= 0 && g.palette_count != want_pal)
        FAIL("palette_count %d, wanted %d", g.palette_count, want_pal);
    if (want_ctype == 3) { /* palette_count is the number of PLTE entries */
        size_t pos = 8;
        while (pos + 12 <= n && memcmp(file + pos + 4, "PLTE", 4))
            pos += 12 + get32(file + pos);
        if (pos + 12 > n || g.palette_count != (int)(get32(file + pos) / 3))
            FAIL("palette_count %d is not the number of PLTE entries", g.palette_count);
    }
    if (g.palette_count) {
        size_t bad = 0;
        if (!g.indices)
            FAIL("palette without indices");
        else
            for (size_t i = 0; i < (size_t)g.width * g.height; i++)
                if (g.indices[i] >= g.palette_count ? g.pixels[i] != 0xFF000000u : g.pixels[i] != g.palette[g.indices[i]])
                    bad++;
        if (bad)
            FAIL("%zu pixels disagree with palette[indices]", bad);
        int a = 0;
        for (int i = 0; i < g.palette_count; i++)
            a |= (g.palette[i] >> 24) != 0xFF;
        if (a != g.palette_has_alpha)
            FAIL("palette_has_alpha %d but the palette says %d", g.palette_has_alpha, a);
    } else if (g.indices) {
        FAIL("indices without a palette");
    }
    if (want_dx < 0 ? (g.dpi_x != 0 || g.dpi_y != 0) : (fabs(g.dpi_x - want_dx) > 0.02 || fabs(g.dpi_y - want_dy) > 0.02))
        FAIL("dpi %.4f x %.4f, wanted %.4f x %.4f", g.dpi_x, g.dpi_y, want_dx, want_dy);
    if (failures == before)
        printf("ok %s: exact %dx%d, pixel_format %08X, palette %d, dpi %.2f x %.2f, %d IDAT\n", name, g.width,
               g.height, g.pixel_format, g.palette_count, g.dpi_x, g.dpi_y, count_chunks(file, n, "IDAT"));
    gp_decoded_free(&g);

    /* chunk rules */
    before = failures;
    {
        uint8_t *m;
        size_t mn;
        gp_decoded h;
        uint8_t *bad_sig = malloc(n);
        memcpy(bad_sig, file, n);
        bad_sig[1] ^= 1;
        if (gp_decode_png(bad_sig, n, &h) == GP_DEC_OK) {
            FAIL("bad signature decoded");
            gp_decoded_free(&h);
        }
        free(bad_sig);
        m = insert_chunk(file, n, "XYZq", 5, 1, &mn); /* unknown critical chunk, valid CRC */
        rc = gp_decode_png(m, mn, &h);
        if (rc != GP_DEC_UNSUPPORTED)
            FAIL("unknown critical chunk gave %d, wanted UNSUPPORTED", rc);
        if (rc == GP_DEC_OK)
            gp_decoded_free(&h);
        free(m);
        m = insert_chunk(file, n, "ruSt", 7, 1, &mn); /* unknown ancillary chunk is ignored */
        rc = gp_decode_png(m, mn, &h);
        if (rc != GP_DEC_OK)
            FAIL("unknown ancillary chunk gave %d", rc);
        else
            gp_decoded_free(&h);
        free(m);
        m = insert_chunk(file, n, "ruSt", 7, 0, &mn); /* ... even with a bad CRC */
        rc = gp_decode_png(m, mn, &h);
        if (rc != GP_DEC_OK)
            FAIL("unknown ancillary chunk with bad CRC gave %d", rc);
        else
            gp_decoded_free(&h);
        free(m);
        m = insert_chunk(file, n, "PLTE", 6, 0, &mn); /* critical chunk with a bad CRC */
        rc = gp_decode_png(m, mn, &h);
        if (rc != GP_DEC_BAD_DATA)
            FAIL("critical chunk with bad CRC gave %d, wanted BAD_DATA", rc);
        if (rc == GP_DEC_OK)
            gp_decoded_free(&h);
        free(m);
        m = malloc(n);
        memcpy(m, file, n);
        {   /* one flipped bit in the first IDAT body, CRC left alone */
            size_t pos = 8;
            while (memcmp(m + pos + 4, "IDAT", 4))
                pos += 12 + get32(m + pos);
            m[pos + 8 + get32(m + pos) / 2] ^= 0x10;
        }
        rc = gp_decode_png(m, n, &h);
        if (rc != GP_DEC_BAD_DATA)
            FAIL("IDAT with bad CRC gave %d, wanted BAD_DATA", rc);
        if (rc == GP_DEC_OK)
            gp_decoded_free(&h);
        free(m);
        if (failures == before)
            printf("ok %s: chunk rules (signature, critical/ancillary, CRC)\n", name);
    }

    /* robustness: truncation, then random flips */
    before = failures;
    {
        size_t step = n / 200 ? n / 200 : 1, len, ntrunc = 0;
        int flips, accepted = 0, nflips = 0;
        uint8_t *m = malloc(n);
        /* every length of the first 96 bytes and of the last 16, a coarse grid in between */
        for (len = 0; len < n; len++) {
            gp_decoded h;
            if (len >= 96 && len + 16 < n && len % step)
                continue;
            rc = gp_decode_png(file, len, &h);
            ntrunc++;
            if (rc == GP_DEC_OK) {
                FAIL("a file truncated to %zu of %zu bytes decoded", len, n);
                gp_decoded_free(&h);
            }
        }
        for (flips = 0; flips < 400; flips++) {
            int k = 1 + (int)(rnd() % 3);
            memcpy(m, file, n);
            while (k--)
                m[rnd() % n] ^= (uint8_t)(1u << (rnd() % 8)) | (uint8_t)(rnd() & 0xFF) * (rnd() % 4 == 0);
            if (flips & 1)
                fix_crcs(m, n);
            accepted += try_decode(m, n) == GP_DEC_OK;
            nflips++;
        }
        /* the IHDR fields flipped one at a time with the CRC repaired: sizes, depth, type, interlace */
        for (size_t at = 16; at < 29; at++)
            for (int b = 0; b < 8; b++) {
                memcpy(m, file, n);
                m[at] ^= (uint8_t)(1u << b);
                fix_crcs(m, n);
                accepted += try_decode(m, n) == GP_DEC_OK;
                nflips++;
            }
        free(m);
        if (failures == before)
            printf("ok %s: robust (%zu truncations rejected, %d mutations, %d still decoded)\n", name, ntrunc, nflips,
                   accepted);
    }

    free(file);
    free(ref);
    return failures ? 1 : 0;
}
