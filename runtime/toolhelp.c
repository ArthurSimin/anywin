/* anywin runtime - Toolhelp32 snapshots (kernel32).
 * The only module reported is the program itself: the relinked image is one ELF and the other
 * modules of a Windows process have no counterpart here. Process snapshots list the Linux
 * processes under /proc, with the executable name taken from /proc/PID/exe (or comm for kernel
 * threads) and the parent/thread counts from /proc/PID/status. */
#include "aw.h"
#include "k32.h"
#include <dirent.h>
#include <unistd.h>

#define TH32CS_SNAPPROCESS 0x00000002u
#define TH32CS_SNAPMODULE 0x00000008u
#define TH32CS_SNAPTHREAD 0x00000004u
#define ERR_INVALID_HANDLE 6
#define ERR_NO_MORE_FILES 18
#define ERR_INSUFFICIENT_BUFFER 122
#define ERR_INVALID_PARAMETER 87

/* MODULEENTRY32W, x64 layout (1080 bytes) */
typedef struct {
    DWORD dwSize, th32ModuleID, th32ProcessID, GlblcntUsage, ProccntUsage;
    BYTE *modBaseAddr;
    DWORD modBaseSize;
    HMODULE hModule;
    WCHAR szModule[256];
    WCHAR szExePath[260];
} MODULEENTRY32W_L;

/* ---- process snapshots ---------------------------------------------------------------- */
struct procinfo {
    DWORD pid, ppid, threads;
    char name[260];
};

struct procsnap {
    DWORD n, pos;
    struct procinfo *v;
};

static int numeric(const char *s)
{
    if (!*s)
        return 0;
    for (; *s; s++)
        if (*s < '0' || *s > '9')
            return 0;
    return 1;
}

static void read_status(struct procinfo *pi)
{
    char path[64], line[512];
    snprintf(path, sizeof path, "/proc/%u/status", pi->pid);
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    while (fgets(line, sizeof line, f)) {
        if (!strncmp(line, "PPid:", 5))
            pi->ppid = (DWORD)strtoul(line + 5, NULL, 10);
        else if (!strncmp(line, "Threads:", 8))
            pi->threads = (DWORD)strtoul(line + 8, NULL, 10);
    }
    fclose(f);
}

static void read_name(struct procinfo *pi)
{
    char path[64];
    snprintf(path, sizeof path, "/proc/%u/exe", pi->pid);
    ssize_t n = readlink(path, pi->name, sizeof pi->name - 1);
    if (n > 0) {
        pi->name[n] = 0;
        char *base = strrchr(pi->name, '/');
        if (base)
            memmove(pi->name, base + 1, strlen(base + 1) + 1);
        return;
    }
    snprintf(path, sizeof path, "/proc/%u/comm", pi->pid);
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    if (fgets(pi->name, sizeof pi->name, f))
        pi->name[strcspn(pi->name, "\n")] = 0;
    fclose(f);
}

/* ---- thread snapshots: the threads the kernel has for each process ---------------------- */
/* One allocation holds the cursor and the entries, so the H_SNAP close path (free of *ext)
 * releases everything. */
struct thsnap {
    DWORD n, pos;
    struct {
        DWORD tid, pid;
    } v[];
};

static struct thsnap *thread_snapshot(void)
{
    struct thsnap *s = calloc(1, sizeof *s);
    if (!s)
        return NULL;
    DIR *d = opendir("/proc");
    if (!d)
        return s;
    struct dirent *pe;
    while ((pe = readdir(d))) {
        if (!numeric(pe->d_name))
            continue;
        char path[300];
        snprintf(path, sizeof path, "/proc/%s/task", pe->d_name);
        DIR *td = opendir(path);
        if (!td)
            continue;
        DWORD pid = (DWORD)strtoul(pe->d_name, NULL, 10);
        struct dirent *te;
        while ((te = readdir(td))) {
            if (!numeric(te->d_name))
                continue;
            struct thsnap *n = realloc(s, sizeof *s + (s->n + 1) * sizeof s->v[0]);
            if (!n) {
                closedir(td);
                closedir(d);
                return s;
            }
            s = n;
            s->v[s->n].tid = (DWORD)strtoul(te->d_name, NULL, 10);
            s->v[s->n].pid = pid;
            s->n++;
        }
        closedir(td);
    }
    closedir(d);
    return s;
}

static struct procsnap *process_snapshot(void)
{
    struct procsnap *s = calloc(1, sizeof *s);
    if (!s)
        return NULL;
    DIR *d = opendir("/proc");
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            if (!numeric(e->d_name))
                continue;
            struct procinfo *n = realloc(s->v, (s->n + 1) * sizeof *n);
            if (!n)
                break;
            s->v = n;
            struct procinfo *pi = &s->v[s->n];
            memset(pi, 0, sizeof *pi);
            pi->pid = (DWORD)strtoul(e->d_name, NULL, 10);
            pi->threads = 1;
            read_status(pi);
            read_name(pi);
            s->n++;
        }
        closedir(d);
    }
    return s;
}

