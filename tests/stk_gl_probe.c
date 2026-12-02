/* WGL probe (no SDL): window + pixel format + legacy and 3.3 core contexts through wglGetProcAddress,
 * shader draw, glReadPixels check, SwapBuffers, resize, multi-thread make-current, clean-failure checks.
 * Prints "ok" / "FAIL" lines; exit 0 when all checks pass.  Driven by tests/stk_gl.sh. */
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <string.h>

typedef char GLchar_;
typedef ptrdiff_t GLsizeiptr_;
#define GL_ARRAY_BUFFER 0x8892
#define GL_STATIC_DRAW 0x88E4
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_MAJOR_VERSION 0x821B
#define GL_MINOR_VERSION 0x821C
#define GL_CONTEXT_PROFILE_MASK 0x9126
#define GL_NUM_EXTENSIONS 0x821D
#define GL_FRAMEBUFFER 0x8D40
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_RGBA8 0x8058
#define GL_DEBUG_OUTPUT 0x92E0
#define GL_DEBUG_OUTPUT_SYNCHRONOUS 0x8242
#define GL_DEBUG_CALLBACK_FUNCTION 0x8244
#define GL_DEBUG_SOURCE_APPLICATION 0x824A
#define GL_DEBUG_TYPE_MARKER 0x8268
#define GL_DEBUG_SEVERITY_NOTIFICATION 0x826B
#define WGL_CONTEXT_MAJOR_VERSION_ARB 0x2091
#define WGL_CONTEXT_MINOR_VERSION_ARB 0x2092
#define WGL_CONTEXT_FLAGS_ARB 0x2094
#define WGL_CONTEXT_PROFILE_MASK_ARB 0x9126
#define WGL_CONTEXT_CORE_PROFILE_BIT_ARB 1
#define WGL_CONTEXT_DEBUG_BIT_ARB 1
#define WGL_DRAW_TO_WINDOW_ARB 0x2001
#define WGL_ACCELERATION_ARB 0x2003
#define WGL_SUPPORT_OPENGL_ARB 0x2010
#define WGL_DOUBLE_BUFFER_ARB 0x2011
#define WGL_PIXEL_TYPE_ARB 0x2013
#define WGL_COLOR_BITS_ARB 0x2014
#define WGL_RED_BITS_ARB 0x2015
#define WGL_DEPTH_BITS_ARB 0x2022
#define WGL_STENCIL_BITS_ARB 0x2023
#define WGL_FULL_ACCELERATION_ARB 0x2027
#define WGL_TYPE_RGBA_ARB 0x202B
#define WGL_SAMPLES_ARB 0x2042
#define WGL_NUMBER_PIXEL_FORMATS_ARB 0x2000

static int checks, failures;
#define CHECK(cond, name)                                                                             \
    do {                                                                                              \
        checks++;                                                                                     \
        if (cond)                                                                                     \
            printf("ok   %s\n", name);                                                                \
        else {                                                                                        \
            failures++;                                                                               \
            printf("FAIL %s (line %d)\n", name, __LINE__);                                            \
        }                                                                                             \
    } while (0)

typedef HGLRC(WINAPI *PFN_ctxattr)(HDC, HGLRC, const int *);
typedef BOOL(WINAPI *PFN_choose)(HDC, const int *, const FLOAT *, UINT, int *, UINT *);
typedef BOOL(WINAPI *PFN_getattr)(HDC, int, int, UINT, const int *, int *);
typedef const char *(WINAPI *PFN_extstr)(HDC);
typedef BOOL(WINAPI *PFN_swapint)(int);
typedef int(WINAPI *PFN_getswapint)(void);
typedef GLuint(WINAPI *PFN_createshader)(GLenum);
typedef void(WINAPI *PFN_shadersource)(GLuint, GLsizei, const char *const *, const GLint *);
typedef void(WINAPI *PFN_u)(GLuint);
typedef void(WINAPI *PFN_getiv)(GLuint, GLenum, GLint *);
typedef GLuint(WINAPI *PFN_createprogram)(void);
typedef void(WINAPI *PFN_attach)(GLuint, GLuint);
typedef void(WINAPI *PFN_genv)(GLsizei, GLuint *);
typedef void(WINAPI *PFN_bindbuf)(GLenum, GLuint);
typedef void(WINAPI *PFN_bufdata)(GLenum, GLsizeiptr_, const void *, GLenum);
typedef const GLubyte *(WINAPI *PFN_getstringi)(GLenum, GLuint);
typedef void(WINAPI *PFN_dbgcb)(void *, const void *);
typedef void(WINAPI *PFN_dbginsert)(GLenum, GLenum, GLuint, GLenum, GLsizei, const char *);
typedef void(WINAPI *PFN_getptr)(GLenum, void **);

