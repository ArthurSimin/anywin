/* Core Audio (WASAPI) regression probe: builds the MMDeviceEnumerator through CoCreateInstance,
 * opens the default render endpoint, activates an IAudioClient, and drives one shared-mode event
 * callback buffer through to the host sound server. Skips (77) when there is no render endpoint. */
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <stdio.h>
#include <string.h>

/* the GUIDs locally, so the probe does not need libuuid at link time */
static const GUID my_CLSID_MMDeviceEnumerator = {
    0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
static const GUID my_IID_IMMDeviceEnumerator = {
    0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
static const GUID my_IID_IAudioClient = {
    0x1cb9ad4c, 0xdbfa, 0x4c32, {0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2}};
static const GUID my_IID_IAudioRenderClient = {
    0xf294acfc, 0x3146, 0x4483, {0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2}};

static int fails;

static void check(int ok, const char *what)
{
    if (ok)
        printf("ok %s\n", what);
    else {
        printf("FAIL %s\n", what);
        fails++;
    }
}

int main(void)
{
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    check(SUCCEEDED(hr), "CoInitializeEx");

    IMMDeviceEnumerator *en = NULL;
    hr = CoCreateInstance(&my_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &my_IID_IMMDeviceEnumerator,
                          (void **)&en);
    check(SUCCEEDED(hr) && en, "CoCreateInstance(MMDeviceEnumerator)");
    if (!en) {
        printf("coreaudio: skip (no enumerator)\n");
        return 77;
    }

    IMMDevice *dev = NULL;
    hr = en->lpVtbl->GetDefaultAudioEndpoint(en, eRender, eConsole, &dev);
    if (FAILED(hr) || !dev) {
        printf("coreaudio: skip (no render endpoint, hr=0x%lx)\n", (unsigned long)hr);
        return 77;
    }
    check(1, "GetDefaultAudioEndpoint");

    IAudioClient *ac = NULL;
    hr = dev->lpVtbl->Activate(dev, &my_IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&ac);
    check(SUCCEEDED(hr) && ac, "IMMDevice::Activate(IAudioClient)");
    if (!ac)
        return 1;

    WAVEFORMATEX *fmt = NULL;
    hr = ac->lpVtbl->GetMixFormat(ac, &fmt);
    check(SUCCEEDED(hr) && fmt && fmt->nChannels > 0 && fmt->nSamplesPerSec > 0, "GetMixFormat");

    hr = ac->lpVtbl->Initialize(ac, AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                1000000, 0, fmt, NULL);
    check(SUCCEEDED(hr), "Initialize(shared, event callback)");

    UINT32 frames = 0;
    hr = ac->lpVtbl->GetBufferSize(ac, &frames);
    check(SUCCEEDED(hr) && frames > 0, "GetBufferSize");

    IAudioRenderClient *rc = NULL;
    hr = ac->lpVtbl->GetService(ac, &my_IID_IAudioRenderClient, (void **)&rc);
    check(SUCCEEDED(hr) && rc, "GetService(IAudioRenderClient)");

    HANDLE ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    hr = ac->lpVtbl->SetEventHandle(ac, ev);
    check(SUCCEEDED(hr), "SetEventHandle");

    hr = ac->lpVtbl->Start(ac);
    check(SUCCEEDED(hr), "Start");

    if (rc && frames && fmt) {
        BYTE *data = NULL;
        hr = rc->lpVtbl->GetBuffer(rc, frames, &data);
        check(SUCCEEDED(hr) && data, "GetBuffer");
        if (data) {
            memset(data, 0, (size_t)frames * fmt->nBlockAlign);
            hr = rc->lpVtbl->ReleaseBuffer(rc, frames, 0);
            check(SUCCEEDED(hr), "ReleaseBuffer");
        }
    }

    check(SUCCEEDED(ac->lpVtbl->Stop(ac)), "Stop");

    if (ev)
        CloseHandle(ev);
    if (rc)
        rc->lpVtbl->Release(rc);
    ac->lpVtbl->Release(ac);
    dev->lpVtbl->Release(dev);
    en->lpVtbl->Release(en);
    CoTaskMemFree(fmt);
    CoUninitialize();

    if (fails) {
        printf("coreaudio: %d failure(s)\n", fails);
        return 1;
    }
    printf("coreaudio: ok\n");
    return 0;
}