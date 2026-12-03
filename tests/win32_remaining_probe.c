/* Probe for the Win32 entry points that were still missing after the main Win32 gap pass:
 * thread snapshots, EX logical-processor topology, temporary files and ReplaceFileW, heap
 * information, key names, window enumeration and drag detection, ANSI display/user-object forms,
 * GUID strings, PROPVARIANT copies, VariantChangeType, the free-threaded marshaler, registry
 * subtree deletion, WinHTTP proxy lookup, WSASendDisconnect and the documented no-device answers
 * of IMM/HID/waveIn.  Run under Xvfb with http_proxy set (the shell script does both); exit
 * status 0 means every check passed. */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <winternl.h>
#include <wincrypt.h>
#include <hidusage.h>
#include <hidpi.h>
#include <mmsystem.h>
#include <objbase.h>
#include <oleauto.h>
#include <propidl.h>
#include <shlwapi.h>
#include <tlhelp32.h>
#include <winhttp.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

static int failures;

static void check(const char *name, int ok)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok)
        failures++;
}

/* ---------------------------------------------------------------- kernel32 */
static void test_paths(void)
{
    WCHAR dir[MAX_PATH];
    UINT n = GetWindowsDirectoryW(dir, MAX_PATH);
    check("GetWindowsDirectoryW", n > 0 && wcscmp(dir, L"C:\\Windows") == 0);

    WCHAR name[MAX_PATH];
    UINT idx = GetTempFileNameW(L".", L"prb", 0, name);
    check("GetTempFileNameW creates a file", idx != 0 && GetFileAttributesW(name) != INVALID_FILE_ATTRIBUTES);

    /* an explicit index only builds the name (documented: the caller creates the file) */
    WCHAR again[MAX_PATH];
    check("GetTempFileNameW with an index only builds the name",
          GetTempFileNameW(L".", L"prb", idx, again) == idx && !wcscmp(again, name));
    DeleteFileW(name);

    /* ReplaceFileW: the replacement takes the place of the replaced file */
    WCHAR replaced[MAX_PATH], replacement[MAX_PATH];
    GetTempFileNameW(L".", L"rep", 0, replaced);
    GetTempFileNameW(L".", L"rep", 0, replacement);
    FILE *f = _wfopen(replaced, L"wb");
    if (f)
        fputs("old", f);
    if (f)
        fclose(f);
    f = _wfopen(replacement, L"wb");
    if (f)
        fputs("new", f);
    if (f)
        fclose(f);
    check("ReplaceFileW", ReplaceFileW(replaced, replacement, NULL, 0, NULL, NULL) == TRUE);
    char buf[8] = {0};
    f = _wfopen(replaced, L"rb");
    size_t got = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
    if (f)
        fclose(f);
    check("ReplaceFileW left the new contents", got == 3 && !strcmp(buf, "new"));
    DeleteFileW(replaced);
    DeleteFileW(replacement);
}

static void test_heap_and_name(void)
{
    ULONG compat = 99;
    SIZE_T ret = sizeof compat;
    check("HeapQueryInformation", HeapQueryInformation(GetProcessHeap(), 0, &compat, sizeof compat, &ret) &&
                                     compat == 0 && ret == sizeof compat);
    ret = 0xdeadbeef; /* an output: its value on entry does not matter */
    check("HeapQueryInformation ignores what *ReturnLength held",
          HeapQueryInformation(GetProcessHeap(), 0, &compat, sizeof compat, &ret) && ret == sizeof compat);
    check("HeapQueryInformation rejects unknown classes",
          HeapQueryInformation(GetProcessHeap(), 7, &compat, sizeof compat, &ret) == FALSE);

    WCHAR name[256];
    DWORD size = 256;
    check("GetComputerNameW", GetComputerNameW(name, &size) && size > 0 && name[0] != 0);
}

