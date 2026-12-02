/* Probe for kernel32 file, time, system-information, locale, string, profile and console APIs:
 * FileTimeToSystemTime, FileTimeToLocalFileTime, GetFileAttributesExA, MoveFileW, CopyFileExW,
 * FindFirstFileExA, GetDiskFreeSpaceExA, GetLogicalDriveStringsA, GetSystemDirectoryW,
 * GetComputerNameExA, MapViewOfFileEx, ReadDirectoryChangesW (synchronous and overlapped),
 * GetLogicalProcessorInformation, GetNumaHighestNodeNumber, GetPhysicallyInstalledSystemMemory,
 * GetUserGeoID, GetGeoInfoA, GetUserPreferredUILanguages, the lstr* family, GetPrivateProfile*,
 * SetConsoleCtrlHandler, FlushConsoleInputBuffer and ReadConsoleInputA.
 *
 * Built without a CRT (-nostdlib -e entry). Settings come from the environment:
 *   T_WORK   work directory (Windows path), T_MODE  "main" (default) or "console"
 *   T_NCPU   logical processors expected (capped at 64), T_MEMKB  MemTotal in KiB
 * Prints "name=ok|FAIL" per check; ends with failures=N. Mode "console" needs a terminal on stdin and
 * is driven by the test script (see k32_files_time.sh). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

void *memset(void *d, int c, size_t n) { unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { unsigned char *p = d; const unsigned char *q = s; while (n--) *p++ = *q++; return d; }
void *memmove(void *d, const void *s, size_t n)
{
    unsigned char *p = d; const unsigned char *q = s;
    if (p < q) while (n--) *p++ = *q++;
    else { p += n; q += n; while (n--) *--p = *--q; }
    return d;
}
int memcmp(const void *a, const void *b, size_t n) { const unsigned char *p = a, *q = b; for (; n; n--, p++, q++) if (*p != *q) return *p - *q; return 0; }

static HANDLE out;
static int fails;

static DWORD slen(const char *s) { DWORD n = 0; while (s[n]) n++; return n; }
static void put(const char *s) { DWORD w; WriteFile(out, s, slen(s), &w, NULL); }
static void putu(unsigned long long v)
{
    char b[24]; int i = 23; b[i] = 0;
    do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v);
    put(b + i);
}
static void check(const char *what, int ok)
{
    put(what);
    if (ok) put("=ok\n");
    else { put("=FAIL\n"); fails++; }
}
static void checkv(const char *what, int ok, unsigned long long got)
{
    put(what);
    if (ok) put("=ok\n");
    else { put("=FAIL (got "); putu(got); put(", error "); putu(GetLastError()); put(")\n"); fails++; }
}
static int seq(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }
static int weq(const WCHAR *a, const WCHAR *b) { while (*a && *a == *b) a++, b++; return *a == *b; }
static int wlen(const WCHAR *s) { int n = 0; while (s[n]) n++; return n; }
static void scopy(char *d, const char *s) { while ((*d++ = *s++)) ; }
static void scat(char *d, const char *s) { scopy(d + slen(d), s); }
static void wide(WCHAR *d, const char *s) { while ((*d++ = (WCHAR)(unsigned char)*s++)) ; }
static void rmdir_a(const char *p) { WCHAR w[MAX_PATH]; wide(w, p); RemoveDirectoryW(w); }

static char work[MAX_PATH];
static void path_in(char *dst, const char *name) { scopy(dst, work); scat(dst, "\\"); scat(dst, name); }

static int write_file(const char *path, const void *data, DWORD n)
{
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD w = 0;
    BOOL ok = n ? WriteFile(h, data, n, &w, NULL) : TRUE;
    CloseHandle(h);
    return ok && w == n;
}

static ULONGLONG ft64(FILETIME f) { return ((ULONGLONG)f.dwHighDateTime << 32) | f.dwLowDateTime; }
static FILETIME mkft(ULONGLONG v) { FILETIME f; f.dwLowDateTime = (DWORD)v; f.dwHighDateTime = (DWORD)(v >> 32); return f; }

/* ---- FILETIME conversion ---- */
static int st_is(const SYSTEMTIME *s, int y, int mo, int dow, int d, int h, int mi, int sec, int ms)
{
    return s->wYear == y && s->wMonth == mo && s->wDayOfWeek == dow && s->wDay == d && s->wHour == h &&
           s->wMinute == mi && s->wSecond == sec && s->wMilliseconds == ms;
}

static void test_time(void)
{
    SYSTEMTIME s;
    FILETIME f = mkft(0);
    check("ft2st_1601", FileTimeToSystemTime(&f, &s) && st_is(&s, 1601, 1, 1, 1, 0, 0, 0, 0));
    f = mkft(116444736000000000ULL);
    check("ft2st_unix_epoch", FileTimeToSystemTime(&f, &s) && st_is(&s, 1970, 1, 4, 1, 0, 0, 0, 0));
    f = mkft(125911584000000000ULL);
    check("ft2st_2000", FileTimeToSystemTime(&f, &s) && st_is(&s, 2000, 1, 6, 1, 0, 0, 0, 0));
    f = mkft(125962560000000000ULL); /* 2000-02-29 (leap day of a leap century) */
    check("ft2st_leap_day", FileTimeToSystemTime(&f, &s) && st_is(&s, 2000, 2, 2, 29, 0, 0, 0, 0));
    f = mkft(126444736000000000ULL + 1234567ULL); /* unix 1e9 s plus 123.4567 ms */
    check("ft2st_1e9", FileTimeToSystemTime(&f, &s) && st_is(&s, 2001, 9, 0, 9, 1, 46, 40, 123));
    f = mkft(0x8000000000000000ULL);
    SetLastError(0);
    check("ft2st_too_big", !FileTimeToSystemTime(&f, &s) && GetLastError() == ERROR_INVALID_PARAMETER);
    /* round trip through SystemTimeToFileTime */
    SYSTEMTIME s2 = {2024, 12, 0, 31, 23, 59, 58, 7};
    FILETIME f2;
    check("ft2st_roundtrip", SystemTimeToFileTime(&s2, &f2) && FileTimeToSystemTime(&f2, &s) &&
                                 st_is(&s, 2024, 12, 2, 31, 23, 59, 58, 7));

    /* local time: the script runs this with TZ=EST5 (UTC-5, no daylight saving) */
    FILETIME utc = mkft(126444736000000000ULL), local, back;
    check("ft2local", FileTimeToLocalFileTime(&utc, &local));
    const char *tz = 0;
    char tzbuf[32];
    DWORD n = GetEnvironmentVariableA("TZ", tzbuf, sizeof tzbuf);
    if (n && n < sizeof tzbuf) tz = tzbuf;
    if (tz && seq(tz, "EST5"))
        checkv("ft2local_offset", ft64(utc) - ft64(local) == 5ULL * 3600 * 10000000ULL, ft64(utc) - ft64(local));
    check("ft2local_roundtrip", LocalFileTimeToFileTime(&local, &back) && ft64(back) == ft64(utc));
    f = mkft(0x8000000000000000ULL);
    check("ft2local_too_big", !FileTimeToLocalFileTime(&f, &local));
}

