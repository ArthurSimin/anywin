/* OpenGL glue: the Xlib / GLX side of the opengl32 namespace (opengl32.c holds the Win32 side).
 *
 * The runtime talks to X11 over its own wire client (x11.c); GLX needs a real Xlib connection, so the
 * first use dlopens libX11.so.6 and libGL.so.1 and opens a second connection to the same display
 * (DISPLAY / XAUTHORITY are honoured by Xlib itself).  Nothing here is linked against X11 or GL: in a
 * static executable (no _DYNAMIC) or without the libraries / the display every function fails cleanly.
 *
 * All functions in this file use the native SysV ABI and know nothing about HWNDs: opengl32.c passes
 * X window ids and geometry. */
#include "aw.h"
#include "gl_glue.h"

/* the X11 / GLX headers are only needed at build time (nothing is linked against the libraries); without
 * them this file builds as a set of stubs and every opengl32 entry point fails cleanly */
#if __has_include(<X11/Xlib.h>) && __has_include(<X11/Xutil.h>) && __has_include(<GL/glx.h>)
#include <dlfcn.h>
#include <pthread.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <GL/glx.h>

#pragma weak dlopen
#pragma weak dlsym
#pragma weak _DYNAMIC
extern char _DYNAMIC[] __attribute__((weak));

#ifndef GLX_FRAMEBUFFER_SRGB_CAPABLE_ARB
#define GLX_FRAMEBUFFER_SRGB_CAPABLE_ARB 0x20B2
#endif
#ifndef GLX_SWAP_INTERVAL_EXT
#define GLX_SWAP_INTERVAL_EXT 0x20F1
#endif

typedef GLXContext (*pfn_create_attribs)(Display *, GLXFBConfig, GLXContext, Bool, const int *);
typedef void (*pfn_swap_ext)(Display *, GLXDrawable, int);
typedef int (*pfn_swap_int)(int);

static struct {
    pthread_once_t once;
    int ok;
    void *hx, *hgl;
    Display *dpy;
    int screen, depth;
    Window root;
    const char *exts;
    char *ext_copy;
    int err_seq;
    /* Xlib */
    __typeof__(XOpenDisplay) *XOpenDisplay_;
    __typeof__(XInitThreads) *XInitThreads_;
    __typeof__(XSetErrorHandler) *XSetErrorHandler_;
    __typeof__(XSync) *XSync_;
    __typeof__(XFlush) *XFlush_;
    __typeof__(XCreateWindow) *XCreateWindow_;
    __typeof__(XDestroyWindow) *XDestroyWindow_;
    __typeof__(XMoveResizeWindow) *XMoveResizeWindow_;
    __typeof__(XMapWindow) *XMapWindow_;
    __typeof__(XUnmapWindow) *XUnmapWindow_;
    __typeof__(XCreateColormap) *XCreateColormap_;
    __typeof__(XFreeColormap) *XFreeColormap_;
    __typeof__(XFree) *XFree_;
    __typeof__(XDefaultScreen) *XDefaultScreen_;
    __typeof__(XRootWindow) *XRootWindow_;
    __typeof__(XDefaultDepth) *XDefaultDepth_;
    /* GLX */
    __typeof__(glXGetProcAddressARB) *glXGetProcAddressARB_;
    __typeof__(glXGetFBConfigs) *glXGetFBConfigs_;
    __typeof__(glXGetFBConfigAttrib) *glXGetFBConfigAttrib_;
    __typeof__(glXGetVisualFromFBConfig) *glXGetVisualFromFBConfig_;
    __typeof__(glXCreateNewContext) *glXCreateNewContext_;
    __typeof__(glXDestroyContext) *glXDestroyContext_;
    __typeof__(glXMakeCurrent) *glXMakeCurrent_;
    __typeof__(glXSwapBuffers) *glXSwapBuffers_;
    __typeof__(glXQueryExtensionsString) *glXQueryExtensionsString_;
    __typeof__(glXGetCurrentDrawable) *glXGetCurrentDrawable_;
    __typeof__(glXQueryDrawable) *glXQueryDrawable_;
    pfn_create_attribs glXCreateContextAttribsARB_;
    pfn_swap_ext glXSwapIntervalEXT_;
    pfn_swap_int glXSwapIntervalMESA_, glXSwapIntervalSGI_, glXGetSwapIntervalMESA_;
    int swap_ext, swap_mesa, swap_sgi, swap_tear;
} G = {.once = PTHREAD_ONCE_INIT};