static void test_topology(void)
{
    DWORD len = 0;
    BOOL ok = GetLogicalProcessorInformationEx(RelationProcessorCore, NULL, &len);
    check("GetLogicalProcessorInformationEx sizes the core list",
          ok == FALSE && GetLastError() == ERROR_INSUFFICIENT_BUFFER && len > 0);
    BYTE *buf = malloc(len ? len : 1);
    DWORD got = len;
    ok = GetLogicalProcessorInformationEx(RelationProcessorCore, (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buf, &got);
    check("GetLogicalProcessorInformationEx fills the list", ok && got == len);
    int entries = 0, shapes_ok = 1;
    for (DWORD off = 0; ok && off < got; entries++) {
        DWORD rel = *(DWORD *)(buf + off), size = *(DWORD *)(buf + off + 4);
        if (rel != RelationProcessorCore || off + size > got || size < 48)
            shapes_ok = 0;
        off += size;
    }
    check("GetLogicalProcessorInformationEx entries are well formed", shapes_ok && entries > 0);
    free(buf);

    len = 0;
    ok = GetLogicalProcessorInformationEx(RelationAll, NULL, &len);
    check("GetLogicalProcessorInformationEx describes every relationship",
          ok == FALSE && GetLastError() == ERROR_INSUFFICIENT_BUFFER && len > 0);
    buf = malloc(len ? len : 1);
    got = len;
    memset(buf, 0xAA, len); /* reserved and group fields must not keep the caller's bytes */
    check("GetLogicalProcessorInformationEx RelationAll fits", GetLogicalProcessorInformationEx(RelationAll, (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buf, &got) && got <= len);
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    int groups = 0, group_ok = 0, caches = 0, cache_ok = 1, cores_ok = 1, logical = 0;
    for (DWORD off = 0; off < got;) {
        SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *e = (void *)(buf + off);
        if (e->Size == 0)
            break;
        if (e->Relationship == RelationGroup) {
            groups++;
            group_ok = e->Size == 80 && e->Group.ActiveGroupCount == 1 &&
                       e->Group.GroupInfo[0].ActiveProcessorCount == si.dwNumberOfProcessors;
        } else if (e->Relationship == RelationCache) {
            caches++;
            cache_ok &= e->Cache.LineSize > 0 && e->Cache.CacheSize > 0 && e->Cache.GroupMask.Group == 0;
        } else if (e->Relationship == RelationProcessorCore) {
            cores_ok &= e->Processor.GroupCount == 1 && e->Processor.GroupMask[0].Group == 0 &&
                        e->Processor.GroupMask[0].Mask != 0;
            for (KAFFINITY m = e->Processor.GroupMask[0].Mask; m; m &= m - 1)
                logical++;
        }
        off += e->Size;
    }
    check("RelationGroup: one 80-byte group with every processor", groups == 1 && group_ok);
    check("RelationCache: line sizes and sizes, group 0", caches > 0 && cache_ok);
    check("RelationProcessorCore: the cores cover every logical processor", cores_ok &&
          logical == (int)si.dwNumberOfProcessors);
    free(buf);
}

static void test_threads(void)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    check("thread snapshot opened", snap != INVALID_HANDLE_VALUE);
    if (snap == INVALID_HANDLE_VALUE)
        return;
    THREADENTRY32 te;
    memset(&te, 0, sizeof te);
    te.dwSize = sizeof te;
    DWORD self = GetCurrentProcessId();
    int total = 0, mine = 0;
    if (Thread32First(snap, &te)) {
        do {
            total++;
            if (te.th32OwnerProcessID == self)
                mine++;
        } while (Thread32Next(snap, &te));
    }
    check("Thread32First/Next list threads", total > 0);
    check("the calling process is among them", mine > 0);
    check("the enumeration ends with ERROR_NO_MORE_FILES", GetLastError() == ERROR_NO_MORE_FILES);
    te.dwSize = 0;
    check("Thread32First checks the entry size", Thread32First(snap, &te) == FALSE);
    CloseHandle(snap);

    /* processes and threads in one snapshot, as TH32CS_SNAPALL callers take it */
    snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS | TH32CS_SNAPTHREAD, 0);
    PROCESSENTRY32W pe;
    memset(&pe, 0, sizeof pe);
    pe.dwSize = sizeof pe;
    int me_proc = 0, me_thread = 0;
    if (snap != INVALID_HANDLE_VALUE && Process32FirstW(snap, &pe))
        do
            me_proc |= pe.th32ProcessID == self;
        while (Process32NextW(snap, &pe));
    te.dwSize = sizeof te;
    if (snap != INVALID_HANDLE_VALUE && Thread32First(snap, &te))
        do
            me_thread |= te.th32ThreadID == GetCurrentThreadId() && te.th32OwnerProcessID == self;
        while (Thread32Next(snap, &te));
    check("a process + thread snapshot lists this process and this thread", me_proc && me_thread);
    if (snap != INVALID_HANDLE_VALUE)
        CloseHandle(snap);
}

/* ---------------------------------------------------------------- user32 */
static HWND g_target, g_found;
static int g_count;

static BOOL CALLBACK enum_cb(HWND h, LPARAM lp)
{
    (void)lp;
    if (h == g_target)
        g_found = h;
    g_count++;
    return TRUE;
}

static LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    return DefWindowProcW(h, m, w, l);
}