/* ---- file APIs ---- */
static struct { ULONGLONG total, last; int calls, stream_switch; DWORD src_size; int stop_after; } cp;

static DWORD WINAPI progress(LARGE_INTEGER total, LARGE_INTEGER xferred, LARGE_INTEGER st, LARGE_INTEGER sx,
                             DWORD stream, DWORD reason, HANDLE src, HANDLE dst, LPVOID data)
{
    (void)st; (void)sx; (void)stream; (void)data;
    cp.calls++;
    cp.total = (ULONGLONG)total.QuadPart;
    cp.last = (ULONGLONG)xferred.QuadPart;
    if (reason == CALLBACK_STREAM_SWITCH) {
        cp.stream_switch++;
        cp.src_size = GetFileSize(src, NULL);
        if (GetFileType(dst) != FILE_TYPE_DISK) cp.src_size = 0;
    }
    if (cp.stop_after && cp.calls >= cp.stop_after) return PROGRESS_CANCEL;
    return PROGRESS_CONTINUE;
}

static void test_files(void)
{
    char p1[MAX_PATH], p2[MAX_PATH], p3[MAX_PATH];
    WCHAR w1[MAX_PATH], w2[MAX_PATH];
    CreateDirectoryA(work, NULL);

    /* GetFileAttributesExA */
    path_in(p1, "attr.txt");
    check("write_attr_file", write_file(p1, "hello world", 11));
    WIN32_FILE_ATTRIBUTE_DATA ad;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    memset(&ad, 0, sizeof ad);
    check("getfileattrex_a", GetFileAttributesExA(p1, GetFileExInfoStandard, &ad) && ad.nFileSizeLow == 11 &&
                                 ad.nFileSizeHigh == 0 && !(ad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY));
    {
        LONGLONG d = (LONGLONG)ft64(now) - (LONGLONG)ft64(ad.ftLastWriteTime);
        check("getfileattrex_mtime", d > -600000000LL && d < 600000000LL); /* within a minute */
    }
    memset(&ad, 0, sizeof ad);
    check("getfileattrex_a_dir", GetFileAttributesExA(work, GetFileExInfoStandard, &ad) &&
                                     (ad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY));
    path_in(p2, "missing.txt");
    SetLastError(0);
    check("getfileattrex_a_missing", !GetFileAttributesExA(p2, GetFileExInfoStandard, &ad) &&
                                         GetLastError() == ERROR_FILE_NOT_FOUND);
    SetLastError(0);
    check("getfileattrex_a_badlevel", !GetFileAttributesExA(p1, (GET_FILEEX_INFO_LEVELS)7, &ad) &&
                                          GetLastError() == ERROR_INVALID_PARAMETER);

    /* MoveFileW */
    path_in(p2, "moved.txt");
    wide(w1, p1);
    wide(w2, p2);
    check("movefilew", MoveFileW(w1, w2) && GetFileAttributesA(p1) == INVALID_FILE_ATTRIBUTES &&
                           GetFileAttributesA(p2) != INVALID_FILE_ATTRIBUTES);
    check("write_attr_file2", write_file(p1, "x", 1));
    SetLastError(0);
    check("movefilew_exists", !MoveFileW(w1, w2) && GetLastError() == ERROR_ALREADY_EXISTS);
    DeleteFileA(p1);
    SetLastError(0);
    check("movefilew_missing", !MoveFileW(w1, w2) && GetLastError() == ERROR_FILE_NOT_FOUND);

    /* CopyFileExW: progress, source/destination handles, cancel, fail-if-exists */
    {
        static char big[200000];
        for (DWORD i = 0; i < sizeof big; i++) big[i] = (char)i;
        path_in(p1, "big.bin");
        path_in(p3, "big_copy.bin");
        check("write_big", write_file(p1, big, sizeof big));
        wide(w1, p1);
        wide(w2, p3);
        memset(&cp, 0, sizeof cp);
        BOOL ok = CopyFileExW(w1, w2, progress, NULL, NULL, 0);
        checkv("copyfileex", ok && cp.stream_switch == 1 && cp.total == sizeof big && cp.last == sizeof big &&
                                 cp.calls >= 4 && cp.src_size == sizeof big, cp.calls);
        WIN32_FILE_ATTRIBUTE_DATA a1, a2;
        GetFileAttributesExA(p1, GetFileExInfoStandard, &a1);
        GetFileAttributesExA(p3, GetFileExInfoStandard, &a2);
        check("copyfileex_size_mtime", a2.nFileSizeLow == sizeof big &&
                                           ft64(a1.ftLastWriteTime) == ft64(a2.ftLastWriteTime));
        SetLastError(0);
        check("copyfileex_exists", !CopyFileExW(w1, w2, NULL, NULL, NULL, COPY_FILE_FAIL_IF_EXISTS) &&
                                       GetLastError() == ERROR_FILE_EXISTS);
        check("copyfileex_overwrite", CopyFileExW(w1, w2, NULL, NULL, NULL, 0));
        DeleteFileA(p3);
        memset(&cp, 0, sizeof cp);
        cp.stop_after = 2;
        SetLastError(0);
        check("copyfileex_cancel_routine", !CopyFileExW(w1, w2, progress, NULL, NULL, 0) &&
                                               GetLastError() == ERROR_REQUEST_ABORTED &&
                                               GetFileAttributesA(p3) == INVALID_FILE_ATTRIBUTES);
        BOOL cancel = TRUE;
        SetLastError(0);
        check("copyfileex_cancel_flag", !CopyFileExW(w1, w2, NULL, NULL, &cancel, 0) &&
                                            GetLastError() == ERROR_REQUEST_ABORTED &&
                                            GetFileAttributesA(p3) == INVALID_FILE_ATTRIBUTES);
        SetLastError(0);
        wide(w2, "Z:\\nonexistent_dir_for_test\\x");
        check("copyfileex_bad_dest", !CopyFileExW(w1, w2, NULL, NULL, NULL, 0) && GetLastError() != 0);
        DeleteFileA(p1);
    }

    /* FindFirstFileExA */
    path_in(p1, "ff_one.txt");
    path_in(p2, "ff_two.txt");
    path_in(p3, "ff_skip.dat");
    write_file(p1, "1", 1);
    write_file(p2, "22", 2);
    write_file(p3, "3", 1);
    {
        char pat[MAX_PATH];
        path_in(pat, "ff_*.txt");
        WIN32_FIND_DATAA fd;
        int found = 0, sum = 0;
        HANDLE h = FindFirstFileExA(pat, FindExInfoStandard, &fd, FindExSearchNameMatch, NULL, 0);
        check("findfirstfileexa", h != INVALID_HANDLE_VALUE);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                found++;
                sum += (int)fd.nFileSizeLow;
                if (!(seq(fd.cFileName, "ff_one.txt") || seq(fd.cFileName, "ff_two.txt"))) found += 100;
            } while (FindNextFileA(h, &fd));
            FindClose(h);
        }
        check("findfirstfileexa_results", found == 2 && sum == 3);
        path_in(pat, "ff_nomatch*");
        SetLastError(0);
        h = FindFirstFileExA(pat, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, 0);
        check("findfirstfileexa_none", h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_NOT_FOUND);
        SetLastError(0);
        h = FindFirstFileExA(pat, (FINDEX_INFO_LEVELS)5, &fd, FindExSearchNameMatch, NULL, 0);
        check("findfirstfileexa_badlevel", h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_INVALID_PARAMETER);
    }
    DeleteFileA(p1);
    DeleteFileA(p2);
    DeleteFileA(p3);

    /* disk and drives */
    {
        ULARGE_INTEGER avail, total, freeb;
        check("diskfreeex_a", GetDiskFreeSpaceExA(work, &avail, &total, &freeb) && total.QuadPart > 0 &&
                                  avail.QuadPart <= total.QuadPart && freeb.QuadPart <= total.QuadPart);
        check("diskfreeex_a_null", GetDiskFreeSpaceExA(NULL, &avail, &total, NULL) && total.QuadPart > 0);
        SetLastError(0);
        check("diskfreeex_a_missing", !GetDiskFreeSpaceExA("Z:\\no\\such\\dir", &avail, &total, NULL) &&
                                          GetLastError() != 0);
        char drives[256];
        DWORD n = GetLogicalDriveStringsA(sizeof drives, drives);
        int has_z = 0;
        DWORD total_len = 0;
        for (const char *d = drives; *d; d += 4) {
            if (d[0] == 'Z' && d[1] == ':' && d[2] == '\\') has_z = 1;
            total_len += 4;
        }
        checkv("logicaldrivestrings_a", n == total_len && has_z && drives[n] == 0, n);
        DWORD need = GetLogicalDriveStringsA(2, drives);
        check("logicaldrivestrings_a_small", need == total_len + 1);
    }

    /* system directory, computer name */
    {
        WCHAR sys[64], ws[64];
        wide(ws, "C:\\Windows\\System32");
        UINT n = GetSystemDirectoryW(sys, 64);
        check("systemdirw", n == 19 && weq(sys, ws));
        check("systemdirw_small", GetSystemDirectoryW(sys, 5) == 20 && GetSystemDirectoryW(NULL, 0) == 20);
        char name[256];
        WCHAR wname[256];
        DWORD sz = sizeof name, wsz = 256;
        check("computernameex_a", GetComputerNameExA(ComputerNameDnsHostname, name, &sz) && sz == slen(name) && sz > 0);
        check("computernameex_matches_w", GetComputerNameExW(ComputerNameDnsHostname, wname, &wsz) &&
                                              wsz == sz && wlen(wname) == (int)sz);
        sz = 1;
        SetLastError(0);
        BOOL ok = GetComputerNameExA(ComputerNameDnsHostname, name, &sz);
        check("computernameex_a_small", !ok && GetLastError() == ERROR_MORE_DATA && sz == wsz + 1);
        sz = sizeof name;
        check("computernameex_a_netbios", GetComputerNameExA(ComputerNameNetBIOS, name, &sz) && sz > 0 && sz <= 15);
        SetLastError(0);
        check("computernameex_a_badtype", !GetComputerNameExA((COMPUTER_NAME_FORMAT)99, name, &sz) &&
                                              GetLastError() == ERROR_INVALID_PARAMETER);
    }
}

