/* UCRT / vcruntime pieces: wide startup (argv, environment, command line), _wputenv, process
 * control (_wsystem, _wspawnv, _cwait, ...), abort / new / invalid-parameter handlers, time zone
 * data, locale locks, and the small vcruntime entry points (__intrinsic_setjmp, _purecall,
 * terminate, __uncaught_exception, ...).
 *
 * Wide argv is parsed from GetCommandLineW() (kernel32), so it always agrees with the narrow one
 * and with what the program reads itself. The wide environment is rebuilt from the process
 * environment (the same one GetEnvironmentVariableW and getenv see) whenever it has changed. */
#include "aw.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;
extern LPWSTR WINAPI __aw_kernel32_GetCommandLineW(void);
extern void WINAPI __aw_kernel32_ExitProcess(UINT code);
extern DWORD WINAPI __aw_kernel32_WaitForSingleObject(HANDLE h, DWORD ms);
extern BOOL WINAPI __aw_kernel32_GetExitCodeProcess(HANDLE h, DWORD *code);
extern BOOL WINAPI __aw_kernel32_CloseHandle(HANDLE h);
extern BOOL WINAPI __aw_kernel32_CreateProcessA(const char *app, char *cmdline, void *pattr, void *tattr, BOOL inherit,
                                                DWORD flags, void *env, const char *cwd, void *si, void *pi);
extern int WINAPI __aw_msvcrt__putenv(const char *s);
extern void *WINAPI __aw_msvcrt__set_invalid_parameter_handler(void *fn);
extern void WINAPI __aw_msvcrt_abort(void);
extern int __aw_msvcrt__sys_nerr;
extern char *__aw_msvcrt__sys_errlist[];

/* ---- wide command line ---------------------------------------------------------------- */

static pthread_mutex_t rt_lock = PTHREAD_MUTEX_INITIALIZER;
static WCHAR **wargv_v;
static int wargc_v;

APIDATA(msvcrt, WCHAR **, __wargv) = NULL;
APIDATA(msvcrt, WCHAR **, _wenviron) = NULL;
APIDATA(msvcrt, WCHAR *, _wcmdln) = NULL;

/* The program name (first token) ends at the next quote when it starts with one, else at white space. */
static const WCHAR *skip_program_name(const WCHAR *p)
{
    while (*p == ' ' || *p == '\t')
        p++;
    if (*p == '"') {
        p++;
        while (*p && *p != '"')
            p++;
        if (*p == '"')
            p++;
    } else {
        while (*p && *p != ' ' && *p != '\t')
            p++;
    }
    return p;
}

/* MS rules: 2n backslashes before a quote give n backslashes and toggle quoting; 2n+1 give n
 * backslashes and a literal quote; "" inside quotes is a literal quote. */
static WCHAR **parse_wide(const WCHAR *cl, int *out_argc)
{
    size_t len = aw_wcslen(cl);
    WCHAR **av = malloc((len / 2 + 2) * sizeof *av);
    int ac = 0;
    const WCHAR *p = cl;
    if (!av) {
        *out_argc = 0;
        return NULL;
    }
    for (;;) {
        while (*p == ' ' || *p == '\t')
            p++;
        if (!*p)
            break;
        WCHAR *arg = malloc((len + 1) * sizeof(WCHAR));
        size_t n = 0;
        if (!arg)
            break;
        if (ac == 0) {
            const WCHAR *e = skip_program_name(p);
            if (*p == '"') {
                for (const WCHAR *q = p + 1; q < e && *q != '"'; q++)
                    arg[n++] = *q;
            } else {
                for (const WCHAR *q = p; q < e; q++)
                    arg[n++] = *q;
            }
            p = e;
        } else {
            int inq = 0;
            for (;;) {
                if (*p == '\\') {
                    size_t nb = 0;
                    while (*p == '\\') {
                        nb++;
                        p++;
                    }
                    if (*p == '"') {
                        for (size_t i = 0; i < nb / 2; i++)
                            arg[n++] = '\\';
                        if (nb & 1)
                            arg[n++] = '"';
                        else
                            inq = !inq;
                        p++;
                    } else {
                        for (size_t i = 0; i < nb; i++)
                            arg[n++] = '\\';
                    }
                    continue;
                }
                if (*p == '"') {
                    if (inq && p[1] == '"') {
                        arg[n++] = '"';
                        p += 2;
                        continue;
                    }
                    inq = !inq;
                    p++;
                    continue;
                }
                if (!*p || (!inq && (*p == ' ' || *p == '\t')))
                    break;
                arg[n++] = *p++;
            }
        }
        arg[n] = 0;
        av[ac++] = arg;
    }
    av[ac] = NULL;
    *out_argc = ac;
    return av;
}