static PFN_createshader glCreateShader_;
static PFN_shadersource glShaderSource_;
static PFN_u glCompileShader_, glUseProgram_, glLinkProgram_, glBindVertexArray_;
static PFN_getiv glGetShaderiv_, glGetProgramiv_;
static PFN_createprogram glCreateProgram_;
static PFN_attach glAttachShader_;
static PFN_genv glGenVertexArrays_, glGenBuffers_;
static PFN_bindbuf glBindBuffer_;
static PFN_bufdata glBufferData_;

static volatile int dbg_hits;
static void WINAPI dbg_cb(GLenum src, GLenum type, GLuint id, GLenum sev, GLsizei len, const char *msg, const void *up)
{
    if (up == (const void *)0x1234 && id == 77 && !strcmp(msg, "hello"))
        dbg_hits++;
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_DESTROY)
        PostQuitMessage(0);
    return DefWindowProcA(h, m, w, l);
}

static void pump(int ms)
{
    MSG msg;
    DWORD end = GetTickCount() + ms;
    while (GetTickCount() < end) {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        Sleep(10);
    }
}

static const char *vs_src = "#version 330 core\nlayout(location=0) in vec2 p;\nvoid main(){gl_Position=vec4(p,0.0,1.0);}\n";
static const char *fs_src = "#version 330 core\nout vec4 c;\nvoid main(){c=vec4(0.0,1.0,0.0,1.0);}\n";

static HDC g_dc;
static HGLRC g_rc;
static volatile int thread_ok;

