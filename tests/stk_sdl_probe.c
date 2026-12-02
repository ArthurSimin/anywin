#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#define SDLCALL __cdecl
typedef struct { uint32_t format; int w, h, refresh_rate; void *driverdata; } SDL_DisplayMode;
typedef struct SDL_Window SDL_Window;
typedef struct { int freq; uint16_t format; uint8_t channels, silence; uint16_t samples, padding; uint32_t size;
  void (SDLCALL *callback)(void *, uint8_t *, int); void *userdata; } SDL_AudioSpec;
typedef struct { uint32_t type; uint8_t pad[52]; } SDL_Event;
typedef struct { uint32_t type, timestamp, windowID; uint8_t event, p1,p2,p3; int32_t data1, data2; } SDL_WindowEvent;
typedef struct { int16_t x,y; int pad; } SDL_Rect_;
int SDLCALL SDL_Init(uint32_t);
void SDLCALL SDL_Quit(void);
const char *SDLCALL SDL_GetError(void);
int SDLCALL SDL_GetNumVideoDisplays(void);
int SDLCALL SDL_GetDesktopDisplayMode(int, SDL_DisplayMode *);
int SDLCALL SDL_GetNumDisplayModes(int);
int SDLCALL SDL_GetDisplayMode(int,int, SDL_DisplayMode *);
const char *SDLCALL SDL_GetCurrentVideoDriver(void);
const char *SDLCALL SDL_GetDisplayName(int);
int SDLCALL SDL_GetDisplayBounds(int, int *);
SDL_Window *SDLCALL SDL_CreateWindow(const char *, int, int, int, int, uint32_t);
void SDLCALL SDL_DestroyWindow(SDL_Window *);
void *SDLCALL SDL_CreateRGBSurface(uint32_t, int, int, int, uint32_t, uint32_t, uint32_t, uint32_t);
void SDLCALL SDL_SetWindowIcon(SDL_Window *, void *);
int SDLCALL SDL_PollEvent(SDL_Event *);
int SDLCALL SDL_SetRelativeMouseMode(int);
void SDLCALL SDL_Delay(uint32_t);
int SDLCALL SDL_GetNumAudioDevices(int);
const char *SDLCALL SDL_GetAudioDeviceName(int, int);
const char *SDLCALL SDL_GetCurrentAudioDriver(void);
uint32_t SDLCALL SDL_OpenAudioDevice(const char *, int, const SDL_AudioSpec *, SDL_AudioSpec *, int);
void SDLCALL SDL_PauseAudioDevice(uint32_t, int);
void SDLCALL SDL_CloseAudioDevice(uint32_t);
int SDLCALL SDL_NumJoysticks(void);
void SDLCALL SDL_SetWindowGrab(SDL_Window *, int);
int SDLCALL SDL_SetWindowBrightness(SDL_Window *, float);
void SDLCALL SDL_SetWindowTitle(SDL_Window *, const char*);
void SDLCALL SDL_GetWindowSize(SDL_Window *, int *, int *);
void SDLCALL SDL_SetWindowSize(SDL_Window *, int, int);
void SDLCALL SDL_ShowWindow(SDL_Window *);
void *SDLCALL SDL_GetWindowSurface(SDL_Window *);
int SDLCALL SDL_UpdateWindowSurface(SDL_Window *);
int SDLCALL SDL_FillRect(void*, const void*, uint32_t);
int SDLCALL SDL_SetWindowFullscreen(SDL_Window *, uint32_t);
void SDLCALL SDL_SetHint(const char*, const char*);
int SDLCALL SDL_ShowCursor(int);
uint32_t SDLCALL SDL_GetTicks(void);
int SDLCALL SDL_GetRelativeMouseMode(void);
int SDLCALL SDL_SetClipboardText(const char*);
char *SDLCALL SDL_GetClipboardText(void);

