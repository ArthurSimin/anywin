/* coreaudio: the Windows Core Audio (WASAPI) render path over libpulse-simple.
 *
 * MMDeviceEnumerator / MMDevice / AudioClient / AudioRenderClient are real COM objects with ms_abi
 * vtables, created by CoCreateInstance(CLSID_MMDeviceEnumerator). FMOD's Windows output speaks only
 * WASAPI (and ASIO), so without this a program using fmod has no audio device at all. The render
 * client is polled by the caller after an event we signal once per period; its frames are written
 * straight to a pulse stream. A missing libpulse or a server that does not answer makes
 * GetDefaultAudioEndpoint report no device, exactly like a machine with no sound card. */
#include "aw.h"
#include <dlfcn.h>
#include <pthread.h>
#include <time.h>

#pragma weak dlopen
#pragma weak dlsym
#pragma weak _DYNAMIC
extern char _DYNAMIC[] __attribute__((weak));

extern BOOL WINAPI __aw_kernel32_SetEvent(HANDLE h);

#define S_OK 0
#define S_FALSE 1
#define E_NOINTERFACE ((HRESULT)0x80004002)
#define E_POINTER ((HRESULT)0x80004003)
#define E_INVALIDARG ((HRESULT)0x80070057)
#define E_OUTOFMEMORY ((HRESULT)0x8007000E)
#define E_NOTIMPL ((HRESULT)0x80004001L)
#define AUDCLNT_E_NOT_INITIALIZED ((HRESULT)0x88890001L)
#define AUDCLNT_E_ALREADY_INITIALIZED ((HRESULT)0x88890002L)
#define AUDCLNT_E_ENDPOINT_CREATE_FAILED ((HRESULT)0x8889000BL)

#define WAVE_FORMAT_PCM 1
#define WAVE_FORMAT_IEEE_FLOAT 0x0003
#define WAVE_FORMAT_EXTENSIBLE 0xFFFE
#define AUDCLNT_SHAREMODE_SHARED 0
#define AUDCLNT_STREAMFLAGS_EVENTCALLBACK 0x00040000
#define DEVICE_STATE_ACTIVE 1

typedef struct { uint32_t d1; uint16_t d2, d3; uint8_t d4[8]; } GUID_S;

/* CLSID_MMDeviceEnumerator */
static const GUID_S CLSID_MMDE = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
static const GUID_S IID_IUnknown_ = {0, 0, 0, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};
#define IID_IMMDeviceEnumerator_ {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}}
#define IID_IMMDevice_ {0xD666063F, 0x1587, 0x4E43, {0x81, 0xF1, 0xB9, 0x48, 0xE8, 0x07, 0x36, 0x3F}}
#define IID_IAudioClient_ {0x1CB9AD4C, 0xDBFA, 0x4C32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}}
#define IID_IAudioRenderClient_ {0xF294ACFC, 0x3146, 0x4483, {0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2}}
#define IID_IPropertyStore_ {0x886D8EEB, 0x8CF2, 0x4446, {0x8D, 0x02, 0xCD, 0xBA, 0x1D, 0xBD, 0xCF, 0x99}}
#define IID_IMMDeviceCollection_ {0x0BD7A1BE, 0x7A1A, 0x44DB, {0x83, 0x97, 0xCC, 0x53, 0x92, 0x38, 0x7B, 0x5E}}
static const GUID_S IID_IMMDeviceEnumerator = IID_IMMDeviceEnumerator_;
static const GUID_S IID_IMMDevice = IID_IMMDevice_;
static const GUID_S IID_IAudioClient = IID_IAudioClient_;
static const GUID_S IID_IAudioRenderClient = IID_IAudioRenderClient_;
static const GUID_S IID_IPropertyStore = IID_IPropertyStore_;
static const GUID_S IID_IMMDeviceCollection = IID_IMMDeviceCollection_;

