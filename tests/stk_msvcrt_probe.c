/* msvcrt2 probe (SuperTuxKart bring-up): exercises the risky msvcrt functions in runtime/msvcrt2.c
 * and runtime/msvcrt_jmp.c. Must be built against the real msvcrt.dll import library:
 *   x86_64-w64-mingw32-gcc -U_UCRT -O0 stk_msvcrt_probe.c -nostartfiles /usr/x86_64-w64-mingw32/lib/crt2.o \
 *       -nodefaultlibs -lmingw32 -lgcc -lmingwex -lmoldname -lmsvcrt-os -lkernel32 -lgcc
 * argv[1] = scratch directory (Windows path). */
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <locale.h>
#include <malloc.h>
#include <math.h>
#include <process.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <wchar.h>
#include <wctype.h>
#include <windows.h>

void __cdecl _lock(int);
void __cdecl _unlock(int);
static int fails, checks;
#define CHECK(c)                                                                                           \
    do {                                                                                                   \
        checks++;                                                                                          \
        if (!(c)) {                                                                                        \
            fails++;                                                                                       \
            printf("FAIL line %d: %s\n", __LINE__, #c);                                                    \
        }                                                                                                  \
    } while (0)

static jmp_buf jb;
static __attribute__((noinline)) void clobber_and_jump(int v)
{
    __asm__ volatile("xorps %%xmm6, %%xmm6\n\txorps %%xmm7, %%xmm7\n\txorps %%xmm15, %%xmm15" ::: "xmm6", "xmm7", "xmm15");
    longjmp(jb, v);
}

static void test_jmp(void)
{
    unsigned long long a = 0x1122334455667788ULL, b = 0x99aabbccddeeff00ULL, r6 = 0, r15 = 0;
    __asm__ volatile("movq %0, %%xmm6\n\tmovq %1, %%xmm15" ::"r"(a), "r"(b) : "xmm6", "xmm15");
    int rv = setjmp(jb);
    if (rv == 0)
        clobber_and_jump(0); /* longjmp(buf, 0) must come back as 1 */
    __asm__ volatile("movq %%xmm6, %0\n\tmovq %%xmm15, %1" : "=r"(r6), "=r"(r15));
    CHECK(rv == 1);
    CHECK(r6 == a);
    CHECK(r15 == b);
    int v = setjmp(jb);
    if (v == 0)
        clobber_and_jump(42);
    CHECK(v == 42);
}

static int cmp_int(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static void test_qsort(void)
{
    int v[] = {5, 3, 9, 1, 7, 2, 8, 0, 6, 4};
    qsort(v, 10, sizeof v[0], cmp_int);
    int ok = 1;
    for (int i = 0; i < 10; i++)
        ok &= v[i] == i;
    CHECK(ok);
    int key = 7;
    int *f = bsearch(&key, v, 10, sizeof v[0], cmp_int);
    CHECK(f && *f == 7);
    key = 11;
    CHECK(bsearch(&key, v, 10, sizeof v[0], cmp_int) == NULL);
}

static void test_scanf(void)
{
    int i = 0, n = 0;
    long l = 0;
    long long ll = 0;
    unsigned u = 0, x = 0;
    float f = 0;
    double d = 0;
    char s[32] = "", c = 0, set[32] = "";
    int r = sscanf("-12 70000 -5000000000 300 ff 1.5 -2.25e2 word Q abc;rest", "%d %ld %lld %u %x %f %lf %31s %c %31[a-z]%n", &i, &l,
                   &ll, &u, &x, &f, &d, s, &c, set, &n);
    CHECK(r == 10);
    CHECK(i == -12 && l == 70000 && ll == -5000000000LL && u == 300 && x == 255);
    CHECK(f == 1.5f && d == -225.0);
    CHECK(!strcmp(s, "word") && c == 'Q' && !strcmp(set, "abc"));
    CHECK(n == 51);
    short h = 0;
    unsigned char hh = 0;
    CHECK(sscanf("123 77", "%hd %hhu", &h, &hh) == 2 && h == 123 && hh == 77);
    CHECK(sscanf("abc", "%d", &i) == 0);
    CHECK(sscanf("", "%d", &i) == EOF);
    int a1 = 0, b1 = 0, c1 = 0;
    CHECK(sscanf("10:20:30", "%d:%d:%d", &a1, &b1, &c1) == 3 && a1 == 10 && b1 == 20 && c1 == 30);
    CHECK(sscanf("0x1f 017 12", "%i %i %i", &a1, &b1, &c1) == 3 && a1 == 31 && b1 == 15 && c1 == 12);
    int sk = 0;
    CHECK(sscanf("5 6", "%*d %d", &sk) == 1 && sk == 6);
}

static void test_conv(void)
{
    errno = 0;
    CHECK(strtol("99999999999", NULL, 10) == 2147483647L && errno == ERANGE);
    errno = 0;
    CHECK(strtol("-99999999999", NULL, 10) == (-2147483647L - 1) && errno == ERANGE);
    char *e;
    CHECK(strtol("  0x1fz", &e, 0) == 31 && *e == 'z');
    CHECK(strtoul("-1", NULL, 10) == 0xffffffffUL);
    errno = 0;
    CHECK(strtoul("4294967296", NULL, 10) == 0xffffffffUL && errno == ERANGE);
    CHECK(strtoul("4000000000", NULL, 10) == 4000000000UL);
    CHECK(atoi("  -77x") == -77);
    CHECK(atol("123456") == 123456);
    CHECK(atof("2.5e1") == 25.0);
    char b[80];
    CHECK(!strcmp(_itoa(-255, b, 10), "-255"));
    CHECK(!strcmp(_itoa(255, b, 16), "ff"));
    CHECK(!strcmp(_ltoa(-1, b, 16), "ffffffff"));
    CHECK(!strcmp(_ultoa(4000000000UL, b, 10), "4000000000"));
    CHECK(!strcmp(_i64toa(-5000000000LL, b, 10), "-5000000000"));
    CHECK(!strcmp(_ui64toa(18446744073709551615ULL, b, 10), "18446744073709551615"));
    srand(1);
    CHECK(rand() == 41 && rand() == 18467 && rand() == 6334 && rand() == 26500);
    char *d = _strdup("Hello");
    CHECK(d && !strcmp(_strupr(d), "HELLO") && !strcmp(_strrev(d), "OLLEH"));
    free(d);
    CHECK(_strnicmp("HelloX", "hELLOy", 5) == 0 && _strnicmp("a", "b", 1) < 0);
    CHECK(_wcsicmp(L"AbC", L"aBc") == 0 && _wcsnicmp(L"abcX", L"ABCy", 3) == 0);
    CHECK(wcsstr(L"hello world", L"o w") != NULL && wcsncmp(L"abc", L"abd", 2) == 0);
    wchar_t wb[16];
    wcscpy(wb, L"xyz");
    CHECK(wcslen(wb) == 3);
    CHECK(towupper(0xe9) == 0xc9 && towlower('Q') == 'q');
    CHECK(isalpha('a') && !isalpha('1') && isspace('\t') && isxdigit('F') && ispunct('!') && isprint(' ') && iscntrl(7));
    CHECK(iswctype(L'a', _ALPHA) && !iswctype(L'1', _ALPHA) && iswctype(L'1', _DIGIT));
    CHECK(_isctype('A', _UPPER) && !_isctype('a', _UPPER));
    CHECK(strcspn("hello", "l") == 2 && strspn("aab", "a") == 2 && strpbrk("abc", "cb") != NULL);
    CHECK(strcoll("a", "b") < 0);
    CHECK(sizeof(wchar_t) == 2);
    wchar_t mb[8];
    CHECK(mbstowcs(mb, "h\xc3\xa9llo", 8) == 5 && mb[1] == 0xe9);
    char nb[16];
    CHECK(wcstombs(nb, mb, 16) == 6 && !strcmp(nb, "h\xc3\xa9llo"));
    CHECK(!strcmp(setlocale(LC_ALL, "C"), "C") && setlocale(LC_ALL, "") != NULL);
    CHECK(_hypot(3, 4) == 5.0);
    int ex;
    CHECK(frexp(8.0, &ex) == 0.5 && ex == 4);
    CHECK(log10(1000.0) > 2.99 && log10(1000.0) < 3.01);
    void *al = _aligned_malloc(100, 64);
    CHECK(al && ((size_t)al % 64) == 0);
    _aligned_free(al);
}

static int wfmt(wchar_t *b, size_t cap, const wchar_t *f, ...)
{
    va_list ap;
    va_start(ap, f);
    int n = _vsnwprintf(b, cap, f, ap);
    va_end(ap);
    return n;
}

static void test_vsnw(void)
{
    wchar_t b[64];
    int n = wfmt(b, 64, L"%d-%s-%S-%c|%5.1f", 42, L"wide", "narrow", L'z', 3.14159);
    CHECK(n == 22 && !wcscmp(b, L"42-wide-narrow-z|  3.1"));
    n = wfmt(b, 4, L"abcdefgh");
    CHECK(n == -1);
    n = wfmt(b, 5, L"abcd");
    CHECK(n == 4 && !wcscmp(b, L"abcd"));
}

static CRITICAL_SECTION dummy;
static volatile LONG thread_flag;
static unsigned __stdcall thr(void *arg)
{
    thread_flag = (LONG)(intptr_t)arg;
    _lock(10);
    _lock(10);
    _unlock(10);
    _unlock(10);
    _endthreadex(7);
    return 0;
}

static void test_thread(void)
{
    unsigned tid = 0;
    HANDLE h = (HANDLE)_beginthreadex(NULL, 0, thr, (void *)5, 0, &tid);
    CHECK(h != NULL && tid != 0);
    CHECK(WaitForSingleObject(h, 5000) == WAIT_OBJECT_0);
    DWORD code = 0;
    GetExitCodeThread(h, &code);
    CHECK(code == 7 && thread_flag == 5);
    CloseHandle(h);
    _lock(3);
    _lock(3);
    _unlock(3);
    _unlock(3);
    CHECK(_doserrno >= 0);
}

static void wjoin(wchar_t *out, const wchar_t *dir, const wchar_t *name)
{
    swprintf(out, 260, L"%ls\\%ls", dir, name);
}

static void test_files(const char *dirA)
{
    wchar_t dir[260], p[260], p2[260];
    mbstowcs(dir, dirA, 260);

    /* stdio */
    wjoin(p, dir, L"t.txt");
    FILE *f = _wfopen(p, L"wb");
    CHECK(f != NULL);
    fputs("line one\nline two\nlast", f);
    fclose(f);
    f = _wfopen(p, L"rb");
    char buf[64];
    CHECK(fgets(buf, 64, f) && !strcmp(buf, "line one\n"));
    CHECK(ftell(f) == 9);
    CHECK(fseek(f, 0, SEEK_END) == 0 && ftell(f) == 22);
    fpos_t pos;
    CHECK(fseek(f, 5, SEEK_SET) == 0 && fgetpos(f, &pos) == 0 && pos == 5);
    CHECK(getc(f) == 'o');
    CHECK(ungetc('Z', f) == 'Z' && getc(f) == 'Z');
    CHECK(fsetpos(f, &pos) == 0 && getc(f) == 'o');
    fseek(f, 0, SEEK_END);
    CHECK(getc(f) == EOF && feof(f) && !ferror(f));
    clearerr(f);
    CHECK(!feof(f));
    rewind(f);
    CHECK(getc(f) == 'l');
    CHECK(_fileno(f) > 2);
    CHECK(_filelengthi64(_fileno(f)) == 22);
    fclose(f);

    /* stat */
    struct _stat64 st;
    CHECK(sizeof st == 56);
    CHECK(_wstat64(p, &st) == 0);
    CHECK(st.st_size == 22 && (st.st_mode & _S_IFMT) == _S_IFREG && (st.st_mode & _S_IWRITE) && st.st_mtime > 1000000000);
    CHECK(_wstat64(dir, &st) == 0 && (st.st_mode & _S_IFMT) == _S_IFDIR);
    wjoin(p2, dir, L"nope.txt");
    CHECK(_wstat64(p2, &st) == -1 && errno == ENOENT);
    char pa[260];
    wcstombs(pa, p, 260);
    CHECK(_stat64(pa, &st) == 0 && st.st_size == 22);

    /* _open family */
    int fd = _wopen(p2, _O_CREAT | _O_RDWR | _O_BINARY, _S_IREAD | _S_IWRITE);
    CHECK(fd > 2);
    CHECK(_write(fd, "0123456789", 10) == 10);
    CHECK(_lseeki64(fd, 2, SEEK_SET) == 2);
    CHECK(_read(fd, buf, 4) == 4 && !memcmp(buf, "2345", 4));
    CHECK(_fstat64(fd, &st) == 0 && st.st_size == 10);
    CHECK(_filelengthi64(fd) == 10);
    FILE *fd2 = _fdopen(fd, "rb");
    CHECK(fd2 && _fileno(fd2) == fd);
    CHECK(fseek(fd2, 0, SEEK_SET) == 0 && fgetc(fd2) == '0');
    fclose(fd2);
    CHECK(_waccess(p2, 0) == 0 && _waccess(p2, 6) == 0);

    /* rename / remove */
    wchar_t p3[260];
    wjoin(p3, dir, L"renamed.txt");
    CHECK(_wrename(p2, p3) == 0 && _waccess(p2, 0) == -1 && _waccess(p3, 0) == 0);
    CHECK(_wrename(p3, p) == -1); /* destination exists */
    CHECK(_wremove(p3) == 0 && _waccess(p3, 0) == -1);

    /* directories */
    wchar_t sub[260];
    wjoin(sub, dir, L"subdir");
    CHECK(_wmkdir(sub) == 0 && _wmkdir(sub) == -1 && errno == EEXIST);
    wjoin(p3, sub, L"inner.dat");
    f = _wfopen(p3, L"w");
    CHECK(f != NULL);
    fclose(f);

    struct _wfinddata64_t fdt;
    CHECK(sizeof fdt == 560);
    wchar_t pat[260];
    wjoin(pat, dir, L"*");
    intptr_t h = _wfindfirst64(pat, &fdt);
    CHECK(h != -1);
    int nfiles = 0, ndirs = 0, sawsub = 0, sawt = 0;
    if (h != -1) {
        do {
            if (!wcscmp(fdt.name, L".") || !wcscmp(fdt.name, L".."))
                continue;
            if (fdt.attrib & _A_SUBDIR) {
                ndirs++;
                sawsub |= !wcscmp(fdt.name, L"subdir");
            } else {
                nfiles++;
                if (!wcscmp(fdt.name, L"t.txt")) {
                    sawt = 1;
                    CHECK(fdt.size == 22 && fdt.time_write > 1000000000);
                }
            }
        } while (_wfindnext64(h, &fdt) == 0);
        CHECK(_findclose(h) == 0);
    }
    CHECK(nfiles == 1 && ndirs == 1 && sawsub && sawt);
    wjoin(pat, dir, L"T*.TXT");
    h = _wfindfirst64(pat, &fdt);
    CHECK(h != -1 && !wcscmp(fdt.name, L"t.txt"));
    CHECK(_wfindnext64(h, &fdt) == -1 && errno == ENOENT);
    _findclose(h);
    wjoin(pat, dir, L"*.zzz");
    CHECK(_wfindfirst64(pat, &fdt) == -1 && errno == ENOENT);

    /* cwd */
    wchar_t cwd[260], full[260];
    CHECK(_wchdir(sub) == 0);
    CHECK(_wgetcwd(cwd, 260) && wcsstr(cwd, L"subdir") && cwd[1] == L':');
    char ca[260];
    CHECK(_getcwd(ca, 260) && strstr(ca, "subdir"));
    CHECK(_wfullpath(full, L"inner.dat", 260) && wcsstr(full, L"subdir\\inner.dat"));
    CHECK(_waccess(L"inner.dat", 0) == 0);
    CHECK(_wchdir(dir) == 0);
    CHECK(_wremove(p3) == 0);
    CHECK(_wmkdir(sub) == -1);
    CHECK(_unlink(pa) == 0 && remove(pa) == -1);
}

static void test_time(void)
{
    __time64_t t = 86400LL * 365 + 3661;
    struct tm *g = _gmtime64(&t);
    CHECK(g && g->tm_year == 71 && g->tm_mon == 0 && g->tm_mday == 1 && g->tm_hour == 1 && g->tm_min == 1 && g->tm_sec == 1);
    CHECK(g->tm_wday == 5 && g->tm_yday == 0);
    char *c = _ctime64(&t);
    CHECK(c && !strcmp(c, "Fri Jan  1 01:01:01 1971\n"));
    struct tm tm = {.tm_year = 100, .tm_mon = 0, .tm_mday = 32, .tm_hour = 12};
    __time64_t r = _mktime64(&tm);
    CHECK(r == 949406400LL && tm.tm_mon == 1 && tm.tm_mday == 1 && tm.tm_wday == 2);
    CHECK(_difftime64(100, 40) == 60.0);
    wchar_t wb[64];
    CHECK(wcsftime(wb, 64, L"%Y-%m-%d %H:%M", &tm) == 16 && !wcscmp(wb, L"2000-02-01 12:00"));
    t = -5;
    CHECK(_gmtime64(&t) == NULL);
}

static void test_env(void)
{
    CHECK(_putenv("STK_PROBE_VAR=hello") == 0);
    CHECK(getenv("STK_PROBE_VAR") && !strcmp(getenv("STK_PROBE_VAR"), "hello"));
    char b[32];
    CHECK(GetEnvironmentVariableA("STK_PROBE_VAR", b, 32) == 5);
    CHECK(_wgetenv(L"STK_PROBE_VAR") && !wcscmp(_wgetenv(L"stk_probe_var"), L"hello"));
    CHECK(_putenv("STK_PROBE_VAR=") == 0 && getenv("STK_PROBE_VAR") == NULL);
    CHECK(_wgetenv(L"STK_PROBE_VAR") == NULL);
    CHECK(__argc >= 2 && __argv && __argv[1]);
    CHECK(_getpid() > 0);
    CHECK(_sys_nerr >= 43 && !strcmp(_sys_errlist[2], "No such file or directory"));
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: probe <scratch dir>\n");
        return 2;
    }
    test_jmp();
    test_qsort();
    test_scanf();
    test_conv();
    test_vsnw();
    test_thread();
    test_files(argv[1]);
    test_time();
    test_env();
    printf("checks=%d fails=%d\n", checks, fails);
    return fails ? 1 : 0;
}