static unsigned long long cnt;
static void SDLCALL cb(void *u, uint8_t *s, int n) { memset(s, 0, n); cnt += n; }
#define CK(x) do { if ((x) != 0) printf("FAIL %s: %s\n", #x, SDL_GetError()); } while (0)
int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    int audio = argc > 1 && !strcmp(argv[1], "noaudio") ? 0 : 1;
    SDL_Init(0);
    uint32_t flags = 0x20 | 0x4000 | 0x200 | 0x2000; /* VIDEO EVENTS JOYSTICK GAMECONTROLLER */
    if (audio) flags |= 0x10;
    printf("init...\n");
    if (SDL_Init(flags) != 0) { printf("SDL_Init failed: %s\n", SDL_GetError()); return 1; }
    printf("driver %s\n", SDL_GetCurrentVideoDriver());
    int nd = SDL_GetNumVideoDisplays();
    printf("displays %d name %s\n", nd, SDL_GetDisplayName(0));
    SDL_DisplayMode m; CK(SDL_GetDesktopDisplayMode(0, &m));
    printf("desktop %dx%d@%d fmt %08x\n", m.w, m.h, m.refresh_rate, m.format);
    int nm = SDL_GetNumDisplayModes(0); printf("modes %d\n", nm);
    for (int i = 0; i < nm; i++) { SDL_DisplayMode q; SDL_GetDisplayMode(0, i, &q); printf(" mode %dx%d@%d\n", q.w, q.h, q.refresh_rate); }
    int b[4]; SDL_GetDisplayBounds(0, b); printf("bounds %d %d %d %d\n", b[0], b[1], b[2], b[3]);
    printf("joysticks %d\n", SDL_NumJoysticks());
    SDL_Window *w = SDL_CreateWindow("sdl probe", 100, 100, 640, 480, 0x4 /*SHOWN=4? */ | 0x20 /*RESIZABLE*/);
    if (!w) { printf("CreateWindow failed: %s\n", SDL_GetError()); return 1; }
    printf("window ok\n");
    void *icon = SDL_CreateRGBSurface(0, 32, 32, 32, 0xff0000, 0xff00, 0xff, 0xff000000);
    SDL_SetWindowIcon(w, icon);
    printf("icon set\n");
    SDL_SetWindowTitle(w, "sdl probe 2");
    void *surf = SDL_GetWindowSurface(w);
    if (surf) { SDL_FillRect(surf, NULL, 0xff8000); CK(SDL_UpdateWindowSurface(w)); printf("surface ok\n"); }
    else printf("GetWindowSurface failed: %s\n", SDL_GetError());
    SDL_SetClipboardText("hello"); char *cbt = SDL_GetClipboardText(); printf("clip %s\n", cbt);
    for (int t = 0; t < 10; t++) {
        SDL_Event e; int n = 0;
        while (SDL_PollEvent(&e)) { n++; if (t == 0) printf("event %x\n", e.type); }
        SDL_Delay(100);
    }
    SDL_SetWindowGrab(w, 1);
    printf("grab ok\n");
    printf("brightness: %d\n", SDL_SetWindowBrightness(w, 1.0f));
    SDL_SetWindowGrab(w, 0);
    if (SDL_SetRelativeMouseMode(1) != 0) printf("relative mouse failed: %s\n", SDL_GetError());
    else printf("relative mouse ok\n");
    for (int t = 0; t < 5; t++) { SDL_Event e; while (SDL_PollEvent(&e)); SDL_Delay(50); }
    SDL_SetRelativeMouseMode(0);
    SDL_SetWindowFullscreen(w, 0x1001);
    for (int t = 0; t < 5; t++) { SDL_Event e; while (SDL_PollEvent(&e)); SDL_Delay(50); }
    SDL_SetWindowFullscreen(w, 0);
    for (int t = 0; t < 3; t++) { SDL_Event e; while (SDL_PollEvent(&e)); SDL_Delay(50); }
    if (audio) {
        printf("audio driver %s\n", SDL_GetCurrentAudioDriver());
        int na = SDL_GetNumAudioDevices(0); printf("audio devices %d\n", na);
        for (int i = 0; i < na; i++) printf(" dev %s\n", SDL_GetAudioDeviceName(i, 0));
        SDL_AudioSpec want, have; memset(&want, 0, sizeof want);
        want.freq = 44100; want.format = 0x8010; want.channels = 2; want.samples = 1024; want.callback = cb;
        uint32_t dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
        if (!dev) printf("OpenAudioDevice failed: %s\n", SDL_GetError());
        else { printf("audio open dev %u freq %d ch %d\n", dev, have.freq, have.channels);
            SDL_PauseAudioDevice(dev, 0); SDL_Delay(700); printf("audio bytes %llu\n", cnt); SDL_CloseAudioDevice(dev); }
    }
    SDL_DestroyWindow(w);
    SDL_Quit();
    printf("done\n");
    return 0;
}
