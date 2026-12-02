/* Combo box geometry and show-after-move paint probe (built with mingw, run under the anywin runtime).
 * Covers the root cause of the PuTTY Session panel radio row: a dropdown combo's window is only as
 * tall as its closed face (CB_GETITEMHEIGHT(-1)), the height passed to CreateWindow is the dropped
 * list height only with CBS_NOINTEGRALHEIGHT (otherwise, as comctl32 v6, the list shows up to
 * CB_SETMINVISIBLE rows: PuTTY's protocol list showed 3 of its 5 entries), and a control moved after
 * creation and shown paints at its new place (no pixels left behind at the old position).
 * Also the open list: a bordered popup with a scroll bar when rows are hidden, Enter / Esc kept from
 * the dialog manager (DLGC_WANTMESSAGE) while it is open, the wheel, and CheckRadioButton leaving the
 * focus alone (PuTTY checks its "Other" radio from the combo's CBN_SELCHANGE). */
#include <windows.h>
#include <stdio.h>
#include <string.h>

#ifndef CB_SETMINVISIBLE
#define CB_SETMINVISIBLE 0x1701 /* commctrl.h, comctl32 v6 */
#endif

static int fails;

static void check(int ok, const char *what, int line)
{
    if (!ok) {
        printf("FAIL %s (line %d)\n", what, line);
        fails++;
    } else {
        printf("ok   %s\n", what);
    }
}
#define CHECK(c, what) check((c) != 0, what, __LINE__)

