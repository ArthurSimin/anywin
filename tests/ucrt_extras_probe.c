/* Probe for CRT gaps: atoll, _ecvt_s, mbstowcs_s / wcstombs_s, rename, _wstat32i64, _msize,
 * _get_errno / _set_errno, fopen_s, _ftime64, _mkgmtime64.
 * Built by tests/ucrt_extras.sh with MinGW against the UCRT. Prints name=ok|FAIL per check and
 * fails=<n> at the end. */
#include <errno.h>
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/timeb.h>
#include <time.h>
#include <wchar.h>
#include <windows.h>

static int fails;
static void check(const char *what, int ok)
{
    printf("%s=%s\n", what, ok ? "ok" : "FAIL");
    if (!ok)
        fails++;
}

static void test_atoll(void)
{
    check("atoll_big", atoll("1234567890123") == 1234567890123ll);
    check("atoll_neg", atoll("  -42xyz") == -42);
    check("atoll_zero", atoll(NULL) == 0);
}

static void test_ecvt(void)
{
    char buf[64];
    int dec = -99, sign = -99;
    int r = _ecvt_s(buf, sizeof buf, 1.2, 5, &dec, &sign);
    check("ecvt_ret", r == 0);
    check("ecvt_digits", strcmp(buf, "12000") == 0);
    check("ecvt_dec", dec == 1 && sign == 0);

    r = _ecvt_s(buf, sizeof buf, -0.0012, 3, &dec, &sign);
    check("ecvt_neg_digits", r == 0 && strcmp(buf, "120") == 0);
    check("ecvt_neg_dec", dec == -2 && sign == 1);

    r = _ecvt_s(buf, sizeof buf, 0.0, 4, &dec, &sign);
    check("ecvt_zero", r == 0 && strcmp(buf, "0000") == 0 && dec == 0 && sign == 0);

    errno = 0;
    check("ecvt_small_buf", _ecvt_s(buf, 2, 1.0, 5, &dec, &sign) == EINVAL && errno == EINVAL);
    check("ecvt_null_dec", _ecvt_s(buf, sizeof buf, 1.0, 5, NULL, &sign) == EINVAL);
    check("ecvt_count_five", _ecvt_s(buf, 7, 9.9999, 5, &dec, &sign) == 0 && strcmp(buf, "99999") == 0);
    check("ecvt_inf", _ecvt_s(buf, 16, 1.0 / 0.0, 10, &dec, &sign) == 0 && strcmp(buf, "1#INF00000") == 0 &&
                           dec == 1 && sign == 0);
    check("ecvt_nan", _ecvt_s(buf, 16, 0.0 / 0.0, 10, &dec, &sign) == 0 && strcmp(buf, "1#IND00000") == 0);
}

static void test_mbstowcs_s(void)
{
    wchar_t w[16];
    size_t n = 0;
    check("mbtowc_s_size", mbstowcs_s(&n, NULL, 0, "abc", 0) == 0 && n == 4);
    check("mbtowc_s_all", mbstowcs_s(&n, w, 16, "abc", 10) == 0 && n == 4 && wcscmp(w, L"abc") == 0);
    check("mbtowc_s_count", mbstowcs_s(&n, w, 16, "abcdef", 2) == 80 && n == 3 && wcscmp(w, L"ab") == 0);
    errno = 0;
    check("mbtowc_s_range", mbstowcs_s(&n, w, 2, "abcdef", 5) == EINVAL && errno == EINVAL);
    check("mbtowc_s_trunc", mbstowcs_s(&n, w, 2, "abcdef", (size_t)-1) == 80 && n == 2 && wcscmp(w, L"a") == 0);
    check("mbtowc_s_null_dst", mbstowcs_s(&n, NULL, 4, "abc", 3) == EINVAL);
    check("mbtowc_s_null_src", mbstowcs_s(&n, w, 16, NULL, 3) == EINVAL);
}

static void test_wcstombs_s(void)
{
    char b[16];
    size_t n = 0;
    check("wcstombs_s_size", wcstombs_s(&n, NULL, 0, L"abc", 0) == 0 && n == 4);
    check("wcstombs_s_all", wcstombs_s(&n, b, 16, L"abc", 10) == 0 && n == 4 && strcmp(b, "abc") == 0);
    /* the runtime's narrow encoding is UTF-8 */
    check("wcstombs_s_utf8", wcstombs_s(&n, b, 16, L"a\u00e7", 10) == 0 && n == 4 &&
                                 strcmp(b, "a\xc3\xa7") == 0);
    errno = 0;
    check("wcstombs_s_range", wcstombs_s(&n, b, 2, L"abcd", 5) == EINVAL && errno == EINVAL);
    check("wcstombs_s_trunc", wcstombs_s(&n, b, 2, L"abcd", (size_t)-1) == 80 && n == 2 && strcmp(b, "a") == 0);
    check("wcstombs_s_null_dst", wcstombs_s(&n, NULL, 4, L"abc", 3) == EINVAL);
}

