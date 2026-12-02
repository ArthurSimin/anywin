/* In-process Windows hooks and UpdateLayeredWindow.
 * Part 1 (synchronous): WH_CALLWNDPROC / WH_CALLWNDPROCRET around SendMessage, hook chains and
 * CallNextHookEx, UnhookWindowsHookEx, WH_GETMESSAGE (sees and may change a message, PM_REMOVE /
 * PM_NOREMOVE), WH_KEYBOARD (a nonzero result discards the key), argument errors, UpdateLayeredWindow.
 * Part 2 (driven by xdotool, see user32_hook.sh): WH_KEYBOARD_LL sees real key events and can
 * swallow one, WH_MOUSE_LL sees motion and button events. The window title is "hook-probe". */
#include <windows.h>
#include <stdio.h>
#include <string.h>

static int fails;
static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    fflush(stdout);
    if (!ok)
        fails++;
}

static HWND g_win;
static int seen_keydown[256];

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_USER + 1: return 77;
    case WM_KEYDOWN:
        if (w < 256)
            seen_keydown[w]++;
        if (w == VK_RETURN)
            PostQuitMessage(0);
        return 0;
    case WM_TIMER: PostQuitMessage(1); return 0;
    case WM_DESTROY:
        if (h == g_win)
            PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

/* ---- part 1 hooks ---- */
static int cwp_count, cwp_chain_count, cwp_chain_next = 1, cwp_nested;
static CWPSTRUCT cwp_last;
static LRESULT ret_seen;
static int ret_count;

static LRESULT CALLBACK cwp_old(int code, WPARAM w, LPARAM l)
{
    if (code == HC_ACTION && ((CWPSTRUCT *)l)->message == WM_USER + 1)
        cwp_chain_count++;
    return CallNextHookEx(NULL, code, w, l);
}

static HHOOK h_cwp_new;
static LRESULT CALLBACK cwp_new(int code, WPARAM w, LPARAM l)
{
    CWPSTRUCT *c = (CWPSTRUCT *)l;
    if (code == HC_ACTION && c->message == WM_USER + 1) {
        cwp_count++;
        cwp_last = *c;
        if (w != 1)
            cwp_last.message = 0;
        SendMessageA(g_win, WM_USER + 5, 0, 0); /* must not recurse into this hook */
        cwp_nested++;
    }
    return cwp_chain_next ? CallNextHookEx(h_cwp_new, code, w, l) : 0;
}

static LRESULT CALLBACK cwpret_proc(int code, WPARAM w, LPARAM l)
{
    CWPRETSTRUCT *c = (CWPRETSTRUCT *)l;
    if (code == HC_ACTION && c->message == WM_USER + 1) {
        ret_count++;
        ret_seen = c->lResult;
    }
    return CallNextHookEx(NULL, code, w, l);
}

static int gm_count, gm_remove_flag = -1;
static LRESULT CALLBACK getmsg_proc(int code, WPARAM w, LPARAM l)
{
    MSG *m = (MSG *)l;
    if (code == HC_ACTION && m->message == WM_USER + 2) {
        gm_count++;
        gm_remove_flag = (int)w;
        m->wParam = 99;
    }
    return CallNextHookEx(NULL, code, w, l);
}

/* a newer WH_GETMESSAGE hook that passes NULL (or its own, just unhooked, handle) to CallNextHookEx:
 * Windows ignores the handle, so the older hook must still run */
static int gm2_count, gm2_unhook;
static HHOOK h_gm2;
static LRESULT CALLBACK getmsg_proc2(int code, WPARAM w, LPARAM l)
{
    if (code == HC_ACTION && ((MSG *)l)->message == WM_USER + 2) {
        gm2_count++;
        if (gm2_unhook) {
            UnhookWindowsHookEx(h_gm2);
            return CallNextHookEx(h_gm2, code, w, l);
        }
    }
    return CallNextHookEx(NULL, code, w, l);
}

static int kb_calls;
static LRESULT CALLBACK kb_proc(int code, WPARAM w, LPARAM l)
{
    if (code == HC_ACTION) {
        kb_calls++;
        if (w == 'X')
            return 1; /* discard */
    }
    return CallNextHookEx(NULL, code, w, l);
}

