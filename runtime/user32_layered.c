/* anywin user32: UpdateLayeredWindow.
 *
 * The X core protocol has no per-pixel window translucency, so the layered content is composed
 * into the window's own back buffer and shown as an ordinary opaque window:
 *   - position and size are applied first (pptDst / psize);
 *   - with ULW_ALPHA and AC_SRC_ALPHA the source is premultiplied ARGB: each colour is scaled by
 *     SourceConstantAlpha and kept as the colour over a black background (the window cannot be
 *     see-through, so transparent areas show black);
 *   - with ULW_ALPHA only, the pixels are copied and SourceConstantAlpha becomes the whole window's
 *     opacity (_NET_WM_WINDOW_OPACITY, which needs a compositing window manager to show);
 *   - ULW_COLORKEY pixels are copied like any other (there is no shape to cut them out of);
 *   - ULW_OPAQUE and a missing source copy the pixels as they are.
 * The window must carry WS_EX_LAYERED, else the call fails with ERROR_INVALID_PARAMETER. */
#include "user32_int.h"
#include "gdi_int.h"

#define E_INVALID_PARAMETER 87
#define ULW_ALPHA 0x2
#define AC_SRC_ALPHA 0x1
#define LAYERED_EX 0x80000

typedef struct {
    BYTE op, flags, alpha, format;
} AW_BLENDFUNCTION;

/* x11.c: keeps the composed image as the window's background pixmap so the server repaints it
 * without the app having to handle Expose (layered windows never paint themselves on Windows). */
extern void plat_window_set_content(uint32_t win, const aw_surface *s, const RECT *r);

API(user32, BOOL, UpdateLayeredWindow,
    (HWND h, HDC hdc_dst, POINT *pdst, SIZE *psize, HDC hdc_src, POINT *psrc, COLORREF key, AW_BLENDFUNCTION *blend,
     DWORD flags))
{
    (void)hdc_dst;
    (void)key;
    aw_win *w = aw_win_from_hwnd(h);
    if (!w || w->parent || !(w->exstyle & LAYERED_EX) || (flags & ~0x7u)) {
        aw_set_last_error(E_INVALID_PARAMETER);
        return FALSE;
    }
    if ((flags & ULW_ALPHA) && !blend) {
        aw_set_last_error(E_INVALID_PARAMETER);
        return FALSE;
    }
    gdi_dc *src = hdc_src ? gdi_get_dc(hdc_src) : NULL;
    if (hdc_src && (!src || !src->surf)) {
        aw_set_last_error(6 /* ERROR_INVALID_HANDLE */);
        return FALSE;
    }
    /* geometry */
    if (pdst || psize) {
        int x = pdst ? pdst->x : w->rect.left, y = pdst ? pdst->y : w->rect.top;
        int cx = psize ? psize->cx : w->rect.right - w->rect.left;
        int cy = psize ? psize->cy : w->rect.bottom - w->rect.top;
        if (cx <= 0 || cy <= 0) {
            aw_set_last_error(E_INVALID_PARAMETER);
            return FALSE;
        }
        __aw_user32_SetWindowPos(h, NULL, x, y, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    aw_surface *dst = w->surf;
    if (src && dst) {
        int sx = 0, sy = 0;
        if (psrc)
            gdi_map(src, psrc->x, psrc->y, &sx, &sy);
        else
            gdi_map(src, 0, 0, &sx, &sy);
        int cw = dst->w, ch = dst->h;
        if (psize) {
            if (psize->cx < cw) cw = psize->cx;
            if (psize->cy < ch) ch = psize->cy;
        }
        if (sx < 0 || sy < 0 || sx >= src->surf->w || sy >= src->surf->h) {
            cw = 0;
        } else {
            if (cw > src->surf->w - sx) cw = src->surf->w - sx;
            if (ch > src->surf->h - sy) ch = src->surf->h - sy;
        }
        int per_pixel = (flags & ULW_ALPHA) && blend && (blend->format & AC_SRC_ALPHA);
        uint32_t sca = (flags & ULW_ALPHA) && blend ? blend->alpha : 255;
        for (int y = 0; y < ch; y++) {
            const uint32_t *sp = surface_row(src->surf, sy + y) + sx;
            uint32_t *dp = surface_row(dst, y);
            for (int x = 0; x < cw; x++) {
                uint32_t p = sp[x];
                if (per_pixel) {
                    uint32_t r = ((p >> 16) & 0xFF) * sca / 255, g = ((p >> 8) & 0xFF) * sca / 255,
                             b = (p & 0xFF) * sca / 255;
                    p = r << 16 | g << 8 | b;
                } else {
                    p &= 0x00FFFFFFu;
                }
                dp[x] = p;
            }
        }
        RECT r = {0, 0, cw, ch};
        surface_mark_dirty(dst, &r);
        plat_window_set_content(w->xwin, dst, &r);
        if (!per_pixel) { /* 255 clears the opacity property, so a fade can end fully opaque */
            aw_win *top = aw_top_ancestor(w);
            if (top && top->xwin && aw_display)
                plat_window_set_opacity(top->xwin, (int)sca);
        }
        aw_flush_all();
    }
    return TRUE;
}
