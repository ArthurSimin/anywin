/* kernel32: locale-name (NLS "Ex") entry points over the LCID versions in k32_locale.c.
 * The runtime has one locale, en-US; every locale name maps to it. */
#include "aw.h"
#include "k32.h"

#define ERR_INVALID_PARAMETER 87
#define ERR_NOT_SUPPORTED 50
#define LCID_EN_US 0x0409
#define NORM_IGNORECASE 1u
#define LCMAP_LOWERCASE 0x100u
#define LCMAP_UPPERCASE 0x200u
#define LCMAP_SORTKEY 0x400u

int WINAPI __aw_kernel32_CompareStringW(DWORD lcid, DWORD flags, const WCHAR *s1, int n1, const WCHAR *s2, int n2);
int WINAPI __aw_kernel32_LCMapStringW(DWORD lcid, DWORD flags, const WCHAR *src, int srclen, WCHAR *dst, int dstlen);
int WINAPI __aw_kernel32_GetLocaleInfoW(DWORD lcid, DWORD type, WCHAR *buf, int cch);

static DWORD fail(DWORD e)
{
    aw_set_last_error(e);
    return 0;
}

API(kernel32, int, CompareStringEx,
    (const WCHAR *locale, DWORD flags, const WCHAR *s1, int n1, const WCHAR *s2, int n2, void *ver, void *res,
     LPARAM lparam))
{
    (void)locale;
    (void)ver;
    (void)res;
    (void)lparam;
    return __aw_kernel32_CompareStringW(LCID_EN_US, flags, s1, n1, s2, n2);
}

API(kernel32, int, CompareStringOrdinal, (const WCHAR *s1, int n1, const WCHAR *s2, int n2, BOOL ignore_case))
{
    if (!s1 || !s2 || n1 < -1 || n2 < -1)
        return fail(ERR_INVALID_PARAMETER);
    return __aw_kernel32_CompareStringW(LCID_EN_US, ignore_case ? NORM_IGNORECASE : 0, s1, n1, s2, n2);
}

API(kernel32, int, LCMapStringEx,
    (const WCHAR *locale, DWORD flags, const WCHAR *src, int srclen, WCHAR *dst, int dstlen, void *ver, void *res,
     LPARAM lparam))
{
    (void)locale;
    (void)ver;
    (void)res;
    (void)lparam;
    if (flags & LCMAP_SORTKEY)
        return fail(ERR_NOT_SUPPORTED);
    if (!src || srclen == 0 || (dst && !dstlen) || (dstlen < 0))
        return fail(ERR_INVALID_PARAMETER);
    if (flags & (LCMAP_LOWERCASE | LCMAP_UPPERCASE))
        return __aw_kernel32_LCMapStringW(LCID_EN_US, flags, src, srclen, dst, dstlen);
    /* no case mapping requested (comparison options only): the string is copied unchanged */
    int n = srclen < 0 ? (int)aw_wcslen(src) + 1 : srclen;
    if (!dstlen)
        return n;
    if (!dst || dstlen < n)
        return fail(122); /* ERROR_INSUFFICIENT_BUFFER */
    memmove(dst, src, (size_t)n * sizeof(WCHAR));
    return n;
}

API(kernel32, int, GetLocaleInfoEx, (const WCHAR *locale, DWORD type, WCHAR *buf, int cch))
{
    (void)locale;
    return __aw_kernel32_GetLocaleInfoW(LCID_EN_US, type, buf, cch);
}