/* ---- part 2 hooks ---- */
static int ll_down[256], ll_up[256];
static int ll_mouse_move, ll_lbutton_down, ll_lbutton_up;
static LONG ll_move_x, ll_move_y;
static LRESULT CALLBACK ll_kb(int code, WPARAM w, LPARAM l)
{
    if (code == HC_ACTION) {
        KBDLLHOOKSTRUCT *k = (KBDLLHOOKSTRUCT *)l;
        if (k->vkCode < 256) {
            if (w == WM_KEYDOWN || w == WM_SYSKEYDOWN)
                ll_down[k->vkCode]++;
            else
                ll_up[k->vkCode]++;
        }
        if (k->vkCode == 'B')
            return 1; /* swallow */
    }
    return CallNextHookEx(NULL, code, w, l);
}

static LRESULT CALLBACK ll_mouse(int code, WPARAM w, LPARAM l)
{
    if (code == HC_ACTION) {
        MSLLHOOKSTRUCT *m = (MSLLHOOKSTRUCT *)l;
        if (w == WM_MOUSEMOVE) {
            ll_mouse_move++;
            ll_move_x = m->pt.x;
            ll_move_y = m->pt.y;
        } else if (w == WM_LBUTTONDOWN) {
            ll_lbutton_down++;
        } else if (w == WM_LBUTTONUP) {
            ll_lbutton_up++;
        }
    }
    return CallNextHookEx(NULL, code, w, l);
}

static int post_then_drain(UINT first, WPARAM fw)
{
    /* posts `first` and a marker, drains until the marker; returns how many `first` arrived */
    int got = 0;
    PostMessageA(g_win, first, fw, 1);
    PostMessageA(g_win, WM_USER + 3, 0, 0);
    MSG m;
    for (int guard = 0; guard < 1000; guard++) {
        if (!PeekMessageA(&m, NULL, 0, 0, PM_REMOVE))
            continue;
        if (m.message == first && m.wParam == fw)
            got++;
        if (m.message == WM_USER + 3)
            break;
        DispatchMessageA(&m);
    }
    return got;
}

