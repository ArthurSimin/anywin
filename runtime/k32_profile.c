/* kernel32: reading .ini files (GetPrivateProfileString and GetPrivateProfileInt, A and W).
 *
 * The file is parsed on every call: "[section]" lines open a section, "key=value" lines inside it are
 * entries, lines starting with ';' are comments. Section and key names compare case-insensitively
 * and the first matching section is the one that is read. Leading and trailing blanks around a key
 * and a value are dropped and a value wrapped in one pair of matching quotes loses them. A file name
 * without a path is looked up in the Windows directory, as on Windows. A file that starts with a
 * UTF-16LE byte-order mark is read as UTF-16, anything else as UTF-8 (the runtime's ANSI). */
#include "aw.h"
#include "k32.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_INI_BYTES (16u << 20)

/* ---- loading ---- */
static char *ini_load(const char *winpath, size_t *len)
{
    *len = 0;
    if (!winpath || !*winpath)
        return NULL;
    char full[4096];
    const char *p = winpath;
    if (!strpbrk(winpath, "\\/:")) { /* a bare file name is relative to the Windows directory */
        snprintf(full, sizeof full, "C:\\Windows\\%s", winpath);
        p = full;
    }
    char *u = aw_unix_path(p);
    if (!u)
        return NULL;
    int fd = open(u, O_RDONLY | O_CLOEXEC);
    free(u);
    if (fd < 0)
        return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > (off_t)MAX_INI_BYTES) {
        close(fd);
        return NULL;
    }
    size_t n = (size_t)st.st_size;
    char *raw = malloc(n + 1);
    size_t got = 0;
    while (raw && got < n) {
        ssize_t r = read(fd, raw + got, n - got);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            break;
        got += (size_t)r;
    }
    close(fd);
    if (!raw)
        return NULL;
    raw[got] = 0;
    if (got >= 2 && (uint8_t)raw[0] == 0xFF && (uint8_t)raw[1] == 0xFE) {
        char *u8 = aw_w2u((const WCHAR *)(raw + 2), (int)((got - 2) / 2));
        free(raw);
        if (!u8)
            return NULL;
        *len = strlen(u8);
        return u8;
    }
    size_t skip = got >= 3 && !memcmp(raw, "\xEF\xBB\xBF", 3) ? 3 : 0;
    if (skip) {
        memmove(raw, raw + skip, got - skip + 1);
        got -= skip;
    }
    *len = got;
    return raw;
}

/* ---- parsing ---- */
static int is_blank(char c) { return c == ' ' || c == '\t'; }

/* next line of the buffer: [*start, *end) without the line break; advances *pos; 0 at the end */
static int next_line(const char *d, size_t len, size_t *pos, const char **start, const char **end)
{
    if (*pos >= len)
        return 0;
    size_t i = *pos;
    while (i < len && d[i] != '\n' && d[i] != '\r')
        i++;
    *start = d + *pos;
    *end = d + i;
    if (i < len && d[i] == '\r' && i + 1 < len && d[i + 1] == '\n')
        i++;
    *pos = i < len ? i + 1 : len;
    return 1;
}

static void trim(const char **s, const char **e)
{
    while (*s < *e && is_blank(**s))
        (*s)++;
    while (*e > *s && is_blank((*e)[-1]))
        (*e)--;
}

/* a "[name]" line: sets the name range and returns 1 */
static int section_line(const char *s, const char *e, const char **ns, const char **ne)
{
    trim(&s, &e);
    if (s >= e || *s != '[')
        return 0;
    const char *close = memchr(s, ']', (size_t)(e - s));
    if (!close)
        return 0;
    *ns = s + 1;
    *ne = close;
    return 1;
}