static void test_user32(void)
{
    WCHAR name[64];
    check("GetKeyboardLayoutNameW", GetKeyboardLayoutNameW(name) && wcscmp(name, L"00000409") == 0);
    check("GetKeyNameTextW names F1", GetKeyNameTextW(0x3B << 16, name, 64) == 2 && wcscmp(name, L"F1") == 0);
    check("GetKeyNameTextW names A", GetKeyNameTextW(0x1E << 16, name, 64) == 1 && name[0] == L'A');
    static const struct { LONG lp; const WCHAR *name; } kn[] = {
        {0x10 << 16, L"Q"}, {0x19 << 16, L"P"}, {0x0D << 16, L"="}, {0x0E << 16, L"Backspace"},
        {0x33 << 16, L","}, {0x34 << 16, L"."}, {0x35 << 16, L"/"}, {0x35 << 16 | 1 << 24, L"Num /"},
        {0x1D << 16, L"Ctrl"}, {0x1D << 16 | 1 << 24, L"Right Ctrl"}, {0x1D << 16 | 1 << 24 | 1 << 25, L"Ctrl"},
        {0x48 << 16, L"Num 8"}, {0x48 << 16 | 1 << 24, L"Up"}, {0x45 << 16 | 1 << 24, L"Num Lock"}};
    int kn_ok = 1;
    for (int i = 0; i < (int)(sizeof kn / sizeof kn[0]); i++)
        if (GetKeyNameTextW(kn[i].lp, name, 64) <= 0 || wcscmp(name, kn[i].name)) {
            printf("     key 0x%08lx: \"%ls\", want \"%ls\"\n", (unsigned long)kn[i].lp, name, kn[i].name);
            kn_ok = 0;
        }
    check("GetKeyNameTextW: letter row, punctuation, extended keys, the left/right bit", kn_ok);

    WCHAR fmt[64];
    check("wsprintfW", wsprintfW(fmt, L"%d-%s-%x", 5, L"x", 255) == 6 && !wcscmp(fmt, L"5-x-ff"));

    char ansi[128] = {0};
    check("GetUserObjectInformationA name",
          GetUserObjectInformationA(GetProcessWindowStation(), 2 /* UOI_NAME */, ansi, sizeof ansi, NULL) &&
              !strcmp(ansi, "WinSta0"));

    DEVMODEA dm;
    memset(&dm, 0, sizeof dm);
    check("EnumDisplaySettingsA", EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &dm) && dm.dmPelsWidth > 0 &&
                                      dm.dmBitsPerPel == 32);

    check("AllowSetForegroundWindow", AllowSetForegroundWindow(GetCurrentProcessId()) == TRUE);

    WNDCLASSW wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"gaps-probe";
    RegisterClassW(&wc);
    HWND h = CreateWindowExW(0, L"gaps-probe", L"gaps probe", WS_OVERLAPPEDWINDOW, 10, 10, 200, 100, NULL, NULL,
                             wc.hInstance, NULL);
    check("probe window created", h != NULL);
    if (!h)
        return;
    g_target = h;
    g_found = NULL;
    g_count = 0;
    check("EnumWindows returns TRUE", EnumWindows(enum_cb, 0) == TRUE);
    check("EnumWindows sees the top-level window", g_found == h && g_count >= 1);
    POINT pt;
    GetCursorPos(&pt);
    check("DragDetect is false without a pressed button", DragDetect(h, pt) == FALSE);
    DestroyWindow(h);
}