static void part1(void)
{
    HINSTANCE hi = GetModuleHandleA(NULL);
    DWORD tid = GetCurrentThreadId();

    /* argument errors */
    check(SetWindowsHookExA(WH_GETMESSAGE, getmsg_proc, NULL, 0) == NULL && GetLastError() == ERROR_HOOK_NEEDS_HMOD,
          "global hook without a module: ERROR_HOOK_NEEDS_HMOD");
    check(SetWindowsHookExA(99, getmsg_proc, hi, tid) == NULL && GetLastError() == ERROR_INVALID_HOOK_FILTER,
          "invalid hook id: ERROR_INVALID_HOOK_FILTER");
    check(SetWindowsHookExA(WH_GETMESSAGE, NULL, hi, tid) == NULL && GetLastError() == ERROR_INVALID_FILTER_PROC,
          "NULL procedure: ERROR_INVALID_FILTER_PROC");
    check(SetWindowsHookExA(WH_KEYBOARD_LL, ll_kb, hi, tid) == NULL, "low-level hooks are global only");
    check(SetWindowsHookExA(WH_JOURNALRECORD, getmsg_proc, hi, 0) == NULL, "journal hooks are not supported");
    check(!UnhookWindowsHookEx((HHOOK)0x1234), "unhooking a bogus handle fails");
    check(GetLastError() == ERROR_INVALID_HOOK_HANDLE, "  with ERROR_INVALID_HOOK_HANDLE");

    /* WH_CALLWNDPROC + WH_CALLWNDPROCRET around SendMessage */
    HHOOK h_old = SetWindowsHookExA(WH_CALLWNDPROC, cwp_old, hi, tid);
    h_cwp_new = SetWindowsHookExW(WH_CALLWNDPROC, cwp_new, hi, tid);
    HHOOK h_ret = SetWindowsHookExA(WH_CALLWNDPROCRET, cwpret_proc, hi, tid);
    check(h_old && h_cwp_new && h_ret, "install three hooks");
    LRESULT r = SendMessageA(g_win, WM_USER + 1, 11, 22);
    check(r == 77, "the window procedure still answers");
    check(cwp_count == 1 && cwp_last.message == WM_USER + 1 && cwp_last.wParam == 11 && cwp_last.lParam == 22 &&
              cwp_last.hwnd == g_win,
          "WH_CALLWNDPROC sees the message (CWPSTRUCT)");
    check(cwp_nested == 1, "a hook that sends a message does not recurse into itself");
    check(cwp_chain_count == 1, "CallNextHookEx runs the next (older) hook");
    check(ret_count == 1 && ret_seen == 77, "WH_CALLWNDPROCRET sees the result (CWPRETSTRUCT.lResult)");
    cwp_chain_next = 0;
    SendMessageA(g_win, WM_USER + 1, 0, 0);
    check(cwp_count == 2 && cwp_chain_count == 1, "a hook that does not call CallNextHookEx ends the chain");
    cwp_chain_next = 1;
    check(UnhookWindowsHookEx(h_cwp_new), "UnhookWindowsHookEx");
    SendMessageA(g_win, WM_USER + 1, 0, 0);
    check(cwp_count == 2 && cwp_chain_count == 2, "after unhooking the newest, the older one is first");
    check(!UnhookWindowsHookEx(h_cwp_new), "unhooking twice fails");
    UnhookWindowsHookEx(h_old);
    UnhookWindowsHookEx(h_ret);
    SendMessageA(g_win, WM_USER + 1, 0, 0);
    check(cwp_chain_count == 2 && cwp_count == 2 && ret_count == 3, "no calls once everything is unhooked");

    /* WH_GETMESSAGE */
    HHOOK h_gm = SetWindowsHookExA(WH_GETMESSAGE, getmsg_proc, hi, tid);
    PostMessageA(g_win, WM_USER + 2, 1, 2);
    MSG m;
    memset(&m, 0, sizeof m);
    BOOL got = PeekMessageA(&m, g_win, WM_USER + 2, WM_USER + 2, PM_NOREMOVE);
    check(got && gm_count == 1 && gm_remove_flag == PM_NOREMOVE, "WH_GETMESSAGE sees PM_NOREMOVE");
    memset(&m, 0, sizeof m);
    got = PeekMessageA(&m, g_win, WM_USER + 2, WM_USER + 2, PM_REMOVE);
    check(got && gm_remove_flag == PM_REMOVE && m.message == WM_USER + 2, "WH_GETMESSAGE sees PM_REMOVE");
    check(m.wParam == 99, "WH_GETMESSAGE may change the message");
    h_gm2 = SetWindowsHookExA(WH_GETMESSAGE, getmsg_proc2, hi, tid);
    int gm_before = gm_count;
    PostMessageA(g_win, WM_USER + 2, 1, 2);
    got = PeekMessageA(&m, g_win, WM_USER + 2, WM_USER + 2, PM_REMOVE);
    check(got && gm2_count == 1 && gm_count == gm_before + 1, "CallNextHookEx(NULL, ...) continues the chain");
    gm2_unhook = 1;
    PostMessageA(g_win, WM_USER + 2, 1, 2);
    got = PeekMessageA(&m, g_win, WM_USER + 2, WM_USER + 2, PM_REMOVE);
    check(got && gm2_count == 2 && gm_count == gm_before + 2, "a hook that unhooks itself still reaches the next one");
    UnhookWindowsHookEx(h_gm);

    /* WH_KEYBOARD */
    HHOOK h_kb = SetWindowsHookExA(WH_KEYBOARD, kb_proc, hi, tid);
    check(h_kb != NULL, "install WH_KEYBOARD");
    int x = post_then_drain(WM_KEYDOWN, 'X');
    int y = post_then_drain(WM_KEYDOWN, 'Y');
    check(x == 0, "a WH_KEYBOARD hook returning nonzero discards the key message");
    check(y == 1 && kb_calls >= 2, "other keys pass through");
    UnhookWindowsHookEx(h_kb);
    check(post_then_drain(WM_KEYDOWN, 'X') == 1, "after unhooking, X arrives");

    /* UpdateLayeredWindow */
    BLENDFUNCTION bf = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    POINT pt = {300, 300}, src = {0, 0};
    SIZE sz = {64, 48};
    HDC mem = CreateCompatibleDC(NULL);
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = 64;
    bi.bmiHeader.biHeight = -48;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void *bits = NULL;
    HBITMAP bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    SelectObject(mem, bmp);
    for (int i = 0; i < 64 * 48; i++)
        ((DWORD *)bits)[i] = 0xFF336699; /* opaque, premultiplied: R 33 G 66 B 99 */
    HWND lw = CreateWindowExA(WS_EX_LAYERED | WS_EX_TOOLWINDOW, "hookprobe", "layered", WS_POPUP, 300, 300, 10, 10,
                              NULL, NULL, hi, NULL);
    check(lw != NULL, "create a WS_EX_LAYERED window");
    ShowWindow(lw, SW_SHOWNA);
    check(UpdateLayeredWindow(lw, NULL, &pt, &sz, mem, &src, 0, &bf, ULW_ALPHA), "UpdateLayeredWindow(ULW_ALPHA)");
    RECT rc;
    GetWindowRect(lw, &rc);
    check(rc.left == 300 && rc.top == 300 && rc.right - rc.left == 64 && rc.bottom - rc.top == 48,
          "UpdateLayeredWindow moved and sized the window");
    HDC wdc = GetWindowDC(lw);
    COLORREF px = GetPixel(wdc, 5, 5);
    check(px == RGB(0x33, 0x66, 0x99), "the window shows the source pixels");
    ReleaseDC(lw, wdc);
    BLENDFUNCTION half = {AC_SRC_OVER, 0, 128, AC_SRC_ALPHA};
    check(UpdateLayeredWindow(lw, NULL, NULL, NULL, mem, &src, 0, &half, ULW_ALPHA), "UpdateLayeredWindow with half alpha");
    wdc = GetWindowDC(lw);
    px = GetPixel(wdc, 5, 5);
    check(GetRValue(px) == 0x33 * 128 / 255 && GetBValue(px) == 0x99 * 128 / 255, "premultiplied pixels scaled by the constant alpha");
    ReleaseDC(lw, wdc);
    check(!UpdateLayeredWindow(g_win, NULL, NULL, NULL, mem, &src, 0, &bf, ULW_ALPHA) && GetLastError() == ERROR_INVALID_PARAMETER,
          "a window without WS_EX_LAYERED: ERROR_INVALID_PARAMETER");
    DestroyWindow(lw);
    DeleteObject(bmp);
    DeleteDC(mem);
}