static DWORD WINAPI thread_main(LPVOID arg)
{
    /* the context was released by the main thread: a second thread can take it */
    if (!wglMakeCurrent(g_dc, g_rc))
        return 1;
    glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    unsigned char px[4] = {0};
    glReadPixels(5, 5, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
    thread_ok = px[0] == 0 && px[1] == 0 && px[2] == 255 && wglGetCurrentContext() == g_rc;
    wglMakeCurrent(NULL, NULL);
    return 0;
}

int main(void)
{
    WNDCLASSA wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "glprobe";
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    RegisterClassA(&wc);
    HWND hw = CreateWindowExA(0, "glprobe", "gl probe", WS_OVERLAPPEDWINDOW, 50, 50, 330, 270, NULL, NULL, wc.hInstance, NULL);
    CHECK(hw != NULL, "CreateWindow");
    ShowWindow(hw, SW_SHOW);
    pump(100);
    RECT rc;
    GetClientRect(hw, &rc);
    int cw = rc.right, ch = rc.bottom;
    HDC dc = GetDC(hw);
    g_dc = dc;

    PIXELFORMATDESCRIPTOR pfd;
    memset(&pfd, 0, sizeof pfd);
    pfd.nSize = sizeof pfd;
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;
    int nfmt = DescribePixelFormat(dc, 1, sizeof pfd, &pfd);
    CHECK(nfmt > 0, "DescribePixelFormat count");
    printf("     %d pixel formats\n", nfmt);
    memset(&pfd, 0, sizeof pfd);
    pfd.nSize = sizeof pfd;
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;
    int pf = ChoosePixelFormat(dc, &pfd);
    CHECK(pf > 0, "ChoosePixelFormat");
    PIXELFORMATDESCRIPTOR got;
    CHECK(DescribePixelFormat(dc, pf, sizeof got, &got) == nfmt && (got.dwFlags & PFD_DOUBLEBUFFER) &&
              got.cDepthBits >= 24 && got.cStencilBits >= 8 && got.cColorBits >= 24,
          "chosen format matches the request");
    CHECK(GetPixelFormat(dc) == 0, "GetPixelFormat before SetPixelFormat is 0");
    CHECK(wglCreateContext(dc) == NULL, "wglCreateContext without a pixel format fails");
    CHECK(SetPixelFormat(dc, pf, &pfd), "SetPixelFormat");
    CHECK(GetPixelFormat(dc) == pf, "GetPixelFormat");

    HGLRC legacy = wglCreateContext(dc);
    CHECK(legacy != NULL, "wglCreateContext");
    CHECK(wglMakeCurrent(dc, legacy), "wglMakeCurrent(legacy)");
    CHECK(wglGetCurrentContext() == legacy && wglGetCurrentDC() == dc, "wglGetCurrent*");
    const char *ver = (const char *)glGetString(GL_VERSION);
    printf("     legacy GL_VERSION=%s RENDERER=%s\n", ver ? ver : "(null)", glGetString(GL_RENDERER));
    CHECK(ver && *ver, "glGetString(GL_VERSION)");

    PFN_extstr getext = (PFN_extstr)wglGetProcAddress("wglGetExtensionsStringARB");
    CHECK(getext != NULL, "wglGetProcAddress(wglGetExtensionsStringARB)");
    const char *wext = getext ? getext(dc) : "";
    printf("     WGL extensions: %s\n", wext);
    CHECK(strstr(wext, "WGL_ARB_create_context_profile") && strstr(wext, "WGL_ARB_pixel_format") &&
              strstr(wext, "WGL_EXT_swap_control"),
          "extension string");
    PFN_ctxattr createattr = (PFN_ctxattr)wglGetProcAddress("wglCreateContextAttribsARB");
    PFN_choose choose = (PFN_choose)wglGetProcAddress("wglChoosePixelFormatARB");
    PFN_getattr getattr = (PFN_getattr)wglGetProcAddress("wglGetPixelFormatAttribivARB");
    PFN_swapint swapint = (PFN_swapint)wglGetProcAddress("wglSwapIntervalEXT");
    PFN_getswapint getswapint = (PFN_getswapint)wglGetProcAddress("wglGetSwapIntervalEXT");
    CHECK(createattr && choose && getattr && swapint && getswapint, "WGL extension entry points");
    CHECK(wglGetProcAddress("glNoSuchFunctionAnywhere") == NULL, "unknown name returns NULL");
    CHECK(wglGetProcAddress("wglNoSuch") == NULL, "unknown wgl name returns NULL");

    /* ARB pixel format query / choose */
    int nf = 0, an = WGL_NUMBER_PIXEL_FORMATS_ARB;
    CHECK(getattr(dc, 1, 0, 1, &an, &nf) && nf == nfmt, "WGL_NUMBER_PIXEL_FORMATS_ARB");
    int attrs[] = {WGL_DRAW_TO_WINDOW_ARB, 1, WGL_SUPPORT_OPENGL_ARB, 1, WGL_DOUBLE_BUFFER_ARB, 1,
                   WGL_PIXEL_TYPE_ARB, WGL_TYPE_RGBA_ARB, WGL_ACCELERATION_ARB, WGL_FULL_ACCELERATION_ARB,
                   WGL_RED_BITS_ARB, 8, WGL_DEPTH_BITS_ARB, 24, WGL_STENCIL_BITS_ARB, 8, 0};
    int fmts[8];
    UINT nm = 0;
    CHECK(choose(dc, attrs, NULL, 8, fmts, &nm) && nm >= 1, "wglChoosePixelFormatARB");
    int qa[] = {WGL_RED_BITS_ARB, WGL_DEPTH_BITS_ARB, WGL_STENCIL_BITS_ARB, WGL_DOUBLE_BUFFER_ARB, WGL_SAMPLES_ARB};
    int qv[5] = {0};
    CHECK(getattr(dc, fmts[0], 0, 5, qa, qv) && qv[0] == 8 && qv[1] >= 24 && qv[2] >= 8 && qv[3] == 1, "attribs of chosen format");
    int bad[] = {0x7777, 1, 0};
    nm = 99;
    CHECK(!choose(dc, bad, NULL, 8, fmts, &nm), "unknown attribute fails");
    int none[] = {WGL_DEPTH_BITS_ARB, 128, 0};
    CHECK(choose(dc, none, NULL, 8, fmts, &nm) && nm == 0, "no format matches 128 depth bits");

    /* ABI: 6 doubles (two on the stack), exported 1.1 entry points */
    {
        GLdouble m[16] = {0}, dr[2] = {0};
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        glOrtho(0.0, 100.0, 0.0, 50.0, -1.0, 1.0);
        glGetDoublev(GL_PROJECTION_MATRIX, m);
        CHECK(m[0] > 0.0199 && m[0] < 0.0201 && m[5] > 0.0399 && m[5] < 0.0401 && m[10] < -0.99 && m[12] < -0.99,
              "glOrtho / glGetDoublev (double arguments)");
        glDepthRange(0.25, 0.75);
        glGetDoublev(GL_DEPTH_RANGE, dr);
        CHECK(dr[0] == 0.25 && dr[1] == 0.75, "glDepthRange (double arguments)");
    }
    wglMakeCurrent(NULL, NULL);
    CHECK(wglGetCurrentContext() == NULL, "released");
    wglDeleteContext(legacy);

    /* 3.3 core context */
    int cattr[] = {WGL_CONTEXT_MAJOR_VERSION_ARB, 3, WGL_CONTEXT_MINOR_VERSION_ARB, 3, WGL_CONTEXT_PROFILE_MASK_ARB,
                   WGL_CONTEXT_CORE_PROFILE_BIT_ARB, WGL_CONTEXT_FLAGS_ARB, WGL_CONTEXT_DEBUG_BIT_ARB, 0};
    HGLRC rcx = createattr(dc, NULL, cattr);
    CHECK(rcx != NULL, "wglCreateContextAttribsARB 3.3 core");
    g_rc = rcx;
    CHECK(wglMakeCurrent(dc, rcx), "wglMakeCurrent(3.3 core)");
    GLint major = 0, minor = 0, prof = 0;
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &prof);
    printf("     core GL_VERSION=%s RENDERER=%s (%d.%d profile=%d)\n", glGetString(GL_VERSION), glGetString(GL_RENDERER), major, minor, prof);
    CHECK(major >= 3 && (major > 3 || minor >= 3) && (prof & 1), "core profile >= 3.3");

#define LOADF(var, name) (var) = (void *)wglGetProcAddress(name)
    LOADF(glCreateShader_, "glCreateShader");
    LOADF(glShaderSource_, "glShaderSource");
    LOADF(glCompileShader_, "glCompileShader");
    LOADF(glGetShaderiv_, "glGetShaderiv");
    LOADF(glGetProgramiv_, "glGetProgramiv");
    LOADF(glCreateProgram_, "glCreateProgram");
    LOADF(glAttachShader_, "glAttachShader");
    LOADF(glLinkProgram_, "glLinkProgram");
    LOADF(glUseProgram_, "glUseProgram");
    LOADF(glGenVertexArrays_, "glGenVertexArrays");
    LOADF(glBindVertexArray_, "glBindVertexArray");
    LOADF(glGenBuffers_, "glGenBuffers");
    LOADF(glBindBuffer_, "glBindBuffer");
    LOADF(glBufferData_, "glBufferData");
    void (WINAPI *glEnableVertexAttribArray_)(GLuint) = (void *)wglGetProcAddress("glEnableVertexAttribArray");
    void (WINAPI *glVertexAttribPointer_)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void *) = (void *)wglGetProcAddress("glVertexAttribPointer");
    PFN_getstringi getstringi = (void *)wglGetProcAddress("glGetStringi");
    CHECK(glCreateShader_ && glShaderSource_ && glCompileShader_ && glGenVertexArrays_ && glBufferData_ && glEnableVertexAttribArray_ && glVertexAttribPointer_ && getstringi, "GL 3.x entry points");
    GLint next = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &next);
    CHECK(next > 0 && getstringi(GL_EXTENSIONS, 0) != NULL, "glGetStringi / GL_NUM_EXTENSIONS");

    /* debug callback: ms_abi application callback wrapped in a SysV trampoline */
    PFN_dbgcb dbgcb = (void *)wglGetProcAddress("glDebugMessageCallback");
    PFN_dbginsert dbgins = (void *)wglGetProcAddress("glDebugMessageInsert");
    PFN_getptr getptr = (void *)wglGetProcAddress("glGetPointerv");
    if (dbgcb && dbgins) {
        glEnable(GL_DEBUG_OUTPUT);
        glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
        dbgcb((void *)dbg_cb, (const void *)0x1234);
        dbgins(GL_DEBUG_SOURCE_APPLICATION, GL_DEBUG_TYPE_MARKER, 77, GL_DEBUG_SEVERITY_NOTIFICATION, -1, "hello");
        CHECK(dbg_hits == 1, "debug callback reaches the ms_abi function");
        void *fn = NULL;
        getptr(GL_DEBUG_CALLBACK_FUNCTION, &fn);
        CHECK(fn == (void *)dbg_cb, "glGetPointerv reports the application callback");
    } else
        printf("     (no KHR_debug in this context)\n");

    /* ABI: float arguments, 64-bit arguments, pointer results */
    {
        void (WINAPI *va4f)(GLuint, GLfloat, GLfloat, GLfloat, GLfloat) = (void *)wglGetProcAddress("glVertexAttrib4f");
        void (WINAPI *gva)(GLuint, GLenum, GLfloat *) = (void *)wglGetProcAddress("glGetVertexAttribfv");
        GLfloat out[4] = {0};
        va4f(3, 1.5f, 2.5f, 3.5f, 4.5f);
        gva(3, 0x8626, out);
        CHECK(out[0] == 1.5f && out[1] == 2.5f && out[2] == 3.5f && out[3] == 4.5f, "glVertexAttrib4f (float arguments)");
        void *(WINAPI *fence)(GLenum, GLbitfield) = (void *)wglGetProcAddress("glFenceSync");
        GLenum(WINAPI * waitsync)(void *, GLbitfield, unsigned long long) = (void *)wglGetProcAddress("glClientWaitSync");
        void (WINAPI *delsync)(void *) = (void *)wglGetProcAddress("glDeleteSync");
        void *sync = fence(0x9117, 0);
        glFlush();
        GLenum r = waitsync(sync, 1, 1000000000ull);
        CHECK(sync && (r == 0x911A || r == 0x911C), "glFenceSync / glClientWaitSync (pointer, 64-bit)");
        delsync(sync);
    }

    /* vsync */
    CHECK(swapint(0), "wglSwapIntervalEXT(0)");
    printf("     swapint(1) -> %d\n", swapint(1));
    printf("     swap interval %d\n", getswapint());

    /* clear + readback */
    glViewport(0, 0, cw, ch);
    glClearColor(1.0f, 0.5f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    unsigned char px[4] = {0};
    glReadPixels(10, 10, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
    printf("     clear pixel %d %d %d %d\n", px[0], px[1], px[2], px[3]);
    CHECK(px[0] == 255 && px[1] >= 127 && px[1] <= 128 && px[2] == 0, "glClear + glReadPixels");
    CHECK(glGetError() == 0, "no GL error");

    /* shader draw */
    GLuint vs = glCreateShader_(GL_VERTEX_SHADER), fs = glCreateShader_(GL_FRAGMENT_SHADER);
    glShaderSource_(vs, 1, &vs_src, NULL);
    glCompileShader_(vs);
    glShaderSource_(fs, 1, &fs_src, NULL);
    glCompileShader_(fs);
    GLint ok = 0;
    glGetShaderiv_(vs, GL_COMPILE_STATUS, &ok);
    CHECK(ok, "vertex shader compiles");
    glGetShaderiv_(fs, GL_COMPILE_STATUS, &ok);
    CHECK(ok, "fragment shader compiles");
    GLuint prog = glCreateProgram_();
    glAttachShader_(prog, vs);
    glAttachShader_(prog, fs);
    glLinkProgram_(prog);
    glGetProgramiv_(prog, GL_LINK_STATUS, &ok);
    CHECK(ok, "program links");
    GLuint vao = 0, vbo = 0;
    glGenVertexArrays_(1, &vao);
    glBindVertexArray_(vao);
    glGenBuffers_(1, &vbo);
    glBindBuffer_(GL_ARRAY_BUFFER, vbo);
    float tri[] = {-1.0f, -1.0f, 3.0f, -1.0f, -1.0f, 3.0f};
    glBufferData_(GL_ARRAY_BUFFER, sizeof tri, tri, GL_STATIC_DRAW);
    glEnableVertexAttribArray_(0);
    glVertexAttribPointer_(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glUseProgram_(prog);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glReadPixels(cw / 2, ch / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
    printf("     draw pixel %d %d %d %d\n", px[0], px[1], px[2], px[3]);
    CHECK(px[0] == 0 && px[1] == 255 && px[2] == 0, "shader triangle drawn");
    CHECK(SwapBuffers(dc), "SwapBuffers");
    CHECK(glGetError() == 0, "no GL error after draw");

    /* resize: the GL child follows the client area */
    SetWindowPos(hw, NULL, 0, 0, 450, 350, SWP_NOMOVE | SWP_NOZORDER);
    pump(200);
    GetClientRect(hw, &rc);
    glViewport(0, 0, rc.right, rc.bottom);
    glClearColor(0.0f, 1.0f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glReadPixels(rc.right - 3, rc.bottom - 3, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
    CHECK(px[0] == 0 && px[1] == 255 && px[2] == 255, "draw into the resized window");
    SwapBuffers(dc);
    if (getenv("GLPROBE_HOLD"))
        pump(atoi(getenv("GLPROBE_HOLD")));

    /* another thread takes the context */
    CHECK(wglMakeCurrent(NULL, NULL), "release before handing over");
    HANDLE th = CreateThread(NULL, 0, thread_main, NULL, 0, NULL);
    WaitForSingleObject(th, 10000);
    CHECK(thread_ok, "second thread makes the context current and renders");
    CHECK(wglMakeCurrent(dc, rcx), "main thread takes the context back");

    /* shared lists */
    HGLRC a = createattr(dc, NULL, cattr), b = createattr(dc, a, cattr);
    CHECK(a && b, "shared context creation");
    CHECK(wglDeleteContext(b) && wglDeleteContext(a), "wglDeleteContext");

    /* an unsupported version fails cleanly */
    int bad_ver[] = {WGL_CONTEXT_MAJOR_VERSION_ARB, 9, WGL_CONTEXT_MINOR_VERSION_ARB, 9, 0};
    SetLastError(0);
    CHECK(createattr(dc, NULL, bad_ver) == NULL && GetLastError() != 0, "9.9 context fails with an error");

    wglMakeCurrent(NULL, NULL);
    CHECK(wglDeleteContext(rcx), "delete 3.3 context");
    ReleaseDC(hw, dc);
    DestroyWindow(hw);
    printf("gl_probe: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