static glue_pf *pfs;
static int npfs;

struct glue_win {
    Window xid;
    Colormap cmap;
    int pf;
    int x, y, w, h, mapped;
};

struct glue_ctx {
    GLXContext c;
    int pf;
    int *attribs; /* zero-terminated copy, NULL for a legacy context */
    int cur_threads;
};

static int x_error(Display *d, XErrorEvent *e)
{
    (void)d;
    __atomic_add_fetch(&G.err_seq, 1, __ATOMIC_SEQ_CST);
    TRACE("gl_glue: X error %d (request %d.%d) resource 0x%lx", e->error_code, e->request_code, e->minor_code,
          (unsigned long)e->resourceid);
    return 0;
}

static int have_ext(const char *name)
{
    if (!G.exts)
        return 0;
    size_t n = strlen(name);
    for (const char *p = G.exts; (p = strstr(p, name)); p += n)
        if ((p == G.exts || p[-1] == ' ') && (p[n] == ' ' || !p[n]))
            return 1;
    return 0;
}

int glue_has_glx_ext(const char *name) { return glue_init() && have_ext(name); }

static int pf_attr(GLXFBConfig c, int a)
{
    int v = 0;
    if (G.glXGetFBConfigAttrib_(G.dpy, c, a, &v) != Success)
        return 0;
    return v;
}

static int pf_cmp(const void *pa, const void *pb)
{
    const glue_pf *a = pa, *b = pb;
#define CMP(expr_a, expr_b) do { int x_ = (expr_a), y_ = (expr_b); if (x_ != y_) return x_ < y_ ? -1 : 1; } while (0)
    CMP(!a->dbl, !b->dbl);
    CMP(a->srgb, b->srgb);
    CMP(a->samples, b->samples);
    CMP(a->stereo, b->stereo);
    CMP(-a->a, -b->a);
    CMP(-a->depth, -b->depth);
    CMP(-a->stencil, -b->stencil);
    CMP(a->accum, b->accum);
    CMP(a->vid, b->vid);
    return 0;
#undef CMP
}

static void enum_formats(void)
{
    int n = 0;
    GLXFBConfig *all = G.glXGetFBConfigs_(G.dpy, G.screen, &n);
    if (!all || n <= 0)
        return;
    glue_pf *tmp = calloc((size_t)n, sizeof *tmp);
    int nt = 0;
    for (int pass = 0; pass < 2 && !nt; pass++) {
        for (int i = 0; i < n; i++) {
            GLXFBConfig c = all[i];
            if (!(pf_attr(c, GLX_RENDER_TYPE) & GLX_RGBA_BIT) || !(pf_attr(c, GLX_DRAWABLE_TYPE) & GLX_WINDOW_BIT))
                continue;
            if (pf_attr(c, GLX_X_VISUAL_TYPE) != GLX_TRUE_COLOR)
                continue;
            int cav = pf_attr(c, GLX_CONFIG_CAVEAT);
            if (pass == 0 && cav != GLX_NONE && cav != 0)
                continue;
            glue_pf p;
            memset(&p, 0, sizeof p);
            p.r = pf_attr(c, GLX_RED_SIZE);
            p.g = pf_attr(c, GLX_GREEN_SIZE);
            p.b = pf_attr(c, GLX_BLUE_SIZE);
            p.a = pf_attr(c, GLX_ALPHA_SIZE);
            if (p.r != 8 || p.g != 8 || p.b != 8) /* 8-bit channels only: no float / 10-bit / 565 formats */
                continue;
            XVisualInfo *vi = G.glXGetVisualFromFBConfig_(G.dpy, c);
            if (!vi)
                continue;
            int vd = vi->depth;
            p.vid = (int)vi->visualid;
            G.XFree_(vi);
            if (vd != G.depth)
                continue;
            p.fbc = c;
            p.depth = pf_attr(c, GLX_DEPTH_SIZE);
            p.stencil = pf_attr(c, GLX_STENCIL_SIZE);
            p.samples = pf_attr(c, GLX_SAMPLES);
            p.sbufs = pf_attr(c, GLX_SAMPLE_BUFFERS);
            if (!p.sbufs)
                p.samples = 0;
            p.accum_r = pf_attr(c, GLX_ACCUM_RED_SIZE);
            p.accum_g = pf_attr(c, GLX_ACCUM_GREEN_SIZE);
            p.accum_b = pf_attr(c, GLX_ACCUM_BLUE_SIZE);
            p.accum_a = pf_attr(c, GLX_ACCUM_ALPHA_SIZE);
            p.accum = p.accum_r + p.accum_g + p.accum_b + p.accum_a;
            p.aux = pf_attr(c, GLX_AUX_BUFFERS);
            p.dbl = pf_attr(c, GLX_DOUBLEBUFFER) != 0;
            p.stereo = pf_attr(c, GLX_STEREO) != 0;
            p.srgb = pf_attr(c, GLX_FRAMEBUFFER_SRGB_CAPABLE_ARB) != 0;
            /* one entry per distinct combination */
            int dup = 0;
            for (int k = 0; k < nt && !dup; k++) {
                const glue_pf *q = &tmp[k];
                dup = q->a == p.a && q->depth == p.depth && q->stencil == p.stencil && q->samples == p.samples &&
                      q->accum == p.accum && q->aux == p.aux && q->dbl == p.dbl && q->stereo == p.stereo &&
                      q->srgb == p.srgb;
            }
            if (!dup)
                tmp[nt++] = p;
        }
    }
    G.XFree_(all);
    qsort(tmp, (size_t)nt, sizeof *tmp, pf_cmp);
    if (nt > 128)
        nt = 128;
    pfs = tmp;
    npfs = nt;
}

