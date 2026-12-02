/* kernel32: console input records, flushing the input buffer and console control events.
 *
 * Console input is a terminal on stdin. ReadConsoleInputA turns the bytes the terminal delivers into
 * KEY_EVENT records (a key-down and a key-up per key, escape sequences for the cursor and editing
 * keys); handles that are not a terminal fail with ERROR_INVALID_HANDLE as a redirected stdin does on
 * Windows. Other event types (mouse, window size) are never produced.
 *
 * SetConsoleCtrlHandler routes SIGINT (CTRL_C_EVENT), SIGQUIT (CTRL_BREAK_EVENT), SIGHUP
 * (CTRL_CLOSE_EVENT) and SIGTERM (CTRL_SHUTDOWN_EVENT) to the registered handlers on a dedicated
 * thread, newest handler first, until one returns TRUE. An event no handler takes goes to the
 * disposition that was in place before the first handler was added (for example a CRT signal()
 * handler), and otherwise ends the process with STATUS_CONTROL_C_EXIT. Registering a handler after
 * the CRT's signal() replaces the CRT's disposition for the signals above; a later signal() call
 * replaces it again. */
#include "aw.h"
#include "k32.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#define ERR_INVALID_HANDLE 6
#define ERR_INVALID_PARAMETER 87
#define ERR_NOT_ENOUGH_MEMORY 8

#define STATUS_CONTROL_C_EXIT 0xC000013Au

BOOL WINAPI __aw_kernel32_CloseHandle(HANDLE h);
HANDLE WINAPI __aw_kernel32_CreateThread(void *sa, SIZE_T stack, THREADPROC proc, void *arg, DWORD flags, DWORD *tid);
void WINAPI __aw_kernel32_ExitProcess(UINT code);

static DWORD fail(DWORD e)
{
    aw_set_last_error(e);
    return 0;
}

/* the console input buffer: stdin when it is a terminal (or any terminal opened for reading) */
static int console_in_fd(HANDLE h)
{
    aw_object *o = aw_handle_get(h, H_FILE);
    if (!o) {
        aw_set_last_error(ERR_INVALID_HANDLE);
        return -1;
    }
    int fd = aw_obj_fd(o), kind = *aw_obj_console(o);
    if (fd < 0 || kind == 1 || (kind != 2 && !isatty(fd))) {
        aw_set_last_error(ERR_INVALID_HANDLE);
        return -1;
    }
    return fd;
}

/* ---- INPUT_RECORD / KEY_EVENT_RECORD (20 bytes): type at 0, bKeyDown 4, repeat 8, vk 10, scan 12,
 * char 14, control keys 16 ---- */
typedef struct {
    WORD type;
    WORD pad;
    LONG down;
    WORD repeat, vk, scan, ch;
    DWORD ctrl;
} KEY_REC;

#define KEY_EVENT 1
#define SHIFT_PRESSED 0x10
#define LEFT_CTRL_PRESSED 0x08
#define ENHANCED_KEY 0x100

static pthread_mutex_t in_lock = PTHREAD_MUTEX_INITIALIZER;
static KEY_REC pending_up;
static int have_up;

static int next_byte(int fd, int block)
{
    for (;;) {
        if (!block) {
            int n = 0;
            if (ioctl(fd, FIONREAD, &n) != 0 || n <= 0)
                return -1;
        }
        unsigned char c;
        ssize_t r = read(fd, &c, 1);
        if (r < 0 && errno == EINTR)
            continue;
        return r == 1 ? c : -1;
    }
}

static WORD oem_vk(int c)
{
    switch (c) {
    case ',': return 0xBC;
    case '-': return 0xBD;
    case '.': return 0xBE;
    case '/': return 0xBF;
    case ';': return 0xBA;
    case '=': return 0xBB;
    case '`': return 0xC0;
    case '[': return 0xDB;
    case '\\': return 0xDC;
    case ']': return 0xDD;
    case '\'': return 0xDE;
    }
    return 0;
}

/* Fills one key-down record for the byte c (reading the rest of an escape sequence from fd when c
 * is ESC and more input is already waiting). */