static void init_wide_argv(void)
{
    pthread_mutex_lock(&rt_lock);
    if (!wargv_v) {
        LPWSTR cl = __aw_kernel32_GetCommandLineW();
        wargv_v = parse_wide(cl ? cl : (const WCHAR *)u"", &wargc_v);
        __aw_msvcrt___wargv = wargv_v;
        __aw_msvcrt__wcmdln = cl;
    }
    pthread_mutex_unlock(&rt_lock);
}

API(msvcrt, int, _configure_wide_argv, (int mode))
{
    (void)mode;
    init_wide_argv();
    return 0;
}

API(msvcrt, WCHAR ***, __p___wargv, (void))
{
    init_wide_argv();
    return &wargv_v;
}

API(msvcrt, int *, __p___wargc, (void))
{
    init_wide_argv();
    return &wargc_v;
}

API(msvcrt, WCHAR **, __p__wcmdln, (void))
{
    init_wide_argv();
    return &__aw_msvcrt__wcmdln;
}

/* msvcrt.dll: __wgetmainargs(&argc, &argv, &envp, expand, &startinfo) */
API(msvcrt, int, __wgetmainargs, (int *pargc, WCHAR ***pargv, WCHAR ***penv, int expand, void *startinfo))
{
    (void)expand;
    (void)startinfo;
    init_wide_argv();
    extern WCHAR ***WINAPI __aw_msvcrt___p__wenviron(void);
    *pargc = wargc_v;
    *pargv = wargv_v;
    *penv = *__aw_msvcrt___p__wenviron();
    return 0;
}

/* wWinMain: the command line without the program name */
API(msvcrt, WCHAR *, _get_wide_winmain_command_line, (void))
{
    const WCHAR *cl = __aw_kernel32_GetCommandLineW();
    if (!cl)
        return NULL;
    const WCHAR *p = skip_program_name(cl);
    while (*p == ' ' || *p == '\t')
        p++;
    return (WCHAR *)p;
}

/* ---- wide environment ------------------------------------------------------------------ */

static WCHAR **wenv_v;
static size_t wenv_n;
static uint64_t wenv_hash;

static uint64_t env_signature(size_t *count)
{
    uint64_t h = 1469598103934665603ull;
    size_t n = 0;
    for (char **e = environ; e && *e; e++, n++) {
        for (const unsigned char *p = (const unsigned char *)*e; *p; p++)
            h = (h ^ *p) * 1099511628211ull;
        h = (h ^ 0xff) * 1099511628211ull;
    }
    *count = n;
    return h;
}

/* rebuilds the wide table when the environment differs from the one it was built from */
static void wenv_refresh(void)
{
    pthread_mutex_lock(&rt_lock);
    size_t n;
    uint64_t h = env_signature(&n);
    if (wenv_v && h == wenv_hash && n == wenv_n) {
        pthread_mutex_unlock(&rt_lock);
        return;
    }
    WCHAR **arr = calloc(n + 1, sizeof *arr);
    if (arr) {
        size_t k = 0;
        for (char **e = environ; e && *e && k < n; e++)
            arr[k++] = aw_u2w(*e, -1);
        WCHAR **old = wenv_v;
        wenv_v = arr;
        wenv_n = n;
        wenv_hash = h;
        __aw_msvcrt__wenviron = arr;
        if (old) {
            for (WCHAR **p = old; *p; p++)
                free(*p);
            free(old);
        }
    }
    pthread_mutex_unlock(&rt_lock);
}