/* a "key=value" line outside comments: sets key and value ranges (trimmed) and returns 1 */
static int entry_line(const char *s, const char *e, const char **ks, const char **ke, const char **vs, const char **ve)
{
    trim(&s, &e);
    if (s >= e || *s == ';' || *s == '[')
        return 0;
    const char *eq = memchr(s, '=', (size_t)(e - s));
    if (!eq)
        return 0;
    *ks = s;
    *ke = eq;
    trim(ks, ke);
    *vs = eq + 1;
    *ve = e;
    trim(vs, ve);
    if (*ve - *vs >= 2 && ((**vs == '"' && (*ve)[-1] == '"') || (**vs == '\'' && (*ve)[-1] == '\''))) {
        (*vs)++;
        (*ve)--;
    }
    return 1;
}

static int name_eq(const char *s, const char *e, const char *name)
{
    size_t n = strlen(name);
    return (size_t)(e - s) == n && strncasecmp(s, name, n) == 0;
}

/* growing output */
struct out {
    char *p;
    size_t n, cap;
};

static void put(struct out *o, const char *s, size_t n, int nul)
{
    if (o->n + n + 2 > o->cap) {
        size_t nc = (o->cap ? o->cap * 2 : 256) + n;
        char *np = realloc(o->p, nc);
        if (!np)
            return;
        o->p = np;
        o->cap = nc;
    }
    memcpy(o->p + o->n, s, n);
    o->n += n;
    if (nul)
        o->p[o->n++] = 0;
}

/* Reads the answer into `o`. Returns 1 when the answer is a name list (section names when section is
 * NULL, key names when key is NULL): names each followed by a NUL. Otherwise the single value (or the
 * default) is stored without a terminator and 0 is returned. `found` tells whether a value existed. */
static int profile_query(const char *section, const char *key, const char *def, const char *file, struct out *o,
                         int *found)
{
    size_t len;
    char *d = ini_load(file, &len);
    int list = !section || !key;
    *found = 0;
    if (!d) {
        if (!list && def)
            put(o, def, strlen(def), 0);
        return list;
    }
    size_t pos = 0;
    const char *ls, *le;
    int in_sect = 0, seen_sect = 0;
    while (next_line(d, len, &pos, &ls, &le)) {
        const char *ns, *ne;
        if (section_line(ls, le, &ns, &ne)) {
            if (!section) {
                put(o, ns, (size_t)(ne - ns), 1);
                continue;
            }
            if (seen_sect)
                break; /* the first matching section only */
            in_sect = name_eq(ns, ne, section);
            seen_sect = in_sect;
            continue;
        }
        if (!section || !in_sect)
            continue;
        const char *ks, *ke, *vs, *ve;
        if (!entry_line(ls, le, &ks, &ke, &vs, &ve))
            continue;
        if (!key) {
            put(o, ks, (size_t)(ke - ks), 1);
        } else if (name_eq(ks, ke, key)) {
            put(o, vs, (size_t)(ve - vs), 0);
            *found = 1;
            break;
        }
    }
    free(d);
    if (!list && !*found && def)
        put(o, def, strlen(def), 0);
    if (list)
        *found = o->n > 0;
    return list;
}

/* copies a result of n chars (a list ends with an extra NUL) into a buffer of `size` chars with the
 * GetPrivateProfileString truncation rules; returns the count written without the final NUL(s) */
static DWORD emit_a(char *buf, DWORD size, const char *src, size_t n, int list)
{
    if (!buf || !size)
        return 0;
    if (list) {
        if (size < 2) {
            buf[0] = 0;
            return 0;
        }
        if (n + 1 <= size) {
            memcpy(buf, src, n);
            buf[n] = 0;
            if (!n)
                buf[1] = 0;
            return (DWORD)n;
        }
        memcpy(buf, src, size - 2);
        buf[size - 2] = buf[size - 1] = 0;
        return size - 2;
    }
    if (n + 1 <= size) {
        memcpy(buf, src, n);
        buf[n] = 0;
        return (DWORD)n;
    }
    memcpy(buf, src, size - 1);
    buf[size - 1] = 0;
    return size - 1;
}