/* ---- MapViewOfFileEx ---- */
static void test_mapviewex(void)
{
    HANDLE m = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 0x20000, NULL);
    check("mapex_create_mapping", m != NULL);
    if (!m) return;
    /* find a free 64 KiB-aligned range by reserving and releasing one */
    char *r = VirtualAlloc(NULL, 0x400000, MEM_RESERVE, PAGE_NOACCESS);
    check("mapex_reserve", r != NULL);
    if (!r) return;
    char *want = (char *)(((ULONG_PTR)r + 0x1FFFF) & ~(ULONG_PTR)0xFFFF) + 0x10000;
    VirtualFree(r, 0, MEM_RELEASE);
    char *v = MapViewOfFileEx(m, FILE_MAP_ALL_ACCESS, 0, 0, 0x20000, want);
    checkv("mapex_at_base", v == want, (unsigned long long)(ULONG_PTR)v);
    if (v == want) {
        v[0] = 'A';
        v[0x1FFFF] = 'Z';
        char *v2 = MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0x20000);
        check("mapex_shared_view", v2 && v2 != v && v2[0] == 'A' && v2[0x1FFFF] == 'Z');
        if (v2) UnmapViewOfFile(v2);
        SetLastError(0);
        char *dup = MapViewOfFileEx(m, FILE_MAP_ALL_ACCESS, 0, 0, 0x10000, want + 0x10000);
        check("mapex_taken", dup == NULL && GetLastError() == ERROR_INVALID_ADDRESS);
        check("mapex_unmap", UnmapViewOfFile(v));
        char *again = MapViewOfFileEx(m, FILE_MAP_READ, 0, 0, 0x10000, want);
        check("mapex_remap", again == want && again[0] == 'A');
        if (again) UnmapViewOfFile(again);
    }
    SetLastError(0);
    char *bad = MapViewOfFileEx(m, FILE_MAP_READ, 0, 0, 0x10000, want + 0x1000);
    check("mapex_unaligned", bad == NULL && GetLastError() == ERROR_MAPPED_ALIGNMENT);
    if (bad) UnmapViewOfFile(bad);
    char *any = MapViewOfFileEx(m, FILE_MAP_READ, 0, 0, 0x10000, NULL);
    check("mapex_null_base", any != NULL);
    if (any) UnmapViewOfFile(any);
    CloseHandle(m);
}

/* ---- ReadDirectoryChangesW ---- */
static DWORD WINAPI make_file_later(LPVOID p)
{
    Sleep(200);
    write_file((const char *)p, "x", 1);
    return 0;
}