API(kernel32, HANDLE, CreateToolhelp32Snapshot, (DWORD flags, DWORD pid))
{
    (void)pid;
    if (flags & TH32CS_SNAPPROCESS) {
        struct procsnap *s = process_snapshot();
        if (!s) {
            aw_set_last_error(8);
            return INVALID_HANDLE_VALUE;
        }
        aw_object *o = aw_object_new(H_SNAP);
        *aw_obj_ext(o) = s;
        HANDLE h = aw_handle_alloc(H_SNAP, o);
        if (!h) {
            free(s->v);
            free(s);
            free(o);
            return INVALID_HANDLE_VALUE;
        }
        aw_set_last_error(0);
        return h;
    }
    if (flags & TH32CS_SNAPTHREAD) {
        struct thsnap *s = thread_snapshot();
        if (!s) {
            aw_set_last_error(8);
            return INVALID_HANDLE_VALUE;
        }
        aw_object *o = aw_object_new(H_SNAP);
        *aw_obj_ext(o) = s;
        HANDLE h = aw_handle_alloc(H_SNAP, o);
        if (!h) {
            free(s);
            free(o);
            return INVALID_HANDLE_VALUE;
        }
        aw_set_last_error(0);
        return h;
    }
    if (!(flags & TH32CS_SNAPMODULE)) {
        aw_set_last_error(ERR_INVALID_HANDLE);
        return INVALID_HANDLE_VALUE;
    }
    aw_object *o = aw_object_new(H_FILE);
    HANDLE h = aw_handle_alloc(H_FILE, o);
    if (!h) {
        free(o);
        return INVALID_HANDLE_VALUE;
    }
    aw_set_last_error(0);
    return h;
}

static void fill_main_module(MODULEENTRY32W_L *m)
{
    m->th32ModuleID = 1;
    m->th32ProcessID = (DWORD)getpid();
    m->modBaseAddr = (BYTE *)__aw_image_base;
    m->modBaseSize = 0; /* the size of the image is not known to the runtime */
    m->hModule = (HMODULE)__aw_image_base;
    WCHAR *exe = aw_u2w(aw_exe_win, -1);
    WCHAR *base = exe;
    for (WCHAR *p = exe; *p; p++)
        if (*p == '\\')
            base = p + 1;
    size_t n = aw_wcslen(base);
    if (n > 255)
        n = 255;
    memcpy(m->szModule, base, n * sizeof(WCHAR));
    m->szModule[n] = 0;
    size_t en = aw_wcslen(exe);
    if (en > 259)
        en = 259;
    memcpy(m->szExePath, exe, en * sizeof(WCHAR));
    m->szExePath[en] = 0;
    free(exe);
}

