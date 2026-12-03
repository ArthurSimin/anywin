/* gdi32: fonts from memory. AddFontMemResourceEx keeps the font data in a memfd and indexes it in
 * the runtime's TrueType layer (font.c) under the family and style names read from the font's
 * 'name' table, so CreateFont with that face finds it. Only TrueType outlines ('glyf') are
 * rendered; other font formats get a handle but text falls back to a default face. The memfd
 * stays open for the life of the process, so its /proc path is never reused. */
#define _GNU_SOURCE
#include "aw.h"
#include "k32.h"
#include <errno.h>
#include <pthread.h>
#include <sys/mman.h>
#include <unistd.h>

#define FONTRES_MAGIC 0x464e5452u

void aw_font_register_file(const char *path, const char *family, const char *style);
void aw_font_unregister_file(const char *path);

struct fontres {
    DWORD magic;
    char path[64];
};

static uint32_t be16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static uint32_t be32(const uint8_t *p) { return be16(p) << 16 | be16(p + 2); }

/* copy a 'name' record as ASCII; UTF-16BE (platform 3) or Mac Roman (platform 1) */
static int name_record(const uint8_t *nt, size_t ntlen, int id, char *out, size_t cap)
{
    if (ntlen < 6)
        return 0;
    uint32_t count = be16(nt + 2), so = be16(nt + 4);
    int best = 0;
    for (uint32_t i = 0; i < count && 6 + (i + 1) * 12 <= ntlen; i++) {
        const uint8_t *r = nt + 6 + i * 12;
        uint32_t plat = be16(r), nid = be16(r + 6), len = be16(r + 8), off = be16(r + 10);
        if ((int)nid != id || (plat != 3 && plat != 1) || so + off + len > ntlen)
            continue;
        if (best == 3 && plat == 1)
            continue;
        size_t n = 0;
        if (plat == 3)
            for (uint32_t k = 0; k + 1 < len && n + 1 < cap; k += 2) {
                uint32_t c = be16(nt + so + off + k);
                out[n++] = c < 0x80 ? (char)c : '?';
            }
        else
            for (uint32_t k = 0; k < len && n + 1 < cap; k++)
                out[n++] = (char)nt[so + off + k];
        out[n] = 0;
        best = (int)plat;
    }
    return best != 0;
}

static void norm_lower(char *s)
{
    char *w = s;
    for (; *s; s++)
        if (isalnum((unsigned char)*s))
            *w++ = (char)tolower((unsigned char)*s);
    *w = 0;
}

/* family and style of the first font in an sfnt, and whether it has TrueType outlines */
static int sfnt_names(const uint8_t *d, size_t len, char *fam, size_t fc, char *sty, size_t sc, int *glyf)
{
    if (len < 12)
        return 0;
    uint32_t tag = be32(d);
    size_t base = 0;
    if (tag == 0x74746366 /* ttcf */) {
        if (len < 16)
            return 0;
        base = be32(d + 12);
        if (base + 12 > len)
            return 0;
        tag = be32(d + base);
    }
    if (tag != 0x00010000 && tag != 0x74727565 /* true */ && tag != 0x4f54544f /* OTTO */)
        return 0;
    uint32_t nt = be16(d + base + 4);
    const uint8_t *name = NULL;
    size_t namelen = 0;
    *glyf = 0;
    for (uint32_t i = 0; i < nt && base + 12 + (i + 1) * 16 <= len; i++) {
        const uint8_t *t = d + base + 12 + i * 16;
        uint32_t off = be32(t + 8), tl = be32(t + 12);
        if (be32(t) == 0x676c7966)
            *glyf = 1;
        if (be32(t) == 0x6e616d65 && off < len && off + tl <= len) {
            name = d + off;
            namelen = tl;
        }
    }
    fam[0] = sty[0] = 0;
    if (name) {
        if (!name_record(name, namelen, 16, fam, fc))
            name_record(name, namelen, 1, fam, fc);
        if (!name_record(name, namelen, 17, sty, sc))
            name_record(name, namelen, 2, sty, sc);
    }
    return 1;
}

API(gdi32, HANDLE, AddFontMemResourceEx, (void *data, DWORD size, void *reserved, DWORD *count))
{
    (void)reserved;
    char fam[128], sty[64];
    int glyf = 0;
    if (!data || !size || !sfnt_names(data, size, fam, sizeof fam, sty, sizeof sty, &glyf)) {
        aw_set_last_error(87);
        return NULL;
    }
    struct fontres *r = calloc(1, sizeof *r);
    if (!r) {
        aw_set_last_error(8);
        return NULL;
    }
    r->magic = FONTRES_MAGIC;
    if (glyf && fam[0]) {
        int fd = memfd_create("anywin-font", 0);
        if (fd < 0 || write(fd, data, size) != (ssize_t)size) {
            if (fd >= 0)
                close(fd);
            free(r);
            aw_set_last_error(8);
            return NULL;
        }
        snprintf(r->path, sizeof r->path, "/proc/self/fd/%d", fd);
        norm_lower(fam);
        norm_lower(sty);
        if (!sty[0])
            strcpy(sty, "regular");
        aw_font_register_file(r->path, fam, sty);
    }
    if (count)
        *count = 1;
    return r;
}

