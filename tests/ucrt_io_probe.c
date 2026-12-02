/* Regression probe for the UCRT runtime pieces (runtime/ucrt_*.c): wide startup and environment,
 * the wide printf/scanf families, low-level io on top of kernel32 handles, stat, conio, time.
 * Built with MinGW against the UCRT (-mcrtdll=ucrt -municode, __USE_MINGW_ANSI_STDIO=0 so the
 * CRT's own __stdio_common_* entry points are used). Prints "ucrt_io: fails=N" at the end. */
#include <errno.h>
#include <fcntl.h>
#include <direct.h>
#include <io.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <share.h>
#include <sys/locking.h>
#include <sys/stat.h>
#include <time.h>
#include <wchar.h>
#include <process.h>
#include <windows.h>
#include <conio.h>

static int fails, checks;

#define CHECK(c)                                                                                         \
    do {                                                                                                 \
        checks++;                                                                                        \
        if (!(c)) {                                                                                      \
            fails++;                                                                                     \
            printf("FAIL line %d: %s\n", __LINE__, #c);                                                  \
        }                                                                                                \
    } while (0)

static void test_startup(int argc, wchar_t **argv)
{
    CHECK(argc == 4);
    CHECK(argc == 4 && !wcscmp(argv[1], L"one"));
    CHECK(argc == 4 && !wcscmp(argv[2], L"two words"));
    CHECK(argc == 4 && !wcscmp(argv[3], L"\u00e7\u00e3o"));
    /* __wargv agrees with the command line the program can read itself */
    LPWSTR cl = GetCommandLineW();
    CHECK(cl && wcsstr(cl, L"\"two words\"") && wcsstr(cl, L"\u00e7\u00e3o"));
    CHECK(__wargv && __wargv[0] && !wcscmp(__wargv[0], argv[0]) && !wcscmp(__wargv[2], argv[2]));
    CHECK(_get_wide_winmain_command_line() && wcsstr(_get_wide_winmain_command_line(), L"one \"two words\""));
    CHECK(__argc == argc);

    /* wide environment round trip: _wputenv / _wgetenv / GetEnvironmentVariableW / _wenviron */
    CHECK(_wputenv(L"AW_UCRT_PROBE=h\u00e9llo") == 0);
    wchar_t *v = _wgetenv(L"AW_UCRT_PROBE");
    CHECK(v && !wcscmp(v, L"h\u00e9llo"));
    wchar_t buf[64];
    DWORD got = GetEnvironmentVariableW(L"AW_UCRT_PROBE", buf, 64);
    CHECK(got == 5 && !wcscmp(buf, L"h\u00e9llo"));
    int found = 0;
    for (wchar_t **e = _wenviron; e && *e; e++)
        if (!wcscmp(*e, L"AW_UCRT_PROBE=h\u00e9llo"))
            found = 1;
    CHECK(found);
    CHECK(_wputenv_s(L"AW_UCRT_PROBE2", L"x y") == 0);
    CHECK(GetEnvironmentVariableW(L"AW_UCRT_PROBE2", buf, 64) == 3);
    CHECK(_wputenv(L"AW_UCRT_PROBE=") == 0); /* removes */
    CHECK(_wgetenv(L"AW_UCRT_PROBE") == NULL);
    found = 0;
    for (wchar_t **e = _wenviron; e && *e; e++)
        if (!wcsncmp(*e, L"AW_UCRT_PROBE=", 14))
            found = 1;
    CHECK(!found);
    CHECK(getenv("AW_UCRT_PROBE2") && !strcmp(getenv("AW_UCRT_PROBE2"), "x y"));
}

static void test_format(void)
{
    wchar_t b[64];
    int r = swprintf(b, 64, L"%d|%5.2f|%ls|%hs|%c|%x|%lld|%s|%S", 42, 3.14159, L"w\u00e9", "narrow", 'z', 255, 1234567890123LL, L"wide", "nar2");
    if (wcscmp(b, L"42| 3.14|w\u00e9|narrow|z|ff|1234567890123|wide|nar2"))
        for (int k = 0; b[k]; k++)
            printf("%04x ", b[k]);
    CHECK(r == (int)wcslen(b));
    CHECK(!wcscmp(b, L"42| 3.14|w\u00e9|narrow|z|ff|1234567890123|wide|nar2"));
    /* truncation: swprintf reports -1 and still terminates */
    wchar_t s[6];
    r = swprintf(s, 6, L"%ls", L"abcdefgh");
    CHECK(r < 0 && !wcscmp(s, L"abcde"));
    r = swprintf(s, 6, L"%d", 12345);
    CHECK(r == 5 && !wcscmp(s, L"12345"));
    r = _snwprintf(s, 6, L"%d", 1234567); /* legacy: -1, buffer full */
    CHECK(r == -1 && !wcsncmp(s, L"12345", 5));
    r = _snwprintf(s, 6, L"%ls", L"abcde"); /* fits exactly (no terminator) */
    CHECK(r == 5 && !wcsncmp(s, L"abcde", 5));
    CHECK(_scwprintf(L"%d-%d", 10, 20) == 5);
    char nb[16];
    r = sprintf_s(nb, sizeof nb, "%d:%s", 7, "ok");
    CHECK(r == 4 && !strcmp(nb, "7:ok"));
    r = sprintf_s(nb, 4, "%s", "toolong");
    CHECK(r == -1 && nb[0] == 0);
    wchar_t ws[8];
    r = swprintf_s(ws, 8, L"%ls", L"abc");
    CHECK(r == 3 && !wcscmp(ws, L"abc"));
    r = _snprintf_s(nb, sizeof nb, _TRUNCATE, "%s", "0123456789abcdefXYZ");
    CHECK(r == -1 && !strcmp(nb, "0123456789abcde"));
    r = _snwprintf_s(ws, 8, _TRUNCATE, L"%ls", L"0123456789");
    CHECK(r == -1 && !wcscmp(ws, L"0123456"));

    FILE *f = _wfsopen(L"fmt.txt", L"w", _SH_DENYNO);
    CHECK(f != NULL);
    if (f) {
        r = fwprintf(f, L"x=%d s=%ls", 5, L"\u00e9");
        CHECK(r == 7);
        fclose(f);
    }
    char line[64] = "";
    f = fopen("fmt.txt", "r");
    if (f) {
        fgets(line, sizeof line, f);
        fclose(f);
    }
    CHECK(!strcmp(line, "x=5 s=\xc3\xa9"));
}

static void test_scanf(void)
{
    int i = 0, j = 0, n = 0;
    unsigned u = 0, x = 0;
    long l = 0;
    long long ll = 0;
    short h = 0;
    float fl = 0;
    double d = 0;
    char s[32] = "", c = 0, set[16] = "";
    int r = sscanf("  -17 0x1F 99 beef 123456789012 -5 3.5 2.25e2 word Q abc123 rest", "%d %i %u %x %lld %hd %f %lf %31s %c %15[a-c]%n", &i, &j,
                   &u, &x, &ll, &h, &fl, &d, s, &c, set, &n);
    CHECK(r == 11);
    CHECK(i == -17 && j == 31 && u == 99 && x == 0xbeef && ll == 123456789012LL && h == -5);
    CHECK(fl == 3.5f && d == 225.0);
    CHECK(!strcmp(s, "word") && c == 'Q' && !strcmp(set, "abc") && n == 56);
    CHECK(sscanf("12 34", "%ld %*d", &l) == 1 && l == 12);
    CHECK(sscanf("", "%d", &i) == -1);
    CHECK(sscanf("abc", "%d", &i) == 0);
    CHECK(sscanf("7", "%d %d", &i, &j) == 1 && i == 7);
    CHECK(sscanf("key=val;", "%[^=]=%[^;]", s, set) == 2 && !strcmp(s, "key") && !strcmp(set, "val"));
    CHECK(sscanf("12345", "%2d%3d", &i, &j) == 2 && i == 12 && j == 345);
    CHECK(sscanf("100%", "%d%%", &i) == 1 && i == 100);
    CHECK(sscanf("-0.5e-1", "%lf", &d) == 1 && fabs(d + 0.05) < 1e-12);
    CHECK(sscanf("inf", "%lf", &d) == 1 && isinf(d));
    CHECK(sscanf("size_t 1234567890123", "%*s %zu", &(size_t){0}) == 1);
    CHECK(sscanf_s("hello world", "%s", s, (unsigned)sizeof s) == 1 && !strcmp(s, "hello"));
    char small[4];
    CHECK(sscanf_s("toolong", "%s", small, (unsigned)sizeof small) == 0);

    wchar_t ws[16] = L"";
    int wi = 0;
    double wd = 0;
    r = swscanf(L"  42 3.5 \u00e9t\u00e9 end", L"%d %lf %ls %n", &wi, &wd, ws, &n);
    CHECK(r == 3 && wi == 42 && wd == 3.5 && !wcscmp(ws, L"\u00e9t\u00e9"));
    CHECK(swscanf(L"x1y", L"x%dy", &wi) == 1 && wi == 1);
    CHECK(swscanf(L"", L"%d", &wi) == -1);

    FILE *f = fopen("scan.txt", "w");
    if (f) {
        fputs("10 20\nname 3.5\n", f);
        fclose(f);
    }
    f = fopen("scan.txt", "r");
    CHECK(f != NULL);
    if (f) {
        CHECK(fscanf(f, "%d %d", &i, &j) == 2 && i == 10 && j == 20);
        CHECK(fscanf(f, "%s %lf", s, &d) == 2 && !strcmp(s, "name") && d == 3.5);
        CHECK(fscanf(f, "%d", &i) == -1);
        fclose(f);
    }
}

static void test_io(void)
{
    FILE *f = _wfsopen(L"io.bin", L"w+b", _SH_DENYNO);
    CHECK(f != NULL);
    if (!f)
        return;
    fputs("0123456789", f);
    fflush(f);
    int fd = _fileno(f);
    CHECK(fd >= 3);
    CHECK(_commit(fd) == 0);
    CHECK(_lseek(fd, 0, SEEK_END) == 10);
    CHECK(_lseek(fd, 2, SEEK_SET) == 2);

    /* the HANDLE of the fd works with kernel32 */
    intptr_t h = _get_osfhandle(fd);
    CHECK(h != -1 && h != 0);
    CHECK(_get_osfhandle(fd) == h);
    char b[8] = "";
    DWORD got = 0;
    CHECK(SetFilePointer((HANDLE)h, 4, NULL, FILE_BEGIN) == 4);
    CHECK(ReadFile((HANDLE)h, b, 3, &got, NULL) && got == 3 && !memcmp(b, "456", 3));
    CHECK(_lseek(fd, 0, SEEK_CUR) == 7); /* shared file offset */
    CHECK(_get_osfhandle(1) == (intptr_t)GetStdHandle(STD_OUTPUT_HANDLE));
    errno = 0;
    CHECK(_get_osfhandle(999) == -1 && errno == EBADF);

    /* _dup / _dup2 */
    int d1 = _dup(fd);
    CHECK(d1 >= 3 && d1 != fd);
    CHECK(_lseek(d1, 0, SEEK_CUR) == 7);
    int d2 = _dup(fd);
    CHECK(_dup2(fd, d2) == 0);
    CHECK(_lseek(d2, 1, SEEK_SET) == 1 && _lseek(fd, 0, SEEK_CUR) == 1);
    CHECK(_close(d1) == 0 && _close(d2) == 0);

    /* _chsize_s grows and shrinks */
    CHECK(_chsize_s(fd, 100) == 0 && _filelength(fd) == 100);
    CHECK(_chsize_s(fd, 4) == 0 && _filelength(fd) == 4);
    fclose(f);

    /* CreateFile handle -> fd -> _write -> _close closes the handle's file */
    HANDLE ch = CreateFileW(L"osf.bin", GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    CHECK(ch != INVALID_HANDLE_VALUE);
    int ofd = _open_osfhandle((intptr_t)ch, _O_BINARY);
    CHECK(ofd >= 3);
    CHECK(_get_osfhandle(ofd) == (intptr_t)ch);
    CHECK(_write(ofd, "handle!", 7) == 7);
    CHECK(_setmode(ofd, _O_TEXT) == _O_BINARY);
    CHECK(_setmode(ofd, _O_BINARY) == _O_TEXT);
    CHECK(_isatty(ofd) == 0);
    CHECK(_close(ofd) == 0);
    struct _stat64i32 st;
    CHECK(_wstat64i32(L"osf.bin", &st) == 0 && st.st_size == 7 && (st.st_mode & _S_IFREG));
    CHECK(_stat64i32("osf.bin", &st) == 0 && st.st_size == 7);
    int sfd = _wopen(L"osf.bin", _O_RDONLY | _O_BINARY, 0);
    CHECK(sfd >= 3 && _fstat64i32(sfd, &st) == 0 && st.st_size == 7);
    CHECK(_wstat64i32(L"nonexistent.zzz", &st) == -1 && errno == ENOENT);
    _close(sfd);

    int fd2 = -1;
    CHECK(_wsopen_s(&fd2, L"sopen.bin", _O_CREAT | _O_RDWR | _O_BINARY, _SH_DENYNO, _S_IREAD | _S_IWRITE) == 0 && fd2 >= 3);
    CHECK(_write(fd2, "abc", 3) == 3);
    CHECK(_locking(fd2, _LK_NBLCK, 0) == 0);
    _close(fd2);
    CHECK(_access("sopen.bin", 0) == 0 && _access("sopen.bin", 6) == 0);
    CHECK(_chmod("sopen.bin", _S_IREAD) == 0);
    CHECK(_stat64i32("sopen.bin", &st) == 0 && !(st.st_mode & _S_IWRITE));
    CHECK(_chmod("sopen.bin", _S_IREAD | _S_IWRITE) == 0 && _access("sopen.bin", 2) == 0);
    CHECK(_access("missing.zzz", 0) == -1);
    CHECK(_mkdir("subdir_x") == 0 && _wrmdir(L"subdir_x") == 0 && _wrmdir(L"subdir_x") == -1);

    CHECK(_isatty(-1) == 0);
    int fd0 = _open("sopen.bin", _O_RDONLY);
    CHECK(fd0 >= 3 && _isatty(fd0) == 0);
    _close(fd0);

    /* stdio streams over reopened files */
    FILE *g = _wfopen(L"first.txt", L"w");
    CHECK(g != NULL);
    g = _wfreopen(L"reopen.txt", L"w", g);
    CHECK(g != NULL);
    if (g) {
        fputs("reopened", g);
        fclose(g);
    }
    char rb[16] = "";
    g = fopen("reopen.txt", "r");
    if (g) {
        fgets(rb, sizeof rb, g);
        fclose(g);
    }
    CHECK(!strcmp(rb, "reopened"));
}

static void test_conio_time(void)
{
    _putch('x');
    _putwch(L'\u00e9');
    _putch('\n');
    _cprintf("cprintf %d\n", 5);
    CHECK(_ungetch('k') == 'k');
    CHECK(_kbhit());
    CHECK(_getch() == 'k');

    clock_t c0 = clock();
    CHECK(c0 >= 0 && c0 < 600000);
    Sleep(60);
    clock_t c1 = clock();
    CHECK(c1 - c0 >= 40 && c1 - c0 < 2000);

    _tzset();
    long tz = 12345;
    int dl = -1;
    CHECK(_get_timezone(&tz) == 0 && tz == 0); /* TZ=UTC in the test */
    CHECK(_get_daylight(&dl) == 0 && dl == 0);
    CHECK(_timezone == 0 && _daylight == 0);
    CHECK(_tzname[0] && !strcmp(_tzname[0], "UTC"));
    CHECK(_sys_nerr > 20 && _sys_errlist[2] && !strcmp(_sys_errlist[2], "No such file or directory"));
}

static void test_process(wchar_t **argv)
{
    const wchar_t *args[] = {argv[0], L"--child", L"a b", NULL};
    CHECK(_wspawnv(_P_WAIT, argv[0], args) == 42);
    const wchar_t *env[] = {L"AW_CHILD_ENV=yes", NULL};
    CHECK(_wspawnve(_P_WAIT, argv[0], args, env) == 43);
    intptr_t h = _wspawnv(_P_NOWAIT, argv[0], args);
    int st = -1;
    CHECK(h != -1 && _cwait(&st, h, 0) == h && st == 42);
    CHECK(_wspawnv(_P_WAIT, L"Z:\\no\\such\\program", args) == -1 && errno == ENOENT);
    CHECK(_wsystem(L"exit 3") == 3);
    CHECK(_wsystem(NULL) != 0);
}

int wmain(int argc, wchar_t **argv)
{
    if (argc == 3 && !wcscmp(argv[1], L"--child")) /* spawned by test_process */
        return wcscmp(argv[2], L"a b") ? 1 : getenv("AW_CHILD_ENV") ? 43 : 42;
    test_startup(argc, argv);
    test_format();
    test_scanf();
    test_io();
    test_conio_time();
    test_process(argv);
    printf("ucrt_io: checks=%d fails=%d\n", checks, fails);
    return fails ? 1 : 0;
}