/* ---------------------------------------------------------------- ole32/oleaut32 */
static void test_ole(void)
{
    GUID g;
    check("CoCreateGuid", CoCreateGuid(&g) == S_OK && ((g.Data3 >> 12) & 0xF) == 4);
    WCHAR text[64];
    check("StringFromGUID2", StringFromGUID2(&g, text, 64) == 39 && text[0] == L'{' && text[37] == L'}');

    VARIANT v;
    VariantInit(&v);
    v.vt = VT_I4;
    v.lVal = 42;
    HRESULT hr = VariantChangeType(&v, &v, 0, VT_BSTR);
    check("VariantChangeType I4 -> BSTR", hr == S_OK && v.vt == VT_BSTR && v.bstrVal && !wcscmp(v.bstrVal, L"42"));
    VariantClear(&v);
    v.vt = VT_I1;
    v.cVal = -1;
    check("VariantChangeType reports overflow", VariantChangeType(&v, &v, 0, VT_UI1) == DISP_E_OVERFLOW);
    VARIANT r8, i4;
    VariantInit(&r8);
    VariantInit(&i4);
    r8.vt = VT_R8;
    r8.dblVal = 2.5;
    int rounded = VariantChangeType(&i4, &r8, 0, VT_I4) == S_OK && i4.vt == VT_I4 && i4.lVal == 2;
    r8.dblVal = 3.5;
    rounded &= VariantChangeType(&i4, &r8, 0, VT_I4) == S_OK && i4.lVal == 4;
    r8.dblVal = -2.7;
    rounded &= VariantChangeType(&i4, &r8, 0, VT_I4) == S_OK && i4.lVal == -3;
    check("VariantChangeType R8 -> I4 rounds half to even", rounded);
    LONG target = 77;
    VARIANT ref, out;
    VariantInit(&ref);
    VariantInit(&out);
    ref.vt = VT_I4 | VT_BYREF;
    ref.plVal = &target;
    check("VariantChangeType dereferences VT_BYREF",
          VariantChangeType(&out, &ref, 0, VT_BSTR) == S_OK && out.vt == VT_BSTR && !wcscmp(out.bstrVal, L"77"));
    VARIANT same;
    VariantInit(&same);
    check("VariantChangeType BSTR -> BSTR copies the string",
          VariantChangeType(&same, &out, 0, VT_BSTR) == S_OK && same.bstrVal != out.bstrVal &&
              !wcscmp(same.bstrVal, L"77"));
    VariantClear(&same);
    VariantClear(&out);

    PROPVARIANT pv;
    memset(&pv, 0, sizeof pv);
    pv.vt = VT_LPWSTR;
    pv.pwszVal = (LPWSTR)L"prop";
    PROPVARIANT copy;
    memset(&copy, 0, sizeof copy);
    hr = PropVariantCopy(&copy, &pv);
    check("PropVariantCopy copies a string", hr == S_OK && copy.vt == VT_LPWSTR && copy.pwszVal != pv.pwszVal &&
                                               !wcscmp(copy.pwszVal, L"prop"));
    free(copy.pwszVal);

    IUnknown *ftm = NULL;
    hr = CoCreateFreeThreadedMarshaler(NULL, &ftm);
    check("CoCreateFreeThreadedMarshaler", hr == S_OK && ftm != NULL);
    if (ftm) {
        void *unk = NULL;
        check("the marshaler answers IUnknown", ftm->lpVtbl->QueryInterface(ftm, &IID_IUnknown, &unk) == S_OK && unk);
        if (unk)
            ((IUnknown *)unk)->lpVtbl->Release(unk);
        check("the marshaler refuses unknown interfaces",
              ftm->lpVtbl->QueryInterface(ftm, &IID_IStream, &unk) == E_NOINTERFACE);
        ftm->lpVtbl->Release(ftm);
    }
}

/* ---------------------------------------------------------------- crypt32/shlwapi */
static void test_crypto_and_registry(void)
{
    HCERTSTORE store = CertOpenStore((LPCSTR)10 /* CERT_STORE_PROV_SYSTEM_A */, 0, 0, 0, "ROOT");
    check("CertOpenStore", store != NULL);
    if (store) {
        BYTE der[4] = {0x30, 0x00, 0x00, 0x00};
        check("CertAddEncodedCertificateToStore fails cleanly",
              CertAddEncodedCertificateToStore(store, 1 /* X509_ASN_ENCODING */, der, sizeof der, 2 /* STORE_ADD */,
                                               NULL) == FALSE &&
                  GetLastError() == 0x80070032u /* ERROR_NOT_SUPPORTED */);
        check("CertVerifyCertificateChainPolicy needs a policy",
              CertVerifyCertificateChainPolicy(NULL, NULL, NULL, NULL) == FALSE);
        CertCloseStore(store, 0);
    }

    HKEY k = NULL;
    DWORD disp = 0;
    LONG rc = RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\AnywinGapsProbe", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &k,
                              &disp);
    check("probe key created", rc == ERROR_SUCCESS);
    if (rc == ERROR_SUCCESS) {
        RegCloseKey(k);
        k = NULL;
        rc = RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\AnywinGapsProbe\\deep\\deeper", 0, NULL, 0, KEY_ALL_ACCESS,
                             NULL, &k, &disp);
        check("probe child key created", rc == ERROR_SUCCESS);
        if (k)
            RegCloseKey(k);
        check("SHDeleteKeyW", SHDeleteKeyW(HKEY_CURRENT_USER, L"Software\\AnywinGapsProbe") == ERROR_SUCCESS);
        check("SHDeleteKeyW removed the tree",
              RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\AnywinGapsProbe", 0, KEY_READ, &k) == ERROR_FILE_NOT_FOUND);
    }
}