static int note_is(const FILE_NOTIFY_INFORMATION *n, DWORD action, const char *name)
{
    if (n->Action != action) return 0;
    int len = (int)(n->FileNameLength / 2);
    if (len != (int)slen(name)) return 0;
    for (int i = 0; i < len; i++)
        if (n->FileName[i] != (WCHAR)(unsigned char)name[i]) return 0;
    return 1;
}

static const FILE_NOTIFY_INFORMATION *note_next(const FILE_NOTIFY_INFORMATION *n)
{
    return n->NextEntryOffset ? (const FILE_NOTIFY_INFORMATION *)((const char *)n + n->NextEntryOffset) : NULL;
}

/* finds an entry with the action and name anywhere in the buffer */
static int notes_have(const void *buf, DWORD action, const char *name)
{
    for (const FILE_NOTIFY_INFORMATION *n = buf; n; n = note_next(n))
        if (note_is(n, action, name)) return 1;
    return 0;
}

static HANDLE open_dir(const char *path)
{
    return CreateFileA(path, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                       OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, NULL);
}

static void test_dirwatch(void)
{
    char wdir[MAX_PATH], f1[MAX_PATH], f2[MAX_PATH], f3[MAX_PATH], sub[MAX_PATH], subf[MAX_PATH];
    path_in(wdir, "watched");
    CreateDirectoryA(wdir, NULL);
    scopy(f1, wdir); scat(f1, "\\a.txt");
    scopy(f2, wdir); scat(f2, "\\b.txt");
    scopy(f3, wdir); scat(f3, "\\c.txt");
    scopy(sub, wdir); scat(sub, "\\sub");
    scopy(subf, sub); scat(subf, "\\deep.txt");
    DeleteFileA(f1); DeleteFileA(f2); DeleteFileA(f3); DeleteFileA(subf); rmdir_a(sub);

    HANDLE d = open_dir(wdir);
    check("rdcw_open_dir", d != INVALID_HANDLE_VALUE);
    if (d == INVALID_HANDLE_VALUE) return;
    static DWORD buf[1024];
    DWORD got = 0;

    /* argument checks */
    SetLastError(0);
    check("rdcw_bad_filter", !ReadDirectoryChangesW(d, buf, sizeof buf, FALSE, 0, &got, NULL, NULL) &&
                                 GetLastError() == ERROR_INVALID_PARAMETER);
    {
        OVERLAPPED ov0;
        memset(&ov0, 0, sizeof ov0);
        SetLastError(0);
        check("rdcw_completion_routine_unsupported",
              !ReadDirectoryChangesW(d, buf, sizeof buf, FALSE, FILE_NOTIFY_CHANGE_FILE_NAME, &got, &ov0,
                                     (LPOVERLAPPED_COMPLETION_ROUTINE)(ULONG_PTR)1) &&
                  GetLastError() == ERROR_NOT_SUPPORTED);
    }
    HANDLE fh = CreateFileA(f1, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    SetLastError(0);
    check("rdcw_file_handle", !ReadDirectoryChangesW(fh, buf, sizeof buf, FALSE, FILE_NOTIFY_CHANGE_FILE_NAME, &got,
                                                     NULL, NULL) && GetLastError() == ERROR_INVALID_HANDLE);
    CloseHandle(fh);
    DeleteFileA(f1);

    /* synchronous: blocks until another thread creates a file */
    {
        HANDLE t = CreateThread(NULL, 0, make_file_later, f1, 0, NULL);
        BOOL ok = ReadDirectoryChangesW(d, buf, sizeof buf, FALSE,
                                        FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE, &got, NULL, NULL);
        WaitForSingleObject(t, 5000);
        CloseHandle(t);
        checkv("rdcw_sync_added", ok && got >= 12 && notes_have(buf, FILE_ACTION_ADDED, "a.txt"), got);
    }

    /* overlapped: pending, then completed by a change made after the call */
    {
        OVERLAPPED ov;
        memset(&ov, 0, sizeof ov);
        ov.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
        BOOL ok = ReadDirectoryChangesW(d, buf, sizeof buf, FALSE, FILE_NOTIFY_CHANGE_FILE_NAME, &got, &ov, NULL);
        check("rdcw_ov_issued", ok);
        check("rdcw_ov_pending", !HasOverlappedIoCompleted(&ov));
        SetLastError(0);
        check("rdcw_ov_incomplete", !GetOverlappedResult(d, &ov, &got, FALSE) && GetLastError() == ERROR_IO_INCOMPLETE);
        SetLastError(0);
        check("rdcw_second_request_refused", !ReadDirectoryChangesW(d, buf, sizeof buf, FALSE,
                                                                    FILE_NOTIFY_CHANGE_FILE_NAME, &got, &ov, NULL));
        write_file(f2, "yy", 2);
        check("rdcw_ov_event", WaitForSingleObject(ov.hEvent, 5000) == WAIT_OBJECT_0);
        DWORD n = 0;
        check("rdcw_ov_result", GetOverlappedResult(d, &ov, &n, TRUE) && n >= 12 &&
                                    notes_have(buf, FILE_ACTION_ADDED, "b.txt"));

        /* a rename inside the directory is reported as an old/new pair */
        ResetEvent(ov.hEvent);
        memset(buf, 0, sizeof buf);
        ok = ReadDirectoryChangesW(d, buf, sizeof buf, FALSE, FILE_NOTIFY_CHANGE_FILE_NAME, &got, &ov, NULL);
        WCHAR wf2[MAX_PATH], wf3[MAX_PATH];
        wide(wf2, f2); wide(wf3, f3);
        MoveFileW(wf2, wf3);
        check("rdcw_rename_event", ok && WaitForSingleObject(ov.hEvent, 5000) == WAIT_OBJECT_0);
        n = 0;
        GetOverlappedResult(d, &ov, &n, TRUE);
        const FILE_NOTIFY_INFORMATION *e0 = (const FILE_NOTIFY_INFORMATION *)buf, *e1 = note_next(e0);
        check("rdcw_rename_pair", n >= 24 && note_is(e0, FILE_ACTION_RENAMED_OLD_NAME, "b.txt") && e1 &&
                                      note_is(e1, FILE_ACTION_RENAMED_NEW_NAME, "c.txt"));

        /* a delete, while no request is outstanding: the change is queued and the next call returns it */
        DeleteFileA(f3);
        Sleep(100);
        ResetEvent(ov.hEvent);
        memset(buf, 0, sizeof buf);
        ok = ReadDirectoryChangesW(d, buf, sizeof buf, FALSE, FILE_NOTIFY_CHANGE_FILE_NAME, &got, &ov, NULL);
        check("rdcw_queued_delete", ok && WaitForSingleObject(ov.hEvent, 5000) == WAIT_OBJECT_0 &&
                                        notes_have(buf, FILE_ACTION_REMOVED, "c.txt"));

        /* CancelIoEx aborts the pending request (ERROR_OPERATION_ABORTED); the handle stays usable */
        ResetEvent(ov.hEvent);
        ok = ReadDirectoryChangesW(d, buf, sizeof buf, FALSE, FILE_NOTIFY_CHANGE_FILE_NAME, &got, &ov, NULL);
        check("rdcw_cancel", ok && CancelIoEx(d, &ov) && WaitForSingleObject(ov.hEvent, 5000) == WAIT_OBJECT_0);
        SetLastError(0);
        check("rdcw_cancel_result", !GetOverlappedResult(d, &ov, &n, TRUE) && GetLastError() == ERROR_OPERATION_ABORTED);
        SetLastError(0);
        check("rdcw_cancel_none", !CancelIoEx(d, NULL) && GetLastError() == ERROR_NOT_FOUND);

        /* a buffer that cannot hold the change: success with zero bytes */
        ResetEvent(ov.hEvent);
        ok = ReadDirectoryChangesW(d, buf, 8, FALSE, FILE_NOTIFY_CHANGE_FILE_NAME, &got, &ov, NULL);
        write_file(f2, "z", 1);
        check("rdcw_overflow_event", ok && WaitForSingleObject(ov.hEvent, 5000) == WAIT_OBJECT_0);
        n = 99;
        check("rdcw_overflow_zero", GetOverlappedResult(d, &ov, &n, TRUE) && n == 0);
        Sleep(100);
        DeleteFileA(f2);
        Sleep(100);
        ResetEvent(ov.hEvent); /* consume the delete so it is not mistaken for the next change */
        ReadDirectoryChangesW(d, buf, sizeof buf, FALSE, FILE_NOTIFY_CHANGE_FILE_NAME, &got, &ov, NULL);
        check("rdcw_consume_delete", WaitForSingleObject(ov.hEvent, 5000) == WAIT_OBJECT_0 &&
                                         GetOverlappedResult(d, &ov, &n, TRUE) && notes_have(buf, FILE_ACTION_REMOVED, "b.txt"));

        /* subtree watch: a file below a new directory is reported with its relative path */
        {
            Sleep(100);
            ResetEvent(ov.hEvent);
            ok = ReadDirectoryChangesW(d, buf, sizeof buf, TRUE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME, &got, &ov, NULL);
            CreateDirectoryA(sub, NULL);
            check("rdcw_subtree_dir", ok && WaitForSingleObject(ov.hEvent, 5000) == WAIT_OBJECT_0);
            n = 0;
            GetOverlappedResult(d, &ov, &n, TRUE);
            check("rdcw_subtree_dir_added", notes_have(buf, FILE_ACTION_ADDED, "sub"));
            ResetEvent(ov.hEvent);
            ok = ReadDirectoryChangesW(d, buf, sizeof buf, TRUE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME, &got, &ov, NULL);
            write_file(subf, "q", 1);
            check("rdcw_subtree_file", ok && WaitForSingleObject(ov.hEvent, 5000) == WAIT_OBJECT_0);
            n = 0;
            GetOverlappedResult(d, &ov, &n, TRUE);
            check("rdcw_subtree_file_added", notes_have(buf, FILE_ACTION_ADDED, "sub\\deep.txt"));
        }

        /* closing the handle with a request outstanding completes it as cancelled */
        ResetEvent(ov.hEvent);
        ok = ReadDirectoryChangesW(d, buf, sizeof buf, TRUE, FILE_NOTIFY_CHANGE_FILE_NAME, &got, &ov, NULL);
        check("rdcw_pending_before_close", ok && !HasOverlappedIoCompleted(&ov));
        CloseHandle(d);
        check("rdcw_close_completes", WaitForSingleObject(ov.hEvent, 5000) == WAIT_OBJECT_0 &&
                                          HasOverlappedIoCompleted(&ov));
        CloseHandle(ov.hEvent);
    }
    DeleteFileA(subf);
    rmdir_a(sub);
}

/* ---- processor topology, NUMA, installed memory ---- */
static int popcount(ULONG_PTR m) { int n = 0; while (m) { n += (int)(m & 1); m >>= 1; } return n; }

static void test_hw(void)
{
    char env[32];
    int ncpu = 0;
    ULONGLONG memkb = 0;
    if (GetEnvironmentVariableA("T_NCPU", env, sizeof env)) for (char *p = env; *p >= '0' && *p <= '9'; p++) ncpu = ncpu * 10 + (*p - '0');
    if (GetEnvironmentVariableA("T_MEMKB", env, sizeof env)) for (char *p = env; *p >= '0' && *p <= '9'; p++) memkb = memkb * 10 + (ULONGLONG)(*p - '0');

    DWORD len = 0;
    SetLastError(0);
    BOOL ok = GetLogicalProcessorInformation(NULL, &len);
    check("lpi_size_query", !ok && GetLastError() == ERROR_INSUFFICIENT_BUFFER && len > 0 &&
                                len % sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION) == 0);
    static SYSTEM_LOGICAL_PROCESSOR_INFORMATION info[1024];
    DWORD cap = sizeof info;
    DWORD n = cap;
    check("lpi_fetch", GetLogicalProcessorInformation(info, &n) && n == len);
    int count = (int)(n / sizeof info[0]);
    int cores = 0, pkgs = 0, numa = 0, caches = 0, smt_ok = 1, cache_ok = 1;
    ULONG_PTR core_union = 0, pkg_union = 0, numa_union = 0;
    DWORD max_node = 0;
    for (int i = 0; i < count; i++) {
        switch (info[i].Relationship) {
        case RelationProcessorCore:
            cores++;
            core_union |= info[i].ProcessorMask;
            if ((info[i].ProcessorCore.Flags == LTP_PC_SMT) != (popcount(info[i].ProcessorMask) > 1)) smt_ok = 0;
            break;
        case RelationProcessorPackage:
            pkgs++;
            pkg_union |= info[i].ProcessorMask;
            break;
        case RelationNumaNode:
            numa++;
            numa_union |= info[i].ProcessorMask;
            if (info[i].NumaNode.NodeNumber > max_node) max_node = info[i].NumaNode.NodeNumber;
            break;
        case RelationCache:
            caches++;
            if (info[i].Cache.Level < 1 || info[i].Cache.Level > 4 || info[i].Cache.Size == 0 ||
                info[i].Cache.LineSize == 0 || info[i].Cache.Type > CacheTrace)
                cache_ok = 0;
            break;
        default:
            break;
        }
    }
    check("lpi_has_core_package_numa", cores >= 1 && pkgs >= 1 && numa >= 1);
    check("lpi_smt_flags", smt_ok);
    if (caches) check("lpi_caches_valid", cache_ok);
    checkv("lpi_core_union_matches_cpus", ncpu <= 0 || popcount(core_union) == (ncpu > 64 ? 64 : ncpu), (unsigned)popcount(core_union));
    check("lpi_package_covers_cores", (core_union & ~pkg_union) == 0 && (pkg_union & ~core_union) == 0);
    check("lpi_numa_covers_cores", (core_union & ~numa_union) == 0);
    for (int i = 0; i < count; i++)
        if (info[i].Relationship == RelationCache && (info[i].ProcessorMask & ~pkg_union)) cache_ok = 0;
    check("lpi_cache_masks_inside_packages", cache_ok);
    n = 16;
    SetLastError(0);
    check("lpi_small_buffer", !GetLogicalProcessorInformation(info, &n) && GetLastError() == ERROR_INSUFFICIENT_BUFFER && n == len);

    ULONG hi = 99;
    check("numa_highest", GetNumaHighestNodeNumber(&hi) && hi == max_node);
    SetLastError(0);
    check("numa_highest_null", !GetNumaHighestNodeNumber(NULL) && GetLastError() == ERROR_INVALID_PARAMETER);

    ULONGLONG kb = 0;
    check("installed_memory", GetPhysicallyInstalledSystemMemory(&kb) && kb > 0);
    checkv("installed_memory_vs_meminfo", memkb == 0 || (kb >= memkb && kb < memkb + 1024), kb);
}

