/* Template for the _splitpath / _makepath family (included twice by ucrt_stdlib.c).
 * Parameters: PF_T element type, PF_PREFIX name prefix for the helpers, PF_SPLIT_S / PF_SPLIT /
 * PF_MAKE_S / PF_MAKE exported names, PF_LEN string length function. */
#define PF_CAT_(a, b) a##_##b
#define PF_CAT(a, b) PF_CAT_(a, b)
#define PF_HELPER(n) PF_CAT(PF_PREFIX, n)
/* API stringifies and pastes its name argument, so the PF_* name must be expanded first */
#define PF_API(mod, ret, name, args) API(mod, ret, name, args)

/* the pieces of a path: drive "C:", directory (through the last separator), name, extension */
struct PF_HELPER(parts) {
    const PF_T *piece[4];
    size_t len[4];
};

static void PF_HELPER(split)(const PF_T *path, struct PF_HELPER(parts) * r)
{
    const PF_T *p = path, *last_slash = NULL, *last_dot = NULL;
    for (int i = 0; i < 4; i++) {
        r->piece[i] = (const PF_T *)zero_units;
        r->len[i] = 0;
    }
    if (p[0] && p[1] == ':') {
        r->piece[0] = p;
        r->len[0] = 2;
        p += 2;
    }
    for (const PF_T *q = p; *q; q++) {
        if (*q == '/' || *q == '\\')
            last_slash = q + 1;
        else if (*q == '.')
            last_dot = q;
    }
    if (last_slash) {
        r->piece[1] = p;
        r->len[1] = (size_t)(last_slash - p);
        p = last_slash;
    }
    size_t rest = PF_LEN(p);
    if (last_dot && last_dot >= p) {
        r->piece[2] = p;
        r->len[2] = (size_t)(last_dot - p);
        r->piece[3] = last_dot;
        r->len[3] = rest - r->len[2];
    } else {
        r->piece[2] = p;
        r->len[2] = rest;
    }
}

/* every output is given with its size, or neither is; a buffer that is too small empties all of them */
PF_API(msvcrt, int, PF_SPLIT_S, (const PF_T *path, PF_T *drive, size_t drive_n, PF_T *dir, size_t dir_n, PF_T *fname,
                              size_t fname_n, PF_T *ext, size_t ext_n))
{
    PF_T *out[4] = {drive, dir, fname, ext};
    size_t cap[4] = {drive_n, dir_n, fname_n, ext_n};
    int bad = !path;
    for (int i = 0; i < 4; i++)
        if ((out[i] == NULL) != (cap[i] == 0))
            bad = 1;
    if (bad) {
        for (int i = 0; i < 4; i++)
            if (out[i] && cap[i])
                out[i][0] = 0;
        errno = EINVAL;
        aw_invalid_parameter_soft();
        return EINVAL;
    }
    struct PF_HELPER(parts) r;
    PF_HELPER(split)(path, &r);
    for (int i = 0; i < 4; i++)
        if (out[i] && r.len[i] >= cap[i]) {
            for (int j = 0; j < 4; j++)
                if (out[j])
                    out[j][0] = 0;
            errno = ERANGE;
            aw_invalid_parameter_soft();
            return ERANGE;
        }
    for (int i = 0; i < 4; i++)
        if (out[i]) {
            memcpy(out[i], r.piece[i], r.len[i] * sizeof(PF_T));
            out[i][r.len[i]] = 0;
        }
    return 0;
}

/* the classic variant assumes the _MAX_* sizes and truncates */
PF_API(msvcrt, void, PF_SPLIT, (const PF_T *path, PF_T *drive, PF_T *dir, PF_T *fname, PF_T *ext))
{
    PF_T *out[4] = {drive, dir, fname, ext};
    size_t cap[4] = {MAX_DRIVE_, MAX_DIR_, MAX_FNAME_, MAX_EXT_};
    struct PF_HELPER(parts) r;
    PF_HELPER(split)(path ? path : (const PF_T *)zero_units, &r);
    for (int i = 0; i < 4; i++)
        if (out[i]) {
            size_t n = r.len[i] < cap[i] - 1 ? r.len[i] : cap[i] - 1;
            memcpy(out[i], r.piece[i], n * sizeof(PF_T));
            out[i][n] = 0;
        }
}

/* Assembles drive + dir + name + ext into cap units. The drive contributes its first letter and ':',
 * a directory without a trailing separator gets a backslash, an extension without '.' gets one.
 * Returns the length, or (size_t)-1 when it does not fit; nothing is written past cap. */
static size_t PF_HELPER(make)(PF_T *path, size_t cap, const PF_T *drive, const PF_T *dir, const PF_T *fname,
                              const PF_T *ext)
{
    size_t n = 0;
    if (drive && drive[0]) {
        if (n + 2 < cap) {
            path[n] = drive[0];
            path[n + 1] = ':';
        }
        n += 2;
    }
    if (dir && dir[0]) {
        size_t l = PF_LEN(dir);
        if (n + l < cap)
            memcpy(path + n, dir, l * sizeof(PF_T));
        n += l;
        if (dir[l - 1] != '/' && dir[l - 1] != '\\') {
            if (n + 1 < cap)
                path[n] = '\\';
            n++;
        }
    }
    if (fname && fname[0]) {
        size_t l = PF_LEN(fname);
        if (n + l < cap)
            memcpy(path + n, fname, l * sizeof(PF_T));
        n += l;
    }
    if (ext && ext[0]) {
        if (ext[0] != '.') {
            if (n + 1 < cap)
                path[n] = '.';
            n++;
        }
        size_t l = PF_LEN(ext);
        if (n + l < cap)
            memcpy(path + n, ext, l * sizeof(PF_T));
        n += l;
    }
    if (n >= cap)
        return (size_t)-1;
    path[n] = 0;
    return n;
}

PF_API(msvcrt, int, PF_MAKE_S, (PF_T * path, size_t cap, const PF_T *drive, const PF_T *dir, const PF_T *fname,
                             const PF_T *ext))
{
    if (!path || !cap) {
        errno = EINVAL;
        aw_invalid_parameter_soft();
        return EINVAL;
    }
    if (PF_HELPER(make)(path, cap, drive, dir, fname, ext) == (size_t)-1) {
        path[0] = 0;
        errno = ERANGE;
        aw_invalid_parameter_soft();
        return ERANGE;
    }
    return 0;
}

/* the classic variant has no size: the caller's buffer must hold the path */
PF_API(msvcrt, void, PF_MAKE, (PF_T * path, const PF_T *drive, const PF_T *dir, const PF_T *fname, const PF_T *ext))
{
    if (path) /* the caller owns the buffer: the whole path is written */
        PF_HELPER(make)(path, (size_t)-1, drive, dir, fname, ext);
}

#undef PF_CAT_
#undef PF_CAT
#undef PF_HELPER
#undef PF_API
