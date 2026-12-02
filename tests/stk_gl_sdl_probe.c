/* GL through the real SDL2.dll (stock WGL backend): SDL_GL_* attributes, window, 3.3 core context,
 * SDL_GL_GetProcAddress, a few frames, SDL_GL_SwapWindow, glReadPixels.  No SDL headers: the few
 * prototypes are declared by hand.  Driven by tests/stk_gl_sdl.sh (needs SDL2.dll next to the exe). */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>

typedef struct SDL_Window SDL_Window;
typedef void *SDL_GLContext;
int SDL_Init(uint32_t);
const char *SDL_GetError(void);
int SDL_GL_SetAttribute(int, int);
int SDL_GL_GetAttribute(int, int *);
SDL_Window *SDL_CreateWindow(const char *, int, int, int, int, uint32_t);
SDL_GLContext SDL_GL_CreateContext(SDL_Window *);
void *SDL_GL_GetProcAddress(const char *);
int SDL_GL_MakeCurrent(SDL_Window *, SDL_GLContext);
void SDL_GL_SwapWindow(SDL_Window *);
int SDL_GL_SetSwapInterval(int);
int SDL_GL_GetSwapInterval(void);
void SDL_GL_GetDrawableSize(SDL_Window *, int *, int *);
void SDL_GL_DeleteContext(SDL_GLContext);
void SDL_DestroyWindow(SDL_Window *);
void SDL_SetWindowSize(SDL_Window *, int, int);
int SDL_PollEvent(void *);
void SDL_Delay(uint32_t);
void SDL_Quit(void);
int SDL_GL_ExtensionSupported(const char *);

#define SDL_INIT_VIDEO 0x20
#define SDL_WINDOW_OPENGL 2
#define SDL_WINDOW_SHOWN 4
#define SDL_WINDOW_RESIZABLE 0x20
#define SDL_WINDOWPOS_CENTERED 0x2FFF0000
enum { A_RED = 0, A_GREEN, A_BLUE, A_ALPHA, A_BUFFER, DOUBLEBUF, DEPTH, STENCIL, ACC_R, ACC_G, ACC_B, ACC_A, STEREO, MSBUF, MSSAMP,
       A_ACCEL, RETAINED, MAJOR, MINOR, EGL, FLAGS, PROFILE, SHARE, SRGB };

#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_DEPTH_BUFFER_BIT 0x100
#define GL_RGBA 0x1908
#define GL_UNSIGNED_BYTE 0x1401
#define GL_VERSION 0x1F02
#define GL_RENDERER 0x1F01
#define GL_NUM_EXTENSIONS 0x821D
#define GL_EXTENSIONS 0x1F03
typedef void (*fn_clear)(unsigned);
typedef void (*fn_clearcolor)(float, float, float, float);
typedef void (*fn_readpixels)(int, int, int, int, unsigned, unsigned, void *);
typedef const unsigned char *(*fn_getstring)(unsigned);
typedef const unsigned char *(*fn_getstringi)(unsigned, unsigned);
typedef void (*fn_getintegerv)(unsigned, int *);
typedef void (*fn_viewport)(int, int, int, int);
typedef void (*fn_genbuffers)(int, unsigned *);

static int checks, failures;
#define CHECK(cond, name)                                                                             \
    do {                                                                                              \
        checks++;                                                                                     \
        if (cond)                                                                                     \
            printf("ok   %s\n", name);                                                                \
        else {                                                                                        \
            failures++;                                                                               \
            printf("FAIL %s (line %d) %s\n", name, __LINE__, SDL_GetError());                         \
        }                                                                                             \
    } while (0)