API(msvcrt, WCHAR ***, __p__wenviron, (void))
{
    wenv_refresh();
    return &wenv_v;
}

API(msvcrt, int, _initialize_wide_environment, (void))
{
    wenv_refresh();
    return 0;
}

API(msvcrt, WCHAR **, _get_initial_wide_environment, (void))
{
    wenv_refresh();
    return wenv_v;
}

/* "NAME=value" sets, "NAME=" removes (msvcrt _putenv semantics) */
API(msvcrt, int, _wputenv, (const WCHAR *s))
{
    if (!s) {
        errno = EINVAL;
        return -1;
    }
    char *u = aw_w2u(s, -1);
    if (!u) {
        errno = ENOMEM;
        return -1;
    }
    int r = __aw_msvcrt__putenv(u);
    free(u);
    wenv_refresh();
    return r;
}

static int putenv_s(const char *name, const char *value)
{
    if (!name || !*name || strchr(name, '=') || !value) {
        errno = EINVAL;
        return EINVAL;
    }
    size_t nl = strlen(name), vl = strlen(value);
    char *s = malloc(nl + vl + 2);
    if (!s) {
        errno = ENOMEM;
        return ENOMEM;
    }
    memcpy(s, name, nl);
    s[nl] = '=';
    memcpy(s + nl + 1, value, vl + 1);
    int r = __aw_msvcrt__putenv(s);
    free(s);
    return r ? errno : 0;
}

API(msvcrt, int, _putenv_s, (const char *name, const char *value))
{
    int r = putenv_s(name, value);
    wenv_refresh();
    return r;
}

API(msvcrt, int, _wputenv_s, (const WCHAR *name, const WCHAR *value))
{
    if (!name || !value) {
        errno = EINVAL;
        return EINVAL;
    }
    char *n = aw_w2u(name, -1), *v = aw_w2u(value, -1);
    int r = (n && v) ? putenv_s(n, v) : (errno = ENOMEM);
    free(n);
    free(v);
    wenv_refresh();
    return r;
}

/* ---- exit-time hooks ------------------------------------------------------------------- */

/* _c_exit: terminates the CRT without running atexit handlers or flushing; the process goes on. */
API(msvcrt, void, _c_exit, (void))
{
}

typedef void(AWCALL *QEXITPROC)(void);
static QEXITPROC qexit_fns[64];
static int qexit_n;

API(msvcrt, int, _crt_at_quick_exit, (QEXITPROC fn))
{
    int r = -1;
    pthread_mutex_lock(&rt_lock);
    if (fn && qexit_n < 64) {
        qexit_fns[qexit_n++] = fn;
        r = 0;
    }
    pthread_mutex_unlock(&rt_lock);
    return r;
}

API(msvcrt, void, quick_exit, (int code))
{
    for (;;) {
        QEXITPROC fn = NULL;
        pthread_mutex_lock(&rt_lock);
        if (qexit_n)
            fn = qexit_fns[--qexit_n];
        pthread_mutex_unlock(&rt_lock);
        if (!fn)
            break;
        fn();
    }
    fflush(NULL);
    __aw_kernel32_ExitProcess((UINT)code);
}

typedef void(AWCALL *TLSCB)(void *, DWORD, void *);
static TLSCB exe_tls_atexit;

/* Remembered only: the thread-local destructors of the exe are not run at process exit. */
API(msvcrt, int, _register_thread_local_exe_atexit_callback, (TLSCB cb))
{
    exe_tls_atexit = cb;
    return 0;
}

API(msvcrt, int, _seh_filter_exe, (DWORD code, void *info))
{
    (void)code;
    (void)info;
    return 0; /* EXCEPTION_CONTINUE_SEARCH */
}