int main(void)
{
    HINSTANCE hi = GetModuleHandleA(NULL);
    WNDCLASSA wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = wndproc;
    wc.hInstance = hi;
    wc.lpszClassName = "hookprobe";
    RegisterClassA(&wc);
    g_win = CreateWindowA("hookprobe", "hook-probe", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 300, 200, NULL, NULL, hi, NULL);
    check(g_win != NULL, "create the window");

    part1();

    /* part 2: low-level hooks, input injected by the test script */
    HHOOK hk = SetWindowsHookExA(WH_KEYBOARD_LL, ll_kb, hi, 0);
    HHOOK hm = SetWindowsHookExA(WH_MOUSE_LL, ll_mouse, hi, 0);
    check(hk && hm, "install WH_KEYBOARD_LL and WH_MOUSE_LL");
    printf("READY\n");
    fflush(stdout);
    SetTimer(g_win, 1, 8000, NULL); /* safety net */
    MSG m;
    int rc = 0;
    while (GetMessageA(&m, NULL, 0, 0)) {
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }
    rc = (int)m.wParam;
    check(rc == 0, "the Return key arrived (loop ended before the timeout)");
    check(ll_down['A'] == 1 && ll_up['A'] == 1, "WH_KEYBOARD_LL saw A down and up");
    check(ll_down['B'] == 1 && ll_up['B'] == 1, "WH_KEYBOARD_LL saw B down and up");
    check(seen_keydown['A'] == 1, "the window got A");
    check(seen_keydown['B'] == 0, "the window did not get B: the hook swallowed it");
    check(ll_down[VK_RETURN] == 1, "WH_KEYBOARD_LL saw Return");
    check(ll_mouse_move > 0 && ll_move_x >= 0 && ll_move_y >= 0, "WH_MOUSE_LL saw pointer motion");
    check(ll_lbutton_down == 1 && ll_lbutton_up == 1, "WH_MOUSE_LL saw the left button down and up");
    UnhookWindowsHookEx(hk);
    UnhookWindowsHookEx(hm);
    printf("user32_hook: %s\n", fails ? "FAILED" : "ok");
    return fails ? 1 : 0;
}
