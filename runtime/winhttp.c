/* WinHTTP: sessions and the proxy-lookup calls a program makes before its own networking.
 *
 * A session is an opaque handle carrying the proxy configuration.  There is no WPAD or PAC engine
 * here, so proxy detection answers with the proxy the environment configures (http_proxy,
 * https_proxy, all_proxy and no_proxy, the same names other WinHTTP-compatible tools honour) and
 * reports "no proxy" when there is none, which is what a machine without automatic discovery
 * produces.  Strings handed to the caller are GlobalAlloc'd, as the API documents.
 */
#include "aw.h"

#define ERR_INVALID_PARAMETER 87
#define ERR_NOT_ENOUGH_MEMORY 8
#define ERROR_WINHTTP_INVALID_PARAMETER 12009

#define WH_MAGIC 0x57485450u /* "WHTP" */

#define WINHTTP_ACCESS_TYPE_DEFAULT_PROXY 0
#define WINHTTP_ACCESS_TYPE_NO_PROXY 1
#define WINHTTP_ACCESS_TYPE_NAMED_PROXY 3
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4

extern HGLOBAL WINAPI __aw_kernel32_GlobalAlloc(DWORD flags, SIZE_T bytes);
extern HGLOBAL WINAPI __aw_kernel32_GlobalFree(HGLOBAL h);
extern char **environ;

typedef struct {
    DWORD magic;
    DWORD access;
    WCHAR *proxy;  /* "host:port" or a scheme=host:port list, NULL for none */
    WCHAR *bypass;
} wh_session;

/* {DWORD dwAccessType; WCHAR *lpszProxy; WCHAR *lpszProxyBypass} */
typedef struct {
    DWORD access;
    WCHAR *proxy;
    WCHAR *bypass;
} wh_proxy_info;

/* {BOOL fAutoDetect; WCHAR *lpszAutoConfigUrl; WCHAR *lpszProxy; WCHAR *lpszProxyBypass} */
typedef struct {
    BOOL autodetect;
    WCHAR *autoconfig_url;
    WCHAR *proxy;
    WCHAR *bypass;
} wh_ie_config;

static const char *env_get(const char *name)
{
    const char *v = getenv(name);
    return v && *v ? v : NULL;
}

static const char *env_proxy(void)
{
    static const char *names[] = {"all_proxy", "https_proxy", "HTTPS_PROXY", "http_proxy", "HTTP_PROXY", NULL};
    for (int i = 0; names[i]; i++)
        if (env_get(names[i]))
            return env_get(names[i]);
    return NULL;
}

static const char *env_bypass(void)
{
    if (env_get("no_proxy"))
        return env_get("no_proxy");
    return env_get("NO_PROXY");
}

/* GlobalAlloc copy, as the caller frees these with GlobalFree */
static WCHAR *global_wide_dup(const WCHAR *s)
{
    if (!s)
        return NULL;
    size_t n = aw_wcslen(s) + 1;
    WCHAR *w = __aw_kernel32_GlobalAlloc(0x40 /* GMEM_FIXED | GMEM_ZEROINIT */, n * sizeof(WCHAR));
    if (w)
        memcpy(w, s, n * sizeof(WCHAR));
    return w;
}

static WCHAR *wide_dup(const WCHAR *s)
{
    if (!s)
        return NULL;
    size_t n = aw_wcslen(s) + 1;
    WCHAR *w = malloc(n * sizeof(WCHAR));
    if (w)
        memcpy(w, s, n * sizeof(WCHAR));
    return w;
}

