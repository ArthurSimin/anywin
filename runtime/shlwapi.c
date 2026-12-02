/* anywin runtime - shlwapi path helpers: PathCanonicalizeW / A.
 *
 * Pure string work on Windows-style paths, as on Windows: '/' becomes '\', "." and empty
 * components disappear, ".." removes the component before it (and is dropped at a root, which it
 * cannot leave), a trailing "." or ".." leaves no trailing separator while an explicit trailing
 * '\' is kept after a real component.  The root is kept as it is: "X:\", "X:", "\", "\\server\share"
 * or "\\?\X:\".  A path with nothing left becomes "\", and "X:" alone becomes "X:\".  The result
 * buffer is MAX_PATH characters; a longer path fails with ERROR_INVALID_PARAMETER. */
#include "aw.h"

#define ERR_INVALID_PARAMETER 87

static WCHAR norm(WCHAR c) { return c == '/' ? '\\' : c; }

static int is_alpha(WCHAR c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

/* length of the root prefix of p (already normalised, n chars); *rooted: stops ".." from going up */
static size_t root_len(const WCHAR *p, size_t n)
{
    if (n >= 4 && p[0] == '\\' && p[1] == '\\' && p[2] == '?' && p[3] == '\\') {
        size_t r = 4;
        if (n >= 6 && is_alpha(p[4]) && p[5] == ':') {
            r = 6;
            if (n > 6 && p[6] == '\\')
                r = 7;
        }
        return r;
    }
    if (n >= 2 && p[0] == '\\' && p[1] == '\\') { /* \\server\share */
        size_t i = 2;
        int parts = 0;
        while (i < n && parts < 2) {
            while (i < n && p[i] != '\\')
                i++;
            parts++;
            if (parts < 2 && i < n)
                i++;
        }
        return i;
    }
    if (n >= 2 && is_alpha(p[0]) && p[1] == ':')
        return n > 2 && p[2] == '\\' ? 3 : 2;
    if (n >= 1 && p[0] == '\\')
        return 1;
    return 0;
}

API(shlwapi, BOOL, PathCanonicalizeW, (WCHAR *out, const WCHAR *path))
{
    if (!out || !path) {
        aw_set_last_error(ERR_INVALID_PARAMETER);
        return FALSE;
    }
    size_t n = aw_wcslen(path);
    if (n >= MAX_PATH) {
        out[0] = 0;
        aw_set_last_error(ERR_INVALID_PARAMETER);
        return FALSE;
    }
    WCHAR in[MAX_PATH];
    for (size_t i = 0; i <= n; i++)
        in[i] = norm(path[i]);
    WCHAR res[MAX_PATH + 2];
    size_t rl = root_len(in, n), w = 0;
    for (size_t i = 0; i < rl; i++)
        res[w++] = in[i];
    size_t base = w;                  /* ".." never removes anything before this */
    int drive_rel = rl == 2 && res[1] == ':'; /* "X:" with no separator: "X:name" stays drive relative */
    int trailing = n > rl && in[n - 1] == '\\';
    size_t marks[MAX_PATH];           /* res length before each kept component */
    int depth = 0;
    size_t i = rl;
    while (i < n) {
        while (i < n && in[i] == '\\')
            i++;
        size_t s = i;
        while (i < n && in[i] != '\\')
            i++;
        size_t cl = i - s;
        if (!cl)
            break;
        if (cl == 1 && in[s] == '.')
            continue;
        if (cl == 2 && in[s] == '.' && in[s + 1] == '.') {
            if (depth > 0)
                w = marks[--depth];
            continue;
        }
        marks[depth++] = w;
        if (w > 0 && res[w - 1] != '\\' && !(w == base && drive_rel))
            res[w++] = '\\';
        for (size_t k = 0; k < cl; k++)
            res[w++] = in[s + k];
    }
    if (depth == 0) {
        if (w == 0 || drive_rel) /* nothing left of a relative path, or a bare "X:" */
            res[w++] = '\\';
    } else if (trailing) {
        res[w++] = '\\';
    }
    res[w] = 0;
    memcpy(out, res, (w + 1) * sizeof(WCHAR));
    return TRUE;
}

API(shlwapi, BOOL, PathCanonicalizeA, (char *out, const char *path))
{
    if (!out || !path) {
        aw_set_last_error(ERR_INVALID_PARAMETER);
        return FALSE;
    }
    WCHAR *w = aw_u2w(path, -1);
    if (!w) {
        aw_set_last_error(8);
        return FALSE;
    }
    WCHAR r[MAX_PATH + 2];
    BOOL ok = __aw_shlwapi_PathCanonicalizeW(r, w);
    free(w);
    if (!ok) {
        out[0] = 0;
        return FALSE;
    }
    if (aw_w2u_buf(r, -1, NULL, 0) >= MAX_PATH) { /* the UTF-8 form does not fit in MAX_PATH */
        out[0] = 0;
        aw_set_last_error(122); /* ERROR_INSUFFICIENT_BUFFER */
        return FALSE;
    }
    aw_w2u_term(r, -1, out, MAX_PATH);
    return TRUE;
}
