/* SuperTuxKart bring-up (wC): USER32 / GDI32 / IMM32 / SETUPAPI / HID / SHELL32 entry points that SDL2 uses.
 * Prints "ok NAME" / "FAIL NAME" lines; exits 0 when everything passed. */
#include <windows.h>
#include <dbt.h>
#include <stdio.h>
#include <string.h>

typedef LONG(WINAPI *CDSEX)(LPCWSTR, DEVMODEW *, HWND, DWORD, LPVOID);
static int fails;
#define CHECK(name, cond) do { if (cond) printf("ok %s\n", name); else { printf("FAIL %s (line %d)\n", name, __LINE__); fails++; } } while (0)

static int mon_calls;
static BOOL CALLBACK mon_cb(HMONITOR m, HDC dc, LPRECT r, LPARAM d)
{
    mon_calls++;
    *(RECT *)d = *r;
    return TRUE;
}

static LRESULT CALLBACK wp(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }

/* the SETUPAPI / HID prototypes, declared by hand (no ddk headers needed) */
typedef struct { DWORD cbSize; GUID g; DWORD f; ULONG_PTR r; } SPDID;
__declspec(dllimport) HANDLE WINAPI SetupDiGetClassDevsA(const GUID *, PCSTR, HWND, DWORD);
__declspec(dllimport) BOOL WINAPI SetupDiEnumDeviceInterfaces(HANDLE, void *, const GUID *, DWORD, SPDID *);
__declspec(dllimport) BOOL WINAPI SetupDiEnumDeviceInfo(HANDLE, DWORD, void *);
__declspec(dllimport) BOOL WINAPI SetupDiDestroyDeviceInfoList(HANDLE);
__declspec(dllimport) void WINAPI HidD_GetHidGuid(GUID *);
__declspec(dllimport) BOOL WINAPI HidD_GetAttributes(HANDLE, void *);

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    /* ---- display devices ---- */
    DISPLAY_DEVICEW dd;
    memset(&dd, 0, sizeof dd);
    dd.cb = sizeof dd;
    CHECK("EnumDisplayDevicesW adapter 0", EnumDisplayDevicesW(NULL, 0, &dd, 0));
    CHECK("adapter name", wcscmp(dd.DeviceName, L"\\\\.\\DISPLAY1") == 0);
    CHECK("adapter flags attached+primary", (dd.StateFlags & 5) == 5);
    DISPLAY_DEVICEW mon;
    memset(&mon, 0, sizeof mon);
    mon.cb = sizeof mon;
    CHECK("EnumDisplayDevicesW monitor 0", EnumDisplayDevicesW(dd.DeviceName, 0, &mon, 0));
    CHECK("monitor attached", (mon.StateFlags & 1) != 0);
    memset(&mon, 0, sizeof mon);
    mon.cb = sizeof mon;
    CHECK("EnumDisplayDevicesW adapter 1 fails", !EnumDisplayDevicesW(NULL, 1, &mon, 0));

    DEVMODEW dm;
    memset(&dm, 0, sizeof dm);
    dm.dmSize = sizeof dm;
    CHECK("sizeof(DEVMODEW)", sizeof(DEVMODEW) == 220);
    CHECK("EnumDisplaySettingsW current", EnumDisplaySettingsW(dd.DeviceName, ENUM_CURRENT_SETTINGS, &dm));
    CHECK("dmSize", dm.dmSize == sizeof dm);
    CHECK("mode 32bpp 60Hz", dm.dmBitsPerPel == 32 && dm.dmDisplayFrequency == 60);
    CHECK("mode matches GetSystemMetrics", (int)dm.dmPelsWidth == GetSystemMetrics(SM_CXSCREEN) && (int)dm.dmPelsHeight == GetSystemMetrics(SM_CYSCREEN));
    printf("  screen %lux%lu\n", dm.dmPelsWidth, dm.dmPelsHeight);
    DEVMODEW m0, m1;
    memset(&m0, 0, sizeof m0); m0.dmSize = sizeof m0;
    memset(&m1, 0, sizeof m1); m1.dmSize = sizeof m1;
    CHECK("mode 0", EnumDisplaySettingsW(dd.DeviceName, 0, &m0));
    CHECK("mode 1 does not exist", !EnumDisplaySettingsW(dd.DeviceName, 1, &m1));

    CDSEX cds = (CDSEX)GetProcAddress(GetModuleHandleA("user32.dll"), "ChangeDisplaySettingsExW");
    CHECK("ChangeDisplaySettingsExW exported", cds != NULL);
    if (cds) {
        CHECK("CDS current mode ok", cds(dd.DeviceName, &dm, NULL, CDS_FULLSCREEN, NULL) == DISP_CHANGE_SUCCESSFUL);
        CHECK("CDS NULL resets", cds(dd.DeviceName, NULL, NULL, 0, NULL) == DISP_CHANGE_SUCCESSFUL);
        DEVMODEW other = dm;
        other.dmPelsWidth += 100;
        other.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
        CHECK("CDS other mode refused", cds(dd.DeviceName, &other, NULL, CDS_FULLSCREEN, NULL) == DISP_CHANGE_BADMODE);
    }

    RECT mr = {0};
    CHECK("EnumDisplayMonitors", EnumDisplayMonitors(NULL, NULL, mon_cb, (LPARAM)&mr) && mon_calls == 1);
    CHECK("monitor rect", mr.right == (int)dm.dmPelsWidth && mr.bottom == (int)dm.dmPelsHeight);
    MONITORINFOEXW mi;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    HMONITOR hm = MonitorFromPoint((POINT){1, 1}, MONITOR_DEFAULTTOPRIMARY);
    CHECK("GetMonitorInfoW", GetMonitorInfoW(hm, (MONITORINFO *)&mi) && mi.dwFlags == MONITORINFOF_PRIMARY);
    CHECK("monitor device name", wcscmp(mi.szDevice, dd.DeviceName) == 0);

    /* ---- GDI: display DC, DIB sections, gamma ---- */
    HDC sdc = GetDC(NULL);
    CHECK("GetDC(NULL)", sdc != NULL);
    CHECK("screen DC HORZRES", GetDeviceCaps(sdc, HORZRES) == (int)dm.dmPelsWidth);
    CHECK("ReleaseDC(NULL)", ReleaseDC(NULL, sdc) == 1);
    HDC ddc = CreateDCW(L"DISPLAY", dd.DeviceName, NULL, NULL);
    CHECK("CreateDCW DISPLAY", ddc != NULL && GetDeviceCaps(ddc, BITSPIXEL) == 32);
    WORD ramp[3][256];
    CHECK("GetDeviceGammaRamp linear", GetDeviceGammaRamp(ddc, ramp) && ramp[0][0] == 0 && ramp[1][128] == 128 * 257 && ramp[2][255] == 65535);
    CHECK("SetDeviceGammaRamp identity", SetDeviceGammaRamp(ddc, ramp));
    WORD dark[3][256];
    for (int c = 0; c < 3; c++) for (int i = 0; i < 256; i++) dark[c][i] = (WORD)(i * 100);
    CHECK("SetDeviceGammaRamp non-linear refused", !SetDeviceGammaRamp(ddc, dark));
    DWORD pl = MAX_PATH; WCHAR pn[MAX_PATH];
    CHECK("GetICMProfileW fails", !GetICMProfileW(ddc, &pl, pn));
    DeleteDC(ddc);

    BITMAPV4HEADER bi;
    memset(&bi, 0, sizeof bi);
    bi.bV4Size = sizeof bi; bi.bV4Width = 16; bi.bV4Height = -16; bi.bV4Planes = 1; bi.bV4BitCount = 32;
    bi.bV4V4Compression = BI_BITFIELDS;
    bi.bV4RedMask = 0x00FF0000; bi.bV4GreenMask = 0x0000FF00; bi.bV4BlueMask = 0x000000FF; bi.bV4AlphaMask = 0xFF000000;
    void *bits = NULL;
    HBITMAP dib = CreateDIBSection(NULL, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
    CHECK("CreateDIBSection top-down", dib != NULL && bits != NULL);
    BITMAPINFOHEADER b2 = {sizeof b2, 4, 4, 1, 32, BI_RGB};
    void *bits2 = NULL;
    HBITMAP dib2 = CreateDIBSection(NULL, (BITMAPINFO *)&b2, DIB_RGB_COLORS, &bits2, NULL, 0);
    CHECK("CreateDIBSection bottom-up", dib2 != NULL && bits2 != NULL);
    BITMAPINFOHEADER b3 = {sizeof b3, 4, 4, 1, 24, BI_RGB};
    CHECK("CreateDIBSection 24bpp refused", CreateDIBSection(NULL, (BITMAPINFO *)&b3, DIB_RGB_COLORS, &(void *){0}, NULL, 0) == NULL);
    if (dib && bits && dib2) {
        DWORD *p = bits;
        for (int i = 0; i < 16 * 16; i++) p[i] = 0xFF112233;
        HDC mdc = CreateCompatibleDC(NULL);
        HGDIOBJ old = SelectObject(mdc, dib);
        CHECK("SelectObject DIB", old != NULL);
        CHECK("GetPixel from DIB", GetPixel(mdc, 3, 3) == RGB(0x11, 0x22, 0x33));
        SetPixel(mdc, 5, 5, RGB(255, 0, 0));
        CHECK("SetPixel writes the DIB memory", (p[5 * 16 + 5] & 0xFFFFFF) == 0xFF0000);
        DWORD *q = bits2; /* bottom-up: first row in memory is the bottom row */
        HDC mdc2 = CreateCompatibleDC(NULL);
        SelectObject(mdc2, dib2);
        SetPixel(mdc2, 0, 3, RGB(1, 2, 3)); /* bottom row (y = 3) -> memory row 0 */
        CHECK("bottom-up DIB row order", (q[0] & 0xFFFFFF) == 0x010203);
        CHECK("BitBlt DIB -> DIB", BitBlt(mdc2, 0, 0, 4, 4, mdc, 0, 0, SRCCOPY) && GetPixel(mdc2, 1, 1) == RGB(0x11, 0x22, 0x33));
        SelectObject(mdc, old);
        DeleteDC(mdc2);
        DeleteDC(mdc);

        /* ---- icons ---- */
        for (int i = 0; i < 16 * 16; i++) p[i] = 0x80FF0000; /* half transparent red, premultiplied or not */
        HBITMAP mask = CreateBitmap(16, 16, 1, 1, NULL);
        ICONINFO ii = {TRUE, 0, 0, mask, dib};
        HICON ic = CreateIconIndirect(&ii);
        CHECK("CreateIconIndirect icon", ic != NULL);
        ICONINFO ci = {FALSE, 3, 4, mask, dib};
        HICON cur = CreateIconIndirect(&ci);
        CHECK("CreateIconIndirect cursor", cur != NULL);
        HICON cp = (HICON)CopyImage(ic, IMAGE_ICON, 32, 32, 0);
        CHECK("CopyImage icon scaled", cp != NULL && cp != ic);
        HBITMAP bc = (HBITMAP)CopyImage(dib, IMAGE_BITMAP, 8, 8, 0);
        CHECK("CopyImage bitmap scaled", bc != NULL);
        CHECK("DestroyIcon", DestroyIcon(cp) && DestroyIcon(ic) && DestroyIcon(cur));
        DeleteObject(bc);
        DeleteObject(mask);
    }
    if (dib) DeleteObject(dib);
    if (dib2) DeleteObject(dib2);

    /* ---- windows ---- */
    WNDCLASSEXW wc = {sizeof wc};
    wc.lpfnWndProc = wp; wc.hInstance = GetModuleHandleW(NULL); wc.lpszClassName = L"stkuser";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassExW(&wc);
    HWND w = CreateWindowExW(0, L"stkuser", L"stk user probe", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 320, 240, NULL, NULL, wc.hInstance, NULL);
    CHECK("window", w != NULL);
    CHECK("implicit WS_EX_WINDOWEDGE", (GetWindowLongW(w, GWL_EXSTYLE) & WS_EX_WINDOWEDGE) != 0);
    MSG msg;
    for (int i = 0; i < 20; i++) { while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg); Sleep(20); }
    HDC wdc = GetDC(w); /* live DC: stays valid while the window geometry changes */
    SetWindowPos(w, NULL, 60, 60, 400, 300, SWP_NOZORDER);
    for (int i = 0; i < 10; i++) { while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg); Sleep(10); }
    HBRUSH red = CreateSolidBrush(RGB(255, 0, 0));
    RECT cr; GetClientRect(w, &cr);
    FillRect(wdc, &cr, red);
    CHECK("window DC survives resize", GetPixel(wdc, cr.right - 2, cr.bottom - 2) == RGB(255, 0, 0));
    ReleaseDC(w, wdc);
    DeleteObject(red);
    CHECK("GetMenu no menu", GetMenu(w) == NULL);

    HANDLE hook = SetWindowsHookExW(WH_KEYBOARD_LL, (HOOKPROC)wp, GetModuleHandleW(NULL), 0);
    CHECK("SetWindowsHookExW", hook != NULL);
    CHECK("CallNextHookEx", CallNextHookEx(hook, 0, 0, 0) == 0);
    CHECK("UnhookWindowsHookEx", UnhookWindowsHookEx(hook));
    CHECK("UnhookWindowsHookEx twice fails", !UnhookWindowsHookEx(hook));
    DEV_BROADCAST_DEVICEINTERFACE_W filter;
    memset(&filter, 0, sizeof filter);
    filter.dbcc_size = sizeof filter; filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    HDEVNOTIFY dn = RegisterDeviceNotificationW(w, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
    CHECK("RegisterDeviceNotificationW", dn != NULL && UnregisterDeviceNotification(dn));
    CHECK("AttachThreadInput", AttachThreadInput(GetCurrentThreadId() + 1, GetCurrentThreadId(), TRUE));
    DWORD seq = GetClipboardSequenceNumber();
    if (OpenClipboard(w)) { EmptyClipboard(); CloseClipboard(); }
    CHECK("GetClipboardSequenceNumber advances", GetClipboardSequenceNumber() != seq);
    SetWindowLongW(w, GWL_EXSTYLE, GetWindowLongW(w, GWL_EXSTYLE) | WS_EX_LAYERED);
    CHECK("SetLayeredWindowAttributes alpha", SetLayeredWindowAttributes(w, 0, 128, LWA_ALPHA));
    CHECK("SetWindowRgn(NULL)", SetWindowRgn(w, NULL, TRUE) != 0);

    /* ---- clip cursor ---- */
    RECT sc; GetClipCursor(&sc);
    CHECK("GetClipCursor default = screen", sc.right == (int)dm.dmPelsWidth && sc.bottom == (int)dm.dmPelsHeight);
    POINT o = {0, 0}; ClientToScreen(w, &o);
    RECT want = {o.x + 10, o.y + 10, o.x + 100, o.y + 100}, got;
    CHECK("ClipCursor", ClipCursor(&want));
    CHECK("GetClipCursor returns it", GetClipCursor(&got) && got.left == want.left && got.bottom == want.bottom);
    printf("  clip window at %ld,%ld\n", o.x, o.y);
    SetCursorPos(o.x + 20, o.y + 20);
    for (int i = 0; i < 10; i++) { while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg); Sleep(10); }
    POINT cp; GetCursorPos(&cp);
    CHECK("SetCursorPos", cp.x == o.x + 20 && cp.y == o.y + 20);
    SetCursorPos(o.x + 5000, o.y + 5000);
    for (int i = 0; i < 10; i++) { while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg); Sleep(10); }
    GetCursorPos(&cp);
    printf("  cursor %ld,%ld\n", cp.x, cp.y); CHECK("pointer confined to the clip window", cp.x < o.x + 401 && cp.y < o.y + 301);
    CHECK("ClipCursor(NULL)", ClipCursor(NULL) && GetClipCursor(&got) && got.right == (int)dm.dmPelsWidth);
    HCURSOR old_cur = SetCursor(NULL);
    SetCursor(LoadCursor(NULL, IDC_HAND));
    (void)old_cur;

    /* ---- raw input: unavailable, cleanly ---- */
    RAWINPUTDEVICE rid = {0x01, 0x02, 0, NULL};
    CHECK("RegisterRawInputDevices fails", !RegisterRawInputDevices(&rid, 1, sizeof rid));
    UINT n = 5;
    CHECK("GetRawInputDeviceList empty", GetRawInputDeviceList(NULL, &n, sizeof(RAWINPUTDEVICELIST)) == 0 && n == 0);
    UINT sz = 0;
    CHECK("GetRawInputData fails", GetRawInputData((HRAWINPUT)1, RID_INPUT, NULL, &sz, sizeof(RAWINPUTHEADER)) == (UINT)-1);

    /* ---- IMM / shell drag ---- */
    CHECK("ImmAssociateContext", ImmAssociateContext(w, NULL) == NULL);
    CHECK("ImmNotifyIME", !ImmNotifyIME(NULL, 1, 0, 0));
    CHECK("ImmGetCandidateListW", ImmGetCandidateListW(NULL, 0, NULL, 0) == 0);
    DragAcceptFiles(w, TRUE);
    WCHAR fn[16];
    CHECK("DragQueryFileW", DragQueryFileW((HDROP)1, 0, fn, 16) == 0);
    DragFinish((HDROP)1);

    /* ---- SETUPAPI / HID ---- */
    GUID hg;
    HidD_GetHidGuid(&hg);
    CHECK("HID GUID", hg.Data1 == 0x4D1E55B2 && hg.Data2 == 0xF16F && hg.Data3 == 0x11CF && hg.Data4[0] == 0x88);
    HANDLE set = SetupDiGetClassDevsA(&hg, NULL, NULL, 0x12 /* PRESENT | DEVICEINTERFACE */);
    CHECK("SetupDiGetClassDevsA", set != INVALID_HANDLE_VALUE && set != NULL);
    SPDID did; did.cbSize = sizeof did;
    CHECK("SetupDiEnumDeviceInterfaces: no items", !SetupDiEnumDeviceInterfaces(set, NULL, &hg, 0, &did) && GetLastError() == ERROR_NO_MORE_ITEMS);
    CHECK("SetupDiEnumDeviceInfo: no items", !SetupDiEnumDeviceInfo(set, 0, &did) && GetLastError() == ERROR_NO_MORE_ITEMS);
    CHECK("SetupDiDestroyDeviceInfoList", SetupDiDestroyDeviceInfoList(set));
    CHECK("HidD_GetAttributes fails", !HidD_GetAttributes(NULL, &did));

    DestroyWindow(w);
    printf(fails ? "stk_user_probe: %d FAILED\n" : "stk_user_probe: all ok\n", fails);
    return fails ? 1 : 0;
}