#define LOAD(h, n) do { G.n##_ = dlsym(h, #n); if (!G.n##_) return 0; } while (0)

static int load_libs(void)
{
    if (!_DYNAMIC || !dlopen || !dlsym)
        return 0;
    G.hx = dlopen("libX11.so.6", RTLD_NOW | RTLD_GLOBAL);
    if (!G.hx)
        return 0;
    G.hgl = dlopen("libGL.so.1", RTLD_NOW | RTLD_GLOBAL);
    if (!G.hgl)
        return 0;
    LOAD(G.hx, XOpenDisplay);
    LOAD(G.hx, XInitThreads);
    LOAD(G.hx, XSetErrorHandler);
    LOAD(G.hx, XSync);
    LOAD(G.hx, XFlush);
    LOAD(G.hx, XCreateWindow);
    LOAD(G.hx, XDestroyWindow);
    LOAD(G.hx, XMoveResizeWindow);
    LOAD(G.hx, XMapWindow);
    LOAD(G.hx, XUnmapWindow);
    LOAD(G.hx, XCreateColormap);
    LOAD(G.hx, XFreeColormap);
    LOAD(G.hx, XFree);
    LOAD(G.hx, XDefaultScreen);
    LOAD(G.hx, XRootWindow);
    LOAD(G.hx, XDefaultDepth);
    LOAD(G.hgl, glXGetProcAddressARB);
    LOAD(G.hgl, glXGetFBConfigs);
    LOAD(G.hgl, glXGetFBConfigAttrib);
    LOAD(G.hgl, glXGetVisualFromFBConfig);
    LOAD(G.hgl, glXCreateNewContext);
    LOAD(G.hgl, glXDestroyContext);
    LOAD(G.hgl, glXMakeCurrent);
    LOAD(G.hgl, glXSwapBuffers);
    LOAD(G.hgl, glXQueryExtensionsString);
    LOAD(G.hgl, glXGetCurrentDrawable);
    LOAD(G.hgl, glXQueryDrawable);
    return 1;
}