API(msvcrt, int, _seh_filter_dll, (DWORD code, void *info))
{
    (void)code;
    (void)info;
    return 0;
}

static unsigned abort_flags = 3; /* _WRITE_ABORT_MSG | _CALL_REPORTFAULT */

API(msvcrt, unsigned, _set_abort_behavior, (unsigned flags, unsigned mask))
{
    unsigned old = abort_flags;
    abort_flags = (old & ~mask) | (flags & mask);
    return old;
}

typedef int(AWCALL *NEWHANDLER)(size_t);
static NEWHANDLER new_handler;

API(msvcrt, NEWHANDLER, _set_new_handler, (NEWHANDLER fn))
{
    NEWHANDLER old = new_handler;
    new_handler = fn;
    return old;
}

/* the handler returns nonzero when the allocation should be retried */
API(msvcrt, int, _callnewh, (size_t size))
{
    NEWHANDLER fn = new_handler;
    return fn && fn(size) ? 1 : 0;
}

API(msvcrt, int, _heapmin, (void))
{
    return 0;
}

/* ---- invalid parameter / fatal errors -------------------------------------------------- */

typedef void(AWCALL *IPHANDLER)(const WCHAR *, const WCHAR *, const WCHAR *, unsigned, uintptr_t);
static __thread IPHANDLER tl_ip_handler;

API(msvcrt, IPHANDLER, _set_thread_local_invalid_parameter_handler, (IPHANDLER fn))
{
    IPHANDLER old = tl_ip_handler;
    tl_ip_handler = fn;
    return old;
}

static IPHANDLER current_ip_handler(void)
{
    if (tl_ip_handler)
        return tl_ip_handler;
    void *g = __aw_msvcrt__set_invalid_parameter_handler(NULL); /* read the global one back */
    __aw_msvcrt__set_invalid_parameter_handler(g);
    return (IPHANDLER)g;
}

static void fatal_exit(const char *msg) __attribute__((noreturn));
static void fatal_exit(const char *msg)
{
    fflush(stdout);
    fprintf(stderr, "%s\n", msg);
    fflush(stderr);
    __aw_msvcrt_abort();
    _exit(3);
}

API(msvcrt, void, _invoke_watson, (const WCHAR *expr, const WCHAR *func, const WCHAR *file, unsigned line,
                                   uintptr_t reserved))
{
    (void)expr;
    (void)func;
    (void)file;
    (void)line;
    (void)reserved;
    fatal_exit("Fatal error: invalid parameter passed to a C runtime function (fast fail).");
}

API(msvcrt, void, _invalid_parameter, (const WCHAR *expr, const WCHAR *func, const WCHAR *file, unsigned line,
                                       uintptr_t reserved))
{
    IPHANDLER h = current_ip_handler();
    if (h) {
        h(expr, func, file, line, reserved);
        return;
    }
    __aw_msvcrt__invoke_watson(expr, func, file, line, reserved);
}

API(msvcrt, void, _invalid_parameter_noinfo, (void))
{
    __aw_msvcrt__invalid_parameter(NULL, NULL, NULL, 0, 0);
}

API(msvcrt, void, _invalid_parameter_noinfo_noreturn, (void))
{
    IPHANDLER h = current_ip_handler();
    if (h)
        h(NULL, NULL, NULL, 0, 0);
    fatal_exit("Fatal error: invalid parameter passed to a C runtime function.");
}

API(msvcrt, void, _purecall, (void))
{
    fatal_exit("R6025\n- pure virtual function call");
}

API(msvcrt, void, __std_terminate, (void))
{
    fatal_exit("terminate called");
}

API(msvcrt, void, terminate, (void))
{
    fatal_exit("terminate called");
}

API(msvcrt, int, __uncaught_exception, (void))
{
    return 0;
}

API(msvcrt, int, __uncaught_exceptions, (void))
{
    return 0;
}

/* type_info names are released with the process */
API(msvcrt, void, __std_type_info_destroy_list, (void *root))
{
    (void)root;
}

