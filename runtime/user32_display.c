/* user32: display configuration (QueryDisplayConfig and friends).
 *
 * The X11 screen is reported as one active display path: a source (the desktop) and one target
 * (the monitor) at the current root-window size and 60 Hz. The alternate-mode and clone arrays are
 * empty. Device-info queries answer with the same single display's names and preferred mode. */
#include "user32_int.h"
#include "aw.h"
#include "gui.h"

#define ERR_INVALID_PARAMETER 87
#define ERR_INSUFFICIENT_BUFFER 122
#define ERR_NOT_SUPPORTED 50

#define QDC_ALL_PATHS 0x1
#define QDC_ONLY_ACTIVE_PATHS 0x2
#define QDC_VIRTUAL_MODE_AWARE 0x10
#define QDC_INCLUDE_HMD 0x20
#define QDC_VIRTUAL_REFRESH_RATE_AWARE 0x40
#define QDC_VALID_FLAGS                                                                                    \
    (QDC_ALL_PATHS | QDC_ONLY_ACTIVE_PATHS | QDC_VIRTUAL_MODE_AWARE | QDC_INCLUDE_HMD |                   \
     QDC_VIRTUAL_REFRESH_RATE_AWARE)

#define DISPLAYCONFIG_PATH_ACTIVE 0x1
#define DISPLAYCONFIG_PATH_MODE_IDX_INVALID 0xFFFFFFFFu
#define DISPLAYCONFIG_SOURCE_IN_USE 0x1
#define DISPLAYCONFIG_TARGET_IN_USE 0x1
#define DISPLAYCONFIG_TARGET_AVAILABLE 1
#define DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL 0x80000001u
#define DISPLAYCONFIG_ROTATION_IDENTITY 1
#define DISPLAYCONFIG_SCALING_IDENTITY 1
#define DISPLAYCONFIG_SCANLINE_ORDERING_PROGRESSIVE 1
#define DISPLAYCONFIG_PIXELFORMAT_32BPP 4

#define DEVINFO_GET_SOURCE_NAME 1
#define DEVINFO_GET_TARGET_NAME 2
#define DEVINFO_GET_TARGET_PREFERRED_MODE 3
#define DEVINFO_GET_ADAPTER_NAME 4

typedef struct {
    uint32_t low, high; /* LUID */
} LUID_L;

typedef struct {
    LUID_L luid;
    uint32_t id, mode_info_idx, status;
} SOURCE_INFO_L;
_Static_assert(sizeof(SOURCE_INFO_L) == 20, "DISPLAYCONFIG_PATH_SOURCE_INFO");

typedef struct {
    LUID_L luid;
    uint32_t id, mode_info_idx, output_technology, rotation, scaling;
    uint32_t refresh_num, refresh_den, scan_line_ordering;
    int available;
    uint32_t status;
} TARGET_INFO_L;
_Static_assert(sizeof(TARGET_INFO_L) == 48, "DISPLAYCONFIG_PATH_TARGET_INFO");

typedef struct {
    uint32_t flags;
    SOURCE_INFO_L source;
    TARGET_INFO_L target;
} PATH_INFO_L;
_Static_assert(sizeof(PATH_INFO_L) == 72, "DISPLAYCONFIG_PATH_INFO");

typedef struct {
    uint32_t info_type, id;
    LUID_L adapter_id;
    uint8_t data[48];
} MODE_INFO_L;
_Static_assert(sizeof(MODE_INFO_L) == 64, "DISPLAYCONFIG_MODE_INFO");

extern int aw_display;

static void screen_size(uint32_t *w, uint32_t *h)
{
    int sw = 1024, sh = 768;
    if (aw_display)
        plat_screen_size(&sw, &sh);
    if (sw <= 0)
        sw = 1024;
    if (sh <= 0)
        sh = 768;
    *w = (uint32_t)sw;
    *h = (uint32_t)sh;
}

static LUID_L adapter_luid(void) { return (LUID_L){0x41574E49u, 0}; } /* "AWIN" */

/* The X11 screen cannot be reconfigured through this runtime, and a program that finds the display
 * configuration API may wait for a mode change made through it that never happens. The buffer-size
 * query reports the API as unsupported, as on a system without it, so callers use
 * EnumDisplaySettings / EnumDisplayDevices, which describe the current screen. QueryDisplayConfig
 * itself still answers with the single active path for callers that size their arrays themselves. */
API(user32, LONG, GetDisplayConfigBufferSizes, (DWORD flags, DWORD *num_paths, DWORD *num_modes))
{
    if ((flags & ~QDC_VALID_FLAGS) || !num_paths || !num_modes)
        return (aw_set_last_error(ERR_INVALID_PARAMETER), ERR_INVALID_PARAMETER);
    *num_paths = 0;
    *num_modes = 0;
    return (aw_set_last_error(ERR_NOT_SUPPORTED), ERR_NOT_SUPPORTED);
}

