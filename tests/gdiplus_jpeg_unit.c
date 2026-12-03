/* Native unit test of the GDI+ JPEG decoder (runtime/gdiplus_jpeg.c), driven by
 * tests/gdiplus_jpeg.sh, which builds the fixtures with ImageMagick and compiles this file with
 * ASan and UBSan.
 *
 *   gdiplus_jpeg_unit DIR          every line of DIR/manifest.txt is "name kind width height dpi":
 *                                  name.jpg is decoded and compared with name.rgba (what libjpeg
 *                                  gives, written by ImageMagick); kind is color, gray or cmyk
 *   gdiplus_jpeg_unit --speed FILE decodes FILE a few times and prints the best time in ms
 *
 * One "ok ..." or "FAIL ..." line per check; exit status 0 only when every check passed. */
#include "gdiplus_codec.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int failures, checks;

#define CHECK(cond, ...)                                                                           \
    do {                                                                                           \
        checks++;                                                                                  \
        if (cond) {                                                                                \
            printf("ok   ");                                                                       \
        } else {                                                                                   \
            printf("FAIL ");                                                                       \
            failures++;                                                                            \
        }                                                                                          \
        printf(__VA_ARGS__);                                                                       \
        printf("\n");                                                                              \
    } while (0)

static uint8_t *load(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    uint8_t *b;
    long n;
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    b = malloc(n > 0 ? (size_t)n : 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) {
        free(b);
        b = NULL;
    }
    fclose(f);
    *len = n > 0 ? (size_t)n : 0;
    return b;
}