static void init_once(void)
{
    if (!load_libs())
        return;
    const char *d = getenv("DISPLAY");
    if (!d || !*d)
        return;
    G.XInitThreads_();
    G.dpy = G.XOpenDisplay_(NULL);
    if (!G.dpy)
        return;
    G.XSetErrorHandler_(x_error);
    G.screen = G.XDefaultScreen_(G.dpy);
    G.root = G.XRootWindow_(G.dpy, G.screen);
    G.depth = G.XDefaultDepth_(G.dpy, G.screen);
    const char *e = G.glXQueryExtensionsString_(G.dpy, G.screen);
    G.ext_copy = strdup(e ? e : "");
    G.exts = G.ext_copy;
    G.glXCreateContextAttribsARB_ = (pfn_create_attribs)(void *)G.glXGetProcAddressARB_((const GLubyte *)"glXCreateContextAttribsARB");
    if (!have_ext("GLX_ARB_create_context"))
        G.glXCreateContextAttribsARB_ = NULL;
    if (have_ext("GLX_EXT_swap_control"))
        G.glXSwapIntervalEXT_ = (pfn_swap_ext)(void *)G.glXGetProcAddressARB_((const GLubyte *)"glXSwapIntervalEXT");
    if (have_ext("GLX_MESA_swap_control")) {
        G.glXSwapIntervalMESA_ = (pfn_swap_int)(void *)G.glXGetProcAddressARB_((const GLubyte *)"glXSwapIntervalMESA");
        G.glXGetSwapIntervalMESA_ = (pfn_swap_int)(void *)G.glXGetProcAddressARB_((const GLubyte *)"glXGetSwapIntervalMESA");
    }
    if (have_ext("GLX_SGI_swap_control"))
        G.glXSwapIntervalSGI_ = (pfn_swap_int)(void *)G.glXGetProcAddressARB_((const GLubyte *)"glXSwapIntervalSGI");
    G.swap_tear = have_ext("GLX_EXT_swap_control_tear");
    enum_formats();
    if (npfs <= 0)
        return;
    G.ok = 1;
    TRACE("gl_glue: GLX ready, %d pixel formats", npfs);
}

int glue_init(void)
{
    pthread_once(&G.once, init_once);
    return G.ok;
}

int glue_npf(void) { return glue_init() ? npfs : 0; }

const glue_pf *glue_pf_get(int idx)
{
    if (!glue_init() || idx < 1 || idx > npfs)
        return NULL;
    return &pfs[idx - 1];
}

int glue_can_create_attribs(void) { return glue_init() && G.glXCreateContextAttribsARB_ != NULL; }

/* ------------------------------------------------------------------ windows */
glue_win *glue_win_create(unsigned long parent, int pf, int x, int y, int w, int h, int visible)
{
    const glue_pf *p = glue_pf_get(pf);
    if (!p || !parent)
        return NULL;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    XVisualInfo *vi = G.glXGetVisualFromFBConfig_(G.dpy, p->fbc);
    if (!vi)
        return NULL;
    int seq = __atomic_load_n(&G.err_seq, __ATOMIC_SEQ_CST);
    glue_win *gw = calloc(1, sizeof *gw);
    gw->pf = pf;
    gw->cmap = G.XCreateColormap_(G.dpy, G.root, vi->visual, AllocNone);
    XSetWindowAttributes at;
    memset(&at, 0, sizeof at);
    at.colormap = gw->cmap;
    at.border_pixel = 0;
    at.event_mask = 0; /* pointer / key events propagate to the runtime's window */
    gw->xid = G.XCreateWindow_(G.dpy, (Window)parent, x, y, (unsigned)w, (unsigned)h, 0, vi->depth, InputOutput,
                               vi->visual, CWColormap | CWBorderPixel | CWEventMask, &at);
    G.XFree_(vi);
    if (visible)
        G.XMapWindow_(G.dpy, gw->xid);
    G.XSync_(G.dpy, False);
    if (__atomic_load_n(&G.err_seq, __ATOMIC_SEQ_CST) != seq) {
        G.XFreeColormap_(G.dpy, gw->cmap);
        free(gw);
        return NULL;
    }
    gw->x = x; gw->y = y; gw->w = w; gw->h = h; gw->mapped = visible != 0;
    return gw;
}

