/* UCRT <stdlib.h> / <time.h> pieces that are not elsewhere: getenv_s, div / ldiv / lldiv,
 * time / ctime / _wctime (msvcrt.dll names for the 64-bit time functions), and the path functions
 * _splitpath / _makepath with their wide and secure variants (namespace msvcrt).
 * Errors follow the secure-CRT convention of the neighbouring files: errno_t result, errno set,
 * output buffers emptied. */
#include "aw.h"
#include <errno.h>
#include <time.h>

extern char *WINAPI __aw_msvcrt_getenv(const char *name);
extern char *WINAPI __aw_msvcrt__ctime64(const int64_t *t);
extern int64_t WINAPI __aw_msvcrt__time64(int64_t *t);

/* ---- getenv_s -------------------------------------------------------------------------- */

/* getenv_s(&needed, buffer, size, name): needed is the length with the terminator; 0 when the
 * variable does not exist. ERANGE when the buffer is too small (buffer left empty). */
API(msvcrt, int, getenv_s, (size_t * ret, char *buf, size_t size, const char *name))
{
    if (!ret || (buf == NULL) != (size == 0)) {
        errno = EINVAL;
        aw_invalid_parameter_soft();
        return EINVAL;
    }
    *ret = 0;
    if (buf)
        *buf = 0;
    if (!name)
        return 0;
    const char *v = __aw_msvcrt_getenv(name);
    if (!v)
        return 0;
    size_t n = strlen(v) + 1;
    *ret = n;
    if (!buf)
        return 0;
    if (size < n) {
        errno = ERANGE;
        return ERANGE;
    }
    memcpy(buf, v, n);
    return 0;
}

/* ---- div ------------------------------------------------------------------------------- */

typedef struct { int quot, rem; } win_div_t;
typedef struct { int32_t quot, rem; } win_ldiv_t;
typedef struct { int64_t quot, rem; } win_lldiv_t;

API(msvcrt, win_div_t, div, (int a, int b))
{
    win_div_t r = {a / b, a % b};
    return r;
}

API(msvcrt, win_ldiv_t, ldiv, (int32_t a, int32_t b))
{
    win_ldiv_t r = {a / b, a % b};
    return r;
}

API(msvcrt, win_lldiv_t, lldiv, (int64_t a, int64_t b))
{
    win_lldiv_t r = {a / b, a % b};
    return r;
}

/* ---- time / ctime ---------------------------------------------------------------------- */

/* time_t is 64 bits: the old names are the 64-bit functions */
API(msvcrt, int64_t, time, (int64_t * t))
{
    return __aw_msvcrt__time64(t);
}

API(msvcrt, char *, ctime, (const int64_t *t))
{
    return __aw_msvcrt__ctime64(t);
}

static __thread WCHAR wctime_buf[32];

API(msvcrt, WCHAR *, _wctime64, (const int64_t *t))
{
    char *s = __aw_msvcrt__ctime64(t);
    if (!s)
        return NULL;
    size_t i = 0;
    for (; s[i] && i < 31; i++)
        wctime_buf[i] = (WCHAR)(unsigned char)s[i];
    wctime_buf[i] = 0;
    return wctime_buf;
}

API(msvcrt, WCHAR *, _wctime, (const int64_t *t))
{
    return __aw_msvcrt__wctime64(t);
}

/* ---- _splitpath / _makepath ------------------------------------------------------------ */

/* The path functions are written once for an element type (ucrt_pathfn.h) and instantiated for
 * char and for WCHAR. */
#define MAX_DRIVE_ 3
#define MAX_DIR_ 256
#define MAX_FNAME_ 256
#define MAX_EXT_ 256

static const uint64_t zero_units[1] = {0};

static size_t clen(const char *s)
{
    return strlen(s);
}

#define PF_T char
#define PF_PREFIX c
#define PF_SPLIT_S _splitpath_s
#define PF_SPLIT _splitpath
#define PF_MAKE_S _makepath_s
#define PF_MAKE _makepath
#define PF_LEN clen
#include "ucrt_pathfn.h"
#undef PF_T
#undef PF_PREFIX
#undef PF_SPLIT_S
#undef PF_SPLIT
#undef PF_MAKE_S
#undef PF_MAKE
#undef PF_LEN

#define PF_T WCHAR
#define PF_PREFIX w
#define PF_SPLIT_S _wsplitpath_s
#define PF_SPLIT _wsplitpath
#define PF_MAKE_S _wmakepath_s
#define PF_MAKE _wmakepath
#define PF_LEN aw_wcslen
#include "ucrt_pathfn.h"
