/* DirectInput 8 probe: the system keyboard (c_dfDIKeyboard) and mouse (c_dfDIMouse2), buffered and
 * immediate data. Driven by tests/dinput8.sh with xdotool; prints one line per check and event:
 *   enum <keyboards> <mice>           devices DIEDFL_ATTACHEDONLY enumerates
 *   ready fails=<n>                   setup checks done
 *   key <dik hex> down|up [state]     buffered keyboard events (state: GetDeviceState agrees)
 *   button <n> down|up                buffered mouse buttons
 *   motion <sum x> <sum y>            relative motion summed from GetDeviceState, printed at the end;
 *                                     the pointer is recentered with SetCursorPos every frame, as
 *                                     games do for mouse look, which must not cancel the motion
 * The q key ends the loop. */
#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <dinput.h>
#include <stdio.h>

static int fails;
static int nkbd, nmouse;

static BOOL CALLBACK enum_cb(LPCDIDEVICEINSTANCEW inst, void *ref)
{
    (void)ref;
    if (GET_DIDEVICE_TYPE(inst->dwDevType) == DI8DEVTYPE_KEYBOARD)
        nkbd++;
    if (GET_DIDEVICE_TYPE(inst->dwDevType) == DI8DEVTYPE_MOUSE)
        nmouse++;
    return DIENUM_CONTINUE;
}

static void check(const char *what, HRESULT hr)
{
    if (FAILED(hr)) {
        printf("fail %s %#lx\n", what, (unsigned long)hr);
        fails++;
    }
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    (void)prev;
    (void)cmd;
    setvbuf(stdout, NULL, _IONBF, 0);
    WNDCLASSW wc = {0};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = inst;
    wc.lpszClassName = L"dinput8_probe";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowW(L"dinput8_probe", L"dinput8 probe", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 640, 480,
                              NULL, NULL, inst, NULL);
    ShowWindow(hwnd, show);
    SetForegroundWindow(hwnd);

    IDirectInput8W *di = NULL;
    check("create", DirectInput8Create(inst, DIRECTINPUT_VERSION, &IID_IDirectInput8W, (void **)&di, NULL));
    if (!di)
        return 1;
    check("enum", IDirectInput8_EnumDevices(di, DI8DEVCLASS_ALL, enum_cb, NULL, DIEDFL_ATTACHEDONLY));
    printf("enum %d %d\n", nkbd, nmouse);

    IDirectInputDevice8W *kbd = NULL, *mouse = NULL;
    check("kbd", IDirectInput8_CreateDevice(di, &GUID_SysKeyboard, &kbd, NULL));
    check("mouse", IDirectInput8_CreateDevice(di, &GUID_SysMouse, &mouse, NULL));
    if (!kbd || !mouse)
        return 1;
    DIPROPDWORD buf = {{sizeof buf, sizeof buf.diph, 0, DIPH_DEVICE}, 64};
    check("kbd format", IDirectInputDevice8_SetDataFormat(kbd, &c_dfDIKeyboard));
    check("kbd coop", IDirectInputDevice8_SetCooperativeLevel(kbd, hwnd, DISCL_NONEXCLUSIVE | DISCL_FOREGROUND));
    check("kbd buffer", IDirectInputDevice8_SetProperty(kbd, DIPROP_BUFFERSIZE, &buf.diph));
    check("mouse format", IDirectInputDevice8_SetDataFormat(mouse, &c_dfDIMouse2));
    check("mouse coop", IDirectInputDevice8_SetCooperativeLevel(mouse, hwnd, DISCL_NONEXCLUSIVE | DISCL_FOREGROUND));
    check("mouse buffer", IDirectInputDevice8_SetProperty(mouse, DIPROP_BUFFERSIZE, &buf.diph));
    check("kbd acquire", IDirectInputDevice8_Acquire(kbd));
    check("mouse acquire", IDirectInputDevice8_Acquire(mouse));
    DIDEVCAPS caps = {sizeof caps};
    check("kbd caps", IDirectInputDevice8_GetCapabilities(kbd, &caps));
    if (GET_DIDEVICE_TYPE(caps.dwDevType) != DI8DEVTYPE_KEYBOARD) {
        printf("fail kbd devtype %#lx\n", (unsigned long)caps.dwDevType);
        fails++;
    }
    printf("ready fails=%d\n", fails);

    long sx = 0, sy = 0;
    int done = 0;
    DWORD start = GetTickCount();
    while (!done && GetTickCount() - start < 15000) {
        MSG m;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        DIDEVICEOBJECTDATA ev[64];
        DWORD n = 64;
        if (SUCCEEDED(IDirectInputDevice8_GetDeviceData(kbd, sizeof ev[0], ev, &n, 0))) {
            BYTE state[256];
            IDirectInputDevice8_GetDeviceState(kbd, sizeof state, state);
            for (DWORD i = 0; i < n; i++) {
                int down = (ev[i].dwData & 0x80) != 0;
                int agrees = (n == 1) && ((state[ev[i].dwOfs] & 0x80) != 0) == down;
                printf("key %02lx %s%s\n", (unsigned long)ev[i].dwOfs, down ? "down" : "up", agrees ? " state" : "");
                if (ev[i].dwOfs == DIK_Q && !down)
                    done = 1;
            }
        }
        n = 64;
        if (SUCCEEDED(IDirectInputDevice8_GetDeviceData(mouse, sizeof ev[0], ev, &n, 0)))
            for (DWORD i = 0; i < n; i++)
                if (ev[i].dwOfs >= DIMOFS_BUTTON0 && ev[i].dwOfs <= DIMOFS_BUTTON7)
                    printf("button %lu %s\n", (unsigned long)(ev[i].dwOfs - DIMOFS_BUTTON0),
                           (ev[i].dwData & 0x80) ? "down" : "up");
        DIMOUSESTATE2 ms;
        if (SUCCEEDED(IDirectInputDevice8_GetDeviceState(mouse, sizeof ms, &ms))) {
            sx += ms.lX;
            sy += ms.lY;
        }
        SetCursorPos(320, 240);
        Sleep(5);
    }
    printf("motion %ld %ld\n", sx, sy);
    IDirectInputDevice8_Unacquire(kbd);
    IDirectInputDevice8_Unacquire(mouse);
    IDirectInputDevice8_Release(kbd);
    IDirectInputDevice8_Release(mouse);
    IDirectInput8_Release(di);
    return fails;
}