void glue_win_move(glue_win *gw, int x, int y, int w, int h, int visible)
{
    if (!gw)
        return;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    visible = visible != 0;
    if (x != gw->x || y != gw->y || w != gw->w || h != gw->h) {
        G.XMoveResizeWindow_(G.dpy, gw->xid, x, y, (unsigned)w, (unsigned)h);
        gw->x = x; gw->y = y; gw->w = w; gw->h = h;
    }
    if (visible != gw->mapped) {
        if (visible)
            G.XMapWindow_(G.dpy, gw->xid);
        else
            G.XUnmapWindow_(G.dpy, gw->xid);
        gw->mapped = visible;
    }
    G.XFlush_(G.dpy);
}

void glue_win_destroy(glue_win *gw)
{
    if (!gw)
        return;
    if (G.glXGetCurrentDrawable_() == gw->xid)
        G.glXMakeCurrent_(G.dpy, None, NULL);
    G.XDestroyWindow_(G.dpy, gw->xid);
    G.XFreeColormap_(G.dpy, gw->cmap);
    G.XSync_(G.dpy, False);
    free(gw);
}

unsigned long glue_win_xid(const glue_win *gw) { return gw ? gw->xid : 0; }
int glue_win_pf(const glue_win *gw) { return gw ? gw->pf : 0; }

/* ------------------------------------------------------------------ contexts */
static GLXContext make_glx(int pf, GLXContext share, const int *attribs)
{
    const glue_pf *p = glue_pf_get(pf);
    if (!p)
        return NULL;
    int seq = __atomic_load_n(&G.err_seq, __ATOMIC_SEQ_CST);
    GLXContext c;
    if (attribs && G.glXCreateContextAttribsARB_)
        c = G.glXCreateContextAttribsARB_(G.dpy, p->fbc, share, True, attribs);
    else if (attribs)
        return NULL;
    else
        c = G.glXCreateNewContext_(G.dpy, p->fbc, GLX_RGBA_TYPE, share, True);
    G.XSync_(G.dpy, False);
    if (__atomic_load_n(&G.err_seq, __ATOMIC_SEQ_CST) != seq) {
        if (c)
            G.glXDestroyContext_(G.dpy, c);
        return NULL;
    }
    return c;
}

glue_ctx *glue_ctx_create(int pf, const glue_ctx *share, const int *attribs)
{
    if (!glue_init())
        return NULL;
    GLXContext c = make_glx(pf, share ? share->c : NULL, attribs);
    if (!c)
        return NULL;
    glue_ctx *x = calloc(1, sizeof *x);
    x->c = c;
    x->pf = pf;
    if (attribs) {
        int n = 0;
        while (attribs[2 * n])
            n++;
        x->attribs = malloc((size_t)(2 * n + 1) * sizeof(int));
        memcpy(x->attribs, attribs, (size_t)(2 * n + 1) * sizeof(int));
    }
    return x;
}

/* wglShareLists on a fresh context: GLX shares only at creation, so the context is recreated. */
int glue_ctx_reshare(glue_ctx *ctx, const glue_ctx *share)
{
    if (!ctx || !share || ctx->cur_threads)
        return 0;
    GLXContext c = make_glx(ctx->pf, share->c, ctx->attribs);
    if (!c)
        return 0;
    G.glXDestroyContext_(G.dpy, ctx->c);
    ctx->c = c;
    return 1;
}

void glue_ctx_destroy(glue_ctx *ctx)
{
    if (!ctx)
        return;
    G.glXDestroyContext_(G.dpy, ctx->c);
    G.XSync_(G.dpy, False);
    free(ctx->attribs);
    free(ctx);
}

/* gw / ctx both NULL: release the calling thread's context */
int glue_make_current(glue_win *gw, glue_ctx *ctx, glue_ctx *prev)
{
    if (!glue_init())
        return 0;
    int seq = __atomic_load_n(&G.err_seq, __ATOMIC_SEQ_CST);
    Bool ok = G.glXMakeCurrent_(G.dpy, gw ? gw->xid : None, ctx ? ctx->c : NULL);
    G.XSync_(G.dpy, False);
    if (!ok || __atomic_load_n(&G.err_seq, __ATOMIC_SEQ_CST) != seq)
        return 0;
    if (prev)
        __atomic_sub_fetch(&prev->cur_threads, 1, __ATOMIC_SEQ_CST);
    if (ctx)
        __atomic_add_fetch(&ctx->cur_threads, 1, __ATOMIC_SEQ_CST);
    return 1;
}