API(winhttp, void *, WinHttpOpen, (const WCHAR *agent, DWORD access, const WCHAR *proxy, const WCHAR *bypass,
                                   DWORD flags))
{
    (void)agent;
    (void)flags;
    if (access > WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY ||
        (access == WINHTTP_ACCESS_TYPE_NAMED_PROXY && !proxy)) {
        aw_set_last_error(ERROR_WINHTTP_INVALID_PARAMETER);
        return NULL;
    }
    wh_session *s = calloc(1, sizeof *s);
    if (!s) {
        aw_set_last_error(ERR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    s->magic = WH_MAGIC;
    s->access = access;
    if (access == WINHTTP_ACCESS_TYPE_NAMED_PROXY) {
        s->proxy = wide_dup(proxy);
        s->bypass = wide_dup(bypass);
        if (!s->proxy) {
            free(s->bypass);
            free(s);
            aw_set_last_error(ERR_NOT_ENOUGH_MEMORY);
            return NULL;
        }
    } else if (access != WINHTTP_ACCESS_TYPE_NO_PROXY) {
        /* the default and automatic modes take the system configuration */
        const char *p = env_proxy(), *b = env_bypass();
        if (p)
            s->proxy = aw_u2w(p, -1);
        if (b)
            s->bypass = aw_u2w(b, -1);
    }
    return s;
}

API(winhttp, BOOL, WinHttpCloseHandle, (void *h))
{
    wh_session *s = h;
    if (!s || s->magic != WH_MAGIC) {
        aw_set_last_error(ERROR_WINHTTP_INVALID_PARAMETER);
        return FALSE;
    }
    s->magic = 0;
    free(s->proxy);
    free(s->bypass);
    free(s);
    return TRUE;
}

API(winhttp, BOOL, WinHttpGetIEProxyConfigForCurrentUser, (wh_ie_config *cfg))
{
    if (!cfg) {
        aw_set_last_error(ERR_INVALID_PARAMETER);
        return FALSE;
    }
    memset(cfg, 0, sizeof *cfg);
    const char *p = env_proxy();
    if (!p)
        return TRUE; /* nothing configured: automatic detection is off and there is no proxy */
    WCHAR *pw = aw_u2w(p, -1);
    const char *b = env_bypass();
    WCHAR *bw = b ? aw_u2w(b, -1) : NULL;
    if (!pw) {
        free(bw);
        aw_set_last_error(ERR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    cfg->proxy = global_wide_dup(pw);
    cfg->bypass = global_wide_dup(bw);
    free(pw);
    free(bw);
    if (!cfg->proxy) {
        aw_set_last_error(ERR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    return TRUE;
}

API(winhttp, BOOL, WinHttpGetProxyForUrl, (void *h, const WCHAR *url, const void *options,
                                           wh_proxy_info *info))
{
    (void)options; /* an automatic-detection request falls back to the system configuration */
    if (!url || !info) {
        aw_set_last_error(ERR_INVALID_PARAMETER);
        return FALSE;
    }
    memset(info, 0, sizeof *info);
    wh_session *s = h;
    if (!s || s->magic != WH_MAGIC) {
        aw_set_last_error(ERROR_WINHTTP_INVALID_PARAMETER);
        return FALSE;
    }
    const WCHAR *proxy = s->proxy, *bypass = s->bypass;
    WCHAR *envp = NULL, *envb = NULL;
    if (!proxy) {
        const char *p = env_proxy(), *b = env_bypass();
        if (p && (envp = aw_u2w(p, -1)))
            proxy = envp;
        if (b && (envb = aw_u2w(b, -1)))
            bypass = envb;
    }
    BOOL ok = TRUE;
    if (!proxy) {
        info->access = WINHTTP_ACCESS_TYPE_NO_PROXY;
    } else {
        info->access = WINHTTP_ACCESS_TYPE_NAMED_PROXY;
        info->proxy = global_wide_dup(proxy);
        if (bypass)
            info->bypass = global_wide_dup(bypass);
        if (!info->proxy) {
            __aw_kernel32_GlobalFree(info->bypass);
            info->bypass = NULL;
            aw_set_last_error(ERR_NOT_ENOUGH_MEMORY);
            ok = FALSE;
        }
    }
    free(envp);
    free(envb);
    return ok;
}