static void key_from_byte(int fd, int c, KEY_REC *k)
{
    memset(k, 0, sizeof *k);
    k->type = KEY_EVENT;
    k->down = 1;
    k->repeat = 1;
    k->ch = (WORD)c;
    if (c == 0x1B) {
        int b = next_byte(fd, 0);
        if (b == '[' || b == 'O') {
            int f = next_byte(fd, 0), num = 0;
            while (f >= '0' && f <= '9') {
                num = num * 10 + (f - '0');
                f = next_byte(fd, 0);
            }
            WORD vk = 0, scan = 0;
            switch (f) {
            case 'A': vk = 0x26; scan = 0x48; break;
            case 'B': vk = 0x28; scan = 0x50; break;
            case 'C': vk = 0x27; scan = 0x4D; break;
            case 'D': vk = 0x25; scan = 0x4B; break;
            case 'H': vk = 0x24; scan = 0x47; break;
            case 'F': vk = 0x23; scan = 0x4F; break;
            case '~':
                switch (num) {
                case 1: case 7: vk = 0x24; scan = 0x47; break;
                case 2: vk = 0x2D; scan = 0x52; break;
                case 3: vk = 0x2E; scan = 0x53; break;
                case 4: case 8: vk = 0x23; scan = 0x4F; break;
                case 5: vk = 0x21; scan = 0x49; break;
                case 6: vk = 0x22; scan = 0x51; break;
                }
                break;
            }
            k->ch = 0;
            k->vk = vk;
            k->scan = scan;
            k->ctrl = ENHANCED_KEY;
            return;
        }
        k->vk = 0x1B;
        k->scan = 0x01;
        if (b >= 0) /* Alt+key: ESC followed by the key (not modelled): report the key itself */
            key_from_byte(fd, b, k);
        return;
    }
    if (c == '\n' || c == '\r') {
        k->ch = '\r';
        k->vk = 0x0D;
        k->scan = 0x1C;
    } else if (c == 0x7F || c == 0x08) {
        k->ch = 0x08;
        k->vk = 0x08;
        k->scan = 0x0E;
    } else if (c == '\t') {
        k->vk = 0x09;
        k->scan = 0x0F;
    } else if (c == ' ') {
        k->vk = 0x20;
        k->scan = 0x39;
    } else if (c >= 1 && c <= 26) { /* Ctrl+letter */
        k->vk = (WORD)('A' + c - 1);
        k->ctrl = LEFT_CTRL_PRESSED;
    } else if (c >= 'a' && c <= 'z') {
        k->vk = (WORD)(c - 32);
    } else if (c >= 'A' && c <= 'Z') {
        k->vk = (WORD)c;
        k->ctrl = SHIFT_PRESSED;
    } else if (c >= '0' && c <= '9') {
        k->vk = (WORD)c;
    } else {
        k->vk = oem_vk(c);
    }
}

API(kernel32, BOOL, ReadConsoleInputA, (HANDLE h, KEY_REC *buf, DWORD len, DWORD *nread))
{
    if (nread)
        *nread = 0;
    int fd = console_in_fd(h);
    if (fd < 0)
        return FALSE;
    if (!buf || !nread || !len)
        return fail(ERR_INVALID_PARAMETER), FALSE;
    DWORD n = 0;
    pthread_mutex_lock(&in_lock);
    while (n < len) {
        if (have_up) {
            buf[n++] = pending_up;
            have_up = 0;
            continue;
        }
        int c = next_byte(fd, n == 0); /* block only until the first event */
        if (c < 0) {
            if (n == 0) { /* end of input or a read error */
                pthread_mutex_unlock(&in_lock);
                return fail(ERR_INVALID_HANDLE), FALSE;
            }
            break;
        }
        key_from_byte(fd, c, &buf[n]);
        pending_up = buf[n++];
        pending_up.down = 0;
        have_up = 1;
    }
    pthread_mutex_unlock(&in_lock);
    *nread = n;
    return TRUE;
}

API(kernel32, BOOL, FlushConsoleInputBuffer, (HANDLE h))
{
    int fd = console_in_fd(h);
    if (fd < 0)
        return FALSE;
    pthread_mutex_lock(&in_lock);
    have_up = 0;
    pthread_mutex_unlock(&in_lock);
    tcflush(fd, TCIFLUSH);
    return TRUE;
}

/* ---- control events ---- */
typedef BOOL(WINAPI *CTRL_HANDLER)(DWORD);

#define MAX_CTRL_HANDLERS 64
static pthread_mutex_t ctrl_lock = PTHREAD_MUTEX_INITIALIZER;
static CTRL_HANDLER handlers[MAX_CTRL_HANDLERS];
static int nhandlers;
static int ignore_ctrl_c;
static int installed;
static int ctrl_pipe[2] = {-1, -1};
static int ctrl_thread_started;

static const struct { int sig; DWORD event; } sigmap[] = {
    {SIGINT, 0}, {SIGQUIT, 1}, {SIGHUP, 2}, {SIGTERM, 6}};