static int guid_eq(const GUID_S *a, const GUID_S *b) { return a && b && !memcmp(a, b, sizeof *a); }

/* ---- WAVEFORMATEX ----------------------------------------------------- */
typedef struct {
    WORD wFormatTag, nChannels;
    DWORD nSamplesPerSec, nAvgBytesPerSec;
    WORD nBlockAlign, wBitsPerSample, cbSize;
} WAVEFORMATEX_;

/* ---- pulse ------------------------------------------------------------ */
typedef struct pa_simple pa_simple;
typedef struct { int format, rate, channels; } pa_sample_spec_;
static pa_simple *(*p_new)(const char *, const char *, int, const char *, const char *, const pa_sample_spec_ *, void *, void *, int *);
static int (*p_write)(pa_simple *, const void *, size_t, int *);
static int (*p_free)(pa_simple *);
static pthread_once_t pulse_once = PTHREAD_ONCE_INIT;
static int pulse_ok;

static void pulse_load(void)
{
    if (!_DYNAMIC || !dlopen || !dlsym)
        return;
    void *h = dlopen("libpulse-simple.so.0", RTLD_NOW | RTLD_GLOBAL);
    if (!h)
        h = dlopen("libpulse-simple.so", RTLD_NOW | RTLD_GLOBAL);
    if (!h)
        return;
    p_new = (void *)dlsym(h, "pa_simple_new");
    p_write = (void *)dlsym(h, "pa_simple_write");
    p_free = (void *)dlsym(h, "pa_simple_free");
    pulse_ok = p_new && p_write && p_free;
}
static int pulse_available(void)
{
    pthread_once(&pulse_once, pulse_load);
    return pulse_ok;
}

#define PA_SAMPLE_U8 0
#define PA_SAMPLE_S16LE 3
#define PA_SAMPLE_S16BE 4
#define PA_SAMPLE_FLOAT32LE 5
#define PA_STREAM_PLAYBACK 1

/* ---- objects ---------------------------------------------------------- */
typedef struct ca_enum { const void *vtbl; LONG refs; } ca_enum;
typedef struct ca_dev { const void *vtbl; LONG refs; } ca_dev;

typedef struct ca_client {
    const void *vtbl;
    LONG refs;
    int inited, started;
    int channels, rate, bits, float_fmt;
    uint32_t buffer_frames;
    HANDLE event;
    pthread_t timer;
    int timer_run;
    pthread_mutex_t m;
    uint8_t *stage;
    pa_simple *pa;
} ca_client;

typedef struct ca_render { const void *vtbl; LONG refs; ca_client *client; } ca_render;
typedef struct ca_propstore { const void *vtbl; LONG refs; } ca_propstore;
typedef struct ca_collection { const void *vtbl; LONG refs; } ca_collection;

#define SELF(t, p) ((t *)(p))
static LONG ca_addref(LONG *r) { return __atomic_add_fetch(r, 1, __ATOMIC_SEQ_CST); }
static LONG ca_release(LONG *r) { return __atomic_sub_fetch(r, 1, __ATOMIC_SEQ_CST); }

/* ---- vtables (filled below) ------------------------------------------ */
static const void *const enum_vtbl[], *const dev_vtbl[], *const client_vtbl[], *const render_vtbl[];
static const void *const coll_vtbl[], *const ps_vtbl[];

/* a render device record; created by GetDefaultAudioEndpoint and the device collection */
static ca_dev *new_device(void)
{
    ca_dev *d = calloc(1, sizeof *d);
    if (d) {
        d->vtbl = dev_vtbl;
        d->refs = 1;
    }
    return d;
}

