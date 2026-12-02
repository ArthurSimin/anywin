/* Interface between opengl32.c (Win32 side) and gl_glue.c (Xlib / GLX side).  Native SysV ABI. */
#ifndef AW_GL_GLUE_H
#define AW_GL_GLUE_H

typedef struct glue_win glue_win;
typedef struct glue_ctx glue_ctx;

/* one pixel format (1-based index = Windows pixel format number) */
typedef struct glue_pf {
    void *fbc; /* GLXFBConfig */
    int vid, r, g, b, a, depth, stencil, samples, sbufs, accum, accum_r, accum_g, accum_b, accum_a, aux;
    int dbl, stereo, srgb;
} glue_pf;

int glue_init(void); /* 1 when libGL / libX11 / the display are usable */
int glue_npf(void);
const glue_pf *glue_pf_get(int idx);
int glue_has_glx_ext(const char *name);
int glue_can_create_attribs(void);

glue_win *glue_win_create(unsigned long parent_xid, int pf, int x, int y, int w, int h, int visible);
void glue_win_move(glue_win *gw, int x, int y, int w, int h, int visible);
void glue_win_destroy(glue_win *gw);
unsigned long glue_win_xid(const glue_win *gw);
int glue_win_pf(const glue_win *gw);

glue_ctx *glue_ctx_create(int pf, const glue_ctx *share, const int *glx_attribs /* NULL: legacy context */);
int glue_ctx_reshare(glue_ctx *ctx, const glue_ctx *share);
void glue_ctx_destroy(glue_ctx *ctx);
int glue_ctx_busy(const glue_ctx *ctx);
int glue_make_current(glue_win *gw, glue_ctx *ctx, glue_ctx *prev);
void glue_swap(glue_win *gw);
int glue_swap_interval(int interval);
int glue_get_swap_interval(void);
void *glue_get_proc(const char *name);
#endif
