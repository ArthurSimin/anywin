/* Probe for borderless fullscreen top-level windows under a window manager (user32_fullscreen.sh).
 *
 * Follows the sequence GLFW-based programs use: a WS_OVERLAPPEDWINDOW window is shown, then switched
 * to fullscreen by replacing its style with WS_POPUP and moving it over the whole screen with
 * SetWindowPos(HWND_TOPMOST, ..., SWP_FRAMECHANGED). While fullscreen, losing the focus minimizes the
 * window (GLFW's auto-iconify), and the WM_SIZE handler forces the window back to the screen size
 * with SetWindowPos (a pattern that used to recurse until the stack ran out).
 *
 * Prints one line per event of interest: fullscreen geometry, WM_SIZE kind, clicks, focus changes,
 * WM_CLOSE. WM_CLOSE is handled by the program (it does not call DefWindowProc): the main loop then
 * destroys the window and returns, as GLFW programs do. */
#include <windows.h>
#include <stdio.h>

static int g_full, g_close, g_sw, g_sh, g_in_size;
static HWND g_hwnd;

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_SIZE:
        printf("size %d %d %d\n", (int)wp, LOWORD(lp), HIWORD(lp));
        if (g_full && wp == SIZE_RESTORED && !g_in_size) {
            /* keeps the window at the screen size, as a fullscreen game does on every resize */
            g_in_size = 1;
            SetWindowPos(h, HWND_TOPMOST, 0, 0, g_sw, g_sh, SWP_NOACTIVATE);
            g_in_size = 0;
        }
        return 0;
    case WM_KILLFOCUS:
        printf("killfocus\n");
        if (g_full)
            ShowWindow(h, SW_MINIMIZE);
        return 0;
    case WM_SETFOCUS:
        printf("setfocus\n");
        return 0;
    case WM_LBUTTONDOWN:
        printf("click %d %d\n", (short)LOWORD(lp), (short)HIWORD(lp));
        SetCapture(h);
        return 0;
    case WM_LBUTTONUP:
        printf("release %d %d\n", (short)LOWORD(lp), (short)HIWORD(lp));
        ReleaseCapture();
        return 0;
    case WM_CLOSE:
        printf("close\n");
        g_close = 1;
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r;
        GetClientRect(h, &r);
        HBRUSH b = CreateSolidBrush(RGB(0, 0, 255));
        FillRect(dc, &r, b);
        DeleteObject(b);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_DESTROY:
        printf("destroy\n");
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

static void pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    while ((LONG)(end - GetTickCount()) > 0 && !g_close) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    }
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE prev, LPSTR cmd, int show)
{
    (void)prev, (void)cmd, (void)show;
    setvbuf(stdout, NULL, _IONBF, 0);
    WNDCLASSW wc = {0};
    wc.style = CS_OWNDC | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = proc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = L"FullscreenProbe";
    RegisterClassW(&wc);
    g_sw = GetSystemMetrics(SM_CXSCREEN);
    g_sh = GetSystemMetrics(SM_CYSCREEN);
    g_hwnd = CreateWindowExW(WS_EX_APPWINDOW, L"FullscreenProbe", L"Fullscreen Probe",
                             WS_OVERLAPPEDWINDOW | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 50, 50, 320, 240, NULL, NULL,
                             hi, NULL);
    ShowWindow(g_hwnd, SW_SHOW);
    SetForegroundWindow(g_hwnd);
    SetFocus(g_hwnd);
    pump(800);

    /* GLFW's switch to a monitor */
    LONG style = GetWindowLongW(g_hwnd, GWL_STYLE);
    style &= ~WS_OVERLAPPEDWINDOW;
    style |= WS_POPUP;
    SetWindowLongW(g_hwnd, GWL_STYLE, style);
    g_full = 1;
    SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, g_sw, g_sh,
                 SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOCOPYBITS | SWP_FRAMECHANGED);
    RECT r, c;
    GetWindowRect(g_hwnd, &r);
    GetClientRect(g_hwnd, &c);
    printf("fullscreen %ld %ld %ld %ld client %ld %ld\n", r.left, r.top, r.right, r.bottom, c.right, c.bottom);

    DWORD end = GetTickCount() + 15000;
    while (!g_close && (LONG)(end - GetTickCount()) > 0)
        pump(100);
    printf("iconic %d\n", IsIconic(g_hwnd) ? 1 : 0);
    DestroyWindow(g_hwnd);
    printf("exit close=%d\n", g_close);
    return 0;
}