static void fill_signal(uint8_t *d, uint32_t w, uint32_t h)
{
    *(uint64_t *)(d + 0) = (uint64_t)w * h * 60; /* pixelRate */
    *(uint32_t *)(d + 8) = w * 60;               /* hSyncFreq.Numerator */
    *(uint32_t *)(d + 12) = 1;                   /* hSyncFreq.Denominator */
    *(uint32_t *)(d + 16) = 60;                  /* vSyncFreq.Numerator */
    *(uint32_t *)(d + 20) = 1;                   /* vSyncFreq.Denominator */
    *(uint32_t *)(d + 24) = w;                   /* activeSize.cx */
    *(uint32_t *)(d + 28) = h;
    *(uint32_t *)(d + 32) = w; /* totalSize.cx */
    *(uint32_t *)(d + 36) = h;
    *(uint32_t *)(d + 40) = 0; /* DISPLAYCONFIG_VIDEO_SIGNAL_INFO.videoStandard */
    *(uint32_t *)(d + 44) = DISPLAYCONFIG_SCANLINE_ORDERING_PROGRESSIVE;
}

API(user32, LONG, QueryDisplayConfig,
    (DWORD flags, DWORD *num_paths, PATH_INFO_L *paths, DWORD *num_modes, MODE_INFO_L *modes,
     DWORD *topology))
{
    if ((flags & ~QDC_VALID_FLAGS) || !num_paths || !num_modes)
        return (aw_set_last_error(ERR_INVALID_PARAMETER), ERR_INVALID_PARAMETER);
    if (*num_paths < 1 || *num_modes < 2 || !paths || !modes) {
        *num_paths = 1;
        *num_modes = 2;
        return (aw_set_last_error(ERR_INSUFFICIENT_BUFFER), ERR_INSUFFICIENT_BUFFER);
    }
    uint32_t w, h;
    screen_size(&w, &h);
    memset(paths, 0, sizeof *paths);
    paths->flags = DISPLAYCONFIG_PATH_ACTIVE;
    paths->source.luid = adapter_luid();
    paths->source.id = 0;
    paths->source.mode_info_idx = 0;
    paths->source.status = DISPLAYCONFIG_SOURCE_IN_USE;
    paths->target.luid = adapter_luid();
    paths->target.id = 0;
    paths->target.mode_info_idx = 1;
    paths->target.output_technology = DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL;
    paths->target.rotation = DISPLAYCONFIG_ROTATION_IDENTITY;
    paths->target.scaling = DISPLAYCONFIG_SCALING_IDENTITY;
    paths->target.refresh_num = 60;
    paths->target.refresh_den = 1;
    paths->target.scan_line_ordering = DISPLAYCONFIG_SCANLINE_ORDERING_PROGRESSIVE;
    paths->target.available = DISPLAYCONFIG_TARGET_AVAILABLE;
    paths->target.status = DISPLAYCONFIG_TARGET_IN_USE;

    memset(modes, 0, 2 * sizeof *modes);
    modes[0].info_type = 1; /* DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE */
    modes[0].adapter_id = adapter_luid();
    *(uint32_t *)(modes[0].data + 0) = w;
    *(uint32_t *)(modes[0].data + 4) = h;
    *(uint32_t *)(modes[0].data + 8) = DISPLAYCONFIG_PIXELFORMAT_32BPP;
    *(int32_t *)(modes[0].data + 12) = 0; /* position.x */
    *(int32_t *)(modes[0].data + 16) = 0; /* position.y */
    modes[1].info_type = 2;               /* DISPLAYCONFIG_MODE_INFO_TYPE_TARGET */
    modes[1].adapter_id = adapter_luid();
    fill_signal(modes[1].data, w, h);
    *num_paths = 1;
    *num_modes = 2;
    if (topology)
        *topology = 1;
    return 0;
}

/* fills a WCHAR field with an ASCII string, capped to cap-1 characters */
static void put_ws(WCHAR *dst, const char *s, int cap)
{
    int i = 0;
    for (; s[i] && i + 1 < cap; i++)
        dst[i] = (WCHAR)(unsigned char)s[i];
    dst[i] = 0;
}