API(gdi32, BOOL, RemoveFontMemResourceEx, (HANDLE h))
{
    struct fontres *r = h;
    if (!r || r->magic != FONTRES_MAGIC) {
        aw_set_last_error(87);
        return FALSE;
    }
    if (r->path[0])
        aw_font_unregister_file(r->path);
    r->magic = 0;
    free(r);
    return TRUE;
}

/* ---- fonts installed from a file (AddFontResourceW / RemoveFontResourceW) --------------------
 * The file is read once to learn the family and style, then indexed under its own path: the
 * TrueType layer opens it when a font of that face is created. Add/Remove are reference counted by
 * path, so two Add calls need two Remove calls, and removing an entry twice fails. */
struct filefont {
    struct filefont *next;
    char *path; /* Unix path, the key */
    int count;
};

static struct filefont *filefonts;
static pthread_mutex_t filefont_lock = PTHREAD_MUTEX_INITIALIZER;

API(gdi32, int, AddFontResourceW, (const WCHAR *name))
{
    if (!name || !*name) {
        aw_set_last_error(87);
        return 0;
    }
    char *u = aw_unix_pathW(name);
    FILE *f = u ? fopen(u, "rb") : NULL;
    if (!f) {
        int e = errno;
        free(u);
        aw_set_last_error(aw_errno_to_win(e));
        return 0;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > (64 << 20)) {
        fclose(f);
        free(u);
        return 0;
    }
    uint8_t *data = malloc((size_t)sz);
    int got = data && fread(data, 1, (size_t)sz, f) == (size_t)sz;
    fclose(f);
    if (!got) {
        free(data);
        free(u);
        aw_set_last_error(8);
        return 0;
    }
    char fam[128], sty[64];
    int glyf = 0;
    int ok = sfnt_names(data, (size_t)sz, fam, sizeof fam, sty, sizeof sty, &glyf);
    free(data);
    if (!ok || !glyf || !fam[0]) {
        free(u);
        aw_set_last_error(0); /* no font from this file, as Windows reports */
        return 0;
    }
    norm_lower(fam);
    norm_lower(sty);
    if (!sty[0])
        strcpy(sty, "regular");
    pthread_mutex_lock(&filefont_lock);
    struct filefont *ff;
    for (ff = filefonts; ff; ff = ff->next)
        if (!strcmp(ff->path, u))
            break;
    if (ff) {
        ff->count++;
    } else {
        ff = calloc(1, sizeof *ff);
        if (ff) {
            ff->path = u;
            ff->count = 1;
            ff->next = filefonts;
            filefonts = ff;
            aw_font_register_file(u, fam, sty);
        }
    }
    pthread_mutex_unlock(&filefont_lock);
    if (!ff) {
        free(u);
        aw_set_last_error(8);
        return 0;
    }
    aw_set_last_error(0);
    return 1;
}

API(gdi32, int, AddFontResourceA, (const char *name))
{
    if (!name)
        return 0;
    WCHAR *w = aw_u2w(name, -1);
    int r = __aw_gdi32_AddFontResourceW(w);
    free(w);
    return r;
}

API(gdi32, BOOL, RemoveFontResourceW, (const WCHAR *name))
{
    if (!name || !*name) {
        aw_set_last_error(87);
        return FALSE;
    }
    char *u = aw_unix_pathW(name);
    if (!u) {
        aw_set_last_error(8);
        return FALSE;
    }
    BOOL ok = FALSE;
    pthread_mutex_lock(&filefont_lock);
    for (struct filefont **p = &filefonts; *p; p = &(*p)->next)
        if (!strcmp((*p)->path, u)) {
            struct filefont *ff = *p;
            ok = TRUE;
            if (--ff->count <= 0) {
                aw_font_unregister_file(ff->path);
                *p = ff->next;
                free(ff->path);
                free(ff);
            }
            break;
        }
    pthread_mutex_unlock(&filefont_lock);
    free(u);
    if (!ok)
        aw_set_last_error(2); /* ERROR_FILE_NOT_FOUND: this file was not added */
    return ok;
}

API(gdi32, BOOL, RemoveFontResourceA, (const char *name))
{
    if (!name)
        return FALSE;
    WCHAR *w = aw_u2w(name, -1);
    BOOL r = __aw_gdi32_RemoveFontResourceW(w);
    free(w);
    return r;
}