/* ---- geo and UI languages ---- */
static void test_geo(void)
{
    check("usergeoid_nation", GetUserGeoID(GEOCLASS_NATION) == 244);
    char b[32];
    check("geoinfo_iso2", GetGeoInfoA(244, GEO_ISO2, b, sizeof b, 0) == 3 && seq(b, "US"));
    check("geoinfo_iso3", GetGeoInfoA(244, GEO_ISO3, b, sizeof b, 0) == 4 && seq(b, "USA"));
    check("geoinfo_nation", GetGeoInfoA(244, GEO_NATION, b, sizeof b, 0) == 4 && seq(b, "244"));
    check("geoinfo_name", GetGeoInfoA(244, GEO_FRIENDLYNAME, b, sizeof b, 0) > 0 && seq(b, "United States"));
    check("geoinfo_other_country", GetGeoInfoA(94, GEO_ISO2, b, sizeof b, 0) == 3 && seq(b, "DE"));
    check("geoinfo_size_query", GetGeoInfoA(244, GEO_ISO3, NULL, 0, 0) == 4);
    SetLastError(0);
    check("geoinfo_small", GetGeoInfoA(244, GEO_ISO3, b, 2, 0) == 0 && GetLastError() == ERROR_INSUFFICIENT_BUFFER);
    SetLastError(0);
    check("geoinfo_bad_geo", GetGeoInfoA(1, GEO_ISO2, b, sizeof b, 0) == 0 && GetLastError() == ERROR_INVALID_PARAMETER);

    ULONG num = 0, cch = 0;
    WCHAR l[32], want[8];
    check("uilang_size", GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &num, NULL, &cch) && num == 1 && cch == 7);
    cch = 32;
    wide(want, "en-US");
    check("uilang_name", GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &num, l, &cch) && num == 1 && cch == 7 &&
                             weq(l, want) && l[5] == 0 && l[6] == 0);
    cch = 32;
    wide(want, "0409");
    check("uilang_id", GetUserPreferredUILanguages(MUI_LANGUAGE_ID, &num, l, &cch) && cch == 6 && weq(l, want));
    cch = 3;
    SetLastError(0);
    check("uilang_small", !GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &num, l, &cch) &&
                              GetLastError() == ERROR_INSUFFICIENT_BUFFER && cch == 7);
    cch = 32;
    SetLastError(0);
    check("uilang_bad_flags", !GetUserPreferredUILanguages(MUI_LANGUAGE_NAME | MUI_LANGUAGE_ID, &num, l, &cch) &&
                                  GetLastError() == ERROR_INVALID_PARAMETER);
}