static struct sigaction prev[4];

static void on_signal(int sig)
{
    int saved = errno;
    unsigned char c = (unsigned char)sig;
    ssize_t r = write(ctrl_pipe[1], &c, 1);
    (void)r;
    errno = saved;
}

static void dispatch(int sig)
{
    DWORD event = 0;
    int idx = -1;
    for (int i = 0; i < 4; i++)
        if (sigmap[i].sig == sig) {
            event = sigmap[i].event;
            idx = i;
        }
    if (idx < 0)
        return;
    CTRL_HANDLER list[MAX_CTRL_HANDLERS];
    pthread_mutex_lock(&ctrl_lock);
    int n = nhandlers, ign = ignore_ctrl_c;
    memcpy(list, handlers, sizeof list);
    struct sigaction old = prev[idx];
    int was = installed;
    pthread_mutex_unlock(&ctrl_lock);
    if (event == 0 && ign)
        return;
    for (int i = n - 1; i >= 0; i--)
        if (list[i](event))
            return;
    /* nobody handled it: the disposition from before the first handler, else terminate */
    if (was && (old.sa_flags & SA_SIGINFO) == 0 && old.sa_handler != SIG_DFL && old.sa_handler != SIG_IGN) {
        old.sa_handler(sig);
        return;
    }
    if (was && old.sa_handler == SIG_IGN)
        return;
    __aw_kernel32_ExitProcess(STATUS_CONTROL_C_EXIT);
}

static DWORD WINAPI ctrl_thread(void *arg)
{
    (void)arg;
    for (;;) {
        unsigned char c;
        ssize_t r = read(ctrl_pipe[0], &c, 1);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            return 0;
        dispatch(c);
    }
}

/* called with ctrl_lock held */
static int start_dispatcher(void)
{
    if (ctrl_thread_started)
        return 0;
    if (pipe2(ctrl_pipe, O_CLOEXEC) != 0)
        return -1;
    HANDLE t = __aw_kernel32_CreateThread(NULL, 0, ctrl_thread, NULL, 0, NULL);
    if (!t) {
        close(ctrl_pipe[0]);
        close(ctrl_pipe[1]);
        ctrl_pipe[0] = ctrl_pipe[1] = -1;
        return -1;
    }
    __aw_kernel32_CloseHandle(t);
    ctrl_thread_started = 1;
    return 0;
}

static void install_signals(void)
{
    if (installed)
        return;
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    for (int i = 0; i < 4; i++)
        sigaction(sigmap[i].sig, &sa, &prev[i]);
    installed = 1;
}

static void restore_signals(void)
{
    if (!installed)
        return;
    for (int i = 0; i < 4; i++)
        sigaction(sigmap[i].sig, &prev[i], NULL);
    installed = 0;
}

/* handler == NULL: Add makes the process ignore CTRL_C_EVENT, !Add makes it handle it again.
 * Otherwise Add registers the routine and !Add removes the most recent registration of it. */
API(kernel32, BOOL, SetConsoleCtrlHandler, (CTRL_HANDLER handler, BOOL add))
{
    BOOL ok = TRUE;
    pthread_mutex_lock(&ctrl_lock);
    if (!handler) {
        if (add && start_dispatcher() != 0) {
            ok = FALSE;
            aw_set_last_error(ERR_NOT_ENOUGH_MEMORY);
        } else {
            ignore_ctrl_c = add ? 1 : 0;
            if (add)
                install_signals();
            else if (!nhandlers)
                restore_signals();
        }
    } else if (add) {
        if (nhandlers >= MAX_CTRL_HANDLERS) {
            ok = FALSE;
            aw_set_last_error(ERR_NOT_ENOUGH_MEMORY);
        } else if (start_dispatcher() != 0) {
            ok = FALSE;
            aw_set_last_error(ERR_NOT_ENOUGH_MEMORY);
        } else {
            handlers[nhandlers++] = handler;
            install_signals();
        }
    } else {
        int found = -1;
        for (int i = nhandlers - 1; i >= 0; i--)
            if (handlers[i] == handler) {
                found = i;
                break;
            }
        if (found < 0) {
            ok = FALSE;
            aw_set_last_error(ERR_INVALID_PARAMETER);
        } else {
            memmove(&handlers[found], &handlers[found + 1], (size_t)(nhandlers - found - 1) * sizeof handlers[0]);
            nhandlers--;
            if (!nhandlers && !ignore_ctrl_c)
                restore_signals();
        }
    }
    pthread_mutex_unlock(&ctrl_lock);
    return ok;
}