int glue_ctx_busy(const glue_ctx *ctx) { return ctx && ctx->cur_threads > 0; }

void glue_swap(glue_win *gw)
{
    if (glue_init() && gw)
        G.glXSwapBuffers_(G.dpy, gw->xid);
}

/* interval applies to the calling thread's current drawable */
int glue_swap_interval(int interval)
{
    if (!glue_init())
        return 0;
    GLXDrawable d = G.glXGetCurrentDrawable_();
    if (!d)
        return 0;
    if (interval < 0 && !G.swap_tear)
        return 0;
    int seq = __atomic_load_n(&G.err_seq, __ATOMIC_SEQ_CST);
    if (G.glXSwapIntervalEXT_) {
        G.glXSwapIntervalEXT_(G.dpy, d, interval);
        G.XSync_(G.dpy, False);
        if (__atomic_load_n(&G.err_seq, __ATOMIC_SEQ_CST) != seq)
            return 0;
        /* the call has no result: read the interval back (a driver without vsync keeps 0) */
        unsigned v = 0;
        G.glXQueryDrawable_(G.dpy, d, GLX_SWAP_INTERVAL_EXT, &v);
        return interval < 0 || (int)v == interval;
    }
    if (interval < 0)
        return 0;
    if (G.glXSwapIntervalMESA_)
        return G.glXSwapIntervalMESA_(interval) == 0;
    if (G.glXSwapIntervalSGI_ && interval > 0)
        return G.glXSwapIntervalSGI_(interval) == 0;
    /* no swap control in this GLX: swaps are never synchronised, which is what interval 0 asks for */
    return interval == 0;
}

int glue_get_swap_interval(void)
{
    if (!glue_init())
        return 0;
    GLXDrawable d = G.glXGetCurrentDrawable_();
    if (d && G.glXSwapIntervalEXT_) {
        unsigned v = 0;
        G.glXQueryDrawable_(G.dpy, d, GLX_SWAP_INTERVAL_EXT, &v);
        return (int)v;
    }
    if (G.glXGetSwapIntervalMESA_)
        return G.glXGetSwapIntervalMESA_(0);
    return G.glXSwapIntervalSGI_ ? 1 : 0;
}

void *glue_get_proc(const char *name)
{
    if (!glue_init())
        return NULL;
    return (void *)G.glXGetProcAddressARB_((const GLubyte *)name);
}

#else /* no X11 / GLX development headers */
int glue_init(void) { return 0; }
int glue_npf(void) { return 0; }
const glue_pf *glue_pf_get(int idx) { (void)idx; return NULL; }
int glue_has_glx_ext(const char *name) { (void)name; return 0; }
int glue_can_create_attribs(void) { return 0; }
glue_win *glue_win_create(unsigned long p, int pf, int x, int y, int w, int h, int v)
{
    (void)p; (void)pf; (void)x; (void)y; (void)w; (void)h; (void)v;
    return NULL;
}
void glue_win_move(glue_win *gw, int x, int y, int w, int h, int v) { (void)gw; (void)x; (void)y; (void)w; (void)h; (void)v; }
void glue_win_destroy(glue_win *gw) { (void)gw; }
unsigned long glue_win_xid(const glue_win *gw) { (void)gw; return 0; }
int glue_win_pf(const glue_win *gw) { (void)gw; return 0; }
glue_ctx *glue_ctx_create(int pf, const glue_ctx *share, const int *a) { (void)pf; (void)share; (void)a; return NULL; }
int glue_ctx_reshare(glue_ctx *c, const glue_ctx *s) { (void)c; (void)s; return 0; }
void glue_ctx_destroy(glue_ctx *c) { (void)c; }
int glue_ctx_busy(const glue_ctx *c) { (void)c; return 0; }
int glue_make_current(glue_win *gw, glue_ctx *c, glue_ctx *prev) { (void)gw; (void)c; (void)prev; return 0; }
void glue_swap(glue_win *gw) { (void)gw; }
int glue_swap_interval(int i) { (void)i; return 0; }
int glue_get_swap_interval(void) { return 0; }
void *glue_get_proc(const char *name) { (void)name; return NULL; }
#endif
