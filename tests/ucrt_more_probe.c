/* Regression probe for the UCRT / msvcrt.dll additions (runtime/ucrt_locale.c, ucrt_stdlib.c,
 * ucrt_rt.c, ucrt_stdio.c, msvcrt2.c): locale objects and _strtod_l, the multibyte string
 * functions, _beginthread / _endthread, __stdio_common_vfprintf_s, _popen / _pclose, tmpfile, div,
 * getenv_s, the narrow WinMain command line, _splitpath / _makepath, the secure printf family
 * under its msvcrt.dll names, time / ctime / _wctime, _set_purecall_handler.
 * Built with MinGW against the UCRT. Names that only the old msvcrt.dll exports are looked up with
 * GetProcAddress on "msvcrt.dll" (the runtime has one namespace for every CRT flavour).
 * Prints "ucrt_more: fails=N". argv: "one" "two words". With --popen-child it is the program
 * _popen starts directly. */
#include <assert.h>
#include <errno.h>
#include <locale.h>
#include <mbstring.h>
#include <process.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>
#include <windows.h>

static int fails, checks;

#define CHECK(c)                                                                                         \
    do {                                                                                                 \
        checks++;                                                                                        \
        if (!(c)) {                                                                                      \
            fails++;                                                                                     \
            printf("FAIL line %d: %s\n", __LINE__, #c);                                                  \
        }                                                                                                \
    } while (0)

/* not in every MinGW header set */
_CRTIMP int __cdecl __stdio_common_vfprintf_s(unsigned __int64 options, FILE *stream, const char *fmt,
                                              _locale_t locale, va_list args);

static FARPROC crt(const char *name)
{
    HMODULE m = LoadLibraryA("msvcrt.dll");
    return m ? GetProcAddress(m, name) : NULL;
}

/* ---- locale ------------------------------------------------------------------------------- */

static void test_locale(void)
{
    _locale_t c = _create_locale(LC_ALL, "C");
    CHECK(c != NULL);
    char *end = NULL;
    CHECK(_strtod_l("1.5abc", &end, c) == 1.5 && end && !strcmp(end, "abc"));
    CHECK(_strtod_l("  -2.25e2x", &end, c) == -225.0 && !strcmp(end, "x"));
    CHECK(_strtod_l("1.5", &end, NULL) == 1.5);
    CHECK(c && *(int *)c->locinfo == 1); /* refcount of a fresh locale */
    CHECK(c && *(unsigned *)((char *)c->locinfo + 4) == 0); /* "C" locale: code page 0 */

    _locale_t de = _create_locale(LC_ALL, "de-DE");
    CHECK(de != NULL);
    CHECK(_strtod_l("1,5xyz", &end, de) == 1.5 && end && !strcmp(end, "xyz"));
    CHECK(_strtod_l("1.5", &end, de) == 1.0 && !strcmp(end, ".5")); /* '.' is not the decimal point */
    CHECK(_strtod_l("2,50", &end, de) == 2.5 && *end == 0);
    struct lconv *lc = de ? *(struct lconv **)((char *)de->locinfo + 48) : NULL;
    CHECK(lc && lc->decimal_point[0] == ',' && lc->thousands_sep[0] == '.');
    CHECK(de && *(unsigned *)((char *)de->locinfo + 4) == 65001); /* the runtime's ANSI code page */

    _locale_t de2 = _create_locale(LC_ALL, "German_Germany.1252");
    CHECK(de2 != NULL);
    CHECK(_strtod_l("3,5", &end, de2) == 3.5);
    _locale_t us = _create_locale(LC_ALL, "en_US.UTF-8");
    CHECK(us != NULL && _strtod_l("3.5", &end, us) == 3.5);
    _locale_t num = _create_locale(LC_NUMERIC, "fr-FR");
    CHECK(num != NULL && _strtod_l("7,25", &end, num) == 7.25);
    _locale_t ctype = _create_locale(LC_CTYPE, "fr-FR"); /* LC_CTYPE leaves the number format alone */
    CHECK(ctype != NULL && _strtod_l("7.25", &end, ctype) == 7.25);
    _locale_t user = _create_locale(LC_ALL, "");
    CHECK(user != NULL);

    errno = 0;
    CHECK(_create_locale(LC_ALL, "no such locale") == NULL && errno == EINVAL);
    CHECK(_create_locale(99, "C") == NULL);
    CHECK(_create_locale(LC_ALL, NULL) == NULL);

    _free_locale(NULL);
    _free_locale(c);
    _free_locale(de);
    _free_locale(de2);
    _free_locale(us);
    _free_locale(num);
    _free_locale(ctype);
    _free_locale(user);
}

/* ---- multibyte ---------------------------------------------------------------------------- */

static void test_mbs(void)
{
    CHECK(_mbscmp((const unsigned char *)"abc", (const unsigned char *)"abd") < 0);
    CHECK(_mbscmp((const unsigned char *)"abc", (const unsigned char *)"abc") == 0);
    CHECK(_mbscmp((const unsigned char *)"b", (const unsigned char *)"a") > 0);
    CHECK(_mbscmp((const unsigned char *)"ab", (const unsigned char *)"abc") < 0);
    CHECK(_mbscmp((const unsigned char *)"\xe9", (const unsigned char *)"a") > 0); /* unsigned bytes */
    CHECK(_mbsicmp((const unsigned char *)"HeLLo", (const unsigned char *)"hello") == 0);
    CHECK(_mbsicmp((const unsigned char *)"a", (const unsigned char *)"B") < 0);
    CHECK(_mbsicmp((const unsigned char *)"Z", (const unsigned char *)"a") > 0);
    CHECK(_mbsicmp((const unsigned char *)"abc", (const unsigned char *)"ab") > 0);

    const unsigned char *h = (const unsigned char *)"hello world";
    CHECK(_mbsstr(h, (const unsigned char *)"o w") == h + 4);
    CHECK(_mbsstr(h, (const unsigned char *)"xyz") == NULL);
    CHECK(_mbsstr(h, (const unsigned char *)"") == h);
    CHECK(_mbsstr(h, (const unsigned char *)"world") == h + 6);
    CHECK(_mbsstr(h, (const unsigned char *)"worlds") == NULL);

    CHECK(_mbscspn((const unsigned char *)"hello", (const unsigned char *)",lo") == 2);
    CHECK(_mbscspn((const unsigned char *)"abc", (const unsigned char *)"xyz") == 3);
    CHECK(_mbscspn((const unsigned char *)"abc", (const unsigned char *)"") == 3);
    CHECK(_mbscspn((const unsigned char *)"", (const unsigned char *)"a") == 0);

    unsigned char d[8];
    memset(d, 'X', sizeof d);
    CHECK(_mbsnbcpy(d, (const unsigned char *)"abcdef", 3) == d);
    CHECK(!memcmp(d, "abcXXXXX", 8)); /* no terminator when the count is reached */
    memset(d, 'X', sizeof d);
    _mbsnbcpy(d, (const unsigned char *)"ab", 5);
    CHECK(!memcmp(d, "ab\0\0\0XXX", 8)); /* padded with NULs up to the count */

    CHECK(_mbstrlen("hello") == 5);
    CHECK(_mbstrlen("") == 0);
    /* the multibyte code page is whatever _ismbblead says: here a single-byte one, so UTF-8 bytes
     * are characters; with a lead byte at 0xc3 the two bytes would be one */
    CHECK(_mbstrlen("\xc3\xa7\xc3\xa3o") == (_ismbblead(0xc3) ? 3 : 5));
}

/* ---- _beginthread ----------------------------------------------------------------------------- */

static HANDLE bt_event;
static volatile int bt_arg_seen;

static void __cdecl bt_plain(void *arg)
{
    bt_arg_seen = (int)(INT_PTR)arg;
    SetEvent(bt_event);
}

static void __cdecl bt_early_end(void *arg)
{
    bt_arg_seen = (int)(INT_PTR)arg;
    SetEvent(bt_event);
    _endthread();
    bt_arg_seen = -1; /* never reached */
}

static int handle_closed(HANDLE h)
{
    for (int i = 0; i < 200; i++) {
        if (WaitForSingleObject(h, 0) == WAIT_FAILED)
            return 1; /* the thread closed its own handle */
        Sleep(10);
    }
    return 0;
}

static void test_beginthread(void)
{
    bt_event = CreateEventA(NULL, FALSE, FALSE, NULL);
    bt_arg_seen = 0;
    uintptr_t h = _beginthread(bt_plain, 0, (void *)(INT_PTR)1234);
    CHECK(h != (uintptr_t)-1 && h != 0);
    CHECK(WaitForSingleObject(bt_event, 5000) == WAIT_OBJECT_0);
    CHECK(bt_arg_seen == 1234);
    CHECK(handle_closed((HANDLE)h));

    bt_arg_seen = 0;
    h = _beginthread(bt_early_end, 0, (void *)(INT_PTR)77);
    CHECK(h != (uintptr_t)-1);
    CHECK(WaitForSingleObject(bt_event, 5000) == WAIT_OBJECT_0);
    CHECK(handle_closed((HANDLE)h));
    CHECK(bt_arg_seen == 77);

    errno = 0;
    CHECK(_beginthread(NULL, 0, NULL) == (uintptr_t)-1 && errno == EINVAL);
    CloseHandle(bt_event);
}

/* ---- secure printf / stdio ---------------------------------------------------------------------- */

static int invalid_calls;
static int errno_in_handler = -1;
static void __cdecl on_invalid(const wchar_t *e, const wchar_t *f, const wchar_t *file, unsigned l, uintptr_t r)
{
    invalid_calls++;
    errno_in_handler = errno; /* the CRT sets errno before it calls the handler */
}

static int vfprintf_s_wrap(FILE *f, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = __stdio_common_vfprintf_s(0, f, fmt, NULL, ap);
    va_end(ap);
    return r;
}

static void test_vfprintf_s(void)
{
    _invalid_parameter_handler old = _set_invalid_parameter_handler(on_invalid);
    FILE *f = tmpfile();
    CHECK(f != NULL);
    if (!f)
        return;
    CHECK(vfprintf_s_wrap(f, "%d-%s|%5.2f", 42, "ab", 3.14159) == 11);
    rewind(f);
    char line[64] = {0};
    CHECK(fgets(line, sizeof line, f) && !strcmp(line, "42-ab| 3.14"));
    CHECK(invalid_calls == 0);

    errno = 0;
    CHECK(vfprintf_s_wrap(f, NULL) == -1 && errno == EINVAL);
    CHECK(invalid_calls == 1);
    errno = 0;
    CHECK(vfprintf_s_wrap(NULL, "x") == -1 && errno == EINVAL);
    CHECK(invalid_calls == 2);
    int n = 0;
    errno = 0;
    CHECK(vfprintf_s_wrap(f, "ab%n", &n) == -1 && errno == EINVAL && n == 0); /* %n is rejected */
    CHECK(invalid_calls == 3);
    CHECK(vfprintf_s_wrap(f, "100%%") == 4); /* an escaped percent is not %n */
    CHECK(invalid_calls == 3);
    fclose(f);
    _set_invalid_parameter_handler(old);
}

typedef int(__cdecl *sprintf_s_fn)(char *, size_t, const char *, ...);
typedef int(__cdecl *vsprintf_s_fn)(char *, size_t, const char *, va_list);
typedef int(__cdecl *swprintf_s_fn)(wchar_t *, size_t, const wchar_t *, ...);
typedef int(__cdecl *snwprintf_s_fn)(wchar_t *, size_t, size_t, const wchar_t *, ...);

static int call_vsprintf_s(vsprintf_s_fn fn, char *buf, size_t n, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = fn(buf, n, fmt, ap);
    va_end(ap);
    return r;
}

static void test_secure_printf(void)
{
    sprintf_s_fn sp = (sprintf_s_fn)crt("sprintf_s");
    vsprintf_s_fn vsp = (vsprintf_s_fn)crt("vsprintf_s");
    swprintf_s_fn swp = (swprintf_s_fn)crt("swprintf_s");
    snwprintf_s_fn snw = (snwprintf_s_fn)crt("_snwprintf_s");
    CHECK(sp && vsp && swp && snw);
    if (!sp || !vsp || !swp || !snw)
        return;
    char b[16];
    CHECK(sp(b, sizeof b, "%d-%s", 42, "ab") == 5 && !strcmp(b, "42-ab"));
    errno = 0;
    memset(b, 'z', sizeof b);
    CHECK(sp(b, 4, "%s", "toolong") == -1 && b[0] == 0 && errno == ERANGE);
    CHECK(call_vsprintf_s(vsp, b, sizeof b, "<%s|%3d>", "x", 7) == 7 && !strcmp(b, "<x|  7>"));
    errno = 0;
    CHECK(call_vsprintf_s(vsp, NULL, 8, "x") == -1 && errno == EINVAL);

    wchar_t w[16];
    CHECK(swp(w, 16, L"%s-%d", L"ab", 7) == 4 && !wcscmp(w, L"ab-7")); /* msvcrt.dll: %s is wide here */
    CHECK(swp(w, 3, L"%s", L"abcdef") == -1 && w[0] == 0);
    CHECK(snw(w, 16, 4, L"%s", L"abcdefgh") == -1 && !wcscmp(w, L"abcd")); /* count 4 < length: truncated */
    CHECK(snw(w, 16, 16, L"%s", L"abc") == 3 && !wcscmp(w, L"abc"));

    /* the invalid-parameter path: errno is set before the handler runs */
    _invalid_parameter_handler old = _set_invalid_parameter_handler(on_invalid);
    invalid_calls = 0;
    errno_in_handler = -1;
    wmemset(w, L'z', 16);
    errno = 0;
    CHECK(snw(w, 4, 10, L"%s", L"abcdef") == -1 && w[0] == 0 && errno == ERANGE); /* does not fit in 4 */
    CHECK(invalid_calls == 1 && errno_in_handler == ERANGE);
    errno = 0;
    CHECK(snw(w, 4, (size_t)-1, L"%s", L"abcdef") == -1 && !wcscmp(w, L"abc") && errno == 80); /* _TRUNCATE */
    CHECK(invalid_calls == 1); /* truncation by _TRUNCATE is not an invalid parameter */
    errno = 0;
    CHECK(snw(w, 4, (size_t)-1, L"%s", L"ab") == 2 && !wcscmp(w, L"ab") && errno == 0);
    errno_in_handler = -1;
    errno = 0;
    CHECK(snw(NULL, 4, 4, L"%s", L"ab") == -1 && errno == EINVAL && invalid_calls == 2 && errno_in_handler == EINVAL);
    CHECK(snw(w, 0, 4, L"%s", L"ab") == -1 && invalid_calls == 3);
    errno_in_handler = -1;
    errno = 0;
    CHECK(sp(b, 4, "%s", "toolong") == -1 && errno == ERANGE && errno_in_handler == ERANGE && invalid_calls == 4);
    errno_in_handler = -1;
    errno = 0;
    CHECK(swp(w, 3, L"%s", L"abcdef") == -1 && errno == ERANGE && errno_in_handler == ERANGE && invalid_calls == 5);
    /* %n is rejected by sprintf_s / vsprintf_s too */
    int cnt = 0;
    errno = 0;
    CHECK(sp(b, sizeof b, "ab%n", &cnt) == -1 && errno == EINVAL && cnt == 0 && invalid_calls == 6);
    errno = 0;
    CHECK(call_vsprintf_s(vsp, b, sizeof b, "ab%n", &cnt) == -1 && errno == EINVAL && cnt == 0 && invalid_calls == 7);
    CHECK(sp(b, sizeof b, "100%%") == 4 && !strcmp(b, "100%") && invalid_calls == 7);
    _set_invalid_parameter_handler(old);
}

/* ---- _popen ------------------------------------------------------------------------------------- */

static void test_popen(const char *self)
{
    char line[128];
    FILE *p = _popen("echo hello", "r"); /* not a program: the shell runs it */
    CHECK(p != NULL);
    if (p) {
        line[0] = 0;
        CHECK(fgets(line, sizeof line, p) != NULL && !strncmp(line, "hello", 5));
        CHECK(_pclose(p) == 0);
    }
    p = _popen("exit 3", "r");
    CHECK(p != NULL);
    if (p) {
        CHECK(fgets(line, sizeof line, p) == NULL);
        CHECK(_pclose(p) == 3);
    }
    /* write mode: the child's stdin is the pipe */
    p = _popen("cat > popen_out.txt", "w");
    CHECK(p != NULL);
    if (p) {
        fputs("data line\n", p);
        CHECK(_pclose(p) == 0);
        FILE *f = fopen("popen_out.txt", "r");
        CHECK(f && fgets(line, sizeof line, f) && !strcmp(line, "data line\n"));
        if (f)
            fclose(f);
        remove("popen_out.txt");
    }
    /* an executable named by a (Windows style, quoted) path is started directly with its arguments */
    char cmd[600];
    snprintf(cmd, sizeof cmd, "\"%s\" --popen-child \"a b\"", self);
    p = _popen(cmd, "r");
    CHECK(p != NULL);
    if (p) {
        line[0] = 0;
        CHECK(fgets(line, sizeof line, p) != NULL && !strcmp(line, "child:a b\n"));
        CHECK(_pclose(p) == 0);
    }
    /* the same with a redirection: the shell runs it, the program path is mapped first */
    snprintf(cmd, sizeof cmd, "\"%s\" --assert-child 2>&1", self);
    p = _popen(cmd, "r");
    CHECK(p != NULL);
    if (p) {
        line[0] = 0;
        CHECK(fgets(line, sizeof line, p) != NULL && strstr(line, "Assertion failed: x > 0, file f.c, line 12"));
        CHECK(_pclose(p) == 3); /* _wassert aborts: exit status 3 */
    }
    /* quotes without white space survive the trip to the shell: echo>"file" */
    p = _popen("echo quoted>\"popen_q.txt\"", "r");
    CHECK(p != NULL);
    if (p) {
        CHECK(_pclose(p) == 0);
        FILE *f = fopen("popen_q.txt", "r");
        CHECK(f && fgets(line, sizeof line, f) && !strncmp(line, "quoted", 6));
        if (f)
            fclose(f);
        remove("popen_q.txt");
    }
    p = _popen("echo \"a\\\"b\" 'c d'", "r"); /* embedded quote, backslash before quote, single quotes */
    CHECK(p != NULL);
    if (p) {
        line[0] = 0;
        CHECK(fgets(line, sizeof line, p) != NULL && !strcmp(line, "a\"b c d\n"));
        _pclose(p);
    }
    errno = 0;
    CHECK(_popen("true", "x") == NULL && errno == EINVAL);
    CHECK(_popen(NULL, "r") == NULL);
    CHECK(_pclose(NULL) == -1);
    p = _popen("exit 5", "w"); /* the exit status of a command that never read its input */
    CHECK(p != NULL && _pclose(p) == 5);
}

static void test_tmpfile(void)
{
    FILE *f = tmpfile();
    CHECK(f != NULL);
    if (!f)
        return;
    CHECK(fputs("hello tmp", f) >= 0);
    rewind(f);
    char b[32] = {0};
    CHECK(fgets(b, sizeof b, f) && !strcmp(b, "hello tmp"));
    CHECK(fseek(f, 0, SEEK_END) == 0 && ftell(f) == 9);
    CHECK(fclose(f) == 0);
}

/* ---- stdlib ------------------------------------------------------------------------------------- */

static void test_stdlib(void)
{
    div_t d = div(7, 2);
    CHECK(d.quot == 3 && d.rem == 1);
    d = div(-7, 2);
    CHECK(d.quot == -3 && d.rem == -1);
    ldiv_t l = ldiv(-100000, 7);
    CHECK(l.quot == -14285 && l.rem == -5);
    lldiv_t ll = lldiv(1LL << 40, 3);
    CHECK(ll.quot == 366503875925LL && ll.rem == 1);

    CHECK(_putenv_s("AW_MORE_VAR", "value") == 0);
    size_t need = 99;
    char buf[32];
    CHECK(getenv_s(&need, buf, sizeof buf, "AW_MORE_VAR") == 0 && need == 6 && !strcmp(buf, "value"));
    CHECK(getenv_s(&need, buf, sizeof buf, "aw_more_var") == 0 && need == 6); /* names are case-insensitive */
    need = 0;
    CHECK(getenv_s(&need, buf, 3, "AW_MORE_VAR") == ERANGE && need == 6 && buf[0] == 0);
    CHECK(getenv_s(&need, NULL, 0, "AW_MORE_VAR") == 0 && need == 6);
    CHECK(getenv_s(&need, buf, sizeof buf, "AW_NO_SUCH_VAR_Q") == 0 && need == 0 && buf[0] == 0);
    errno = 0;
    CHECK(getenv_s(NULL, buf, sizeof buf, "X") == EINVAL && errno == EINVAL);
    CHECK(getenv_s(&need, NULL, 4, "X") == EINVAL);
}

static void test_time(void)
{
    typedef __int64(__cdecl * time_fn)(__int64 *);
    typedef char *(__cdecl * ctime_fn)(const __int64 *);
    typedef wchar_t *(__cdecl * wctime_fn)(const __int64 *);
    time_fn t = (time_fn)crt("time");
    ctime_fn c = (ctime_fn)crt("ctime");
    wctime_fn wc = (wctime_fn)crt("_wctime");
    CHECK(t && c && wc);
    if (!t || !c || !wc)
        return;
    __int64 now = 0;
    __int64 r = t(&now);
    CHECK(r == now && r > 1700000000LL);
    CHECK(t(NULL) >= r);
    __int64 zero = 0;
    CHECK(!strcmp(c(&zero), "Thu Jan  1 00:00:00 1970\n")); /* the test runs with TZ=UTC */
    CHECK(!wcscmp(wc(&zero), L"Thu Jan  1 00:00:00 1970\n"));
    __int64 later = 86400LL * 365 + 3661;
    CHECK(!strcmp(c(&later), "Fri Jan  1 01:01:01 1971\n"));
}

/* ---- paths -------------------------------------------------------------------------------------- */

static void test_paths(void)
{
    char drv[8], dir[64], fn[64], ext[16];
    CHECK(_splitpath_s("C:\\dir\\sub\\file.tar.gz", drv, 8, dir, 64, fn, 64, ext, 16) == 0);
    CHECK(!strcmp(drv, "C:") && !strcmp(dir, "\\dir\\sub\\") && !strcmp(fn, "file.tar") && !strcmp(ext, ".gz"));
    CHECK(_splitpath_s("rel/x.c", NULL, 0, dir, 64, fn, 64, ext, 16) == 0);
    CHECK(!strcmp(dir, "rel/") && !strcmp(fn, "x") && !strcmp(ext, ".c"));
    CHECK(_splitpath_s("noext", drv, 8, dir, 64, fn, 64, ext, 16) == 0);
    CHECK(!drv[0] && !dir[0] && !strcmp(fn, "noext") && !ext[0]);
    CHECK(_splitpath_s("a.b\\c", drv, 8, dir, 64, fn, 64, ext, 16) == 0); /* the dot is before the separator */
    CHECK(!strcmp(dir, "a.b\\") && !strcmp(fn, "c") && !ext[0]);
    errno = 0;
    char tiny[2];
    CHECK(_splitpath_s("C:\\d\\f.ext", drv, 8, dir, 64, fn, 64, tiny, 2) == ERANGE && errno == ERANGE);
    CHECK(!drv[0] && !dir[0] && !fn[0] && !tiny[0]); /* every output is emptied */
    CHECK(_splitpath_s(NULL, drv, 8, dir, 64, fn, 64, ext, 16) == EINVAL);
    CHECK(_splitpath_s("x", drv, 0, dir, 64, fn, 64, ext, 16) == EINVAL); /* buffer without size */

    wchar_t wd[8], wdir[64], wf[64], we[16];
    CHECK(_wsplitpath_s(L"D:\\é\\ção.txt", wd, 8, wdir, 64, wf, 64, we, 16) == 0);
    CHECK(!wcscmp(wd, L"D:") && !wcscmp(wdir, L"\\é\\") && !wcscmp(wf, L"ção") && !wcscmp(we, L".txt"));
    CHECK(_wsplitpath_s(L"x.yz", wd, 8, wdir, 64, wf, 64, we, 3) == ERANGE && !wf[0]); /* ".yz" needs 4 */
    char mk[64];
    CHECK(_makepath_s(mk, sizeof mk, "C", "dir", "file", "txt") == 0 && !strcmp(mk, "C:dir\\file.txt"));
    CHECK(_makepath_s(mk, sizeof mk, "C:", "\\a\\b\\", "f", ".e") == 0 && !strcmp(mk, "C:\\a\\b\\f.e"));
    CHECK(_makepath_s(mk, sizeof mk, NULL, "a/b", NULL, NULL) == 0 && !strcmp(mk, "a/b\\"));
    CHECK(_makepath_s(mk, sizeof mk, NULL, NULL, "f", NULL) == 0 && !strcmp(mk, "f"));
    errno = 0;
    CHECK(_makepath_s(mk, 4, "C", "dir", "file", "txt") == ERANGE && mk[0] == 0 && errno == ERANGE);
    CHECK(_makepath_s(NULL, 4, "C", NULL, NULL, NULL) == EINVAL);
    wchar_t wm[64];
    CHECK(_wmakepath_s(wm, 64, L"E", L"d", L"n", L"x") == 0 && !wcscmp(wm, L"E:d\\n.x"));
    CHECK(_wmakepath_s(wm, 3, L"E", L"d", L"n", L"x") == ERANGE && wm[0] == 0);
    /* the classic variants */
    char cp[260];
    _makepath(cp, "C", "d", "f", "e");
    CHECK(!strcmp(cp, "C:d\\f.e"));
    /* no size is passed: a path longer than _MAX_PATH is written whole (the caller owns the buffer) */
    {
        char longdir[400], longp[800];
        memset(longdir, 'd', sizeof longdir - 1);
        longdir[sizeof longdir - 1] = 0;
        _makepath(longp, "C", longdir, "file", "txt");
        CHECK(strlen(longp) == 2 + 399 + 1 + 4 + 4 && !strncmp(longp, "C:ddd", 5) && !strcmp(longp + 401, "\\file.txt"));
        wchar_t wdirl[400], wlp[800];
        wmemset(wdirl, L'd', 399);
        wdirl[399] = 0;
        _wmakepath(wlp, L"C", wdirl, L"file", L"txt");
        CHECK(wcslen(wlp) == 410 && !wcscmp(wlp + 401, L"\\file.txt"));
    }
    _splitpath("C:\\q\\w.t", drv, dir, fn, ext);
    CHECK(!strcmp(drv, "C:") && !strcmp(dir, "\\q\\") && !strcmp(fn, "w") && !strcmp(ext, ".t"));
}

/* ---- startup / misc ------------------------------------------------------------------------------ */

static void test_cmdline(void)
{
    const char *s = _get_narrow_winmain_command_line();
    CHECK(s && !strncmp(s, "one \"two words\"", 15));
    CHECK(s && !strstr(s, ".exe"));
}

static int purecall_ran;
static void __cdecl on_purecall(void)
{
    purecall_ran = 1;
    printf("purecall-handler-ran\n");
    fflush(stdout);
    ExitProcess(0);
}

typedef void(__cdecl *purecall_fn)(void);
typedef purecall_fn(__cdecl *set_purecall_fn)(purecall_fn);

static void test_vcruntime(void)
{
    HMODULE vc = LoadLibraryA("vcruntime140.dll");
    set_purecall_fn setp = vc ? (set_purecall_fn)GetProcAddress(vc, "_set_purecall_handler") : NULL;
    CHECK(setp != NULL);
    if (setp) {
        CHECK(setp(on_purecall) == NULL);
        CHECK(setp(on_purecall) == on_purecall); /* returns the previous handler */
    }
    typedef BOOL(__cdecl * init_cs_fn)(CRITICAL_SECTION *, DWORD, DWORD);
    init_cs_fn ics = vc ? (init_cs_fn)GetProcAddress(vc, "__vcrt_InitializeCriticalSectionEx") : NULL;
    CHECK(ics != NULL);
    if (ics) {
        CRITICAL_SECTION cs;
        CHECK(ics(&cs, 0, 0) != 0);
        EnterCriticalSection(&cs);
        LeaveCriticalSection(&cs);
        DeleteCriticalSection(&cs);
    }
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--popen-child")) {
        printf("child:%s\n", argc > 2 ? argv[2] : "?");
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "--assert-child")) {
        _wassert(L"x > 0", L"f.c", 12);
        return 0;
    }
    CHECK(argc == 3);
    char self[MAX_PATH];
    GetModuleFileNameA(NULL, self, sizeof self);

    test_locale();
    test_mbs();
    test_beginthread();
    test_vfprintf_s();
    test_secure_printf();
    test_tmpfile();
    test_stdlib();
    test_time();
    test_paths();
    test_cmdline();
    test_popen(self);
    test_vcruntime();
    printf("ucrt_more: %d checks, fails=%d\n", checks, fails);
    fflush(stdout);
    /* the pure-call handler runs last: it ends the process */
    typedef void(__cdecl * pc_fn)(void);
    pc_fn pc = (pc_fn)crt("_purecall");
    if (pc && !fails)
        pc();
    return fails ? 1 : 0;
}