/* ---------------------------------------------------------------- no-device answers */
static void test_no_device(void)
{
    DWORD conv = 1, sent = 1;
    check("ImmGetConversionStatus reports no context", ImmGetConversionStatus(NULL, &conv, &sent) == FALSE);
    USAGE usage = 0;
    ULONG n = 1;
    check("HidP_SetUsages without preparsed data",
          HidP_SetUsages(HidP_Input, 0, 0, &usage, &n, NULL, NULL, 0) == HIDP_STATUS_INVALID_PREPARSED_DATA);
    check("HidP_SetUsageValue without preparsed data",
          HidP_SetUsageValue(HidP_Input, 0, 0, 0, 1, NULL, NULL, 0) == HIDP_STATUS_INVALID_PREPARSED_DATA);
    WAVEOUTCAPSA caps;
    memset(&caps, 0, sizeof caps);
    UINT rc = waveOutGetDevCapsA(WAVE_MAPPER, &caps, sizeof caps);
    check("waveOutGetDevCapsA", rc == MMSYSERR_NOERROR || rc == MMSYSERR_NODRIVER);
    WAVEINCAPSA icaps;
    check("waveInGetDevCapsA reports no device", waveInGetDevCapsA(0, &icaps, sizeof icaps) == MMSYSERR_BADDEVICEID);
}

/* ---------------------------------------------------------------- ws2_32/winhttp */
static void test_net(void)
{
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        check("WSAStartup", 0);
        return;
    }
    SOCKET srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    int bound = srv != INVALID_SOCKET && bind(srv, (struct sockaddr *)&addr, sizeof addr) == 0;
    check("loopback listener bound", bound && listen(srv, 1) == 0);
    if (bound) {
        int len = sizeof addr;
        getsockname(srv, (struct sockaddr *)&addr, &len);
        SOCKET cli = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (cli != INVALID_SOCKET && connect(cli, (struct sockaddr *)&addr, sizeof addr) == 0) {
            SOCKET acc = accept(srv, NULL, NULL);
            check("connection accepted", acc != INVALID_SOCKET);
            WSABUF buf;
            char payload[] = "bye";
            buf.len = 3;
            buf.buf = payload;
            check("WSASendDisconnect", WSASendDisconnect(cli, &buf) == 0);
            char got[8] = {0};
            int total = 0, r;
            while (acc != INVALID_SOCKET && (r = recv(acc, got + total, (int)sizeof got - 1 - total, 0)) > 0)
                total += r;
            check("WSASendDisconnect delivered the data before closing",
                  total == 3 && !memcmp(got, "bye", 3) && r == 0);
            if (acc != INVALID_SOCKET)
                closesocket(acc);
            closesocket(cli);
        }
        closesocket(srv);
    }

    WINHTTP_CURRENT_USER_IE_PROXY_CONFIG cfg;
    memset(&cfg, 0, sizeof cfg);
    check("WinHttpGetIEProxyConfigForCurrentUser", WinHttpGetIEProxyConfigForCurrentUser(&cfg) == TRUE);
    check("the environment proxy is reported",
          cfg.lpszProxy != NULL && !wcscmp(cfg.lpszProxy, L"http://127.0.0.1:3128") && cfg.fAutoDetect == FALSE);
    GlobalFree(cfg.lpszProxy);
    GlobalFree(cfg.lpszProxyBypass);

    HINTERNET s = WinHttpOpen(L"probe/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0);
    check("WinHttpOpen", s != NULL);
    if (s) {
        WINHTTP_PROXY_INFO info;
        memset(&info, 0, sizeof info);
        check("WinHttpGetProxyForUrl", WinHttpGetProxyForUrl(s, L"http://example.com/", NULL, &info) == TRUE);
        check("the session proxy is used", info.dwAccessType == WINHTTP_ACCESS_TYPE_NAMED_PROXY && info.lpszProxy &&
                                               !wcscmp(info.lpszProxy, L"http://127.0.0.1:3128"));
        GlobalFree(info.lpszProxy);
        GlobalFree(info.lpszProxyBypass);
        check("WinHttpCloseHandle", WinHttpCloseHandle(s) == TRUE);
    }
    check("WinHttpOpen rejects NAMED_PROXY without a proxy",
          WinHttpOpen(L"probe/1.0", WINHTTP_ACCESS_TYPE_NAMED_PROXY, NULL, NULL, 0) == NULL);
    WSACleanup();
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    test_paths();
    test_heap_and_name();
    test_topology();
    test_threads();
    test_user32();
    test_ole();
    test_crypto_and_registry();
    test_no_device();
    test_net();
    printf("win32_remaining: %s (%d failure%s)\n", failures ? "FAILED" : "ok", failures,
           failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
