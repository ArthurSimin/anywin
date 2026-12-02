/* usp10 (Uniscribe): a minimal "simple script" implementation. ScriptItemize returns one item for
 * the whole string; ScriptShape maps each UTF-16 code unit to a glyph whose index is that code
 * unit (a surrogate pair becomes one glyph, U+FFFD) and ScriptPlace takes the advances from the
 * runtime's GDI font for the device context (the same widths GetTextExtentPoint reports).
 * No reordering, ligatures or complex shaping: right-to-left and Indic text are laid out in
 * logical order. */
#include "aw.h"
#include "k32.h"
#include "gui.h"

#define S_OK 0
#define E_PENDING ((HRESULT)0x8000000Au)
#define E_INVALIDARG ((HRESULT)0x80070057u)
#define E_OUTOFMEMORY ((HRESULT)0x8007000Eu)
#define CACHE_MAGIC 0x55535031u

struct script_cache {
    DWORD magic;
    aw_font *font;
};

typedef struct { int iCharPos; WORD bits, state; } SCRIPT_ITEM_L;

API(usp10, HRESULT, ScriptItemize, (const WCHAR *chars, int n, int max_items, const void *control, const void *state,
                                   SCRIPT_ITEM_L *items, int *count))
{
    (void)control;
    if (!chars || n <= 0 || !items || !count)
        return E_INVALIDARG;
    if (max_items < 2) /* one item plus the terminating item at iCharPos == n */
        return E_OUTOFMEMORY;
    memset(items, 0, 2 * sizeof *items);
    items[0].iCharPos = 0;
    items[0].state = state ? *(const WORD *)state : 0;
    items[1].iCharPos = n;
    items[1].state = items[0].state;
    *count = 1;
    return S_OK;
}

static struct script_cache *get_cache(void **pcache, HDC hdc)
{
    if (!pcache)
        return NULL;
    struct script_cache *c = *pcache;
    if (!c) {
        if (!hdc)
            return NULL;
        c = calloc(1, sizeof *c);
        if (!c)
            return NULL;
        c->magic = CACHE_MAGIC;
        *pcache = c;
    }
    if (c->magic != CACHE_MAGIC)
        return NULL;
    if (hdc)
        c->font = gdi_dc_font(hdc);
    return c;
}

API(usp10, HRESULT, ScriptShape, (HDC hdc, void **cache, const WCHAR *chars, int n, int max_glyphs, void *sa,
                                 WORD *glyphs, WORD *clust, WORD *attrs, int *nglyphs))
{
    (void)sa;
    if (!cache || !chars || n <= 0 || !glyphs || !clust || !attrs || !nglyphs)
        return E_INVALIDARG;
    struct script_cache *c = get_cache(cache, hdc);
    if (!c) /* first call needs a device context to pick the font */
        return hdc || *cache ? E_INVALIDARG : E_PENDING;
    if (max_glyphs < n)
        return E_OUTOFMEMORY;
    int g = 0;
    for (int i = 0; i < n; g++) {
        int len = 1;
        WCHAR ch = chars[i];
        if (ch >= 0xD800 && ch < 0xDC00 && i + 1 < n && chars[i + 1] >= 0xDC00 && chars[i + 1] < 0xE000) {
            len = 2;
            ch = 0xFFFD;
        }
        glyphs[g] = ch;
        attrs[g] = (WORD)((ch == ' ' ? 8 : 2) /* justify blank / character */ | 0x10 /* fClusterStart */);
        for (int k = 0; k < len; k++)
            clust[i + k] = (WORD)g;
        i += len;
    }
    *nglyphs = g;
    return S_OK;
}

API(usp10, HRESULT, ScriptPlace, (HDC hdc, void **cache, const WORD *glyphs, int n, const WORD *attrs, void *sa,
                                 int *advance, void *goffset, int *abc))
{
    (void)attrs;
    (void)sa;
    if (!cache || !glyphs || n <= 0 || !advance)
        return E_INVALIDARG;
    struct script_cache *c = get_cache(cache, hdc);
    if (!c || !c->font)
        return hdc || *cache ? E_INVALIDARG : E_PENDING;
    int total = 0;
    for (int i = 0; i < n; i++) {
        advance[i] = font_advance(c->font, glyphs[i]);
        total += advance[i];
    }
    if (goffset)
        memset(goffset, 0, (size_t)n * 8); /* GOFFSET {du, dv} */
    if (abc) {
        abc[0] = 0;           /* abcA */
        abc[1] = total;       /* abcB */
        abc[2] = 0;           /* abcC */
    }
    return S_OK;
}

API(usp10, HRESULT, ScriptFreeCache, (void **cache))
{
    if (!cache)
        return E_INVALIDARG;
    struct script_cache *c = *cache;
    if (c && c->magic == CACHE_MAGIC) {
        c->magic = 0;
        free(c);
    }
    *cache = NULL;
    return S_OK;
}