int main(int argc, char **argv)
{
    CHECK(SDL_Init(SDL_INIT_VIDEO) == 0, "SDL_Init(VIDEO)");
    if (failures)
        return 1;
    SDL_GL_SetAttribute(MAJOR, 3);
    SDL_GL_SetAttribute(MINOR, 3);
    SDL_GL_SetAttribute(PROFILE, 1);
    SDL_GL_SetAttribute(DEPTH, 24);
    SDL_GL_SetAttribute(STENCIL, 8);
    SDL_GL_SetAttribute(DOUBLEBUF, 1);
    SDL_Window *win = SDL_CreateWindow("sdl gl probe", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 400, 300,
                                       SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    CHECK(win != NULL, "SDL_CreateWindow(OPENGL)");
    if (!win)
        return 1;
    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    CHECK(ctx != NULL, "SDL_GL_CreateContext");
    if (!ctx)
        return 1;
    CHECK(SDL_GL_MakeCurrent(win, ctx) == 0, "SDL_GL_MakeCurrent");
    int major = 0, minor = 0, depth = 0, stencil = 0, dbl = 0;
    SDL_GL_GetAttribute(MAJOR, &major);
    SDL_GL_GetAttribute(MINOR, &minor);
    SDL_GL_GetAttribute(DEPTH, &depth);
    SDL_GL_GetAttribute(STENCIL, &stencil);
    SDL_GL_GetAttribute(DOUBLEBUF, &dbl);
    printf("     context %d.%d depth %d stencil %d double %d\n", major, minor, depth, stencil, dbl);
    CHECK(major >= 3 && depth >= 24 && stencil >= 8 && dbl == 1, "context attributes");

    fn_clear clear = SDL_GL_GetProcAddress("glClear");
    fn_clearcolor clearcolor = SDL_GL_GetProcAddress("glClearColor");
    fn_readpixels readpixels = SDL_GL_GetProcAddress("glReadPixels");
    fn_getstring getstring = SDL_GL_GetProcAddress("glGetString");
    fn_getstringi getstringi = SDL_GL_GetProcAddress("glGetStringi");
    fn_getintegerv getintegerv = SDL_GL_GetProcAddress("glGetIntegerv");
    fn_viewport viewport = SDL_GL_GetProcAddress("glViewport");
    fn_genbuffers genbuffers = SDL_GL_GetProcAddress("glGenBuffers");
    CHECK(clear && clearcolor && readpixels && getstring && getstringi && getintegerv && viewport && genbuffers,
          "SDL_GL_GetProcAddress (1.1 and 3.x)");
    CHECK(SDL_GL_GetProcAddress("glNotARealFunction") == NULL, "unknown function is NULL");
    printf("     GL_VERSION=%s\n     GL_RENDERER=%s\n", getstring(GL_VERSION), getstring(GL_RENDERER));
    int next = 0;
    getintegerv(GL_NUM_EXTENSIONS, &next);
    CHECK(next > 0 && getstringi(GL_EXTENSIONS, 0), "glGetStringi");
    CHECK(SDL_GL_ExtensionSupported("GL_ARB_vertex_buffer_object") != 0, "SDL_GL_ExtensionSupported");
    SDL_GL_SetSwapInterval(0);
    printf("     swap interval %d\n", SDL_GL_GetSwapInterval());

    int bad = 0;
    int hold = argc > 1 ? atoi(argv[1]) : 0;
    for (int f = 0; f < 6; f++) {
        int dw, dh;
        SDL_GL_GetDrawableSize(win, &dw, &dh);
        viewport(0, 0, dw, dh);
        float r = f % 3 == 0, g = f % 3 == 1, b = f % 3 == 2;
        clearcolor(r, g, b, 1.0f);
        clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        unsigned char px[4] = {0};
        readpixels(dw / 2, dh / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
        if (px[0] != (unsigned char)(r * 255) || px[1] != (unsigned char)(g * 255) || px[2] != (unsigned char)(b * 255))
            bad++;
        SDL_GL_SwapWindow(win);
        char ev[64];
        while (SDL_PollEvent(ev)) {}
        SDL_Delay(20);
    }
    CHECK(bad == 0, "frames: clear, readback, SDL_GL_SwapWindow");

    SDL_SetWindowSize(win, 520, 380);
    SDL_Delay(100);
    char ev[64];
    while (SDL_PollEvent(ev)) {}
    int dw, dh;
    SDL_GL_GetDrawableSize(win, &dw, &dh);
    printf("     drawable after resize %dx%d\n", dw, dh);
    CHECK(dw == 520 && dh == 380, "drawable size follows SDL_SetWindowSize");
    viewport(0, 0, dw, dh);
    clearcolor(1, 1, 0, 1);
    clear(GL_COLOR_BUFFER_BIT);
    SDL_GL_SwapWindow(win);
    /* optional hold (GLSDL_HOLD ms): count the input events SDL receives through the GL child window */
    int n_motion = 0, n_button = 0, n_key = 0;
    for (int t = 0; t < hold / 20; t++) {
        while (SDL_PollEvent(ev)) {
            uint32_t type = *(uint32_t *)ev;
            n_motion += type == 0x400;
            n_button += type == 0x401;
            n_key += type == 0x300;
        }
        SDL_Delay(20);
    }
    if (hold)
        printf("     input events: motion=%d button=%d key=%d\n", n_motion, n_button, n_key);

    SDL_GL_DeleteContext(ctx);
    SDL_DestroyWindow(win);
    SDL_Quit();
    printf("gl_sdl_probe: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