API(kernel32, BOOL, Module32FirstW, (HANDLE snap, MODULEENTRY32W_L *m))
{
    if (!aw_handle_object(snap)) {
        aw_set_last_error(ERR_INVALID_HANDLE);
        return FALSE;
    }
    if (!m || m->dwSize < sizeof *m) {
        aw_set_last_error(ERR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    DWORD size = m->dwSize;
    memset(m, 0, sizeof *m);
    m->dwSize = size;
    fill_main_module(m);
    aw_set_last_error(0);
    return TRUE;
}

API(kernel32, BOOL, Module32NextW, (HANDLE snap, MODULEENTRY32W_L *m))
{
    (void)m;
    if (!aw_handle_object(snap)) {
        aw_set_last_error(ERR_INVALID_HANDLE);
        return FALSE;
    }
    aw_set_last_error(ERR_NO_MORE_FILES);
    return FALSE;
}

/* ---- PROCESSENTRY32: the bare names are the ANSI entries (they carry a char file name), the W
 * entries the same record with a WCHAR file name. ------------------------------------------------ */
#define PROC_FIELDS                                                                                         \
    DWORD dwSize, cntUsage, th32ProcessID;                                                                  \
    ULONG_PTR th32DefaultHeapID;                                                                            \
    DWORD th32ModuleID, cntThreads, th32ParentProcessID;                                                    \
    LONG pcPriClassBase;                                                                                    \
    DWORD dwFlags

typedef struct {
    PROC_FIELDS;
    char szExeFile[260];
} PROCESSENTRY32A_L;

typedef struct {
    PROC_FIELDS;
    WCHAR szExeFile[260];
} PROCESSENTRY32W_L2;

_Static_assert(sizeof(PROCESSENTRY32A_L) == 304, "PROCESSENTRY32A layout");
_Static_assert(sizeof(PROCESSENTRY32W_L2) == 568, "PROCESSENTRY32W layout");

static struct procsnap *snap_get(HANDLE h)
{
    aw_object *o = aw_handle_get(h, H_SNAP);
    return o ? *aw_obj_ext(o) : NULL;
}

static BOOL proc_next(HANDLE snap, DWORD size, DWORD need, void *out, WCHAR *wbuf, char *abuf)
{
    struct procsnap *s = snap_get(snap);
    if (!s) {
        aw_set_last_error(ERR_INVALID_HANDLE);
        return FALSE;
    }
    if (size < need || !out) {
        aw_set_last_error(ERR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    if (s->pos >= s->n) {
        aw_set_last_error(ERR_NO_MORE_FILES);
        return FALSE;
    }
    struct procinfo *pi = &s->v[s->pos++];
    memset(out, 0, need);
    *(DWORD *)((char *)out + 0) = size;
    *(DWORD *)((char *)out + 8) = pi->pid;
    *(DWORD *)((char *)out + 24) = 1;
    *(DWORD *)((char *)out + 28) = pi->threads ? pi->threads : 1;
    *(DWORD *)((char *)out + 32) = pi->ppid;
    *(LONG *)((char *)out + 36) = 8; /* NORMAL_PRIORITY_CLASS base priority */
    if (wbuf) {
        WCHAR *w = aw_u2w(pi->name, -1);
        if (w) {
            size_t n = aw_wcslen(w);
            if (n > 259)
                n = 259;
            memcpy(wbuf, w, n * sizeof(WCHAR));
            wbuf[n] = 0;
            free(w);
        }
    } else if (abuf) {
        snprintf(abuf, 260, "%s", pi->name);
    }
    return TRUE;
}

API(kernel32, BOOL, Process32First, (HANDLE snap, PROCESSENTRY32A_L *e))
{
    struct procsnap *s = snap_get(snap);
    if (!s) {
        aw_set_last_error(ERR_INVALID_HANDLE);
        return FALSE;
    }
    s->pos = 0;
    return proc_next(snap, e ? e->dwSize : 0, sizeof(PROCESSENTRY32A_L), e, NULL, e ? e->szExeFile : NULL);
}

API(kernel32, BOOL, Process32Next, (HANDLE snap, PROCESSENTRY32A_L *e))
{
    return proc_next(snap, e ? e->dwSize : 0, sizeof(PROCESSENTRY32A_L), e, NULL, e ? e->szExeFile : NULL);
}

API(kernel32, BOOL, Process32FirstW, (HANDLE snap, PROCESSENTRY32W_L2 *e))
{
    struct procsnap *s = snap_get(snap);
    if (!s) {
        aw_set_last_error(ERR_INVALID_HANDLE);
        return FALSE;
    }
    s->pos = 0;
    return proc_next(snap, e ? e->dwSize : 0, sizeof(PROCESSENTRY32W_L2), e, e ? e->szExeFile : NULL, NULL);
}

API(kernel32, BOOL, Process32NextW, (HANDLE snap, PROCESSENTRY32W_L2 *e))
{
    return proc_next(snap, e ? e->dwSize : 0, sizeof(PROCESSENTRY32W_L2), e, e ? e->szExeFile : NULL, NULL);
}

/* ---- THREADENTRY32 --------------------------------------------------------------------- */
typedef struct {
    DWORD dwSize, cntUsage, th32ThreadID, th32OwnerProcessID;
    LONG tpBasePri, tpDeltaPri, dwFlags;
} THREADENTRY32_L;
_Static_assert(sizeof(THREADENTRY32_L) == 28, "THREADENTRY32 layout");

static struct thsnap *thr_snap_get(HANDLE h)
{
    aw_object *o = aw_handle_get(h, H_SNAP);
    return o ? *aw_obj_ext(o) : NULL;
}

/* Both calls walk the same list; `pos` is the cursor the caller advances by iterating. */
static BOOL thread_next(struct thsnap *s, DWORD size, THREADENTRY32_L *e)
{
    if (size < sizeof *e || !e) {
        aw_set_last_error(ERR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    if (s->pos >= s->n) {
        aw_set_last_error(ERR_NO_MORE_FILES);
        return FALSE;
    }
    DWORD tid = s->v[s->pos].tid, pid = s->v[s->pos].pid;
    s->pos++;
    DWORD keep = e->dwSize;
    memset(e, 0, sizeof *e);
    e->dwSize = keep;
    e->cntUsage = 1;
    e->th32ThreadID = tid;
    e->th32OwnerProcessID = pid;
    e->tpBasePri = 8; /* NORMAL_PRIORITY_CLASS base priority, as the process entries report */
    return TRUE;
}

API(kernel32, BOOL, Thread32First, (HANDLE snap, THREADENTRY32_L *e))
{
    struct thsnap *s = thr_snap_get(snap);
    if (!s) {
        aw_set_last_error(ERR_INVALID_HANDLE);
        return FALSE;
    }
    s->pos = 0;
    return thread_next(s, e ? e->dwSize : 0, e);
}

API(kernel32, BOOL, Thread32Next, (HANDLE snap, THREADENTRY32_L *e))
{
    struct thsnap *s = thr_snap_get(snap);
    if (!s) {
        aw_set_last_error(ERR_INVALID_HANDLE);
        return FALSE;
    }
    return thread_next(s, e ? e->dwSize : 0, e);
}
