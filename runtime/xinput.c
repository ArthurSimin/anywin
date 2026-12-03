/* anywin runtime - XInput: controller queries. No gamepad is connected, so every per-controller
 * call reports ERROR_DEVICE_NOT_CONNECTED; XInputEnable is state the caller cannot observe. */
#include "aw.h"

#define ERROR_DEVICE_NOT_CONNECTED 1167

API(xinput1_4, DWORD, XInputGetState, (DWORD index, void *state))
{
    (void)index;
    (void)state;
    return ERROR_DEVICE_NOT_CONNECTED;
}

API(xinput1_4, DWORD, XInputSetState, (DWORD index, void *vibration))
{
    (void)index;
    (void)vibration;
    return ERROR_DEVICE_NOT_CONNECTED;
}

API(xinput1_4, DWORD, XInputGetCapabilities, (DWORD index, DWORD flags, void *caps))
{
    (void)index;
    (void)flags;
    (void)caps;
    return ERROR_DEVICE_NOT_CONNECTED;
}

API(xinput1_4, DWORD, XInputGetBatteryInformation, (DWORD index, BYTE type, void *battery))
{
    (void)index;
    (void)type;
    (void)battery;
    return ERROR_DEVICE_NOT_CONNECTED;
}

API(xinput1_4, DWORD, XInputGetKeystroke, (DWORD index, DWORD flags, void *keystroke))
{
    (void)index;
    (void)flags;
    (void)keystroke;
    return ERROR_DEVICE_NOT_CONNECTED;
}

API(xinput1_4, void, XInputEnable, (BOOL enable)) { (void)enable; }

/* the older names are the same library */
ALIAS(xinput1_3, XInputGetState, __aw_xinput1_4_XInputGetState);
ALIAS(xinput1_3, XInputSetState, __aw_xinput1_4_XInputSetState);
ALIAS(xinput1_3, XInputGetCapabilities, __aw_xinput1_4_XInputGetCapabilities);
ALIAS(xinput1_3, XInputGetBatteryInformation, __aw_xinput1_4_XInputGetBatteryInformation);
ALIAS(xinput1_3, XInputGetKeystroke, __aw_xinput1_4_XInputGetKeystroke);
ALIAS(xinput1_3, XInputEnable, __aw_xinput1_4_XInputEnable);
ALIAS(xinput9_1_0, XInputGetState, __aw_xinput1_4_XInputGetState);
ALIAS(xinput9_1_0, XInputSetState, __aw_xinput1_4_XInputSetState);
ALIAS(xinput9_1_0, XInputGetCapabilities, __aw_xinput1_4_XInputGetCapabilities);