static void pump(void)
{
    MSG m;
    for (int i = 0; i < 200 && PeekMessageW(&m, NULL, 0, 0, PM_REMOVE); i++) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

/* number of pixels in client rect r of w that differ from the top-left background pixel */
static int ink_in(HWND w, RECT r)
{
    HDC dc = GetDC(w);
    COLORREF bg = GetPixel(dc, 0, 0), c;
    int n = 0;
    for (int y = r.top; y < r.bottom; y++)
        for (int x = r.left; x < r.right; x++) {
            c = GetPixel(dc, x, y);
            if (c != bg)
                n++;
        }
    ReleaseDC(w, dc);
    return n;
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE prev, LPSTR cmd, int show)
{
    HWND top, combo, radio;
    WNDCLASSW wc;
    memset(&wc, 0, sizeof wc);
    RECT wr, dr, cr;
    int closed, h;
    (void)prev; (void)cmd; (void)show;

    /* a window class with a background brush, as dialogs have: the parent erases what a child leaves */
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = hi;
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wc.lpszClassName = L"anywin_combo_probe";
    RegisterClassW(&wc);
    top = CreateWindowExW(0, wc.lpszClassName, L"combo-probe", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 300, 300, NULL, NULL, hi, NULL);
    CHECK(top != NULL, "top-level window created");

    /* a dropdown combo asks for 200 px: the list is 200 px tall, the window only the closed face */
    combo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                            10, 10, 150, 200, top, (HMENU)1, hi, NULL);
    CHECK(combo != NULL, "dropdown combo created");
    SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)L"Raw");
    SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)L"Telnet");
    SendMessageW(combo, CB_SETCURSEL, 1, 0);
    pump();

    closed = (int)SendMessageW(combo, CB_GETITEMHEIGHT, (WPARAM)-1, 0);
    GetWindowRect(combo, &wr);
    h = wr.bottom - wr.top;
    CHECK(closed > 0 && h == closed, "dropdown combo window is as tall as its closed face");
    CHECK(h < 100, "dropdown combo window does not keep the requested dropped height");
    CHECK(SendMessageW(combo, CB_GETCURSEL, 0, 0) == 1, "selection kept in the combo");

    {
        int ih = (int)SendMessageW(combo, CB_GETITEMHEIGHT, 0, 0);
        SendMessageW(combo, CB_GETDROPPEDCONTROLRECT, 0, (LPARAM)&dr);
        CHECK(dr.bottom - dr.top == 2 * ih + 2, "drop list fits its 2 items, not the 200 px template height");
    }

    /* a radio shown at (10,150), then moved with SetWindowPos: the new place paints, the old one is cleared */
    radio = CreateWindowExW(0, L"BUTTON", L"Raw", WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON, 10, 150, 80, 16,
                            top, (HMENU)2, hi, NULL);
    CHECK(radio != NULL, "radio created");
    pump();
    UpdateWindow(top);
    pump();
    cr.left = 10; cr.top = 150; cr.right = 90; cr.bottom = 166;
    CHECK(ink_in(top, cr) > 0, "radio paints at its creation position");
    SetWindowPos(radio, NULL, 10, 200, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    pump();
    UpdateWindow(top);
    pump();
    cr.left = 10; cr.top = 200; cr.right = 90; cr.bottom = 216;
    CHECK(ink_in(top, cr) > 0, "moved radio paints at its new position");
    cr.left = 10; cr.top = 150; cr.right = 90; cr.bottom = 166;
    CHECK(ink_in(top, cr) == 0, "nothing is left at the old position");

    /* PuTTY's protocol combo: 5 items in a template only 3 rows tall -> all 5 rows show */
    {
        HWND c5 = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                                  170, 10, 100, 60, top, (HMENU)3, hi, NULL);
        static const WCHAR *names[] = {L"Telnet", L"Rlogin", L"SUPDUP", L"Raw", L"Bare ssh-connection"};
        int ih;
        for (int i = 0; i < 5; i++)
            SendMessageW(c5, CB_ADDSTRING, 0, (LPARAM)names[i]);
        SendMessageW(c5, CB_SETCURSEL, 0, 0);
        ih = (int)SendMessageW(c5, CB_GETITEMHEIGHT, 0, 0);
        SendMessageW(c5, CB_GETDROPPEDCONTROLRECT, 0, (LPARAM)&dr);
        CHECK(dr.bottom - dr.top == 5 * ih + 2, "all 5 protocol items fit in the drop list");
        CHECK(dr.right - dr.left > 100, "drop list widens to its longest item");

        /* open: a bordered popup without a scroll bar; the dialog manager leaves Enter / Esc to it */
        SetFocus(c5);
        SendMessageW(c5, CB_SHOWDROPDOWN, TRUE, 0);
        pump();
        {
            COMBOBOXINFO ci;
            RECT lw, lc;
            MSG m;
            memset(&ci, 0, sizeof ci);
            ci.cbSize = sizeof ci;
            GetComboBoxInfo(c5, &ci);
            CHECK(ci.hwndList != NULL && IsWindowVisible(ci.hwndList), "drop list is open");
            GetWindowRect(ci.hwndList, &lw);
            GetClientRect(ci.hwndList, &lc);
            CHECK(lw.right - lw.left - lc.right == 2 && lw.bottom - lw.top - lc.bottom == 2,
                  "drop list has a 1 px border and no scroll bar");
            memset(&m, 0, sizeof m);
            m.hwnd = c5;
            m.message = WM_KEYDOWN;
            m.wParam = VK_ESCAPE;
            CHECK(SendMessageW(c5, WM_GETDLGCODE, VK_ESCAPE, (LPARAM)&m) & DLGC_WANTMESSAGE,
                  "open combo wants Esc (DLGC_WANTMESSAGE)");
            CHECK(!IsDialogMessageW(top, &m), "IsDialogMessage leaves Esc to the open combo");
            SendMessageW(c5, WM_KEYDOWN, VK_ESCAPE, 0);
            pump();
            CHECK(!SendMessageW(c5, CB_GETDROPPEDSTATE, 0, 0), "Esc closes the list");
            CHECK(!(SendMessageW(c5, WM_GETDLGCODE, VK_ESCAPE, (LPARAM)&m) & DLGC_WANTMESSAGE),
                  "closed combo leaves Esc to the dialog");
        }

        /* the wheel over the focused closed combo moves the selection */
        SendMessageW(c5, WM_MOUSEWHEEL, MAKEWPARAM(0, (WORD)(short)-120), 0);
        CHECK(SendMessageW(c5, CB_GETCURSEL, 0, 0) == 1, "wheel down selects the next item");

        /* CheckRadioButton only changes the marks */
        CreateWindowExW(0, L"BUTTON", L"SSH", WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | WS_GROUP, 170, 100, 80, 16,
                        top, (HMENU)10, hi, NULL);
        CreateWindowExW(0, L"BUTTON", L"Other", WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON, 170, 120, 80, 16, top,
                        (HMENU)11, hi, NULL);
        SetFocus(c5);
        CheckRadioButton(top, 10, 11, 11);
        CHECK(IsDlgButtonChecked(top, 11) == BST_CHECKED && GetFocus() == c5,
              "CheckRadioButton checks without taking the focus");
        DestroyWindow(c5);
    }

    /* many items: CB_SETMINVISIBLE rows and a scroll bar; CBS_NOINTEGRALHEIGHT keeps the template height */
    {
        HWND cm = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                                  170, 10, 100, 60, top, (HMENU)4, hi, NULL);
        HWND cn = CreateWindowExW(0, L"COMBOBOX", L"",
                                  WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL | CBS_NOINTEGRALHEIGHT, 170, 40,
                                  100, 150, top, (HMENU)5, hi, NULL);
        int ih, ch;
        WCHAR t[16];
        for (int i = 0; i < 40; i++) {
            wsprintfW(t, L"item %d", i);
            SendMessageW(cm, CB_ADDSTRING, 0, (LPARAM)t);
            SendMessageW(cn, CB_ADDSTRING, 0, (LPARAM)t);
        }
        CHECK(!SendMessageW(cm, CB_SETMINVISIBLE, 0, 0), "CB_SETMINVISIBLE rejects 0");
        CHECK(SendMessageW(cm, CB_SETMINVISIBLE, 8, 0), "CB_SETMINVISIBLE 8");
        ih = (int)SendMessageW(cm, CB_GETITEMHEIGHT, 0, 0);
        SendMessageW(cm, CB_GETDROPPEDCONTROLRECT, 0, (LPARAM)&dr);
        CHECK(dr.bottom - dr.top == 8 * ih + 2, "40 items show CB_SETMINVISIBLE (8) rows");
        ch = (int)SendMessageW(cn, CB_GETITEMHEIGHT, (WPARAM)-1, 0);
        SendMessageW(cn, CB_GETDROPPEDCONTROLRECT, 0, (LPARAM)&dr);
        CHECK(dr.bottom - dr.top == 150 - ch, "CBS_NOINTEGRALHEIGHT keeps the template height");

        SendMessageW(cm, CB_SHOWDROPDOWN, TRUE, 0);
        pump();
        {
            COMBOBOXINFO ci;
            SCROLLINFO si;
            memset(&ci, 0, sizeof ci);
            ci.cbSize = sizeof ci;
            GetComboBoxInfo(cm, &ci);
            memset(&si, 0, sizeof si);
            si.cbSize = sizeof si;
            si.fMask = SIF_ALL;
            CHECK(ci.hwndList && GetScrollInfo(ci.hwndList, SB_VERT, &si) && si.nMax == 39 && si.nPage == 8 &&
                      si.nPos == 0,
                  "open list has a scroll bar over the 40 items, 8 per page");
            SendMessageW(ci.hwndList, WM_VSCROLL, SB_PAGEDOWN, 0);
            CHECK(SendMessageW(cm, CB_GETTOPINDEX, 0, 0) == 8, "page down scrolls the list by 8 rows");
            SendMessageW(cm, WM_MOUSEWHEEL, MAKEWPARAM(0, 120), 0);
            CHECK(SendMessageW(cm, CB_GETTOPINDEX, 0, 0) == 5, "wheel up scrolls the open list by 3 rows");
            memset(&si, 0, sizeof si);
            si.cbSize = sizeof si;
            si.fMask = SIF_POS;
            GetScrollInfo(ci.hwndList, SB_VERT, &si);
            CHECK(si.nPos == 5, "scroll bar follows the list");
        }
        SendMessageW(cm, CB_SHOWDROPDOWN, FALSE, 0);
        DestroyWindow(cm);
        DestroyWindow(cn);
    }

    printf("core_combo: %d failures\n", fails);
    return fails ? 1 : 0;
}