static DWORD emit_w(WCHAR *buf, DWORD size, const WCHAR *src, size_t n, int list)
{
    if (!buf || !size)
        return 0;
    if (list) {
        if (size < 2) {
            buf[0] = 0;
            return 0;
        }
        if (n + 1 <= size) {
            memcpy(buf, src, n * sizeof(WCHAR));
            buf[n] = 0;
            if (!n)
                buf[1] = 0;
            return (DWORD)n;
        }
        memcpy(buf, src, (size - 2) * sizeof(WCHAR));
        buf[size - 2] = buf[size - 1] = 0;
        return size - 2;
    }
    if (n + 1 <= size) {
        memcpy(buf, src, n * sizeof(WCHAR));
        buf[n] = 0;
        return (DWORD)n;
    }
    memcpy(buf, src, (size - 1) * sizeof(WCHAR));
    buf[size - 1] = 0;
    return size - 1;
}

API(kernel32, DWORD, GetPrivateProfileStringA,
    (const char *section, const char *key, const char *def, char *buf, DWORD size, const char *file))
{
    struct out o = {0};
    int found;
    int list = profile_query(section, key, def ? def : "", file, &o, &found);
    DWORD r = emit_a(buf, size, o.p ? o.p : "", o.n, list);
    free(o.p);
    aw_set_last_error(0);
    return r;
}

static char *narrow(const WCHAR *w)
{
    return w ? aw_w2u(w, -1) : NULL;
}

API(kernel32, DWORD, GetPrivateProfileStringW,
    (const WCHAR *section, const WCHAR *key, const WCHAR *def, WCHAR *buf, DWORD size, const WCHAR *file))
{
    char *s = narrow(section), *k = narrow(key), *d = narrow(def ? def : (const WCHAR[]){0}), *f = narrow(file);
    struct out o = {0};
    int found;
    DWORD r = 0;
    if ((!section || s) && (!key || k) && d) {
        int list = profile_query(s, k, d, f, &o, &found);
        WCHAR *w = malloc((o.n + 2) * sizeof(WCHAR));
        if (w) {
            int wn = o.n ? aw_u2w_buf(o.p, (int)o.n, w, (int)o.n + 1) : 0;
            r = emit_w(buf, size, w, (size_t)(wn < 0 ? 0 : wn), list);
            free(w);
        }
    }
    free(o.p);
    free(s);
    free(k);
    free(d);
    free(f);
    aw_set_last_error(0);
    return r;
}

/* the integer at the start of a value: optional '-', then digits; no digits is 0 */
static UINT parse_int(const char *s, size_t n)
{
    size_t i = 0;
    int neg = 0;
    if (i < n && s[i] == '-') {
        neg = 1;
        i++;
    }
    uint32_t v = 0;
    for (; i < n && s[i] >= '0' && s[i] <= '9'; i++)
        v = v * 10 + (uint32_t)(s[i] - '0');
    return neg ? (UINT)(0 - v) : v;
}

static UINT profile_int(const char *section, const char *key, INT def, const char *file)
{
    if (!section || !key)
        return (UINT)def;
    struct out o = {0};
    int found;
    profile_query(section, key, NULL, file, &o, &found);
    UINT r = found && o.n ? parse_int(o.p, o.n) : (UINT)def; /* a missing or empty value is the default */
    free(o.p);
    return r;
}

API(kernel32, UINT, GetPrivateProfileIntA, (const char *section, const char *key, INT def, const char *file))
{
    UINT r = profile_int(section, key, def, file);
    aw_set_last_error(0);
    return r;
}

API(kernel32, UINT, GetPrivateProfileIntW, (const WCHAR *section, const WCHAR *key, INT def, const WCHAR *file))
{
    char *s = narrow(section), *k = narrow(key), *f = narrow(file);
    UINT r = (section && !s) || (key && !k) ? (UINT)def : profile_int(s, k, def, f);
    free(s);
    free(k);
    free(f);
    aw_set_last_error(0);
    return r;
}
