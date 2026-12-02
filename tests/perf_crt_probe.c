/* Correctness of the msvcrt fast paths (memcpy, memmove, memset, memcmp, strlen, strcmp):
 * every size 0..600 at several alignments against byte-wise references, overlapping memmove in
 * both directions, and strings ending right before an unreadable page (no over-read). */
#include <windows.h>
#include <stdio.h>
#include <string.h>

typedef void *(*cpy_fn)(void *, const void *, size_t);
typedef void *(*set_fn)(void *, int, size_t);
typedef int (*cmp_fn)(const void *, const void *, size_t);
typedef size_t (*len_fn)(const char *);
typedef int (*scmp_fn)(const char *, const char *);
/* through volatile pointers: the calls go to the imports, never to compiler builtins */
static cpy_fn volatile p_memcpy = memcpy, p_memmove = memmove;
static set_fn volatile p_memset = memset;
static cmp_fn volatile p_memcmp = memcmp;
static len_fn volatile p_strlen = strlen;
static scmp_fn volatile p_strcmp = strcmp;

static int fails;
#define CHECK(c, ...) do { if (!(c)) { if (fails++ < 20) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } } while (0)

static unsigned rng = 12345;
static unsigned rnd(void) { rng = rng * 1103515245u + 12345u; return rng >> 8; }
static int sgn(int v) { return v < 0 ? -1 : v > 0; }

static unsigned char A[2048], B[2048], R[2048];

int main(void)
{
    /* memcpy / memset / memcmp: every size and alignment pair */
    for (size_t n = 0; n <= 600; n++)
        for (int da = 0; da < 4; da++)
            for (int sa = 0; sa < 4; sa++) {
                size_t d = 64 + da * 5, s = 1024 + sa * 3;
                for (int i = 0; i < 2048; i++) A[i] = (unsigned char)rnd();
                memcpy(R, A, sizeof A); /* builtin copy as reference */
                for (size_t i = 0; i < n; i++) R[d + i] = A[s + i];
                void *r = p_memcpy(A + d, A + s, n);
                CHECK(r == A + d, "memcpy ret n=%u", (unsigned)n);
                for (int i = 0; i < 2048; i++)
                    if (A[i] != R[i]) { CHECK(0, "memcpy n=%u da=%d sa=%d byte %d", (unsigned)n, da, sa, i); break; }
                int c = (int)(rnd() & 0xff);
                for (size_t i = 0; i < n; i++) R[d + i] = (unsigned char)c;
                r = p_memset(A + d, c | 0x100, n); /* only the low byte counts */
                CHECK(r == A + d, "memset ret");
                for (int i = 0; i < 2048; i++)
                    if (A[i] != R[i]) { CHECK(0, "memset n=%u da=%d byte %d", (unsigned)n, da, i); break; }
                /* memcmp: equal, then one byte differs at a random place (both directions) */
                for (size_t i = 0; i < n; i++) B[s + i] = A[d + i];
                CHECK(p_memcmp(A + d, B + s, n) == 0, "memcmp equal n=%u", (unsigned)n);
                if (n) {
                    size_t k = rnd() % n;
                    unsigned char o = B[s + k];
                    B[s + k] = (unsigned char)(o + 1 + rnd() % 255);
                    int want = A[d + k] < B[s + k] ? -1 : 1;
                    CHECK(sgn(p_memcmp(A + d, B + s, n)) == want, "memcmp n=%u k=%u", (unsigned)n, (unsigned)k);
                    CHECK(sgn(p_memcmp(B + s, A + d, n)) == -want, "memcmp rev n=%u k=%u", (unsigned)n, (unsigned)k);
                    B[s + k] = o;
                }
            }

    /* memmove: overlapping both ways, all small distances */
    for (size_t n = 0; n <= 600; n += (n < 80 ? 1 : 7))
        for (int dist = -70; dist <= 70; dist++) {
            for (int i = 0; i < 2048; i++) A[i] = (unsigned char)rnd();
            size_t s = 700, d = (size_t)((int)s + dist);
            memcpy(R, A, sizeof A);
            unsigned char tmp[700];
            for (size_t i = 0; i < n; i++) tmp[i] = A[s + i];
            for (size_t i = 0; i < n; i++) R[d + i] = tmp[i];
            p_memmove(A + d, A + s, n);
            for (int i = 0; i < 2048; i++)
                if (A[i] != R[i]) { CHECK(0, "memmove n=%u dist=%d byte %d", (unsigned)n, dist, i); break; }
        }

    /* strlen / strcmp at every alignment and length */
    static char S1[1200], S2[1200];
    for (int len = 0; len < 300; len++)
        for (int a1 = 0; a1 < 16; a1++) {
            int a2 = (a1 * 7 + len) % 16;
            char *x = S1 + 32 + a1, *y = S2 + 32 + a2;
            memset(S1, 'z', sizeof S1);
            memset(S2, 'z', sizeof S2);
            for (int i = 0; i < len; i++) x[i] = y[i] = (char)('a' + rnd() % 26);
            x[len] = y[len] = 0;
            CHECK(p_strlen(x) == (size_t)len, "strlen len=%d a=%d got %u", len, a1, (unsigned)p_strlen(x));
            CHECK(p_strcmp(x, y) == 0, "strcmp equal len=%d", len);
            if (len) {
                int k = (int)(rnd() % len);
                y[k] = (char)(x[k] + 1);
                CHECK(p_strcmp(x, y) < 0 && p_strcmp(y, x) > 0, "strcmp differ len=%d k=%d", len, k);
                y[k] = x[k];
                y[len] = 'q'; y[len + 1] = 0; /* y longer */
                CHECK(p_strcmp(x, y) < 0 && p_strcmp(y, x) > 0, "strcmp prefix len=%d", len);
                y[k] = (char)0xe9; /* high byte compares as unsigned */
                CHECK(p_strcmp(x, y) < 0, "strcmp unsigned len=%d", len);
            }
        }

    /* no reads past the terminator: strings that end at the last byte before a PAGE_NOACCESS page */
    static unsigned char pages[4 * 4096] __attribute__((aligned(4096)));
    unsigned char *pg = pages;
    DWORD old;
    CHECK(pg && VirtualProtect(pg + 4096, 4096, PAGE_NOACCESS, &old), "guard page");
    if (pg) {
        unsigned char *pg2 = pg + 8192; /* the other operand ends right before pages[3], also locked */
        CHECK(VirtualProtect(pg + 12288, 4096, PAGE_NOACCESS, &old), "guard page 2");
        for (int len = 0; len < 40; len++) {
            char *x = (char *)pg + 4096 - 1 - len;
            char *y = (char *)pg2 - 1 - len + 4096;
            memset(x, 'k', len);
            x[len] = 0;
            memset(y, 'k', len);
            y[len] = 0;
            CHECK(p_strlen(x) == (size_t)len, "strlen guard len=%d", len);
            CHECK(p_strcmp(x, y) == 0, "strcmp guard len=%d", len);
            CHECK(p_strcmp(x, "kkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkkk") < 0 || len >= 43, "strcmp guard prefix");
            CHECK(p_memcmp(x, y, len) == 0, "memcmp guard len=%d", len);
            p_memcpy(pg2 + 4096 - len - 1, x, len + 1);
            p_memmove(x, x, len + 1);
        }
        VirtualProtect(pg + 4096, 4096, PAGE_READWRITE, &old);
        VirtualProtect(pg + 12288, 4096, PAGE_READWRITE, &old);
    }
    printf("fails=%d\n", fails);
    return fails != 0;
}