/* ================= IMMDeviceEnumerator ================================= */
static HRESULT WINAPI en_qi(void *This, const GUID_S *iid, void **out)
{
    (void)This;
    if (!out)
        return E_POINTER;
    if (guid_eq(iid, &IID_IUnknown_) || guid_eq(iid, &IID_IMMDeviceEnumerator)) {
        *out = This;
        ca_addref(&SELF(ca_enum, This)->refs);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG WINAPI en_addref(void *This) { return (ULONG)ca_addref(&SELF(ca_enum, This)->refs); }
static ULONG WINAPI en_release(void *This)
{
    LONG r = ca_release(&SELF(ca_enum, This)->refs);
    if (r == 0)
        free(This);
    return (ULONG)r;
}
static HRESULT WINAPI en_EnumAudioEndpoints(void *This, int flow, DWORD mask, void **out)
{
    (void)This;
    (void)flow;
    (void)mask;
    TRACE("coreaudio: EnumAudioEndpoints");
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (!pulse_available())
        return S_OK; /* an empty collection: no render endpoints */
    ca_collection *c = calloc(1, sizeof *c);
    if (!c)
        return E_OUTOFMEMORY;
    c->vtbl = coll_vtbl;
    c->refs = 1;
    *out = c;
    return S_OK;
}
static HRESULT WINAPI en_GetDefaultAudioEndpoint(void *This, int flow, int role, void **out)
{
    (void)This;
    (void)flow;
    (void)role;
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (!pulse_available())
        return AUDCLNT_E_ENDPOINT_CREATE_FAILED;
    TRACE("coreaudio: GetDefaultAudioEndpoint flow=%d role=%d", flow, role);
    ca_dev *d = new_device();
    if (!d)
        return E_OUTOFMEMORY;
    *out = d;
    return S_OK;
}
static HRESULT WINAPI en_GetDevice(void *This, const WCHAR *id, void **out)
{
    (void)This;
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (!id || !pulse_available())
        return E_INVALIDARG;
    TRACE("coreaudio: GetDevice(id) -> device");
    ca_dev *d = new_device();
    if (!d)
        return E_OUTOFMEMORY;
    *out = d;
    return S_OK;
}
static HRESULT WINAPI en_RegisterEndpointNotificationCallback(void *This, void *client)
{
    (void)This;
    (void)client;
    return S_OK;
}
static HRESULT WINAPI en_UnregisterEndpointNotificationCallback(void *This, void *client)
{
    (void)This;
    (void)client;
    return S_OK;
}

/* ================= IMMDevice =========================================== */
static HRESULT WINAPI dev_qi(void *This, const GUID_S *iid, void **out)
{
    if (!out)
        return E_POINTER;
    if (guid_eq(iid, &IID_IUnknown_) || guid_eq(iid, &IID_IMMDevice)) {
        *out = This;
        ca_addref(&SELF(ca_dev, This)->refs);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG WINAPI dev_addref(void *This) { return (ULONG)ca_addref(&SELF(ca_dev, This)->refs); }
static ULONG WINAPI dev_release(void *This)
{
    LONG r = ca_release(&SELF(ca_dev, This)->refs);
    if (r == 0)
        free(This);
    return (ULONG)r;
}
static HRESULT WINAPI dev_Activate(void *This, const GUID_S *iid, DWORD clsctx, void *params, void **out)
{
    (void)This;
    (void)clsctx;
    (void)params;
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (!guid_eq(iid, &IID_IAudioClient))
        return E_NOINTERFACE;
    TRACE("coreaudio: IMMDevice::Activate(IAudioClient)");
    ca_client *c = calloc(1, sizeof *c);
    if (!c)
        return E_OUTOFMEMORY;
    c->vtbl = client_vtbl;
    c->refs = 1;
    c->channels = 2;
    c->rate = 48000;
    c->bits = 32;
    c->float_fmt = 1;
    c->buffer_frames = 480; /* 10 ms at 48 kHz */
    pthread_mutex_init(&c->m, NULL);
    *out = c;
    return S_OK;
}
static HRESULT WINAPI dev_OpenPropertyStore(void *This, DWORD access, void **out)
{
    (void)This;
    (void)access;
    TRACE("coreaudio: OpenPropertyStore access=%x", access);
    if (!out)
        return E_POINTER;
    *out = NULL;
    ca_propstore *ps = calloc(1, sizeof *ps);
    if (!ps)
        return E_OUTOFMEMORY;
    ps->vtbl = ps_vtbl;
    ps->refs = 1;
    *out = ps;
    return S_OK;
}
static HRESULT WINAPI dev_GetId(void *This, WCHAR **out)
{
    (void)This;
    TRACE("coreaudio: GetId");
    if (!out)
        return E_POINTER;
    extern void *WINAPI __aw_ole32_CoTaskMemAlloc(SIZE_T);
    static const WCHAR id[] = {'a', 'n', 'y', 'w', 'i', 'n', '-', 'd', 'e', 'f', 'a', 'u', 'l', 't', 0};
    WCHAR *p = (WCHAR *)__aw_ole32_CoTaskMemAlloc(sizeof id);
    if (!p)
        return E_OUTOFMEMORY;
    memcpy(p, id, sizeof id);
    *out = p;
    return S_OK;
}
static HRESULT WINAPI dev_GetState(void *This, DWORD *state)
{
    (void)This;
    TRACE("coreaudio: GetState");
    if (!state)
        return E_POINTER;
    *state = DEVICE_STATE_ACTIVE;
    return S_OK;
}

/* ================= AudioClient ========================================= */
static void client_dispose(ca_client *c)
{
    if (c->timer_run) {
        c->timer_run = 0;
        pthread_join(c->timer, NULL);
    }
    if (c->pa)
        p_free(c->pa);
    free(c->stage);
    pthread_mutex_destroy(&c->m);
    free(c);
}
static void *client_timer(void *arg)
{
    ca_client *c = arg;
    while (c->timer_run) {
        if (c->event)
            __aw_kernel32_SetEvent(c->event);
        struct timespec ts = {0, (long)c->buffer_frames * 1000000000L / c->rate};
        nanosleep(&ts, NULL);
    }
    return NULL;
}
static HRESULT WINAPI cl_qi(void *This, const GUID_S *iid, void **out)
{
    if (!out)
        return E_POINTER;
    if (guid_eq(iid, &IID_IUnknown_) || guid_eq(iid, &IID_IAudioClient)) {
        *out = This;
        ca_addref(&SELF(ca_client, This)->refs);
        return S_OK;
    }
    TRACE("coreaudio: AudioClient QI iid=%08x -> E_NOINTERFACE", iid ? iid->d1 : 0);
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG WINAPI cl_addref(void *This) { return (ULONG)ca_addref(&SELF(ca_client, This)->refs); }
static ULONG WINAPI cl_release(void *This)
{
    ca_client *c = SELF(ca_client, This);
    LONG r = ca_release(&c->refs);
    if (r == 0)
        client_dispose(c);
    return (ULONG)r;
}
static HRESULT WINAPI cl_Initialize(void *This, int share, DWORD flags, long long dur, long long period,
                                    const WAVEFORMATEX_ *fmt, const GUID_S *session)
{
    (void)period;
    (void)session;
    ca_client *c = SELF(ca_client, This);
    if (c->inited)
        return AUDCLNT_E_ALREADY_INITIALIZED;
    TRACE("coreaudio: Initialize share=%d flags=%x tag=%d ch=%d rate=%u bits=%d", share, flags,
          fmt ? fmt->wFormatTag : -1, fmt ? fmt->nChannels : 0, fmt ? fmt->nSamplesPerSec : 0,
          fmt ? fmt->wBitsPerSample : 0);
    if (share != AUDCLNT_SHAREMODE_SHARED || !fmt)
        return E_INVALIDARG;
    /* WAVE_FORMAT_EXTENSIBLE carries the real sample type in its SubFormat GUID; PCM and
     * IEEE-float are the only ones the runtime plays. */
    int float_fmt;
    if (fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT)
        float_fmt = 1;
    else if (fmt->wFormatTag == WAVE_FORMAT_PCM)
        float_fmt = 0;
    else if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && fmt->cbSize >= 22) {
        static const uint8_t sub_float[16] = {0x03, 0,    0,    0,    0, 0, 0x10, 0,
                                              0x80, 0,    0,    0xAA, 0, 0x38, 0x9B, 0x71};
        float_fmt = !memcmp((const uint8_t *)fmt + 24, sub_float, 16);
    } else
        return E_INVALIDARG;
    c->channels = fmt->nChannels;
    c->rate = (int)fmt->nSamplesPerSec;
    c->bits = fmt->wBitsPerSample;
    c->float_fmt = float_fmt;
    if (dur > 0) {
        long long frames = dur * c->rate / 10000000LL;
        if (frames > 0 && frames < 100000)
            c->buffer_frames = (uint32_t)frames;
    }
    (void)flags;
    c->inited = 1;
    TRACE("coreaudio: Initialize tag=%d ch=%d rate=%u bits=%d float=%d frames=%u dur=%lld", fmt->wFormatTag,
          c->channels, c->rate, c->bits, c->float_fmt, c->buffer_frames, dur);
    return S_OK;
}
static HRESULT WINAPI cl_GetBufferSize(void *This, UINT *frames)
{
    if (!frames)
        return E_POINTER;
    *frames = SELF(ca_client, This)->buffer_frames;
    TRACE("coreaudio: GetBufferSize %u", *frames);
    return S_OK;
}
static HRESULT WINAPI cl_GetStreamLatency(void *This, long long *lat)
{
    (void)This;
    if (!lat)
        return E_POINTER;
    *lat = 0;
    return S_OK;
}
static HRESULT WINAPI cl_GetCurrentPadding(void *This, UINT *pad)
{
    (void)This;
    if (!pad)
        return E_POINTER;
    *pad = 0;
    return S_OK;
}
static HRESULT WINAPI cl_IsFormatSupported(void *This, int share, const WAVEFORMATEX_ *fmt, WAVEFORMATEX_ **closest)
{
    (void)This;
    (void)share;
    TRACE("coreaudio: IsFormatSupported tag=%d ch=%d rate=%u bits=%d", fmt ? fmt->wFormatTag : -1,
          fmt ? fmt->nChannels : 0, fmt ? fmt->nSamplesPerSec : 0, fmt ? fmt->wBitsPerSample : 0);
    if (closest)
        *closest = NULL;
    return S_OK;
}
static HRESULT WINAPI cl_GetMixFormat(void *This, WAVEFORMATEX_ **out)
{
    ca_client *c = SELF(ca_client, This);
    extern void *WINAPI __aw_ole32_CoTaskMemAlloc(SIZE_T);
    if (!out)
        return E_POINTER;
    WAVEFORMATEX_ *f = (WAVEFORMATEX_ *)__aw_ole32_CoTaskMemAlloc(sizeof *f);
    if (!f)
        return E_OUTOFMEMORY;
    memset(f, 0, sizeof *f);
    f->wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    f->nChannels = (WORD)c->channels;
    f->nSamplesPerSec = (DWORD)c->rate;
    f->wBitsPerSample = (WORD)c->bits;
    f->nBlockAlign = (WORD)(c->channels * c->bits / 8);
    f->nAvgBytesPerSec = f->nSamplesPerSec * f->nBlockAlign;
    f->cbSize = 0;
    *out = f;
    TRACE("coreaudio: GetMixFormat %dch %uHz %dbits", c->channels, c->rate, c->bits);
    return S_OK;
}
static HRESULT WINAPI cl_GetDevicePeriod(void *This, long long *def, long long *mn)
{
    (void)This;
    TRACE("coreaudio: GetDevicePeriod");
    if (def)
        *def = 100000; /* 10 ms */
    if (mn)
        *mn = 30000; /* 3 ms */
    return S_OK;
}
static HRESULT WINAPI cl_Start(void *This)
{
    ca_client *c = SELF(ca_client, This);
    TRACE("coreaudio: Start enter inited=%d started=%d", c->inited, c->started);
    if (!c->inited)
        return AUDCLNT_E_NOT_INITIALIZED;
    if (c->started)
        return S_OK;
    if (pulse_available()) {
        pa_sample_spec_ ss = {c->float_fmt ? PA_SAMPLE_FLOAT32LE : PA_SAMPLE_S16LE, c->rate, c->channels};
        int err = 0;
        c->pa = p_new(NULL, "anywin", PA_STREAM_PLAYBACK, NULL, "game", &ss, NULL, NULL, &err);
        TRACE("coreaudio: pa_simple_new -> %p err=%d", (void *)c->pa, err);
        if (!c->pa)
            return AUDCLNT_E_ENDPOINT_CREATE_FAILED;
    }
    if (!c->stage)
        c->stage = calloc(1, (size_t)c->buffer_frames * c->channels * c->bits / 8);
    c->started = 1;
    c->timer_run = 1;
    pthread_create(&c->timer, NULL, client_timer, c);
    TRACE("coreaudio: Start pa=%p buffer_frames=%u", (void *)c->pa, c->buffer_frames);
    return S_OK;
}
static HRESULT WINAPI cl_Stop(void *This)
{
    ca_client *c = SELF(ca_client, This);
    c->started = 0;
    return S_OK;
}
static HRESULT WINAPI cl_Reset(void *This)
{
    (void)This;
    return S_OK;
}
static HRESULT WINAPI cl_SetEventHandle(void *This, HANDLE ev)
{
    SELF(ca_client, This)->event = ev;
    TRACE("coreaudio: SetEventHandle %p", (void *)ev);
    return S_OK;
}
static HRESULT WINAPI cl_GetService(void *This, const GUID_S *iid, void **out)
{
    ca_client *c = SELF(ca_client, This);
    if (!out)
        return E_POINTER;
    *out = NULL;
    TRACE("coreaudio: GetService iid=%08x", iid ? iid->d1 : 0);
    if (!guid_eq(iid, &IID_IAudioRenderClient))
        return E_NOINTERFACE;
    TRACE("coreaudio: GetService(IAudioRenderClient)");
    ca_render *r = calloc(1, sizeof *r);
    if (!r)
        return E_OUTOFMEMORY;
    r->vtbl = render_vtbl;
    r->refs = 1;
    r->client = c;
    ca_addref(&c->refs);
    *out = r;
    return S_OK;
}

/* ================= AudioRenderClient =================================== */
static HRESULT WINAPI rc_qi(void *This, const GUID_S *iid, void **out)
{
    if (!out)
        return E_POINTER;
    if (guid_eq(iid, &IID_IUnknown_) || guid_eq(iid, &IID_IAudioRenderClient)) {
        *out = This;
        ca_addref(&SELF(ca_render, This)->refs);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG WINAPI rc_addref(void *This) { return (ULONG)ca_addref(&SELF(ca_render, This)->refs); }
static ULONG WINAPI rc_release(void *This)
{
    ca_render *r = SELF(ca_render, This);
    LONG n = ca_release(&r->refs);
    if (n == 0) {
        ca_release(&r->client->refs);
        free(r);
    }
    return (ULONG)n;
}
static HRESULT WINAPI rc_GetBuffer(void *This, UINT frames, BYTE **data)
{
    ca_client *c = SELF(ca_render, This)->client;
    if (!data)
        return E_POINTER;
    if (frames > c->buffer_frames)
        frames = c->buffer_frames;
    *data = c->stage;
    return S_OK;
}
static HRESULT WINAPI rc_ReleaseBuffer(void *This, UINT frames, DWORD flags)
{
    (void)flags;
    ca_client *c = SELF(ca_render, This)->client;
    if (!c->pa || !c->stage)
        return S_OK;
    size_t bytes = (size_t)frames * c->channels * c->bits / 8;
    if (bytes == 0)
        return S_OK;
    pthread_mutex_lock(&c->m);
    int err = 0;
    p_write(c->pa, c->stage, bytes, &err);
    pthread_mutex_unlock(&c->m);
    return S_OK;
}

/* ================= property store ====================================== */
/* fmod opens the endpoint's property store for the friendly name and form factor, and enumerates
 * endpoints to build its device list; without either it discards the device. Only the handful of
 * keys a render client reads are provided; anything else is VT_EMPTY. */
#define VT_UI4 19
#define VT_LPWSTR 31

typedef struct { WORD vt, r1, r2, r3; uint64_t lo, hi; } PROPVARIANT_;
typedef struct { GUID_S fmtid; DWORD pid; } PROPERTYKEY_;

static const PROPERTYKEY_ ca_keys[4] = {
    {{0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 14}, /* FriendlyName */
    {{0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 2},  /* DeviceDesc */
    {{0x026E516E, 0xB814, 0x414B, {0x83, 0xCD, 0x85, 0x6D, 0x6F, 0xEF, 0x48, 0x22}}, 2},  /* DeviceInterface */
    {{0x1DA5D803, 0xD492, 0x4EDD, {0x8C, 0x23, 0xE0, 0xC0, 0xFF, 0xEE, 0x7F, 0x0E}}, 0},  /* FormFactor */
};

static HRESULT WINAPI ps_qi(void *This, const GUID_S *iid, void **out)
{
    if (!out)
        return E_POINTER;
    if (guid_eq(iid, &IID_IUnknown_) || guid_eq(iid, &IID_IPropertyStore)) {
        *out = This;
        ca_addref(&SELF(ca_propstore, This)->refs);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG WINAPI ps_addref(void *This) { return (ULONG)ca_addref(&SELF(ca_propstore, This)->refs); }
static ULONG WINAPI ps_release(void *This)
{
    LONG r = ca_release(&SELF(ca_propstore, This)->refs);
    if (r == 0)
        free(This);
    return (ULONG)r;
}
static HRESULT WINAPI ps_GetCount(void *This, DWORD *n)
{
    (void)This;
    if (!n)
        return E_POINTER;
    *n = 4;
    return S_OK;
}
static HRESULT WINAPI ps_GetAt(void *This, DWORD i, PROPERTYKEY_ *key)
{
    (void)This;
    if (!key)
        return E_POINTER;
    if (i >= 4)
        return E_INVALIDARG;
    *key = ca_keys[i];
    return S_OK;
}
static HRESULT WINAPI ps_GetValue(void *This, const PROPERTYKEY_ *key, PROPVARIANT_ *pv)
{
    (void)This;
    if (!key || !pv)
        return E_POINTER;
    memset(pv, 0, sizeof *pv);
    for (int i = 0; i < 4; i++) {
        if (!guid_eq(&key->fmtid, &ca_keys[i].fmtid) || key->pid != ca_keys[i].pid)
            continue;
        if (i == 3) { /* speakers */
            pv->vt = VT_UI4;
            pv->lo = 1;
            return S_OK;
        }
        pv->vt = VT_LPWSTR;
        pv->lo = (uint64_t)(uintptr_t)aw_u2w(i == 0 ? "anywin output" : "anywin", -1);
        return pv->lo ? S_OK : E_OUTOFMEMORY;
    }
    return S_OK; /* VT_EMPTY */
}
static HRESULT WINAPI ps_SetValue(void *This, const PROPERTYKEY_ *key, const PROPVARIANT_ *pv)
{
    (void)This;
    (void)key;
    (void)pv;
    return S_OK;
}
static HRESULT WINAPI ps_Commit(void *This)
{
    (void)This;
    return S_OK;
}

/* ================= device collection =================================== */
static HRESULT WINAPI co_qi(void *This, const GUID_S *iid, void **out)
{
    if (!out)
        return E_POINTER;
    if (guid_eq(iid, &IID_IUnknown_) || guid_eq(iid, &IID_IMMDeviceCollection)) {
        *out = This;
        ca_addref(&SELF(ca_collection, This)->refs);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG WINAPI co_addref(void *This) { return (ULONG)ca_addref(&SELF(ca_collection, This)->refs); }
static ULONG WINAPI co_release(void *This)
{
    LONG r = ca_release(&SELF(ca_collection, This)->refs);
    if (r == 0)
        free(This);
    return (ULONG)r;
}
static HRESULT WINAPI co_GetCount(void *This, UINT *n)
{
    (void)This;
    if (!n)
        return E_POINTER;
    *n = pulse_available() ? 1 : 0;
    return S_OK;
}
static HRESULT WINAPI co_Item(void *This, UINT i, void **out)
{
    (void)This;
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (i != 0)
        return E_INVALIDARG;
    ca_dev *d = new_device();
    if (!d)
        return E_OUTOFMEMORY;
    *out = d;
    return S_OK;
}

/* ---- vtable definitions ----------------------------------------------- */
static const void *const enum_vtbl[] = {(void *)en_qi,    (void *)en_addref, (void *)en_release,
                                        (void *)en_EnumAudioEndpoints, (void *)en_GetDefaultAudioEndpoint,
                                        (void *)en_GetDevice, (void *)en_RegisterEndpointNotificationCallback,
                                        (void *)en_UnregisterEndpointNotificationCallback};
static const void *const dev_vtbl[] = {(void *)dev_qi,    (void *)dev_addref, (void *)dev_release,
                                       (void *)dev_Activate, (void *)dev_OpenPropertyStore,
                                       (void *)dev_GetId,  (void *)dev_GetState};
static const void *const client_vtbl[] = {(void *)cl_qi,     (void *)cl_addref,  (void *)cl_release,
                                          (void *)cl_Initialize, (void *)cl_GetBufferSize,
                                          (void *)cl_GetStreamLatency, (void *)cl_GetCurrentPadding,
                                          (void *)cl_IsFormatSupported, (void *)cl_GetMixFormat,
                                          (void *)cl_GetDevicePeriod, (void *)cl_Start, (void *)cl_Stop,
                                          (void *)cl_Reset, (void *)cl_SetEventHandle, (void *)cl_GetService};
static const void *const render_vtbl[] = {(void *)rc_qi, (void *)rc_addref, (void *)rc_release,
                                          (void *)rc_GetBuffer, (void *)rc_ReleaseBuffer};
static const void *const coll_vtbl[] = {(void *)co_qi, (void *)co_addref, (void *)co_release,
                                        (void *)co_GetCount, (void *)co_Item};
static const void *const ps_vtbl[] = {(void *)ps_qi,  (void *)ps_addref,   (void *)ps_release,
                                      (void *)ps_GetCount, (void *)ps_GetAt, (void *)ps_GetValue,
                                      (void *)ps_SetValue, (void *)ps_Commit};

/* called by ole32!CoCreateInstance for the WASAPI classes */
HRESULT aw_coreaudio_cocreate(const GUID_S *clsid, const GUID_S *iid, void **out)
{
    if (!out || !clsid || !iid)
        return E_POINTER;
    *out = NULL;
    TRACE("coreaudio: CoCreateInstance clsid=%08x-%04x iid=%08x", clsid->d1, clsid->d2, iid->d1);
    if (!guid_eq(clsid, &CLSID_MMDE))
        return E_NOINTERFACE;
    ca_enum *e = calloc(1, sizeof *e);
    if (!e)
        return E_OUTOFMEMORY;
    e->vtbl = enum_vtbl;
    e->refs = 1;
    *out = e;
    return S_OK;
}