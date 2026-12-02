/* Win32 odds and ends that need no window: WSAStringToAddressA/W, WSASocketA and
 * WSAGetOverlappedResult over loopback UDP, CommandLineToArgvW quoting rules, an IStream over
 * global memory, StringFromGUID2, PathCanonicalizeW/A, RtlPcToFileHeader, LoadStringA/W,
 * GetKeyboardLayoutList, EnumDisplayDevicesA, ExtEscape, waveOut volume, the crypt32 "no signature
 * found" path. Console program; prints "ok ..." / "FAIL ..." per check. */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <objidl.h>
#include <wincrypt.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <mmsystem.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define IDS_HELLO 1
#define IDS_SECOND 2
#define IDS_EMPTYNEIGHBOUR 4
#define IDS_BLOCK2 17
#define IDS_FAR 1000

NTSYSAPI PVOID NTAPI RtlPcToFileHeader(PVOID PcValue, PVOID *BaseOfImage);

static int fails;
static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        fails++;
}

/* ---- WSAStringToAddress / overlapped results ---------------------------------------------- */
static int s2a(const char *s, int af, SOCKADDR_STORAGE *sa, int *len)
{
    memset(sa, 0, sizeof *sa);
    *len = sizeof *sa;
    return WSAStringToAddressA((LPSTR)s, af, NULL, (LPSOCKADDR)sa, len);
}

