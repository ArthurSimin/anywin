/* anywin runtime - shell32: CommandLineToArgvW and SHGetFolderPathA. */
#include "aw.h"

#define ERR_INVALID_PARAMETER 87
#define ERR_NOT_ENOUGH_MEMORY 8

HLOCAL WINAPI __aw_kernel32_LocalAlloc(DWORD flags, SIZE_T bytes);
DWORD WINAPI __aw_kernel32_GetModuleFileNameW(HMODULE h, WCHAR *buf, DWORD n);
HRESULT WINAPI __aw_shell32_SHGetFolderPathW(HWND hwnd, int csidl, HANDLE token, DWORD flags, WCHAR *path);

static int is_ws(WCHAR c) { return c == ' ' || c == '\t'; }

/* Windows' argument splitting (the rules of the C runtime since VS 2008, which CommandLineToArgvW
 * follows), except that the first argument is the program name and takes no backslash or "" rules:
 *   - the program name is up to the next quote when it starts with one, else up to the first blank;
 *   - 2n backslashes followed by a quote give n backslashes and the quote toggles quoting; 2n+1 give
 *     n backslashes and a literal quote; backslashes not before a quote are literal;
 *   - inside quotes, "" gives one literal quote and quoting continues;
 *   - blanks outside quotes separate arguments.
 * The result is one LocalAlloc block: the pointer array (NULL terminated) then the strings, to be
 * released with one LocalFree.  An empty command line gives the program's own path as argv[0]. */
API(shell32, WCHAR **, CommandLineToArgvW, (const WCHAR *cmd, int *pargc))
{
    if (!cmd) {
        aw_set_last_error(ERR_INVALID_PARAMETER);
        return NULL;
    }
    size_t len = aw_wcslen(cmd);
    WCHAR exe[MAX_PATH + 1];
    if (!*cmd) {
        DWORD n = __aw_kernel32_GetModuleFileNameW(NULL, exe, MAX_PATH);
        exe[n < MAX_PATH ? n : MAX_PATH] = 0;
        cmd = exe;
        len = aw_wcslen(exe);
        /* the path is a single argument: quote it so that blanks in it do not split it */
        WCHAR *q = malloc((len + 3) * sizeof(WCHAR));
        if (!q) {
            aw_set_last_error(ERR_NOT_ENOUGH_MEMORY);
            return NULL;
        }
        q[0] = '"';
        memcpy(q + 1, exe, len * sizeof(WCHAR));
        q[len + 1] = '"';
        q[len + 2] = 0;
        WCHAR **r = __aw_shell32_CommandLineToArgvW(q, pargc);
        free(q);
        return r;
    }
    /* worst case: every character is an argument of its own */
    size_t maxargs = len / 2 + 2;
    WCHAR *pool = malloc((len + maxargs + 2) * sizeof(WCHAR));
    size_t *off = malloc((maxargs + 1) * sizeof(size_t));
    if (!pool || !off) {
        free(pool);
        free(off);
        aw_set_last_error(ERR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    size_t np = 0;
    int argc = 0;
    const WCHAR *s = cmd;
    /* argument 0 */
    off[argc++] = np;
    if (*s == '"') {
        s++;
        while (*s && *s != '"')
            pool[np++] = *s++;
        if (*s == '"')
            s++;
    } else {
        while (*s && !is_ws(*s))
            pool[np++] = *s++;
    }
    pool[np++] = 0;
    while (is_ws(*s))
        s++;
    /* the others */
    while (*s) {
        off[argc++] = np;
        int inq = 0;
        while (*s && (inq || !is_ws(*s))) {
            if (*s == '\\') {
                size_t n = 0;
                while (s[n] == '\\')
                    n++;
                if (s[n] == '"') {
                    for (size_t i = 0; i < n / 2; i++)
                        pool[np++] = '\\';
                    if (n & 1) {
                        pool[np++] = '"';
                        s += n + 1;
                    } else {
                        s += n; /* the quote is handled next */
                    }
                } else {
                    for (size_t i = 0; i < n; i++)
                        pool[np++] = '\\';
                    s += n;
                }
            } else if (*s == '"') {
                if (inq && s[1] == '"') {
                    pool[np++] = '"';
                    s += 2;
                } else {
                    inq = !inq;
                    s++;
                }
            } else {
                pool[np++] = *s++;
            }
        }
        pool[np++] = 0;
        while (is_ws(*s))
            s++;
    }
    WCHAR **argv = __aw_kernel32_LocalAlloc(0, (size_t)(argc + 1) * sizeof(WCHAR *) + np * sizeof(WCHAR));
    if (!argv) {
        free(pool);
        free(off);
        aw_set_last_error(ERR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    WCHAR *strs = (WCHAR *)(argv + argc + 1);
    memcpy(strs, pool, np * sizeof(WCHAR));
    for (int i = 0; i < argc; i++)
        argv[i] = strs + off[i];
    argv[argc] = NULL;
    free(pool);
    free(off);
    if (pargc)
        *pargc = argc;
    return argv;
}

/* the same folders as SHGetFolderPathW (stk_kernel.c), converted to the ANSI (UTF-8) charset */
API(shell32, HRESULT, SHGetFolderPathA, (HWND hwnd, int csidl, HANDLE token, DWORD flags, char *path))
{
    WCHAR w[MAX_PATH];
    if (!path)
        return (HRESULT)0x80070057; /* E_INVALIDARG */
    HRESULT hr = __aw_shell32_SHGetFolderPathW(hwnd, csidl, token, flags, w);
    if (hr < 0)
        return hr;
    int n = aw_w2u_buf(w, -1, NULL, 0) < MAX_PATH ? aw_w2u_term(w, -1, path, MAX_PATH) : 0;
    if (n <= 0) {
        path[0] = 0;
        return (HRESULT)0x8007007A; /* HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER) */
    }
    return 0;
}
