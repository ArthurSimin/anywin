/* UCRT math / string / complex / locale probe for runtime/ucrt_math.c and runtime/ucrt_string.c.
 * Built against the UCRT import library (see tests/ucrt_math.sh). */
#include <errno.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>
#include <wctype.h>
#include <fenv.h>
#include <ctype.h>

static int fails, checks;
#define CHECK(c)                                                                                           \
    do {                                                                                                   \
        checks++;                                                                                          \
        if (!(c)) {                                                                                        \
            fails++;                                                                                       \
            printf("FAIL line %d: %s\n", __LINE__, #c);                                                    \
        }                                                                                                  \
    } while (0)
#define NEAR(a, b) (fabs((double)(a) - (double)(b)) < 1e-9)
#define NEARF(a, b) (fabsf((a) - (b)) < 1e-5f)

typedef struct { double v[2]; } Dc;
typedef struct { float v[2]; } Fc;
/* asm labels bypass the compiler's builtin complex functions */
extern Dc c_ccos(Dc) __asm__("ccos");
extern Dc c_cexp(Dc) __asm__("cexp");
extern Dc c_csqrt(Dc) __asm__("csqrt");
extern Dc c_cpow(Dc, Dc) __asm__("cpow");
extern Fc c_cexpf(Fc) __asm__("cexpf");
extern double c_cabs(Dc) __asm__("cabs");
extern float c_cabsf(Fc) __asm__("cabsf");
extern double c_carg(Dc) __asm__("carg");
extern double c_creal(Dc) __asm__("creal");
extern double c_cimag(Dc) __asm__("cimag");
extern Dc c_Cbuild(double, double) __asm__("_Cbuild");
extern double c_Cabs(Dc) __asm__("_cabs");
extern short c_dclass(double) __asm__("_dclass");
extern short c_fdclass(float) __asm__("_fdclass");
extern short c_dsign(double) __asm__("_dsign");
extern int c_dpcomp(double, double) __asm__("_dpcomp");
extern unsigned c_controlfp(unsigned, unsigned) __asm__("_controlfp");
extern int rand_s(unsigned *);
extern float _hypotf(float, float);
extern size_t _Strftime(char *, size_t, const char *, const struct tm *, void *);
extern char *_Getdays(void);
extern char *_Getmonths(void);
extern void *_Gettnames(void);

extern size_t __strncnt(const char *, size_t);
extern size_t wcsnlen(const wchar_t *, size_t);
extern int feclearexcept(int);
extern int fetestexcept(int);

static void math_tests(void)
{
    volatile double z = 0.0, one = 1.0, inf = INFINITY;
    CHECK(pow(0.0, 0.0) == 1.0);
    CHECK(pow(2.0, 10.0) == 1024.0);
    CHECK(NEAR(powf(2.0f, 0.5f), 1.41421356f));
    CHECK(fmod(-5.5, 2.0) == -1.5);
    CHECK(fmod(5.5, -2.0) == 1.5);
    CHECK(round(2.5) == 3.0 && round(-2.5) == -3.0 && round(0.49999999999999994) == 0.0);
    CHECK(trunc(-2.7) == -2.0 && truncf(2.7f) == 2.0f);
    CHECK(floor(-1.5) == -2.0 && ceil(-1.5) == -1.0 && floorf(1.5f) == 1.0f && ceilf(1.2f) == 2.0f);
    CHECK(rint(2.5) == 2.0 && rint(3.5) == 4.0);
    CHECK(lrint(2.5) == 2 && lrint(-3.5) == -4);
    volatile double huge_v = 1e30;
    CHECK(lrint(huge_v) == (-2147483647L - 1));
    CHECK(sizeof(long) == 4);
    CHECK(copysign(3.0, -0.0) == -3.0);
    CHECK(fabs(-4.0) == 4.0 && sqrt(81.0) == 9.0 && sqrtf(16.0f) == 4.0f);
    CHECK(isnan(sqrt(-1.0)));
    CHECK(NEAR(exp(1.0), 2.718281828459045) && NEAR(exp2(10.0), 1024.0) && NEAR(expm1(0.0), 0.0));
    CHECK(NEAR(log(M_E), 1.0) && NEAR(log2(8.0), 3.0) && NEAR(log1p(0.0), 0.0) && NEARF(logf(1.0f), 0.0f));
    CHECK(log(z) == -INFINITY);
    CHECK(NEAR(sin(M_PI / 2), 1.0) && NEAR(cos(0.0), 1.0) && NEARF(sinf(0.0f), 0.0f) && NEARF(tanf(0.0f), 0.0f));
    CHECK(NEAR(atan2(1.0, 1.0), M_PI / 4) && NEAR(atan2(-0.0, -1.0), -M_PI) && NEARF(atan2f(0.0f, -1.0f), (float)M_PI));
    CHECK(NEARF(atanf(1.0f), (float)M_PI / 4) && NEARF(acosf(1.0f), 0.0f) && NEARF(asinf(0.0f), 0.0f));
    CHECK(NEARF(coshf(0.0f), 1.0f) && NEARF(sinhf(0.0f), 0.0f) && NEARF(tanhf(0.0f), 0.0f));
    CHECK(NEAR(asinh(0.0), 0.0) && NEAR(acosh(1.0), 0.0) && NEAR(atanh(0.0), 0.0));
    CHECK(NEAR(cbrt(27.0), 3.0) && NEAR(hypot(3.0, 4.0), 5.0) && NEARF(_hypotf(3.0f, 4.0f), 5.0f));
    CHECK(NEAR(erf(0.0), 0.0) && NEAR(erfc(0.0), 1.0));
    CHECK(fmax(1.0, 2.0) == 2.0 && fmin(1.0, 2.0) == 1.0 && fmax(NAN, 1.0) == 1.0 && fminf(1.0f, 2.0f) == 1.0f);
    CHECK(fma(2.0, 3.0, 4.0) == 10.0);
    CHECK(ldexp(1.0, 4) == 16.0);
    double ip;
    CHECK(modf(-3.25, &ip) == -0.25 && ip == -3.0);
    float fip;
    CHECK(modff(3.5f, &fip) == 0.5f && fip == 3.0f);
    CHECK(nextafter(1.0, 2.0) > 1.0 && nextafter(1.0, 0.0) < 1.0 && nextafterf(1.0f, 2.0f) > 1.0f);
    CHECK(pow(-8.0, 1.0 / 3.0) != pow(-8.0, 1.0 / 3.0)); /* NaN */
    CHECK(pow(one, NAN) == 1.0);
    CHECK(pow(z, -1.0) == INFINITY);
    CHECK(pow(inf, 0.0) == 1.0);
    CHECK(c_dclass(1.0) == -1 && c_dclass(0.0) == 0 && c_dclass(INFINITY) == 1 && c_dclass(NAN) == 2 &&
          c_dclass(4.9e-324) == -2);
    CHECK(c_fdclass(1.0f) == -1 && c_fdclass(NAN) == 2);
    CHECK(c_dsign(-1.0) != 0 && c_dsign(1.0) == 0 && c_dsign(-0.0) != 0);
    CHECK(c_dpcomp(1.0, 2.0) == 1 && c_dpcomp(2.0, 2.0) == 2 && c_dpcomp(3.0, 2.0) == 4 && c_dpcomp(NAN, 1.0) == 0);
    CHECK(isless(1.0, 2.0) && isgreater(2.0, 1.0) && !isless(NAN, 1.0));
    CHECK(fpclassify(0.0) == FP_ZERO && fpclassify(1.0) == FP_NORMAL && fpclassify(INFINITY) == FP_INFINITE);
}

static void fenv_tests(void)
{
    unsigned def = c_controlfp(0, 0);
    CHECK((def & 0x1f) == 0x1f);              /* all exceptions masked by default */
    unsigned old = def;
    c_controlfp(0x100, 0x300); /* round down */
    CHECK((c_controlfp(0, 0) & 0x300) == 0x100);
    volatile double v25 = 2.5, vm25 = -2.5, v21 = 2.1, v29 = 2.9;
    CHECK(lrint(v25) == 2 && lrint(vm25) == -3);
    c_controlfp(0x200, 0x300); /* round up */
    CHECK(lrint(v21) == 3);
    c_controlfp(0x300, 0x300); /* chop */
    CHECK(lrint(v29) == 2);
    c_controlfp(old & 0x300, 0x300);
    CHECK((c_controlfp(0, 0) & 0x300) == (old & 0x300));
    CHECK(lrint(v25) == 2);
    feclearexcept(FE_ALL_EXCEPT);
    CHECK(fetestexcept(FE_ALL_EXCEPT) == 0);
    volatile double z = 0.0, one = 1.0;
    volatile double r = one / z;
    (void)r;
    CHECK(fetestexcept(FE_DIVBYZERO) != 0 && fetestexcept(FE_OVERFLOW) == 0);
    feclearexcept(FE_DIVBYZERO);
    CHECK(fetestexcept(FE_DIVBYZERO) == 0);
    volatile double big = 1e308;
    big = big * 10.0;
    CHECK(fetestexcept(FE_OVERFLOW | FE_INEXACT) == (FE_OVERFLOW | FE_INEXACT));
    feclearexcept(FE_ALL_EXCEPT);
    CHECK(fetestexcept(FE_ALL_EXCEPT) == 0);
}

static void complex_tests(void)
{
    Dc a = c_Cbuild(3.0, 4.0);
    CHECK(c_creal(a) == 3.0 && c_cimag(a) == 4.0);
    CHECK(NEAR(c_cabs(a), 5.0) && NEAR(c_Cabs(a), 5.0));
    Fc f = {{3.0f, 4.0f}};
    CHECK(NEARF(c_cabsf(f), 5.0f));
    CHECK(NEAR(c_carg(c_Cbuild(0.0, 1.0)), M_PI / 2));
    Dc e = c_cexp(c_Cbuild(0.0, M_PI));
    CHECK(NEAR(e.v[0], -1.0) && NEAR(e.v[1], 0.0));
    Fc ef = {{0.0f, 0.0f}};
    Fc er = c_cexpf(ef);
    CHECK(NEARF(er.v[0], 1.0f) && NEARF(er.v[1], 0.0f));
    Dc c = c_ccos(c_Cbuild(0.0, 0.0));
    CHECK(NEAR(c.v[0], 1.0) && NEAR(c.v[1], 0.0));
    Dc s = c_csqrt(c_Cbuild(-4.0, 0.0));
    CHECK(NEAR(s.v[0], 0.0) && NEAR(s.v[1], 2.0));
    Dc p = c_cpow(c_Cbuild(0.0, 1.0), c_Cbuild(2.0, 0.0));
    CHECK(NEAR(p.v[0], -1.0) && NEAR(p.v[1], 0.0));
}

static void string_tests(void)
{
    char b[8];
    CHECK(strcpy_s(b, sizeof b, "abc") == 0 && !strcmp(b, "abc"));
    CHECK(strcpy_s(b, sizeof b, "toolongvalue") == ERANGE && b[0] == 0);
    CHECK(strcpy_s(NULL, 8, "x") == EINVAL);
    CHECK(strcpy_s(b, 0, "x") == EINVAL);
    CHECK(strcpy_s(b, sizeof b, NULL) == EINVAL && b[0] == 0);
    strcpy(b, "ab");
    CHECK(strcat_s(b, sizeof b, "cd") == 0 && !strcmp(b, "abcd"));
    CHECK(strcat_s(b, sizeof b, "efghij") == ERANGE && b[0] == 0);
    CHECK(strncpy_s(b, sizeof b, "abcdef", 3) == 0 && !strcmp(b, "abc"));
    CHECK(strncpy_s(b, 4, "abcdef", 5) == ERANGE && b[0] == 0);
    CHECK(strncpy_s(b, 4, "abcdef", (size_t)-1) == 80 && !strcmp(b, "abc")); /* STRUNCATE */
    CHECK(strncpy_s(b, sizeof b, "xy", (size_t)-1) == 0 && !strcmp(b, "xy"));
    char big[64] = "ab";
    strncat(big, "cdefgh", 3);
    CHECK(!strcmp(big, "abcde"));
    CHECK(strerror_s(big, sizeof big, ENOENT) == 0 && strlen(big) > 3);
    CHECK(strerror_s(NULL, 4, ENOENT) == EINVAL);
    CHECK(__strncnt("hello", 3) == 3 && __strncnt("hi", 10) == 2);
    char tk[] = "a,b;;c";
    char *ctx = NULL;
    char *t = strtok_s(tk, ",;", &ctx);
    CHECK(t && !strcmp(t, "a"));
    t = strtok_s(NULL, ",;", &ctx);
    CHECK(t && !strcmp(t, "b"));
    t = strtok_s(NULL, ",;", &ctx);
    CHECK(t && !strcmp(t, "c"));
    CHECK(strtok_s(NULL, ",;", &ctx) == NULL);
    char tk2[] = " x  y ";
    t = strtok(tk2, " ");
    CHECK(t && !strcmp(t, "x"));
    t = strtok(NULL, " ");
    CHECK(t && !strcmp(t, "y") && !strtok(NULL, " "));

    char *e;
    CHECK(strtod("1e-5", &e) == 1e-5 && *e == 0);
    CHECK(strtod("  -2.5abc", &e) == -2.5 && !strcmp(e, "abc"));
    CHECK(isinf(strtod("inf", NULL)) && isinf(strtod("-INFINITY", NULL)) && isnan(strtod("nan", NULL)));
    CHECK(strtod("0x1.8p1", &e) == 3.0 && *e == 0);
    CHECK(strtod("1,5", &e) == 1.0 && *e == ',');
    errno = 0;
    volatile const char *huge = "1e999";
    double hv = strtod((const char *)huge, NULL);
    CHECK(isinf(hv) && errno == ERANGE);
    CHECK(strtof("1.5", NULL) == 1.5f);
    CHECK(strtoll("-9223372036854775808", NULL, 10) == (long long)0x8000000000000000ull);
    CHECK(strtoull("18446744073709551615", NULL, 10) == 0xffffffffffffffffull);
    CHECK(strtoll("ff", &e, 16) == 255 && *e == 0);
    CHECK(strtoll("0x10", NULL, 0) == 16);
    errno = 0;
    strtoull("18446744073709551616", NULL, 10);
    CHECK(errno == ERANGE);
}

static void wide_tests(void)
{
    wchar_t w[8];
    CHECK(wcscpy_s(w, 8, L"abc") == 0 && !wcscmp(w, L"abc"));
    CHECK(wcscpy_s(w, 4, L"abcd") == ERANGE && w[0] == 0);
    CHECK(wcscat_s(w, 8, L"x") == 0);
    wcscpy(w, L"ab");
    CHECK(wcscat_s(w, 8, L"cd") == 0 && !wcscmp(w, L"abcd"));
    CHECK(wcscat_s(w, 8, L"efghijk") == ERANGE && w[0] == 0);
    CHECK(wcsncpy_s(w, 8, L"abcdef", 2) == 0 && !wcscmp(w, L"ab"));
    CHECK(wcsncpy_s(w, 3, L"abcdef", (size_t)-1) == 80 && !wcscmp(w, L"ab"));
    CHECK(wcscpy_s(NULL, 4, L"x") == EINVAL);
    const wchar_t *s = L"a/b/c";
    CHECK(wcsrchr(s, L'/') == s + 3 && wcschr(s, L'/') == s + 1 && wcschr(s, L'z') == NULL);
    CHECK(wcsrchr(s, 0) == s + 5);
    CHECK(wcsnlen(L"hello", 3) == 3 && wcsnlen(L"hi", 9) == 2);
    wchar_t tk[] = L"one two  three";
    wchar_t *ctx = NULL, *t = wcstok_s(tk, L" ", &ctx);
    CHECK(t && !wcscmp(t, L"one"));
    t = wcstok_s(NULL, L" ", &ctx);
    CHECK(t && !wcscmp(t, L"two"));
    t = wcstok_s(NULL, L" ", &ctx);
    CHECK(t && !wcscmp(t, L"three"));
    CHECK(wcstok_s(NULL, L" ", &ctx) == NULL);
    wchar_t *e;
    CHECK(wcstol(L"  -123x", &e, 10) == -123 && *e == L'x');
    CHECK(wcstol(L"0x1f", NULL, 0) == 31);
    errno = 0;
    CHECK(wcstol(L"99999999999", NULL, 10) == 2147483647 && errno == ERANGE);
    CHECK(wcstoul(L"4294967295", NULL, 10) == 0xffffffffUL);
    CHECK(wcstod(L"2.5e1z", &e) == 25.0 && *e == L'z');
    CHECK(_wtoi(L"  42") == 42 && _wtoi(L"-7") == -7 && _wtoi(L"x") == 0);
    wchar_t *d = _wcsdup(L"dup");
    CHECK(d && !wcscmp(d, L"dup"));
    free(d);
    CHECK(wcsspn(L"aabc", L"a") == 2 && wcscspn(L"abc", L"c") == 2 && wcspbrk(L"abc", L"cb") != NULL);
}

static void ctype_tests(void)
{
    const unsigned short *t = __pctype_func();
    CHECK((t['A'] & 1) && (t['A'] & 0x100) && (t['A'] & 0x80));
    CHECK((t['g'] & 2) && !(t['g'] & 0x80));
    CHECK((t['5'] & 4) && (t['5'] & 0x80));
    CHECK((t[' '] & 8) && (t[' '] & 0x40));
    CHECK((t['!'] & 0x10) && (t[0] & 0x20) && t[200] == 0);
    CHECK(t[-1] == 0);
    CHECK(isdigit('7') && !isdigit('a') && !isdigit(200));
    CHECK(iswalnum(L'a') && iswalnum(L'9') && !iswalnum(L'-') && iswalnum(0xe9));
    CHECK(iswdigit(L'5') && !iswdigit(L'x'));
    CHECK(iswspace(L' ') && iswspace(L'\n') && !iswspace(L'a'));
    CHECK(iswxdigit(L'f') && iswxdigit(L'A') && !iswxdigit(L'g'));
    CHECK(btowc('a') == L'a' && btowc(EOF) == WEOF);
    mbstate_t st;
    memset(&st, 0, sizeof st);
    wchar_t wc = 0;
    CHECK(mbrtowc(&wc, "A", 1, &st) == 1 && wc == L'A');
    CHECK(mbrtowc(&wc, "\xc3\xa9", 2, &st) == 2 && wc == 0xe9);
    CHECK(mbrtowc(&wc, "\xe2\x82\xac", 3, &st) == 3 && wc == 0x20ac);
    CHECK(mbrtowc(&wc, "\xe2", 1, &st) == (size_t)-2 && mbrtowc(&wc, "\x82\xac", 2, &st) == 2 && wc == 0x20ac);
    CHECK(mbrtowc(&wc, "\xff", 1, &st) == (size_t)-1);
    char out[8];
    memset(&st, 0, sizeof st);
    CHECK(wcrtomb(out, 0x20ac, &st) == 3 && (unsigned char)out[0] == 0xe2);
    CHECK(wcrtomb(out, L'z', &st) == 1 && out[0] == 'z');
    unsigned r1 = 0, r2 = 0;
    CHECK(rand_s(&r1) == 0 && rand_s(&r2) == 0 && (r1 != r2 || r1 != 0));
    CHECK(rand_s(NULL) == EINVAL);
    CHECK(MB_CUR_MAX >= 1);
    char *days = _Getdays(), *months = _Getmonths();
    CHECK(days && !strncmp(days, ":Sun:Sunday:Mon:Monday", 22) && strstr(days, ":Saturday"));
    CHECK(months && !strncmp(months, ":Jan:January:Feb", 16) && strstr(months, ":December"));
    free(days);
    free(months);
    void *tn = _Gettnames();
    struct tm tmv;
    memset(&tmv, 0, sizeof tmv);
    tmv.tm_year = 124; tmv.tm_mon = 1; tmv.tm_mday = 29; tmv.tm_wday = 4; tmv.tm_yday = 59; tmv.tm_hour = 13;
    char buf[64];
    CHECK(_Strftime(buf, sizeof buf, "%Y-%m-%d %H %A %B", &tmv, tn) > 0 && !strcmp(buf, "2024-02-29 13 Thursday February"));
    free(tn);
}

int main(void)
{
    math_tests();
    fenv_tests();
    complex_tests();
    string_tests();
    wide_tests();
    ctype_tests();
    printf("checks=%d fails=%d\n", checks, fails);
    return fails != 0;
}