/* MSVC's setjmp intrinsics take (buf) or (buf, frame); both are _setjmp from msvcrt_jmp.c, with a
 * null frame when the compiler passes none (the frame only matters for SEH unwinding). */
void __aw_msvcrt___intrinsic_setjmp(void);
void __aw_msvcrt___intrinsic_setjmpex(void);
AW_EXPORT_ENTRY(msvcrt, "__intrinsic_setjmp", __aw_msvcrt___intrinsic_setjmp)
AW_EXPORT_ENTRY(msvcrt, "__intrinsic_setjmpex", __aw_msvcrt___intrinsic_setjmpex)

__asm__(".text\n"
        ".p2align 4\n"
        ".globl __aw_msvcrt___intrinsic_setjmp\n"
        ".type __aw_msvcrt___intrinsic_setjmp,@function\n"
        "__aw_msvcrt___intrinsic_setjmp:\n"
        "    xor %edx, %edx\n"
        "    jmp __aw_msvcrt__setjmp\n"
        ".size __aw_msvcrt___intrinsic_setjmp, .-__aw_msvcrt___intrinsic_setjmp\n"
        ".p2align 4\n"
        ".globl __aw_msvcrt___intrinsic_setjmpex\n"
        ".type __aw_msvcrt___intrinsic_setjmpex,@function\n"
        "__aw_msvcrt___intrinsic_setjmpex:\n"
        "    jmp __aw_msvcrt__setjmp\n"
        ".size __aw_msvcrt___intrinsic_setjmpex, .-__aw_msvcrt___intrinsic_setjmpex\n");

/* ---- processes ------------------------------------------------------------------------- */