static void test_wsa(void)
{
    WSADATA wd;
    WSAStartup(MAKEWORD(2, 2), &wd);
    SOCKADDR_STORAGE ss;
    int len;
    SOCKADDR_IN *v4 = (SOCKADDR_IN *)&ss;
    SOCKADDR_IN6 *v6 = (SOCKADDR_IN6 *)&ss;

    check(s2a("127.0.0.1", AF_INET, &ss, &len) == 0 && len == (int)sizeof(SOCKADDR_IN) && v4->sin_family == AF_INET &&
              v4->sin_addr.s_addr == htonl(INADDR_LOOPBACK) && v4->sin_port == 0,
          "WSAStringToAddressA 127.0.0.1");
    check(s2a("10.1.2.3:8080", AF_INET, &ss, &len) == 0 && v4->sin_addr.s_addr == htonl(0x0A010203) &&
              ntohs(v4->sin_port) == 8080,
          "WSAStringToAddressA with port");
    check(s2a("256.1.1.1", AF_INET, &ss, &len) == SOCKET_ERROR && WSAGetLastError() == WSAEINVAL, "octet out of range");
    check(s2a("1.2.3.4:", AF_INET, &ss, &len) == SOCKET_ERROR, "empty port");
    check(s2a("1.2.3.4:70000", AF_INET, &ss, &len) == SOCKET_ERROR, "port out of range");
    check(s2a("1.2.3.4 ", AF_INET, &ss, &len) == SOCKET_ERROR, "trailing blank");
    check(s2a("", AF_INET, &ss, &len) == SOCKET_ERROR, "empty string");
    check(s2a("::1", AF_INET, &ss, &len) == SOCKET_ERROR, "an IPv6 string is not IPv4");

    static const unsigned char loop6[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    check(s2a("::1", AF_INET6, &ss, &len) == 0 && len == (int)sizeof(SOCKADDR_IN6) && v6->sin6_family == AF_INET6 &&
              !memcmp(&v6->sin6_addr, loop6, 16) && v6->sin6_port == 0,
          "WSAStringToAddressA ::1");
    check(s2a("[::1]:443", AF_INET6, &ss, &len) == 0 && !memcmp(&v6->sin6_addr, loop6, 16) && ntohs(v6->sin6_port) == 443,
          "[::1]:443");
    check(s2a("[fe80::1%5]:80", AF_INET6, &ss, &len) == 0 && ntohs(v6->sin6_port) == 80 && v6->sin6_scope_id == 5 &&
              v6->sin6_addr.s6_addr[0] == 0xfe && v6->sin6_addr.s6_addr[1] == 0x80,
          "[fe80::1%5]:80 with scope id");
    check(s2a("2001:db8::2", AF_INET6, &ss, &len) == 0 && v6->sin6_addr.s6_addr[0] == 0x20 &&
              v6->sin6_addr.s6_addr[15] == 2,
          "2001:db8::2");
    check(s2a("[2001:db8::2]", AF_INET6, &ss, &len) == 0 && v6->sin6_port == 0, "brackets without port");
    check(s2a("[::1", AF_INET6, &ss, &len) == SOCKET_ERROR, "missing ]");
    check(s2a("[::1]x", AF_INET6, &ss, &len) == SOCKET_ERROR, "junk after ]");
    check(s2a("[::1]:", AF_INET6, &ss, &len) == SOCKET_ERROR, "empty port after ]");
    check(s2a("nonsense", AF_INET6, &ss, &len) == SOCKET_ERROR, "not an address");
    len = 4;
    check(WSAStringToAddressA("127.0.0.1", AF_INET, NULL, (LPSOCKADDR)&ss, &len) == SOCKET_ERROR &&
              WSAGetLastError() == WSAEFAULT && len == (int)sizeof(SOCKADDR_IN),
          "short buffer: WSAEFAULT and the needed length");
    check(s2a("127.0.0.1", AF_UNSPEC, &ss, &len) == SOCKET_ERROR && WSAGetLastError() == WSAEINVAL, "AF_UNSPEC");
    memset(&ss, 0, sizeof ss);
    len = sizeof ss;
    check(WSAStringToAddressW(L"192.168.0.9:22", AF_INET, NULL, (LPSOCKADDR)&ss, &len) == 0 &&
              v4->sin_addr.s_addr == htonl(0xC0A80009) && ntohs(v4->sin_port) == 22,
          "WSAStringToAddressW");
    char text[64];
    DWORD tl = sizeof text;
    check(WSAAddressToStringA((LPSOCKADDR)&ss, sizeof(SOCKADDR_IN), NULL, text, &tl) == 0 &&
              !strcmp(text, "192.168.0.9:22"),
          "round trip through WSAAddressToStringA");

    /* overlapped datagram I/O over loopback, results read back with WSAGetOverlappedResult */
    SOCKET a = WSASocketA(AF_INET, SOCK_DGRAM, IPPROTO_UDP, NULL, 0, WSA_FLAG_OVERLAPPED);
    check(a != INVALID_SOCKET, "WSASocketA(WSA_FLAG_OVERLAPPED)");
    SOCKADDR_IN lo;
    memset(&lo, 0, sizeof lo);
    lo.sin_family = AF_INET;
    lo.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    check(bind(a, (SOCKADDR *)&lo, sizeof lo) == 0, "bind");
    int ll = sizeof lo;
    getsockname(a, (SOCKADDR *)&lo, &ll);
    WSAEVENT ev = WSACreateEvent();
    WSAOVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    ov.hEvent = ev;
    WSABUF wb = {5, (CHAR *)"hello"};
    DWORD sent = 0, xfer = 0, fl = 0;
    check(WSASendTo(a, &wb, 1, &sent, 0, (SOCKADDR *)&lo, sizeof lo, &ov, NULL) == 0, "WSASendTo overlapped");
    check(WSAGetOverlappedResult(a, &ov, &xfer, FALSE, &fl) && xfer == 5, "WSAGetOverlappedResult: 5 bytes sent");
    char rb[16] = {0};
    WSABUF rbuf = {sizeof rb, rb};
    WSAOVERLAPPED ov2;
    memset(&ov2, 0, sizeof ov2);
    ov2.hEvent = ev;
    DWORD got = 0;
    fl = 0;
    int rr = WSARecvFrom(a, &rbuf, 1, &got, &fl, NULL, NULL, &ov2, NULL);
    check(rr == 0 || WSAGetLastError() == WSA_IO_PENDING, "WSARecvFrom overlapped");
    xfer = 0;
    check(WSAGetOverlappedResult(a, &ov2, &xfer, TRUE, &fl) && xfer == 5 && !memcmp(rb, "hello", 5),
          "WSAGetOverlappedResult: 5 bytes received");
    WSAOVERLAPPED pend;
    memset(&pend, 0, sizeof pend);
    pend.Internal = 0x103; /* STATUS_PENDING */
    check(!WSAGetOverlappedResult(a, &pend, &xfer, FALSE, &fl) && WSAGetLastError() == WSA_IO_INCOMPLETE,
          "a pending operation: WSA_IO_INCOMPLETE");
    check(!WSAGetOverlappedResult((SOCKET)9999, &ov, &xfer, FALSE, &fl) && WSAGetLastError() == WSAENOTSOCK,
          "not a socket: WSAENOTSOCK");
    WSACloseEvent(ev);
    closesocket(a);
    WSACleanup();
}

/* ---- CommandLineToArgvW ---------------------------------------------------------------------- */
static int argv_is(const WCHAR *cmd, int n, ...)
{
    int argc = -1;
    WCHAR **argv = CommandLineToArgvW(cmd, &argc);
    int ok = argv && argc == n;
    va_list ap;
    va_start(ap, n);
    for (int i = 0; ok && i < n; i++) {
        const WCHAR *want = va_arg(ap, const WCHAR *);
        if (wcscmp(argv[i], want)) {
            wprintf(L"     arg %d: got [%ls] want [%ls]\n", i, argv[i], want);
            ok = 0;
        }
    }
    va_end(ap);
    if (argv && !ok && argc != n)
        printf("     argc %d, want %d\n", argc, n);
    if (argv)
        LocalFree(argv);
    return ok;
}

static void test_cmdline(void)
{
    check(argv_is(L"prog \"a b c\" d e", 4, L"prog", L"a b c", L"d", L"e"), "quoted argument");
    check(argv_is(L"prog \"ab\\\"c\" \"\\\\\" d", 4, L"prog", L"ab\"c", L"\\", L"d"), "escaped quote, doubled backslash");
    check(argv_is(L"prog a\\\\\\b d\"e f\"g h", 4, L"prog", L"a\\\\\\b", L"de fg", L"h"),
          "backslashes not before a quote are literal");
    check(argv_is(L"prog a\\\\\\\"b c d", 4, L"prog", L"a\\\"b", L"c", L"d"), "3 backslashes + quote");
    check(argv_is(L"prog a\\\\\\\\\"b c\" d e", 4, L"prog", L"a\\\\b c", L"d", L"e"), "4 backslashes + quote");
    check(argv_is(L"prog a\"b\"\" c d", 2, L"prog", L"ab\" c d"), "\"\" inside quotes is a quote");
    check(argv_is(L"prog \"a\"\"b\"", 2, L"prog", L"a\"b"), "\"a\"\"b\"");
    check(argv_is(L"prog a\"\"b", 2, L"prog", L"ab"), "\"\" outside quotes");
    check(argv_is(L"\"C:\\Program Files\\x.exe\" /f", 2, L"C:\\Program Files\\x.exe", L"/f"), "quoted program path");
    check(argv_is(L"\"C:\\dir\\\\\" x", 2, L"C:\\dir\\\\", L"x"), "program name takes no backslash rules");
    check(argv_is(L"p\ta\t\tb", 3, L"p", L"a", L"b"), "tabs separate");
    check(argv_is(L"p \"\" x", 3, L"p", L"", L"x"), "empty quoted argument");
    check(argv_is(L"p   a   ", 2, L"p", L"a"), "trailing blanks");
    int argc = 0;
    WCHAR **argv = CommandLineToArgvW(L"", &argc);
    check(argv && argc == 1 && wcslen(argv[0]) > 4 && argv[1] == NULL, "empty command line: the program's own path");
    if (argv)
        LocalFree(argv);
}

/* ---- IStream over global memory ---------------------------------------------------------------- */
static void test_stream(void)
{
    IStream *s = NULL;
    check(CreateStreamOnHGlobal(NULL, TRUE, &s) == S_OK && s, "CreateStreamOnHGlobal(NULL)");
    ULONG n = 0;
    check(s->lpVtbl->Write(s, "hello, ", 7, &n) == S_OK && n == 7, "Write");
    check(s->lpVtbl->Write(s, "world", 5, &n) == S_OK && n == 5, "Write more");
    LARGE_INTEGER z;
    ULARGE_INTEGER pos;
    z.QuadPart = 0;
    check(s->lpVtbl->Seek(s, z, STREAM_SEEK_CUR, &pos) == S_OK && pos.QuadPart == 12, "Seek(CUR, 0) = 12");
    STATSTG st;
    check(s->lpVtbl->Stat(s, &st, STATFLAG_NONAME) == S_OK && st.cbSize.QuadPart == 12 && st.type == STGTY_STREAM &&
              st.pwcsName == NULL,
          "Stat: size 12, STGTY_STREAM");
    check(s->lpVtbl->Seek(s, z, STREAM_SEEK_SET, &pos) == S_OK && pos.QuadPart == 0, "Seek(SET, 0)");
    char buf[32] = {0};
    check(s->lpVtbl->Read(s, buf, 5, &n) == S_OK && n == 5 && !memcmp(buf, "hello", 5), "Read 5");
    z.QuadPart = -5;
    check(s->lpVtbl->Seek(s, z, STREAM_SEEK_END, &pos) == S_OK && pos.QuadPart == 7, "Seek(END, -5) = 7");
    check(s->lpVtbl->Read(s, buf, 31, &n) == S_OK && n == 5 && !memcmp(buf, "world", 5), "short read at the end");
    check(s->lpVtbl->Read(s, buf, 4, &n) == S_OK && n == 0, "Read at the end gives 0 bytes");
    z.QuadPart = -1;
    check(s->lpVtbl->Seek(s, z, STREAM_SEEK_SET, &pos) == STG_E_INVALIDFUNCTION, "Seek before the start fails");

    /* growing past the end by seeking leaves zeros */
    z.QuadPart = 20;
    s->lpVtbl->Seek(s, z, STREAM_SEEK_SET, &pos);
    s->lpVtbl->Write(s, "!", 1, &n);
    z.QuadPart = 12;
    s->lpVtbl->Seek(s, z, STREAM_SEEK_SET, &pos);
    memset(buf, 0xAA, sizeof buf);
    s->lpVtbl->Read(s, buf, 9, &n);
    check(n == 9 && buf[0] == 0 && buf[7] == 0 && buf[8] == '!', "the gap reads as zeros");

    /* the bytes are visible through the HGLOBAL */
    HGLOBAL hg = NULL;
    check(GetHGlobalFromStream(s, &hg) == S_OK && hg, "GetHGlobalFromStream");
    char *p = GlobalLock(hg);
    check(p && !memcmp(p, "hello, world", 12) && GlobalSize(hg) >= 21, "contents through GlobalLock");
    GlobalUnlock(hg);

    /* SetSize, Clone, CopyTo */
    ULARGE_INTEGER sz;
    sz.QuadPart = 5;
    check(s->lpVtbl->SetSize(s, sz) == S_OK, "SetSize(5)");
    s->lpVtbl->Stat(s, &st, STATFLAG_NONAME);
    check(st.cbSize.QuadPart == 5, "Stat after SetSize");
    z.QuadPart = 2;
    s->lpVtbl->Seek(s, z, STREAM_SEEK_SET, &pos);
    IStream *c = NULL;
    check(s->lpVtbl->Clone(s, &c) == S_OK && c, "Clone");
    z.QuadPart = 0;
    check(c->lpVtbl->Seek(c, z, STREAM_SEEK_CUR, &pos) == S_OK && pos.QuadPart == 2, "the clone starts at the same position");
    c->lpVtbl->Write(c, "XY", 2, &n);
    s->lpVtbl->Seek(s, z, STREAM_SEEK_CUR, &pos);
    check(pos.QuadPart == 2, "the clone has its own position");
    s->lpVtbl->Seek(s, z, STREAM_SEEK_SET, &pos);
    s->lpVtbl->Read(s, buf, 5, &n);
    check(n == 5 && !memcmp(buf, "heXYo", 5), "a write through the clone is seen by the original");
    IStream *d = NULL;
    CreateStreamOnHGlobal(NULL, TRUE, &d);
    s->lpVtbl->Seek(s, z, STREAM_SEEK_SET, &pos);
    ULARGE_INTEGER big, rd, wr;
    big.QuadPart = 100;
    check(s->lpVtbl->CopyTo(s, d, big, &rd, &wr) == S_OK && rd.QuadPart == 5 && wr.QuadPart == 5, "CopyTo");
    d->lpVtbl->Seek(d, z, STREAM_SEEK_SET, &pos);
    memset(buf, 0, sizeof buf);
    d->lpVtbl->Read(d, buf, 5, &n);
    check(!memcmp(buf, "heXYo", 5), "CopyTo contents");
    check(s->lpVtbl->LockRegion(s, pos, pos, LOCK_WRITE) == STG_E_INVALIDFUNCTION, "LockRegion is not supported");
    IUnknown *u = NULL;
    check(s->lpVtbl->QueryInterface(s, &IID_IStream, (void **)&u) == S_OK && u == (IUnknown *)s, "QueryInterface(IStream)");
    u->lpVtbl->Release(u);
    GUID bogus = {1, 2, 3, {4, 5, 6, 7, 8, 9, 10, 11}};
    check(s->lpVtbl->QueryInterface(s, &bogus, (void **)&u) == E_NOINTERFACE && u == NULL, "QueryInterface(unknown) fails");
    check(c->lpVtbl->Release(c) == 0, "Release the clone");
    check(d->lpVtbl->Release(d) == 0, "Release a stream");
    check(s->lpVtbl->Release(s) == 0, "Release the last reference (fDeleteOnRelease frees the block)");

    /* a caller's block that is kept after the stream goes away */
    HGLOBAL mine = GlobalAlloc(GMEM_MOVEABLE, 16);
    char *mp = GlobalLock(mine);
    memcpy(mp, "0123456789ABCDEF", 16);
    GlobalUnlock(mine);
    IStream *m = NULL;
    check(CreateStreamOnHGlobal(mine, FALSE, &m) == S_OK, "CreateStreamOnHGlobal(existing block)");
    m->lpVtbl->Stat(m, &st, STATFLAG_NONAME);
    check(st.cbSize.QuadPart == GlobalSize(mine), "the stream is as large as the block");
    m->lpVtbl->Read(m, buf, 10, &n);
    check(n == 10 && !memcmp(buf, "0123456789", 10), "reads the caller's block");
    m->lpVtbl->Release(m);
    mp = GlobalLock(mine);
    check(mp && !memcmp(mp, "0123456789ABCDEF", 16), "the block survives without fDeleteOnRelease");
    GlobalUnlock(mine);
    GlobalFree(mine);
    check(GetHGlobalFromStream(NULL, &hg) == E_INVALIDARG, "GetHGlobalFromStream(NULL)");

    GUID g = {0x12345678, 0xabcd, 0xef01, {0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef, 0x0a}};
    WCHAR gs[64];
    check(StringFromGUID2(&g, gs, 64) == 39 && !wcscmp(gs, L"{12345678-ABCD-EF01-2345-6789ABCDEF0A}"),
          "StringFromGUID2");
    check(StringFromGUID2(&g, gs, 38) == 0, "StringFromGUID2: buffer too small");
    check(StringFromGUID2(&IID_IStream, gs, 39) == 39 && !wcscmp(gs, L"{0000000C-0000-0000-C000-000000000046}"),
          "StringFromGUID2(IID_IStream)");
}

/* ---- PathCanonicalize -------------------------------------------------------------------------- */
static int canon_is(const WCHAR *in, const WCHAR *want)
{
    WCHAR out[MAX_PATH];
    if (!PathCanonicalizeW(out, in)) {
        wprintf(L"     [%ls] failed\n", in);
        return 0;
    }
    if (wcscmp(out, want)) {
        wprintf(L"     [%ls]: got [%ls] want [%ls]\n", in, out, want);
        return 0;
    }
    return 1;
}

static void test_path(void)
{
    check(canon_is(L"A:\\name_1\\.\\name_2\\..\\name_3", L"A:\\name_1\\name_3"), "PathCanonicalizeW: documented example 1");
    check(canon_is(L"A:\\name_1\\..\\name_2\\.\\name_3", L"A:\\name_2\\name_3"), "PathCanonicalizeW: documented example 2");
    check(canon_is(L"C:/a/b/../c", L"C:\\a\\c"), "forward slashes become backslashes");
    check(canon_is(L"C:\\a\\b\\..", L"C:\\a"), "trailing ..");
    check(canon_is(L"C:\\a\\..", L"C:\\"), "back to the root");
    check(canon_is(L"C:\\a\\.", L"C:\\a"), "trailing .");
    check(canon_is(L"C:\\a\\b\\", L"C:\\a\\b\\"), "explicit trailing backslash kept");
    check(canon_is(L"C:\\a\\\\b", L"C:\\a\\b"), "doubled backslash");
    check(canon_is(L"C:\\..\\x", L"C:\\x"), ".. cannot leave the root");
    check(canon_is(L"C:\\", L"C:\\"), "root");
    check(canon_is(L"A:", L"A:\\"), "bare drive");
    check(canon_is(L"", L"\\"), "empty path");
    check(canon_is(L"\\a\\..\\b", L"\\b"), "rooted without a drive");
    check(canon_is(L"\\\\srv\\share\\a\\..\\b", L"\\\\srv\\share\\b"), "UNC path");
    check(canon_is(L"dir\\sub\\..\\file.txt", L"dir\\file.txt"), "relative path");
    char outa[MAX_PATH];
    check(PathCanonicalizeA(outa, "C:\\x\\.\\y\\..\\z") && !strcmp(outa, "C:\\x\\z"), "PathCanonicalizeA");
    WCHAR longp[400], out[MAX_PATH];
    for (int i = 0; i < 399; i++)
        longp[i] = (i % 8 == 0) ? L'\\' : L'a';
    longp[0] = L'C';
    longp[1] = L':';
    longp[399] = 0;
    check(!PathCanonicalizeW(out, longp), "a path of 399 characters fails");
}

/* ---- the rest ----------------------------------------------------------------------------------- */
static void test_rest(void)
{
    /* RtlPcToFileHeader on this program's own code */
    PVOID base = (PVOID)1;
    PVOID r = RtlPcToFileHeader((PVOID)(void *)test_rest, &base);
    check(r && r == (PVOID)GetModuleHandleW(NULL) && base == r, "RtlPcToFileHeader(own code) = the exe's base");
    base = (PVOID)1;
    check(RtlPcToFileHeader((PVOID)(uintptr_t)0x1000, &base) == NULL && base == NULL, "RtlPcToFileHeader(unmapped address)");

    /* LoadString from the string table of the exe */
    char sa[64];
    WCHAR sw[64];
    check(LoadStringA(NULL, IDS_HELLO, sa, sizeof sa) == 5 && !strcmp(sa, "Hello"), "LoadStringA");
    check(LoadStringW(GetModuleHandleW(NULL), IDS_SECOND, sw, 64) == 12 && !wcscmp(sw, L"Second entry"), "LoadStringW");
    check(LoadStringA(NULL, IDS_BLOCK2, sa, sizeof sa) == 9 && !strcmp(sa, "Block two"), "a string in the second block");
    check(LoadStringA(NULL, IDS_FAR, sa, sizeof sa) == 7 && !strcmp(sa, "Far one"), "a string in a distant block");
    check(LoadStringA(NULL, IDS_HELLO, sa, 3) == 2 && !strcmp(sa, "He"), "LoadStringA truncates and terminates");
    check(LoadStringA(NULL, IDS_EMPTYNEIGHBOUR, sa, sizeof sa) == 3 && !strcmp(sa, "Two"), "a string after unused slots");
    check(LoadStringA(NULL, 3, sa, sizeof sa) == 0, "an unused id gives 0");
    check(LoadStringA(NULL, 5000, sa, sizeof sa) == 0 && GetLastError() == ERROR_RESOURCE_NAME_NOT_FOUND, "a missing block");
    LPCWSTR direct = NULL;
    check(LoadStringW(NULL, IDS_HELLO, (LPWSTR)&direct, 0) == 5 && direct && !wcsncmp(direct, L"Hello", 5),
          "LoadStringW with cch 0 returns a pointer into the resource");

    /* keyboard layouts and display devices */
    check(GetKeyboardLayoutList(0, NULL) == 1, "GetKeyboardLayoutList(0) counts 1");
    HKL kl[4] = {0};
    check(GetKeyboardLayoutList(4, kl) == 1 && kl[0] == GetKeyboardLayout(0), "GetKeyboardLayoutList matches GetKeyboardLayout");
    DISPLAY_DEVICEA dd;
    memset(&dd, 0, sizeof dd);
    dd.cb = sizeof dd;
    check(EnumDisplayDevicesA(NULL, 0, &dd, 0) && dd.DeviceName[0] && dd.DeviceString[0] &&
              (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE),
          "EnumDisplayDevicesA: the primary adapter");
    DISPLAY_DEVICEA mon;
    memset(&mon, 0, sizeof mon);
    mon.cb = sizeof mon;
    check(EnumDisplayDevicesA(dd.DeviceName, 0, &mon, 0) && mon.DeviceString[0], "EnumDisplayDevicesA: its monitor");
    memset(&mon, 0, sizeof mon);
    mon.cb = sizeof mon;
    check(!EnumDisplayDevicesA(NULL, 99, &mon, 0), "EnumDisplayDevicesA: no device 99");

    /* ExtEscape */
    HDC dc = CreateCompatibleDC(NULL);
    int esc = 12345;
    check(ExtEscape(dc, QUERYESCSUPPORT, sizeof esc, (LPCSTR)&esc, 0, NULL) == 0, "ExtEscape(QUERYESCSUPPORT): unsupported");
    check(ExtEscape(dc, 4242, 0, NULL, 0, NULL) == 0, "ExtEscape(unknown escape) = 0");
    DeleteDC(dc);
    check(ExtEscape(NULL, 4242, 0, NULL, 0, NULL) == 0, "ExtEscape(NULL DC) = 0");

    /* waveOut volume: with an audio server it round trips, without one it reports no driver */
    DWORD vol = 0;
    MMRESULT mr = waveOutSetVolume((HWAVEOUT)(UINT_PTR)0, 0x40008000);
    if (mr == MMSYSERR_NOERROR) {
        check(waveOutGetVolume((HWAVEOUT)(UINT_PTR)0, &vol) == MMSYSERR_NOERROR && vol == 0x40008000,
              "waveOutSetVolume / GetVolume round trip on the device");
        waveOutSetVolume((HWAVEOUT)(UINT_PTR)0, 0xFFFFFFFF);
    } else {
        check(mr == MMSYSERR_NODRIVER, "waveOutSetVolume without audio: MMSYSERR_NODRIVER");
    }
    check(waveOutGetVolume((HWAVEOUT)(UINT_PTR)0, NULL) == MMSYSERR_INVALPARAM, "waveOutGetVolume(NULL)");
    check(waveOutSetVolume((HWAVEOUT)(UINT_PTR)77, 0) == MMSYSERR_BADDEVICEID, "waveOutSetVolume(bad device id)");

    /* crypt32: no signature, no certificate */
    WCHAR self[MAX_PATH];
    GetModuleFileNameW(NULL, self, MAX_PATH);
    DWORD enc = 1, content = 1, format = 1;
    HCERTSTORE store = (HCERTSTORE)1;
    HCRYPTMSG msg = (HCRYPTMSG)1;
    BOOL ok = CryptQueryObject(CERT_QUERY_OBJECT_FILE, self, CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED,
                               CERT_QUERY_FORMAT_FLAG_BINARY, 0, &enc, &content, &format, &store, &msg, NULL);
    check(!ok && GetLastError() == (DWORD)CRYPT_E_NO_MATCH && store == NULL && msg == NULL,
          "CryptQueryObject(unsigned file): CRYPT_E_NO_MATCH, outputs cleared");
    ok = CryptQueryObject(CERT_QUERY_OBJECT_FILE, L"Z:\\no\\such\\file.dll", CERT_QUERY_CONTENT_FLAG_ALL,
                          CERT_QUERY_FORMAT_FLAG_ALL, 0, NULL, NULL, NULL, NULL, NULL, NULL);
    check(!ok && GetLastError() == ERROR_FILE_NOT_FOUND, "CryptQueryObject(missing file): ERROR_FILE_NOT_FOUND");
    check(!CryptQueryObject(CERT_QUERY_OBJECT_FILE, NULL, 0, 0, 0, NULL, NULL, NULL, NULL, NULL, NULL), "CryptQueryObject(NULL)");
    DWORD cb = 0;
    check(!CryptMsgGetParam(NULL, CMSG_SIGNER_INFO_PARAM, 0, NULL, &cb) && GetLastError() == ERROR_INVALID_HANDLE,
          "CryptMsgGetParam(no message)");
    check(CryptMsgClose(NULL), "CryptMsgClose(NULL)");
    HCERTSTORE ms = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, NULL);
    check(ms != NULL, "CertOpenStore(memory)");
    CERT_INFO ci;
    memset(&ci, 0, sizeof ci);
    check(CertFindCertificateInStore(ms, X509_ASN_ENCODING, 0, CERT_FIND_SUBJECT_CERT, &ci, NULL) == NULL &&
              GetLastError() == (DWORD)CRYPT_E_NOT_FOUND,
          "CertFindCertificateInStore(empty store): CRYPT_E_NOT_FOUND");
    check(CertFindCertificateInStore(NULL, X509_ASN_ENCODING, 0, CERT_FIND_ANY, NULL, NULL) == NULL &&
              GetLastError() == ERROR_INVALID_HANDLE,
          "CertFindCertificateInStore(NULL store)");
    check(!CertGetCertificateContextProperty(NULL, CERT_HASH_PROP_ID, NULL, &cb), "CertGetCertificateContextProperty(NULL)");
    CertCloseStore(ms, 0);
}

int main(void)
{
    test_wsa();
    test_cmdline();
    test_stream();
    test_path();
    test_rest();
    printf("win32_misc_more: %s\n", fails ? "FAILED" : "ok");
    return fails ? 1 : 0;
}