static uint32_t rng_state = 0x9E3779B9u;
static uint32_t rng(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

/* A decoder result must be internally consistent whatever the input was. */
static int sane(const gp_decoded *d)
{
    if (d->format != GP_IMG_JPEG || d->width <= 0 || d->height <= 0 || !d->pixels || d->frame_count != 1)
        return 0;
    if (d->pixel_format == GP_PF_8BPP_INDEXED && (!d->indices || d->palette_count != 256))
        return 0;
    return 1;
}

static void touch(const gp_decoded *d)
{
    /* read every pixel so a short allocation shows up under ASan */
    uint32_t acc = 0;
    size_t i, n = (size_t)d->width * d->height;
    for (i = 0; i < n; i++)
        acc += d->pixels[i];
    if (d->indices)
        for (i = 0; i < n; i++)
            acc += d->indices[i];
    if (acc == 0x12345678u)
        putchar('\0');
}

/* Decodes a damaged copy; the result may be an error or an image but never a crash. Returns the
 * decoder's result code. */
static int decode_damaged(const uint8_t *data, size_t len)
{
    gp_decoded d;
    int rc = gp_decode_jpeg(data, len, &d);
    if (rc == GP_DEC_OK) {
        if (!sane(&d))
            return 1000;
        touch(&d);
        gp_decoded_free(&d);
    } else if (d.pixels || d.indices) {
        return 1001; /* nothing may be left allocated on an error */
    }
    return rc;
}

static void robustness(const char *name, const uint8_t *data, size_t len)
{
    size_t step = len / 48 + 1, n, i;
    int bad = 0, ok_count = 0, err_count = 0, flips = getenv("GDIPLUS_JPEG_FUZZ") ? atoi(getenv("GDIPLUS_JPEG_FUZZ")) : 400;
    uint8_t *copy = malloc(len);
    if (!copy)
        return;
    /* truncations at a coarse step, and the last few bytes */
    for (n = 0; n < len; n += step) {
        int rc = decode_damaged(data, n);
        bad += rc >= 1000;
        rc == GP_DEC_OK ? ok_count++ : err_count++;
    }
    for (n = len > 8 ? len - 8 : 0; n < len; n++) {
        int rc = decode_damaged(data, n);
        bad += rc >= 1000;
        rc == GP_DEC_OK ? ok_count++ : err_count++;
    }
    CHECK(!bad, "%s: %d truncations (%d decoded, %d rejected)", name, ok_count + err_count, ok_count,
          err_count);
    /* random byte changes: anywhere in the file, then concentrated on the headers */
    bad = ok_count = err_count = 0;
    for (i = 0; i < (size_t)flips; i++) {
        int rc, k, nflip = 1 + (int)(rng() % 4);
        size_t span = i < (size_t)flips * 5 / 8 ? len : (len < 700 ? len : 700);
        memcpy(copy, data, len);
        for (k = 0; k < nflip; k++) {
            size_t pos = rng() % span;
            copy[pos] = (i & 1) ? (uint8_t)rng() : (uint8_t)(copy[pos] ^ (1u << (rng() % 8)));
        }
        rc = decode_damaged(copy, len);
        bad += rc >= 1000;
        rc == GP_DEC_OK ? ok_count++ : err_count++;
    }
    CHECK(!bad, "%s: %d random byte changes (%d decoded, %d rejected)", name, flips, ok_count, err_count);
    free(copy);
}

static int compare_with_libjpeg(const char *dir, const char *name, const char *kind, int w, int h,
                                double dpi)
{
    char path[1024];
    size_t jl, rl;
    uint8_t *jpg, *ref;
    gp_decoded d;
    int rc, is_gray = !strcmp(kind, "gray");
    /* the decoder is built to match libjpeg bit for bit; the margin only allows for another
     * libjpeg build rounding differently */
    double mean, maxmean = 0.25;
    int maxerr, limit = 4;
    size_t i, n;
    long long sum = 0;
    int fails_before = failures;

    snprintf(path, sizeof path, "%s/%s.jpg", dir, name);
    jpg = load(path, &jl);
    snprintf(path, sizeof path, "%s/%s.rgba", dir, name);
    ref = load(path, &rl);
    if (!jpg || !ref) {
        CHECK(0, "%s: fixture files missing", name);
        free(jpg);
        free(ref);
        return 1;
    }
    rc = gp_decode_jpeg(jpg, jl, &d);
    CHECK(rc == GP_DEC_OK, "%s: decodes (rc %d)", name, rc);
    if (rc == GP_DEC_OK) {
        CHECK(d.width == w && d.height == h, "%s: size %dx%d (want %dx%d)", name, d.width, d.height, w, h);
        CHECK(d.format == GP_IMG_JPEG && d.frame_count == 1, "%s: format and frame count", name);
        CHECK(d.pixel_format == (is_gray ? GP_PF_8BPP_INDEXED : GP_PF_24BPP_RGB),
              "%s: pixel format 0x%08X", name, d.pixel_format);
        CHECK(d.dpi_x == dpi && d.dpi_y == dpi, "%s: dpi %.2f x %.2f (want %.2f)", name, d.dpi_x, d.dpi_y, dpi);
        if (is_gray) {
            int pal_ok = d.palette_count == 256 && d.indices;
            for (i = 0; pal_ok && i < 256; i++)
                pal_ok = d.palette[i] == (0xFF000000u | (uint32_t)i * 0x010101u);
            for (i = 0; pal_ok && i < (size_t)d.width * d.height; i++)
                pal_ok = d.pixels[i] == d.palette[d.indices[i]];
            CHECK(pal_ok, "%s: gray palette and indices agree with the pixels", name);
        } else {
            CHECK(d.palette_count == 0 && !d.indices, "%s: no palette", name);
        }
        n = (size_t)d.width * d.height;
        if (rl == n * 4 && d.width == w && d.height == h) {
            int alpha_ok = 1;
            maxerr = 0;
            for (i = 0; i < n; i++) {
                uint32_t p = d.pixels[i];
                int c;
                int got[3] = {(int)(p >> 16 & 255), (int)(p >> 8 & 255), (int)(p & 255)};
                alpha_ok &= (p >> 24) == 255;
                for (c = 0; c < 3; c++) {
                    int e = got[c] - ref[i * 4 + c];
                    if (e < 0)
                        e = -e;
                    sum += e;
                    if (e > maxerr)
                        maxerr = e;
                }
            }
            mean = (double)sum / (double)(n * 3);
            CHECK(alpha_ok, "%s: alpha is 255", name);
            CHECK(mean < maxmean && maxerr <= limit, "%s: vs libjpeg mean abs error %.4f, max %d "
                  "(limits %.1f, %d)", name, mean, maxerr, maxmean, limit);
        } else {
            CHECK(0, "%s: reference has %zu bytes, want %zu", name, rl, n * 4);
        }
        gp_decoded_free(&d);
    }
    if (rc == GP_DEC_OK) {
        /* the same file but whole again after every kind of damage */
        robustness(name, jpg, jl);
    }
    free(jpg);
    free(ref);
    return failures != fails_before;
}

static size_t find2(const uint8_t *d, size_t len, uint8_t a, uint8_t b)
{
    size_t i;
    for (i = 0; i + 1 < len; i++)
        if (d[i] == a && d[i + 1] == b)
            return i;
    return (size_t)-1;
}

/* Rewrites every 8-bit DQT segment as a 16-bit one with the same values. */
static uint8_t *widen_dqt(const uint8_t *d, size_t len, size_t *outlen)
{
    uint8_t *o = malloc(len * 2 + 512);
    size_t i = 2, w = 2;
    if (!o)
        return NULL;
    o[0] = d[0];
    o[1] = d[1];
    while (i + 4 <= len) {
        if (d[i] == 0xFF && d[i + 1] == 0xDB) {
            size_t sl = (size_t)d[i + 2] << 8 | d[i + 3], p = i + 4, end = i + 2 + sl, newsl = 2;
            size_t lenpos = w + 2, k;
            o[w++] = 0xFF;
            o[w++] = 0xDB;
            w += 2;
            while (p + 65 <= end) {
                o[w++] = (uint8_t)((d[p] & 15) | 0x10);
                for (k = 0; k < 64; k++) {
                    o[w++] = 0;
                    o[w++] = d[p + 1 + k];
                }
                newsl += 129;
                p += 65;
            }
            o[lenpos] = (uint8_t)(newsl >> 8);
            o[lenpos + 1] = (uint8_t)newsl;
            i = end;
        } else if (d[i] == 0xFF && d[i + 1] == 0xDA) {
            break;
        } else {
            size_t sl = (size_t)d[i + 2] << 8 | d[i + 3];
            memcpy(o + w, d + i, sl + 2);
            w += sl + 2;
            i += sl + 2;
        }
    }
    memcpy(o + w, d + i, len - i);
    w += len - i;
    *outlen = w;
    return o;
}

static void structure_tests(const char *dir)
{
    char path[1024];
    size_t len, wl, pos;
    uint8_t *jpg, *w16, *copy;
    gp_decoded a, b;
    int rc;
    static const uint8_t garbage[] = "this is not a jpeg file at all";

    snprintf(path, sizeof path, "%s/base420.jpg", dir);
    jpg = load(path, &len);
    if (!jpg) {
        CHECK(0, "structure tests: base420.jpg missing");
        return;
    }
    /* 16-bit quantisation tables with the same values decode to the very same picture */
    w16 = widen_dqt(jpg, len, &wl);
    rc = gp_decode_jpeg(jpg, len, &a);
    if (w16 && rc == GP_DEC_OK) {
        rc = gp_decode_jpeg(w16, wl, &b);
        CHECK(rc == GP_DEC_OK && a.width == b.width &&
                  !memcmp(a.pixels, b.pixels, (size_t)a.width * a.height * 4),
              "16-bit DQT decodes like the 8-bit one (rc %d)", rc);
        if (rc == GP_DEC_OK)
            gp_decoded_free(&b);
        gp_decoded_free(&a);
    } else {
        CHECK(0, "16-bit DQT: setup failed");
    }
    free(w16);

    copy = malloc(len);
    memcpy(copy, jpg, len);
    pos = find2(copy, len, 0xFF, 0xC0);
    CHECK(pos != (size_t)-1, "baseline SOF0 present in the fixture");
    if (pos != (size_t)-1) {
        copy[pos + 1] = 0xC9; /* arithmetic coded, sequential */
        CHECK(gp_decode_jpeg(copy, len, &a) == GP_DEC_UNSUPPORTED, "arithmetic coding (SOF9) is unsupported");
        copy[pos + 1] = 0xCA; /* arithmetic coded, progressive */
        CHECK(gp_decode_jpeg(copy, len, &a) == GP_DEC_UNSUPPORTED, "arithmetic coding (SOF10) is unsupported");
        copy[pos + 1] = 0xC3; /* lossless */
        CHECK(gp_decode_jpeg(copy, len, &a) == GP_DEC_UNSUPPORTED, "lossless (SOF3) is unsupported");
        copy[pos + 1] = 0xC5; /* hierarchical */
        CHECK(gp_decode_jpeg(copy, len, &a) == GP_DEC_UNSUPPORTED, "hierarchical (SOF5) is unsupported");
        copy[pos + 1] = 0xC0;
        copy[pos + 4] = 12; /* precision byte */
        CHECK(gp_decode_jpeg(copy, len, &a) == GP_DEC_UNSUPPORTED, "12-bit precision is unsupported");
        copy[pos + 4] = 8;
        CHECK(decode_damaged(copy, len) == GP_DEC_OK, "restored fixture decodes again");
    }
    free(copy);

    CHECK(gp_decode_jpeg(garbage, sizeof garbage, &a) == GP_DEC_BAD_DATA, "garbage is bad data");
    CHECK(gp_decode_jpeg(jpg, 2, &a) == GP_DEC_BAD_DATA, "SOI only is bad data");
    CHECK(gp_decode_jpeg(jpg, 20, &a) == GP_DEC_BAD_DATA, "a file cut inside the headers is bad data");
    CHECK(gp_decode_jpeg(NULL, 0, &a) == GP_DEC_BAD_DATA, "NULL input is bad data");
    free(jpg);
}

/* A truncated progressive file shows what its first scans carried. */
static void progressive_truncation(const char *dir)
{
    char path[1024];
    size_t len;
    uint8_t *jpg;
    gp_decoded d;
    int rc;
    snprintf(path, sizeof path, "%s/prog420.jpg", dir);
    jpg = load(path, &len);
    if (!jpg) {
        CHECK(0, "progressive truncation: prog420.jpg missing");
        return;
    }
    rc = gp_decode_jpeg(jpg, len * 3 / 4, &d);
    CHECK(rc == GP_DEC_OK && d.width == 333 && d.height == 217,
          "progressive file cut at 75%% still gives the picture (rc %d)", rc);
    if (rc == GP_DEC_OK)
        gp_decoded_free(&d);
    free(jpg);
}

static int speed(const char *path)
{
    size_t len;
    uint8_t *jpg = load(path, &len);
    double best = 1e9;
    int i;
    if (!jpg)
        return 2;
    for (i = 0; i < 3; i++) {
        struct timespec t0, t1;
        gp_decoded d;
        double ms;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        if (gp_decode_jpeg(jpg, len, &d) != GP_DEC_OK)
            return 3;
        clock_gettime(CLOCK_MONOTONIC, &t1);
        ms = (double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
        if (ms < best)
            best = ms;
        gp_decoded_free(&d);
    }
    printf("%.1f\n", best);
    free(jpg);
    return 0;
}

int main(int argc, char **argv)
{
    char path[1024], line[512];
    FILE *m;
    if (argc == 3 && !strcmp(argv[1], "--speed"))
        return speed(argv[2]);
    if (argc != 2) {
        fprintf(stderr, "usage: %s DIR | --speed FILE\n", argv[0]);
        return 2;
    }
    snprintf(path, sizeof path, "%s/manifest.txt", argv[1]);
    m = fopen(path, "r");
    if (!m) {
        fprintf(stderr, "no %s\n", path);
        return 2;
    }
    while (fgets(line, sizeof line, m)) {
        char name[128], kind[16];
        int w, h;
        double dpi;
        if (sscanf(line, "%127s %15s %d %d %lf", name, kind, &w, &h, &dpi) == 5)
            compare_with_libjpeg(argv[1], name, kind, w, h, dpi);
    }
    fclose(m);
    structure_tests(argv[1]);
    progressive_truncation(argv[1]);
    printf("unit %s: %d checks, %d failed\n", failures ? "FAIL" : "PASS", checks, failures);
    return failures ? 1 : 0;
}