API(user32, LONG, DisplayConfigGetDeviceInfo, (void *info))
{
    uint8_t *p = info;
    if (!p)
        return (aw_set_last_error(ERR_INVALID_PARAMETER), ERR_INVALID_PARAMETER);
    uint32_t type = *(uint32_t *)(p + 0), size = *(uint32_t *)(p + 4);
    uint32_t w, h;
    screen_size(&w, &h);
    switch (type) {
    case DEVINFO_GET_SOURCE_NAME: {
        if (size < 84)
            return (aw_set_last_error(ERR_INVALID_PARAMETER), ERR_INVALID_PARAMETER);
        put_ws((WCHAR *)(p + 20), "\\\\.\\DISPLAY1", 32);
        return 0;
    }
    case DEVINFO_GET_ADAPTER_NAME: {
        if (size < 276)
            return (aw_set_last_error(ERR_INVALID_PARAMETER), ERR_INVALID_PARAMETER);
        put_ws((WCHAR *)(p + 20), "\\\\.\\DISPLAY1", 128);
        return 0;
    }
    case DEVINFO_GET_TARGET_NAME: {
        if (size < 420)
            return (aw_set_last_error(ERR_INVALID_PARAMETER), ERR_INVALID_PARAMETER);
        *(uint32_t *)(p + 24) = 0; /* flags */
        *(uint32_t *)(p + 28) = 0; /* edidManufactureId */
        *(uint32_t *)(p + 32) = 0; /* edidProductCodeId */
        *(uint32_t *)(p + 36) = DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL; /* outputTechnology */
        put_ws((WCHAR *)(p + 40), "X11", 128);                    /* connectorInstance */
        put_ws((WCHAR *)(p + 164), "X11 display", 64);            /* monitorFriendlyDeviceName */
        put_ws((WCHAR *)(p + 292), "\\\\.\\DISPLAY1", 128);       /* monitorDevicePath */
        return 0;
    }
    case DEVINFO_GET_TARGET_PREFERRED_MODE: {
        if (size < 76)
            return (aw_set_last_error(ERR_INVALID_PARAMETER), ERR_INVALID_PARAMETER);
        *(uint32_t *)(p + 20) = w;
        *(uint32_t *)(p + 24) = h;
        fill_signal(p + 28, w, h); /* DISPLAYCONFIG_TARGET_MODE.videoSignalInfo */
        return 0;
    }
    default:
        return (aw_set_last_error(ERR_INVALID_PARAMETER), ERR_INVALID_PARAMETER);
    }
}

/* ====================================================================== */
/* ANSI forms of the display enumeration                                  */
/* ====================================================================== */
extern BOOL WINAPI __aw_user32_EnumDisplaySettingsW(const WCHAR *dev, DWORD mode, DEVMODEW *dm);

static void ws_to_a(char *dst, size_t cap, const WCHAR *src)
{
    size_t i = 0;
    for (; src[i] && i + 1 < cap; i++)
        dst[i] = src[i] < 0x80 ? (char)src[i] : '?';
    dst[i] = 0;
}

API(user32, BOOL, EnumDisplaySettingsA, (const char *dev, DWORD mode, DEVMODEA *dm))
{
    if (!dm) {
        aw_set_last_error(ERR_INVALID_PARAMETER);
        return FALSE;
    }
    WCHAR wdev[64];
    const WCHAR *wd = NULL;
    if (dev && *dev) {
        int n = aw_u2w_buf(dev, -1, wdev, 63);
        wdev[n] = 0;
        wd = wdev;
    }
    DEVMODEW w;
    memset(&w, 0, sizeof w);
    w.dmSize = sizeof w;
    if (!__aw_user32_EnumDisplaySettingsW(wd, mode, &w))
        return FALSE;
    memset(dm, 0, sizeof *dm);
    ws_to_a((char *)dm->dmDeviceName, sizeof dm->dmDeviceName, w.dmDeviceName);
    dm->dmSpecVersion = w.dmSpecVersion;
    dm->dmDriverVersion = w.dmDriverVersion;
    dm->dmSize = sizeof *dm;
    dm->dmDriverExtra = w.dmDriverExtra;
    dm->dmFields = w.dmFields;
    dm->dmPositionX = w.dmPositionX;
    dm->dmPositionY = w.dmPositionY;
    dm->dmDisplayOrientation = w.dmDisplayOrientation;
    dm->dmDisplayFixedOutput = w.dmDisplayFixedOutput;
    dm->dmColor = w.dmColor;
    dm->dmDuplex = w.dmDuplex;
    dm->dmYResolution = w.dmYResolution;
    dm->dmTTOption = w.dmTTOption;
    dm->dmCollate = w.dmCollate;
    ws_to_a((char *)dm->dmFormName, sizeof dm->dmFormName, w.dmFormName);
    dm->dmLogPixels = w.dmLogPixels;
    dm->dmBitsPerPel = w.dmBitsPerPel;
    dm->dmPelsWidth = w.dmPelsWidth;
    dm->dmPelsHeight = w.dmPelsHeight;
    dm->dmDisplayFlags = w.dmDisplayFlags;
    dm->dmDisplayFrequency = w.dmDisplayFrequency;
    dm->dmICMMethod = w.dmICMMethod;
    dm->dmICMIntent = w.dmICMIntent;
    dm->dmMediaType = w.dmMediaType;
    dm->dmDitherType = w.dmDitherType;
    dm->dmReserved1 = w.dmReserved1;
    dm->dmReserved2 = w.dmReserved2;
    dm->dmPanningWidth = w.dmPanningWidth;
    dm->dmPanningHeight = w.dmPanningHeight;
    return TRUE;
}
