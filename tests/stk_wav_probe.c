#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <math.h>
static volatile LONG done_count;
static void CALLBACK cb(HWAVEOUT h, UINT msg, DWORD_PTR inst, DWORD_PTR p1, DWORD_PTR p2)
{
    if (msg == WOM_DONE) { InterlockedIncrement(&done_count); }
    else if (msg == WOM_OPEN) printf("WOM_OPEN\n"); else if (msg == WOM_CLOSE) printf("WOM_CLOSE\n");
}
int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("timeGetTime %lu\n", (unsigned long)(timeGetTime() > 0));
    printf("beginperiod %u\n", timeBeginPeriod(1));
    UINT n = waveOutGetNumDevs(); printf("numdevs %u waveIn %u\n", n, waveInGetNumDevs());
    if (!n) return 0;
    WAVEOUTCAPSW caps; UINT cr = waveOutGetDevCapsW(0, &caps, sizeof caps); printf("caps %u %ls ch %u\n", cr, caps.szPname, caps.wChannels);
    WCHAR et[64]; waveOutGetErrorTextW(WAVERR_BADFORMAT, et, 64); printf("err text: %ls\n", et);
    WAVEFORMATEX fmt = {WAVE_FORMAT_PCM, 2, 44100, 44100 * 4, 4, 16, 0};
    HWAVEOUT h;
    fmt.wBitsPerSample = 12; printf("bad format open: %u\n", waveOutOpen(&h, WAVE_MAPPER, &fmt, 0, 0, 0)); fmt.wBitsPerSample = 16;
    UINT r = waveOutOpen(&h, WAVE_MAPPER, &fmt, (DWORD_PTR)cb, 0, CALLBACK_FUNCTION);
    printf("open %u\n", r);
    enum { NB = 8, FR = 4410 };
    static short buf[NB][FR * 2]; WAVEHDR hdr[NB];
    double ph = 0;
    for (int b = 0; b < NB; b++) {
        for (int i = 0; i < FR; i++) { short v = (short)(((int)(ph) % 100 - 50) * 60); ph += 1.0 * 440 * 100 / 44100; buf[b][2 * i] = buf[b][2 * i + 1] = v; }
        memset(&hdr[b], 0, sizeof hdr[b]); hdr[b].lpData = (LPSTR)buf[b]; hdr[b].dwBufferLength = sizeof buf[b];
        printf("prep %u ", waveOutPrepareHeader(h, &hdr[b], sizeof hdr[b]));
        printf("write %u\n", waveOutWrite(h, &hdr[b], sizeof hdr[b]));
    }
    DWORD t0 = timeGetTime();
    while (done_count < NB) Sleep(10);
    DWORD el = timeGetTime() - t0; printf("all done after %lu ms (expected ~800)\n", (unsigned long)el); int bad = !(el > 500 && el < 1500);
    for (int b = 0; b < NB; b++) if (!(hdr[b].dwFlags & WHDR_DONE)) printf("hdr %d not flagged done\n", b);
    MMTIME mt; mt.wType = TIME_BYTES; waveOutGetPosition(h, &mt, sizeof mt); printf("pos %lu bytes\n", (unsigned long)mt.u.cb);
    /* reset with queued */
    done_count = 0;
    for (int b = 0; b < NB; b++) waveOutWrite(h, &hdr[b], sizeof hdr[b]);
    Sleep(150);
    printf("reset %u\n", waveOutReset(h));
    Sleep(50);
    printf("done after reset %ld\n", (long)done_count);
    for (int b = 0; b < NB; b++) printf("unprep %u ", waveOutUnprepareHeader(h, &hdr[b], sizeof hdr[b]));
    printf("\nclose %u\n", waveOutClose(h));
    bad |= done_count != NB;
    /* event callback */
    HANDLE ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    r = waveOutOpen(&h, WAVE_MAPPER, &fmt, (DWORD_PTR)ev, 0, CALLBACK_EVENT); printf("open event %u\n", r);
    waveOutPrepareHeader(h, &hdr[0], sizeof hdr[0]); waveOutWrite(h, &hdr[0], sizeof hdr[0]);
    for (int k = 0; k < 20 && !(hdr[0].dwFlags & WHDR_DONE); k++) WaitForSingleObject(ev, 100);
    printf("event flags %lx\n", (unsigned long)hdr[0].dwFlags);
    bad |= !(hdr[0].dwFlags & WHDR_DONE);
    waveOutUnprepareHeader(h, &hdr[0], sizeof hdr[0]); printf("close %u\n", waveOutClose(h));
    printf(bad ? "wav: FAILED\n" : "wav: all ok\n");
    return bad;
}