/* ---- lstr family ---- */
static void test_lstr(void)
{
    check("lstrlena", lstrlenA("hello") == 5 && lstrlenA("") == 0 && lstrlenA(NULL) == 0);
    WCHAR a[32], b[32], c[32];
    wide(a, "hello");
    check("lstrlenw", lstrlenW(a) == 5 && lstrlenW(NULL) == 0);
    char buf[32];
    scopy(buf, "foo");
    check("lstrcata", lstrcatA(buf, "bar") == buf && seq(buf, "foobar") && lstrcatA(NULL, "x") == NULL);
    wide(b, "foo");
    wide(c, "bar");
    check("lstrcatw", lstrcatW(b, c) == b && lstrlenW(b) == 6);
    wide(c, "foobar");
    check("lstrcatw_value", weq(b, c));
    WCHAR d[32];
    check("lstrcpyw", lstrcpyW(d, c) == d && weq(d, c) && lstrcpyW(NULL, c) == NULL && lstrcpyW(d, NULL) == NULL);
    check("lstrcmpa", lstrcmpA("a", "b") < 0 && lstrcmpA("b", "a") > 0 && lstrcmpA("same", "same") == 0 &&
                          lstrcmpA("ab", "abc") < 0 && lstrcmpA("ABC", "abc") != 0);
    check("lstrcmpa_null", lstrcmpA(NULL, NULL) == 0 && lstrcmpA(NULL, "x") < 0 && lstrcmpA("x", NULL) > 0);
    check("lstrcmpia", lstrcmpiA("ABC", "abc") == 0 && lstrcmpiA("abc", "abd") < 0 && lstrcmpiA("b", "A") > 0);
    WCHAR x[8], y[8], z[8];
    wide(x, "Hello"); wide(y, "hELLO"); wide(z, "World");
    check("lstrcmpw", lstrcmpW(x, x) == 0 && lstrcmpW(x, z) < 0 && lstrcmpW(z, x) > 0 && lstrcmpW(x, y) != 0);
    check("lstrcmpiw", lstrcmpiW(x, y) == 0 && lstrcmpiW(x, z) < 0 && lstrcmpiW(NULL, NULL) == 0);
}