static int run_shell(const char *cmd)
{
    fflush(NULL);
    int st = system(cmd);
    if (st == -1)
        return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

/* cmd.exe is not there: the command goes to /bin/sh. system(NULL) reports that a shell exists. */
API(msvcrt, int, system, (const char *cmd))
{
    if (!cmd)
        return 1;
    return run_shell(cmd);
}

API(msvcrt, int, _wsystem, (const WCHAR *cmd))
{
    if (!cmd)
        return 1;
    char *u = aw_w2u(cmd, -1);
    if (!u) {
        errno = ENOMEM;
        return -1;
    }
    int r = run_shell(u);
    free(u);
    return r;
}

struct sbuf {
    char *p;
    size_t n, cap;
};

static int sb_add(struct sbuf *b, const char *s, size_t n)
{
    if (b->n + n + 1 > b->cap) {
        size_t nc = (b->n + n + 1) * 2;
        char *np = realloc(b->p, nc);
        if (!np)
            return -1;
        b->p = np;
        b->cap = nc;
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
    return 0;
}

/* One argument as the CRT writes it into a command line: quoted when empty or when it holds
 * white space, backslashes before a quote doubled. */
static int add_arg(struct sbuf *b, const char *a)
{
    int quote = !*a;
    for (const char *p = a; *p; p++)
        if (*p == ' ' || *p == '\t')
            quote = 1;
    if (!quote)
        return sb_add(b, a, strlen(a));
    if (sb_add(b, "\"", 1))
        return -1;
    for (const char *p = a; *p;) {
        size_t nb = 0;
        while (*p == '\\') {
            nb++;
            p++;
        }
        if (!*p || *p == '"') {
            for (size_t i = 0; i < nb * 2; i++)
                if (sb_add(b, "\\", 1))
                    return -1;
            if (*p == '"') {
                if (sb_add(b, "\\\"", 2))
                    return -1;
                p++;
            }
        } else {
            for (size_t i = 0; i < nb; i++)
                if (sb_add(b, "\\", 1))
                    return -1;
            if (sb_add(b, p, 1))
                return -1;
            p++;
        }
    }
    return sb_add(b, "\"", 1);
}

#define P_WAIT 0
#define P_NOWAIT 1
#define P_OVERLAY 2
#define P_NOWAITO 3
#define P_DETACH 4

static intptr_t spawn_wide(int mode, const WCHAR *cmd, const WCHAR *const *argv, const WCHAR *const *envp)
{
    if (!cmd || !argv || !argv[0] || mode < 0 || mode > P_DETACH) {
        errno = EINVAL;
        return -1;
    }
    char *app = aw_w2u(cmd, -1);
    struct sbuf cl = {0}, env = {0};
    intptr_t result = -1;
    if (!app || sb_add(&cl, "", 0)) {
        errno = ENOMEM;
        goto out;
    }
    for (int i = 0; argv[i]; i++) {
        char *a = aw_w2u(argv[i], -1);
        int bad = !a || (i && sb_add(&cl, " ", 1)) || add_arg(&cl, a);
        free(a);
        if (bad) {
            errno = ENOMEM;
            goto out;
        }
    }
    if (envp) {
        sb_add(&env, "", 0);
        for (int i = 0; envp[i]; i++) {
            char *e = aw_w2u(envp[i], -1);
            if (!e || sb_add(&env, e, strlen(e) + 1)) {
                free(e);
                errno = ENOMEM;
                goto out;
            }
            free(e);
        }
        if (sb_add(&env, "", 1)) {
            errno = ENOMEM;
            goto out;
        }
    }
    {
        uint8_t si[104], pi[24];
        memset(si, 0, sizeof si);
        memset(pi, 0, sizeof pi);
        *(uint32_t *)si = sizeof si;
        fflush(NULL);
        if (!__aw_kernel32_CreateProcessA(app, cl.p, NULL, NULL, TRUE, 0, envp ? env.p : NULL, NULL, si, pi)) {
            DWORD e = aw_get_last_error();
            errno = (e == 2 || e == 3) ? ENOENT : ENOEXEC;
            goto out;
        }
        HANDLE hp = *(HANDLE *)pi, ht = *(HANDLE *)(pi + 8);
        __aw_kernel32_CloseHandle(ht);
        if (mode == P_NOWAIT || mode == P_NOWAITO) {
            result = (intptr_t)hp;
        } else if (mode == P_DETACH) {
            __aw_kernel32_CloseHandle(hp);
            result = 0;
        } else {
            DWORD code = 0;
            __aw_kernel32_WaitForSingleObject(hp, 0xffffffffu);
            __aw_kernel32_GetExitCodeProcess(hp, &code);
            __aw_kernel32_CloseHandle(hp);
            if (mode == P_OVERLAY) /* exec: the current program ends with the child's status */
                __aw_kernel32_ExitProcess(code);
            result = (intptr_t)(int)code;
        }
    }
out:
    free(app);
    free(cl.p);
    free(env.p);
    return result;
}

API(msvcrt, intptr_t, _wspawnv, (int mode, const WCHAR *cmd, const WCHAR *const *argv))
{
    return spawn_wide(mode, cmd, argv, NULL);
}

API(msvcrt, intptr_t, _wspawnve, (int mode, const WCHAR *cmd, const WCHAR *const *argv, const WCHAR *const *envp))
{
    return spawn_wide(mode, cmd, argv, envp);
}

API(msvcrt, intptr_t, _wexecv, (const WCHAR *cmd, const WCHAR *const *argv))
{
    return spawn_wide(P_OVERLAY, cmd, argv, NULL);
}

API(msvcrt, intptr_t, _wexecve, (const WCHAR *cmd, const WCHAR *const *argv, const WCHAR *const *envp))
{
    return spawn_wide(P_OVERLAY, cmd, argv, envp);
}

/* _cwait(&status, process_handle, action): the exit code goes to *status; the handle is released */
API(msvcrt, intptr_t, _cwait, (int *termstat, intptr_t handle, int action))
{
    (void)action;
    HANDLE h = (HANDLE)handle;
    if (!aw_handle_get(h, H_PROCESS)) {
        errno = ECHILD;
        return -1;
    }
    DWORD code = 0;
    __aw_kernel32_WaitForSingleObject(h, 0xffffffffu);
    __aw_kernel32_GetExitCodeProcess(h, &code);
    __aw_kernel32_CloseHandle(h);
    if (termstat)
        *termstat = (int)code;
    return handle;
}

/* ---- time ----------------------------------------------------------------------------- */

static struct timespec clock_start;

__attribute__((constructor)) static void clock_note_start(void)
{
    clock_gettime(CLOCK_MONOTONIC, &clock_start);
}

/* milliseconds since the process started (CLOCKS_PER_SEC is 1000) */
API(msvcrt, int32_t, clock, (void))
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    int64_t ms = ((int64_t)t.tv_sec - clock_start.tv_sec) * 1000 + (t.tv_nsec - clock_start.tv_nsec) / 1000000;
    return (int32_t)ms;
}

APIDATA(msvcrt, int, _daylight) = 0;
APIDATA(msvcrt, int32_t, _timezone) = 0;
APIDATA(msvcrt, int32_t, _dstbias) = 0;
char *__aw_msvcrt__tzname[2] = {"UTC", "UTC"};
AW_EXPORT_ENTRY(msvcrt, "_tzname", __aw_msvcrt__tzname)

static int tz_done;

/* seconds west of UTC, whether DST exists, and the zone names, from the C library's tz state */
API(msvcrt, void, _tzset, (void))
{
    tzset();
    pthread_mutex_lock(&rt_lock);
    __aw_msvcrt__daylight = daylight;
    __aw_msvcrt__timezone = (int32_t)timezone;
    __aw_msvcrt__dstbias = daylight ? -3600 : 0;
    __aw_msvcrt__tzname[0] = tzname[0];
    __aw_msvcrt__tzname[1] = tzname[1];
    tz_done = 1;
    pthread_mutex_unlock(&rt_lock);
}

static void tz_ensure(void)
{
    if (!tz_done)
        __aw_msvcrt__tzset();
}

API(msvcrt, int *, __daylight, (void))
{
    tz_ensure();
    return &__aw_msvcrt__daylight;
}

API(msvcrt, int32_t *, __timezone, (void))
{
    tz_ensure();
    return &__aw_msvcrt__timezone;
}

API(msvcrt, int32_t *, __dstbias, (void))
{
    tz_ensure();
    return &__aw_msvcrt__dstbias;
}

API(msvcrt, char **, __tzname, (void))
{
    tz_ensure();
    return __aw_msvcrt__tzname;
}

API(msvcrt, int, _get_daylight, (int *v))
{
    if (!v) {
        errno = EINVAL;
        return EINVAL;
    }
    tz_ensure();
    *v = __aw_msvcrt__daylight;
    return 0;
}

API(msvcrt, int, _get_timezone, (int32_t *v))
{
    if (!v) {
        errno = EINVAL;
        return EINVAL;
    }
    tz_ensure();
    *v = __aw_msvcrt__timezone;
    return 0;
}

API(msvcrt, int, _get_dstbias, (int32_t *v))
{
    if (!v) {
        errno = EINVAL;
        return EINVAL;
    }
    tz_ensure();
    *v = __aw_msvcrt__dstbias;
    return 0;
}

/* ---- error tables, locale ------------------------------------------------------------- */

API(msvcrt, char **, __sys_errlist, (void))
{
    return __aw_msvcrt__sys_errlist;
}

API(msvcrt, int *, __sys_nerr, (void))
{
    return &__aw_msvcrt__sys_nerr;
}

/* int, not void: vcruntime puts it in the .CRT$XI initializer table run by _initterm_e,
 * where a non-zero return aborts startup */
API(msvcrt, int, __initialize_lconv_for_unsigned_char, (void))
{
    return 0;
}

static pthread_mutex_t locale_lock = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;

API(msvcrt, void, _lock_locales, (void))
{
    pthread_mutex_lock(&locale_lock);
}

API(msvcrt, void, _unlock_locales, (void))
{
    pthread_mutex_unlock(&locale_lock);
}