static void test_rename(void)
{
    FILE *a = fopen("ren_a.txt", "wb");
    fwrite("a", 1, 1, a);
    fclose(a);
    FILE *b = fopen("ren_b.txt", "wb");
    fwrite("b", 1, 1, b);
    fclose(b);

    errno = 0;
    check("rename_noreplace", rename("ren_a.txt", "ren_b.txt") == -1 && errno == EEXIST);
    check("rename_ok", rename("ren_a.txt", "ren_c.txt") == 0);
    check("rename_moved", GetFileAttributesA("ren_c.txt") != INVALID_FILE_ATTRIBUTES &&
                              GetFileAttributesA("ren_a.txt") == INVALID_FILE_ATTRIBUTES);
    check("rename_missing", rename("ren_missing.txt", "ren_d.txt") == -1);
    remove("ren_b.txt");
    remove("ren_c.txt");
}

static void test_stat(void)
{
    FILE *f = fopen("st_a.bin", "wb");
    char ten[10] = {0};
    fwrite(ten, 1, sizeof ten, f);
    fclose(f);

    struct _stat32i64 st;
    memset(&st, 0, sizeof st);
    check("stat32i64_sizeof", sizeof(struct _stat32i64) == 48);
    check("stat32i64_ret", _wstat32i64(L"st_a.bin", &st) == 0);
    check("stat32i64_fields", st.st_size == 10 && (st.st_mode & _S_IFREG) != 0 && st.st_nlink >= 1);
    check("wstat32i64_ret", _wstat32i64(L"st_a.bin", &st) == 0 && st.st_size == 10);
    check("wstat32i64_missing", _wstat32i64(L"st_missing.bin", &st) == -1);
    remove("st_a.bin");
}

static void test_msize_errno(void)
{
    void *p = malloc(100);
    check("msize", p && _msize(p) >= 100);
    free(p);
    errno = 0;
    check("msize_null", _msize(NULL) == (size_t)-1 && errno == EINVAL);

    int e = -1;
    check("get_errno", _get_errno(&e) == 0 && e == errno);
    check("set_errno", _set_errno(1234) == 0 && errno == 1234);
    errno = 0;
    check("get_errno_null", _get_errno(NULL) == EINVAL);
    _set_errno(0);
}

static void test_fopen_s(void)
{
    FILE *f = (FILE *)1;
    check("fopen_s_bad_out", fopen_s(NULL, "x", "w") == EINVAL);
    errno = 0;
    check("fopen_s_null_name", fopen_s(&f, NULL, "w") == EINVAL && f == NULL);
    f = (FILE *)1;
    check("fopen_s_null_mode", fopen_s(&f, "x", NULL) == EINVAL && f == NULL);
    f = (FILE *)1;
    check("fopen_s_missing", fopen_s(&f, "fs_missing.txt", "r") == ENOENT && f == NULL);

    check("fopen_s_ok", fopen_s(&f, "fs_a.txt", "w+") == 0 && f != NULL);
    check("fopen_s_write", fwrite("hex", 1, 3, f) == 3);
    rewind(f);
    char b[4] = {0};
    check("fopen_s_read", fread(b, 1, 3, f) == 3 && memcmp(b, "hex", 3) == 0);
    fclose(f);
    remove("fs_a.txt");
}

static void test_time(void)
{
    struct __timeb64 tb;
    memset(&tb, 0, sizeof tb);
    _ftime64(&tb);
    int64_t now = (int64_t)time(NULL);
    check("ftime_time", tb.time >= now - 5 && tb.time <= now + 5);
    check("ftime_millitm", tb.millitm < 1000);
    check("ftime_tz", tb.timezone > -24 * 60 && tb.timezone < 24 * 60);

    struct tm tm;
    memset(&tm, 0, sizeof tm);
    tm.tm_year = 2020 - 1900;
    tm.tm_mon = 0;
    tm.tm_mday = 1;
    check("mkgmtime_epoch", _mkgmtime64(&tm) == 1577836800ll);
    memset(&tm, 0, sizeof tm);
    tm.tm_year = 70;
    tm.tm_mday = 1;
    check("mkgmtime_zero", _mkgmtime64(&tm) == 0);
}

int main(void)
{
    test_atoll();
    test_ecvt();
    test_mbstowcs_s();
    test_wcstombs_s();
    test_rename();
    test_stat();
    test_msize_errno();
    test_fopen_s();
    test_time();
    printf("fails=%d\n", fails);
    return fails != 0;
}
