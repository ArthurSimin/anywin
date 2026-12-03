/* Win32 gaps closed for D3D runtimes (DXVK): AllocateLocallyUniqueId, RegNotifyChangeKeyValue,
 * ProcessIdToSessionId, GetTempFileName, SetupDiOpenDevRegKey, RtlDllShutdownInProgress, the gdi32
 * D3DKMT* thunks (no kernel display adapter: clean NTSTATUS failures), and the CRT's wctype,
 * mbsrtowcs and _wfopen_s.  Console program; prints "ok ..." / "FAIL ..." per check. */
#include <windows.h>
#include <setupapi.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

static int fails;
static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        fails++;
}

typedef LONG(WINAPI *kmt_fn)(void *);
typedef BOOLEAN(WINAPI *shutdown_fn)(void);

int main(void)
{
    LUID a, b;
    check(AllocateLocallyUniqueId(&a) && AllocateLocallyUniqueId(&b), "AllocateLocallyUniqueId");
    check(a.LowPart != b.LowPart || a.HighPart != b.HighPart, "LUIDs are unique");

    HKEY k;
    check(RegCreateKeyExA(HKEY_CURRENT_USER, "Software\\anywin_gaps3", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &k, NULL) == 0,
          "RegCreateKeyEx");
    HANDLE ev = CreateEventA(NULL, TRUE, FALSE, NULL);
    check(RegNotifyChangeKeyValue(k, TRUE, REG_NOTIFY_CHANGE_LAST_SET, ev, TRUE) == ERROR_SUCCESS,
          "RegNotifyChangeKeyValue (asynchronous)");
    check(WaitForSingleObject(ev, 0) == WAIT_TIMEOUT, "no change reported");
    check(RegNotifyChangeKeyValue(k, TRUE, REG_NOTIFY_CHANGE_LAST_SET, NULL, TRUE) == ERROR_INVALID_PARAMETER,
          "asynchronous without an event -> ERROR_INVALID_PARAMETER");
    RegCloseKey(k);
    RegDeleteKeyA(HKEY_CURRENT_USER, "Software\\anywin_gaps3");
    CloseHandle(ev);

    DWORD sess = 99;
    check(ProcessIdToSessionId(GetCurrentProcessId(), &sess) && sess == 1, "ProcessIdToSessionId(self) -> 1");

    WCHAR dir[MAX_PATH], name[MAX_PATH], name2[MAX_PATH];
    GetTempPathW(MAX_PATH, dir);
    UINT u = GetTempFileNameW(dir, L"aw", 0, name);
    check(u != 0 && GetFileAttributesW(name) != INVALID_FILE_ATTRIBUTES, "GetTempFileNameW creates a file");
    check(wcsstr(name, L"\\aw") && !wcscmp(name + wcslen(name) - 4, L".tmp"), "name is <dir>\\aw<hex>.tmp");
    UINT u2 = GetTempFileNameW(dir, L"aw", 0, name2);
    check(u2 != 0 && wcscmp(name, name2), "a second call picks another name");
    check(GetTempFileNameW(dir, L"abcdef", 0x1234, name2) == 0x1234 && wcsstr(name2, L"\\abc1234.tmp"),
          "unique number given: only the name is built");
    FILE *f = NULL;
    check(_wfopen_s(&f, name, L"w") == 0 && f, "_wfopen_s");
    if (f) {
        fputs("x", f);
        fclose(f);
    }
    check(_wfopen_s(&f, L"Z:\\no\\such\\dir\\file", L"r") != 0 && f == NULL, "_wfopen_s of a missing file fails");
    DeleteFileW(name);
    if (u2 && GetTempFileNameW(dir, L"aw", u2, name2))
        DeleteFileW(name2);

    check(SetupDiOpenDevRegKey(INVALID_HANDLE_VALUE, NULL, 1, 0, 1, KEY_READ) == INVALID_HANDLE_VALUE,
          "SetupDiOpenDevRegKey on no device set");

    shutdown_fn sd = (shutdown_fn)(void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlDllShutdownInProgress");
    check(sd && !sd(), "RtlDllShutdownInProgress -> FALSE while running");

    HMODULE gdi = GetModuleHandleA("gdi32.dll");
    if (!gdi)
        gdi = LoadLibraryA("gdi32.dll");
    kmt_fn open = (kmt_fn)(void *)GetProcAddress(gdi, "D3DKMTOpenAdapterFromLuid");
    kmt_fn close = (kmt_fn)(void *)GetProcAddress(gdi, "D3DKMTCloseAdapter");
    char desc[64] = {0};
    check(open && (ULONG)open(desc) == 0xC00000BB, "D3DKMTOpenAdapterFromLuid -> STATUS_NOT_SUPPORTED");
    check(close && (ULONG)close(desc) == 0xC000000D, "D3DKMTCloseAdapter -> STATUS_INVALID_PARAMETER");

    check(wctype("alpha") && iswctype(L'a', wctype("alpha")) && !iswctype(L'1', wctype("alpha")), "wctype(alpha)");
    check(iswctype(L'7', wctype("alnum")) && iswctype(L'Z', wctype("alnum")) && !iswctype(L'-', wctype("alnum")),
          "wctype(alnum)");
    check(iswctype(L' ', wctype("space")) && iswctype(L'f', wctype("xdigit")) && wctype("nonsense") == 0,
          "wctype(space, xdigit, unknown)");
    const char *src = "h\xc3\xa9llo";
    const char *p = src;
    mbstate_t st;
    memset(&st, 0, sizeof st);
    wchar_t w[16];
    size_t n = mbsrtowcs(w, &p, 16, &st);
    check(n == 5 && p == NULL && w[1] == 0xe9 && w[5] == 0, "mbsrtowcs (UTF-8) whole string");
    p = src;
    check(mbsrtowcs(NULL, &p, 0, &st) == 5 && p == src, "mbsrtowcs length only");
    n = mbsrtowcs(w, &p, 2, &st);
    check(n == 2 && p == src + 3, "mbsrtowcs stops after n characters");

    printf(fails ? "win32_gaps3: %d failures\n" : "win32_gaps3: ok\n", fails);
    return fails ? 1 : 0;
}