/* ---- INI files ---- */
static void test_profile(void)
{
    static const char ini[] =
        "; a comment\r\n"
        "[Video]\r\n"
        "Width = 1920\r\n"
        "Title=\"Quoted Name\"\r\n"
        "Single='abc'\r\n"
        "Empty=\r\n"
        "  Spaced Key  =   spaced value   \r\n"
        ";Hidden=1\r\n"
        "[audio]\r\n"
        "Volume=-5\r\n"
        "Mixed=12abc\r\n"
        "[Video]\r\n"
        "Width=640\r\n";
    char path[MAX_PATH], out[64];
    path_in(path, "settings.ini");
    check("ini_write", write_file(path, ini, sizeof ini - 1));

    DWORD n = GetPrivateProfileStringA("Video", "width", "def", out, sizeof out, path);
    check("ini_value_case_insensitive_first_section", n == 4 && seq(out, "1920"));
    n = GetPrivateProfileStringA("VIDEO", "Title", "def", out, sizeof out, path);
    check("ini_double_quotes_stripped", n == 11 && seq(out, "Quoted Name"));
    n = GetPrivateProfileStringA("Video", "Single", "def", out, sizeof out, path);
    check("ini_single_quotes_stripped", n == 3 && seq(out, "abc"));
    n = GetPrivateProfileStringA("Video", "Empty", "def", out, sizeof out, path);
    check("ini_empty_value_is_not_default", n == 0 && out[0] == 0);
    n = GetPrivateProfileStringA("Video", "Spaced Key", "def", out, sizeof out, path);
    check("ini_trimmed_key_and_value", n == 12 && seq(out, "spaced value"));
    n = GetPrivateProfileStringA("Video", "Hidden", "def", out, sizeof out, path);
    check("ini_comment_ignored", n == 3 && seq(out, "def"));
    n = GetPrivateProfileStringA("Video", "Missing", "fallback", out, sizeof out, path);
    check("ini_default_missing_key", n == 8 && seq(out, "fallback"));
    n = GetPrivateProfileStringA("Nope", "Width", "fallback", out, sizeof out, path);
    check("ini_default_missing_section", n == 8 && seq(out, "fallback"));
    n = GetPrivateProfileStringA("Video", "Width", "fallback", out, sizeof out, "Z:\\no\\such\\file.ini");
    check("ini_default_missing_file", n == 8 && seq(out, "fallback"));
    n = GetPrivateProfileStringA("Video", "Missing", NULL, out, sizeof out, path);
    check("ini_null_default", n == 0 && out[0] == 0);
    n = GetPrivateProfileStringA("Video", "Width", "def", out, 4, path);
    check("ini_truncated", n == 3 && seq(out, "192"));
    n = GetPrivateProfileStringA("Video", "Width", "def", out, 0, path);
    check("ini_zero_size", n == 0);

    /* name lists */
    n = GetPrivateProfileStringA(NULL, NULL, NULL, out, sizeof out, path);
    check("ini_section_names", n >= 12 && !memcmp(out, "Video\0audio\0", 12) && out[n] == 0);
    static const char keys[] = "Width\0Title\0Single\0Empty\0Spaced Key\0";
    n = GetPrivateProfileStringA("Video", NULL, NULL, out, sizeof out, path);
    checkv("ini_key_names", n == sizeof keys - 1 && !memcmp(out, keys, sizeof keys) && out[n] == 0, n);
    n = GetPrivateProfileStringA("Video", NULL, NULL, out, 8, path);
    check("ini_key_names_truncated", n == 6 && !memcmp(out, "Width\0", 6) && out[6] == 0 && out[7] == 0);
    n = GetPrivateProfileStringA("Nope", NULL, NULL, out, sizeof out, path);
    check("ini_key_names_missing_section", n == 0 && out[0] == 0 && out[1] == 0);

    /* integers */
    check("ini_int_negative", GetPrivateProfileIntA("audio", "Volume", 7, path) == (UINT)-5);
    check("ini_int_prefix", GetPrivateProfileIntA("audio", "Mixed", 7, path) == 12);
    check("ini_int_missing", GetPrivateProfileIntA("audio", "Nope", 7, path) == 7);
    check("ini_int_empty_is_default", GetPrivateProfileIntA("Video", "Empty", 9, path) == 9);
    check("ini_int_width", GetPrivateProfileIntA("Video", "Width", 0, path) == 1920);

    /* wide forms */
    WCHAR wpath[MAX_PATH], ws[16], wk[16], wd[16], wout[64], want[32];
    wide(wpath, path);
    wide(ws, "Video"); wide(wk, "Title"); wide(wd, "def");
    n = GetPrivateProfileStringW(ws, wk, wd, wout, 64, wpath);
    wide(want, "Quoted Name");
    check("ini_w_value", n == 11 && weq(wout, want));
    wide(wk, "Missing");
    n = GetPrivateProfileStringW(ws, wk, wd, wout, 64, wpath);
    check("ini_w_default", n == 3 && wout[0] == 'd' && wout[2] == 'f');
    n = GetPrivateProfileStringW(ws, NULL, NULL, wout, 64, wpath);
    check("ini_w_key_names", n == sizeof keys - 1 && wout[0] == 'W' && wout[5] == 0 && wout[6] == 'T');
    wide(ws, "audio"); wide(wk, "Volume");
    check("ini_w_int", GetPrivateProfileIntW(ws, wk, 0, wpath) == (UINT)-5);

    /* UTF-16 file with a byte-order mark */
    {
        static const WCHAR u16[] = {0xFEFF, '[', 'U', ']', '\r', '\n', 'K', '=', 0xE9, '\r', '\n', 0};
        char p16[MAX_PATH];
        path_in(p16, "utf16.ini");
        write_file(p16, u16, sizeof u16 - sizeof(WCHAR));
        wide(wpath, p16);
        WCHAR wu[4], wkk[4];
        wide(wu, "U"); wide(wkk, "K");
        n = GetPrivateProfileStringW(wu, wkk, wd, wout, 64, wpath);
        check("ini_utf16_file", n == 1 && wout[0] == 0xE9);
    }

    /* a bare file name is looked up in the Windows directory (the script put bare.ini there) */
    check("ini_bare_name_in_windows_dir", GetPrivateProfileIntA("s", "k", 0, "bare.ini") == 42);
}

/* ---- console control events ---- */
static volatile LONG ev_calls[4];
static volatile LONG ev_last_type;
static volatile LONG order_log[8];
static volatile LONG order_n;

static BOOL WINAPI ctrl_one(DWORD t)
{
    order_log[order_n & 7] = 1;
    InterlockedIncrement(&order_n);
    ev_last_type = (LONG)t;
    InterlockedIncrement(&ev_calls[0]);
    return TRUE;
}

static BOOL WINAPI ctrl_two(DWORD t)
{
    (void)t;
    order_log[order_n & 7] = 2;
    InterlockedIncrement(&order_n);
    InterlockedIncrement(&ev_calls[1]);
    return FALSE; /* pass it on */
}

static int wait_calls(volatile LONG *p, LONG want, int ms)
{
    for (int i = 0; i < ms / 10; i++) {
        if (*p >= want) return 1;
        Sleep(10);
    }
    return *p >= want;
}

