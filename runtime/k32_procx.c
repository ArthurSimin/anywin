/* kernel32: CreateProcessW, process/thread attribute lists, and console process control.
 * CreateProcessW converts its strings to UTF-8 and uses CreateProcessA's fork/exec. The attribute
 * list is stored as given (a handle list or parent process cannot be honoured by fork/exec; the
 * standard handles still come from STARTUPINFO). */
#include "aw.h"
#include "k32.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define ERR_INVALID_HANDLE 6
#define ERR_ACCESS_DENIED 5
#define ERR_INVALID_PARAMETER 87
#define ERR_INSUFFICIENT_BUFFER 122
#define ERR_NOT_FOUND 1168

BOOL WINAPI __aw_kernel32_CreateProcessA(const char *app, char *cmdline, void *pattr, void *tattr, BOOL inherit,
                                         DWORD flags, void *env, const char *cwd, void *si, void *pi);

static DWORD fail(DWORD e)
{
    aw_set_last_error(e);
    return 0;
}

API(kernel32, BOOL, CreateProcessW, (const WCHAR *app, WCHAR *cmdline, void *pattr, void *tattr, BOOL inherit,
                                     DWORD flags, void *env, const WCHAR *cwd, void *si, void *pi))
{
    char *a = app ? aw_w2u(app, -1) : NULL;
    char *c = cmdline ? aw_w2u(cmdline, -1) : NULL;
    char *d = cwd ? aw_w2u(cwd, -1) : NULL;
    BOOL ok = __aw_kernel32_CreateProcessA(a, c, pattr, tattr, inherit, flags, env, d, si, pi);
    free(a);
    free(c);
    free(d);
    return ok;
}

/* ---- PROC_THREAD_ATTRIBUTE_LIST: header, then {attribute, size, value} entries ---- */
struct attr {
    DWORD_PTR attribute;
    SIZE_T size;
    void *value;
};
struct attr_list {
    DWORD capacity, count;
    struct attr e[];
};

API(kernel32, BOOL, InitializeProcThreadAttributeList, (void *list, DWORD count, DWORD flags, SIZE_T *size))
{
    (void)flags;
    if (!size || !count)
        return fail(ERR_INVALID_PARAMETER), FALSE;
    SIZE_T need = sizeof(struct attr_list) + (SIZE_T)count * sizeof(struct attr);
    if (!list || *size < need) {
        *size = need;
        return fail(ERR_INSUFFICIENT_BUFFER), FALSE;
    }
    struct attr_list *l = list;
    l->capacity = count;
    l->count = 0;
    return TRUE;
}

API(kernel32, BOOL, UpdateProcThreadAttribute,
    (void *list, DWORD flags, DWORD_PTR attr, void *value, SIZE_T size, void *prev, SIZE_T *retsize))
{
    (void)flags;
    (void)prev;
    (void)retsize;
    struct attr_list *l = list;
    if (!l || !value || !size)
        return fail(ERR_INVALID_PARAMETER), FALSE;
    for (DWORD i = 0; i < l->count; i++)
        if (l->e[i].attribute == attr) /* each attribute can be set once */
            return fail(ERR_INVALID_PARAMETER), FALSE;
    if (l->count >= l->capacity)
        return fail(ERR_INVALID_PARAMETER), FALSE;
    l->e[l->count++] = (struct attr){attr, size, value};
    return TRUE;
}

API(kernel32, void, DeleteProcThreadAttributeList, (void *list))
{
    struct attr_list *l = list;
    if (l)
        l->count = 0;
}

/* ---- console ---- */
API(kernel32, BOOL, AttachConsole, (DWORD pid))
{
    if (pid != (DWORD)-1 && pid != (DWORD)getpid()) /* only the parent's console (a terminal) can be shared */
        return fail(ERR_INVALID_PARAMETER), FALSE;
    if (pid == (DWORD)getpid() || isatty(0) || isatty(1) || isatty(2)) {
        /* a process that already has its terminal is "already attached" */
        return fail(ERR_ACCESS_DENIED), FALSE;
    }
    return fail(ERR_INVALID_HANDLE), FALSE; /* no console to attach to */
}

/* CTRL_C_EVENT (0) is SIGINT and CTRL_BREAK_EVENT (1) SIGQUIT; the group id is a process group,
 * 0 meaning every process sharing the console, here the caller's process group. */
API(kernel32, BOOL, GenerateConsoleCtrlEvent, (DWORD event, DWORD group))
{
    if (event > 1)
        return fail(ERR_INVALID_PARAMETER), FALSE;
    int sig = event == 0 ? SIGINT : SIGQUIT;
    int r;
    if (group == 0)
        r = kill(0, sig);
    else if ((r = kill(-(pid_t)group, sig)) != 0 && errno == ESRCH)
        r = kill((pid_t)group, sig);
    if (r != 0)
        return fail(errno == EPERM ? ERR_ACCESS_DENIED : ERR_INVALID_PARAMETER), FALSE;
    return TRUE;
}

API(kernel32, BOOL, GetNumberOfConsoleInputEvents, (HANDLE h, DWORD *n))
{
    aw_object *o = aw_handle_get(h, H_FILE);
    /* only input buffers have input events: Python (and others) tell a console's input handle
     * from its output handles by whether this call succeeds */
    if (!n || !o || *aw_obj_console(o) != 2 || aw_obj_fd(o) < 0)
        return fail(ERR_INVALID_HANDLE), FALSE;
    int avail = 0;
    if (ioctl(aw_obj_fd(o), FIONREAD, &avail) != 0)
        avail = 0;
    *n = (DWORD)avail; /* one key event per pending byte */
    extern DWORD aw_console_input_events(void);
    DWORD synth = aw_console_input_events();
    *n += synth;
    return TRUE;
}

/* line input as bytes (the runtime's ANSI strings are UTF-8) */
API(kernel32, BOOL, ReadConsoleA, (HANDLE h, char *buf, DWORD n, DWORD *nread, void *ctl))
{
    (void)ctl;
    if (nread)
        *nread = 0;
    int fd = aw_handle_fd(h);
    if (fd < 0 || !buf)
        return fail(ERR_INVALID_HANDLE), FALSE;
    DWORD got = 0;
    while (got < n) {
        char c;
        ssize_t r = read(fd, &c, 1);
        if (r < 0 && errno == EINTR)
            continue;
        if (r < 0)
            return fail(aw_errno_to_win(errno)), FALSE;
        if (r == 0)
            break;
        buf[got++] = c;
        if (c == '\n')
            break;
    }
    if (nread)
        *nread = got;
    return TRUE;
}

/* one interactive session: every live process is in session 1 */
API(kernel32, BOOL, ProcessIdToSessionId, (DWORD pid, DWORD *session))
{
    char p[32];
    snprintf(p, sizeof p, "/proc/%u", pid);
    if (!session || access(p, F_OK)) {
        aw_set_last_error(87);
        return FALSE;
    }
    *session = 1;
    return TRUE;
}