static void test_ctrl(void)
{
    SetLastError(0);
    check("ctrl_remove_unknown", !SetConsoleCtrlHandler(ctrl_one, FALSE) && GetLastError() == ERROR_INVALID_PARAMETER);
    check("ctrl_add_one", SetConsoleCtrlHandler(ctrl_one, TRUE));
    DWORD pid = GetCurrentProcessId();
    check("ctrl_generate_c", GenerateConsoleCtrlEvent(CTRL_C_EVENT, pid));
    check("ctrl_c_delivered", wait_calls(&ev_calls[0], 1, 3000) && ev_last_type == CTRL_C_EVENT);
    check("ctrl_break_delivered", GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, pid) && wait_calls(&ev_calls[0], 2, 3000) &&
                                      ev_last_type == CTRL_BREAK_EVENT);

    /* newest first; a handler that returns FALSE passes the event to the older one */
    check("ctrl_add_two", SetConsoleCtrlHandler(ctrl_two, TRUE));
    order_n = 0;
    GenerateConsoleCtrlEvent(CTRL_C_EVENT, pid);
    check("ctrl_order", wait_calls(&ev_calls[0], 3, 3000) && order_n == 2 && order_log[0] == 2 && order_log[1] == 1);
    check("ctrl_remove_two", SetConsoleCtrlHandler(ctrl_two, FALSE));
    order_n = 0;
    GenerateConsoleCtrlEvent(CTRL_C_EVENT, pid);
    check("ctrl_after_remove", wait_calls(&ev_calls[0], 4, 3000) && order_n == 1 && order_log[0] == 1 && ev_calls[1] == 1);

    /* a NULL handler with Add makes the process ignore CTRL+C */
    check("ctrl_ignore_on", SetConsoleCtrlHandler(NULL, TRUE));
    GenerateConsoleCtrlEvent(CTRL_C_EVENT, pid);
    Sleep(300);
    check("ctrl_ignored", ev_calls[0] == 4);
    GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, pid); /* break is not ignored */
    check("ctrl_break_not_ignored", wait_calls(&ev_calls[0], 5, 3000));
    check("ctrl_ignore_off", SetConsoleCtrlHandler(NULL, FALSE));
    GenerateConsoleCtrlEvent(CTRL_C_EVENT, pid);
    check("ctrl_c_again", wait_calls(&ev_calls[0], 6, 3000));
    check("ctrl_remove_one", SetConsoleCtrlHandler(ctrl_one, FALSE));
}

/* ---- console input ---- */
static void test_console_absent(void)
{
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    INPUT_RECORD rec[4];
    DWORD n = 77;
    SetLastError(0);
    check("readconsoleinput_not_console", !ReadConsoleInputA(in, rec, 4, &n) && n == 0 &&
                                              GetLastError() == ERROR_INVALID_HANDLE);
    SetLastError(0);
    check("flushconsole_not_console", !FlushConsoleInputBuffer(in) && GetLastError() == ERROR_INVALID_HANDLE);
    SetLastError(0);
    check("flushconsole_bad_handle", !FlushConsoleInputBuffer((HANDLE)0x7ff0) && GetLastError() == ERROR_INVALID_HANDLE);
}

static int read_events(HANDLE in, INPUT_RECORD *rec, int want)
{
    int got = 0;
    while (got < want) {
        DWORD n = 0;
        if (!ReadConsoleInputA(in, rec + got, (DWORD)(want - got), &n) || n == 0) return got;
        got += (int)n;
    }
    return got;
}

static int key_is(const INPUT_RECORD *r, int down, char ch, WORD vk)
{
    return r->EventType == KEY_EVENT && r->Event.KeyEvent.bKeyDown == (BOOL)down &&
           r->Event.KeyEvent.uChar.AsciiChar == ch && r->Event.KeyEvent.wVirtualKeyCode == vk;
}

static void test_console(void)
{
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    INPUT_RECORD rec[16];
    put("console=start\n");
    int got = read_events(in, rec, 6);
    check("console_read_xy", got == 6 && key_is(&rec[0], 1, 'x', 'X') && key_is(&rec[1], 0, 'x', 'X') &&
                                 key_is(&rec[2], 1, 'y', 'Y') && key_is(&rec[3], 0, 'y', 'Y') &&
                                 key_is(&rec[4], 1, '\r', VK_RETURN) && key_is(&rec[5], 0, '\r', VK_RETURN));
    DWORD n = 0;
    /* one event at a time: the key-up of a key is delivered by the next call */
    put("console=one_at_a_time\n");
    int ok = ReadConsoleInputA(in, rec, 1, &n) && n == 1 && key_is(&rec[0], 1, 'm', 'M');
    ok = ok && ReadConsoleInputA(in, rec, 1, &n) && n == 1 && key_is(&rec[0], 0, 'm', 'M');
    check("console_read_single", ok);
    int rest = read_events(in, rec, 2); /* the Enter that ended the line */
    check("console_read_enter", rest == 2 && key_is(&rec[0], 1, '\r', VK_RETURN));

    put("console=flush_ready\n");
    Sleep(600); /* the script types a line meanwhile */
    check("console_flush", FlushConsoleInputBuffer(in));
    put("console=flushed\n");
    got = read_events(in, rec, 2);
    check("console_after_flush", got == 2 && key_is(&rec[0], 1, 'q', 'Q'));
    read_events(in, rec, 2); /* its Enter */

    put("console=arrow\n");
    got = read_events(in, rec, 2);
    check("console_arrow_up", got == 2 && rec[0].EventType == KEY_EVENT && rec[0].Event.KeyEvent.bKeyDown &&
                                  rec[0].Event.KeyEvent.wVirtualKeyCode == VK_UP &&
                                  (rec[0].Event.KeyEvent.dwControlKeyState & ENHANCED_KEY) &&
                                  rec[0].Event.KeyEvent.uChar.AsciiChar == 0);
}

void entry(void)
{
    out = GetStdHandle(STD_OUTPUT_HANDLE);
    char mode[16] = "main";
    GetEnvironmentVariableA("T_MODE", mode, sizeof mode);
    if (!GetEnvironmentVariableA("T_WORK", work, sizeof work)) {
        put("T_WORK not set\n");
        ExitProcess(2);
    }
    if (seq(mode, "console")) {
        test_console();
    } else {
        test_time();
        test_files();
        test_mapviewex();
        test_dirwatch();
        test_hw();
        test_geo();
        test_lstr();
        test_profile();
        test_ctrl();
        test_console_absent();
    }
    put("failures=");
    putu((unsigned)fails);
    put("\n");
    ExitProcess((UINT)fails);
}
