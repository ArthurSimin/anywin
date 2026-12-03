/* kernel32: process statistics and scheduling. The numbers come from /proc: statm for the memory
 * sizes, status for the peak working set and committed data, io for the I/O counters and stat for
 * the page-fault count. SetPriorityClass maps the Windows classes onto nice values (what
 * GetPriorityClass in k32_proc.c reads back); lifting a process above normal needs the same
 * privilege as lowering its nice value. */
#include "aw.h"
#include "k32.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/resource.h>
#include <unistd.h>

#define ERR_INVALID_HANDLE 6
#define ERR_INVALID_PARAMETER 87
#define ERR_ACCESS_DENIED 5

int aw_process_pid(HANDLE h); /* k32_proc.c */

static DWORD fail(DWORD e)
{
    aw_set_last_error(e);
    return 0;
}

API(kernel32, DWORD, GetProcessId, (HANDLE h))
{
    int pid = aw_process_pid(h);
    if (!pid)
        return fail(ERR_INVALID_HANDLE);
    return (DWORD)pid;
}

static int read_small(const char *path, char *buf, size_t cap)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return 0;
    ssize_t n = read(fd, buf, cap - 1);
    close(fd);
    if (n < 0)
        return 0;
    buf[n] = 0;
    return 1;
}

/* a line of /proc/PID/status: "VmHWM:\t  1234 kB" */
static unsigned long long status_kb(const char *status, const char *name)
{
    size_t len = strlen(name);
    for (const char *p = status; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL)
        if (!strncmp(p, name, len))
            return strtoull(p + len, NULL, 10);
    return 0;
}

/* statm: size resident shared text lib data dt (pages) */
static int statm_pages(pid_t pid, unsigned long long *size, unsigned long long *resident)
{
    char path[64], buf[256];
    snprintf(path, sizeof path, "/proc/%d/statm", (int)pid);
    if (!read_small(path, buf, sizeof buf))
        return 0;
    return sscanf(buf, "%llu %llu", size, resident) == 2;
}

/* minflt and majflt are the 8th and 10th fields after the command name in /proc/PID/stat */
static unsigned long long page_faults(pid_t pid)
{
    char path[64], buf[2048];
    snprintf(path, sizeof path, "/proc/%d/stat", (int)pid);
    if (!read_small(path, buf, sizeof buf))
        return 0;
    char *close_paren = strrchr(buf, ')');
    if (!close_paren)
        return 0;
    char *p = close_paren + 2; /* state */
    while (*p && *p != ' ')
        p++;
    while (*p == ' ')
        p++;
    unsigned long long v, minflt = 0, majflt = 0;
    for (int field = 4; field <= 12 && p && *p; field++) {
        v = strtoull(p, &p, 10);
        if (field == 10)
            minflt = v;
        else if (field == 12)
            majflt = v;
        if (!*p || *p == '\n')
            break;
        p++;
    }
    return minflt + majflt;
}

/* IO_COUNTERS: six 64-bit values */
typedef struct {
    uint64_t ReadOperationCount, WriteOperationCount, OtherOperationCount;
    uint64_t ReadTransferCount, WriteTransferCount, OtherTransferCount;
} IO_COUNTERS_L;

API(kernel32, BOOL, GetProcessIoCounters, (HANDLE h, IO_COUNTERS_L *counters))
{
    int pid = aw_process_pid(h);
    if (!pid)
        return fail(ERR_INVALID_HANDLE), FALSE;
    if (!counters)
        return fail(ERR_INVALID_PARAMETER), FALSE;
    char path[64], buf[1024];
    snprintf(path, sizeof path, "/proc/%d/io", pid);
    memset(counters, 0, sizeof *counters);
    if (!read_small(path, buf, sizeof buf))
        return fail(ERR_ACCESS_DENIED), FALSE;
    for (const char *p = buf; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL) {
        unsigned long long v = strtoull(p + strcspn(p, "0123456789"), NULL, 10);
        if (!strncmp(p, "syscr:", 6))
            counters->ReadOperationCount = v;
        else if (!strncmp(p, "syscw:", 6))
            counters->WriteOperationCount = v;
        else if (!strncmp(p, "rchar:", 6))
            counters->ReadTransferCount = v;
        else if (!strncmp(p, "wchar:", 6))
            counters->WriteTransferCount = v;
    }
    return TRUE;
}

/* PROCESS_MEMORY_COUNTERS, x64: cb, PageFaultCount, then eight SIZE_T values */
#define PMC_SIZE 72
API(kernel32, BOOL, K32GetProcessMemoryInfo, (HANDLE h, void *counters, DWORD cb))
{
    int pid = aw_process_pid(h);
    if (!pid)
        return fail(ERR_INVALID_HANDLE), FALSE;
    if (!counters || cb < PMC_SIZE)
        return fail(122), FALSE; /* ERROR_INSUFFICIENT_BUFFER */
    uint8_t *p = counters;
    memset(p, 0, PMC_SIZE);
    long page = sysconf(_SC_PAGESIZE);
    if (page <= 0)
        page = 4096;
    unsigned long long size = 0, resident = 0;
    statm_pages((pid_t)pid, &size, &resident);
    char path[64], status[8192];
    snprintf(path, sizeof path, "/proc/%d/status", pid);
    read_small(path, status, sizeof status);
    unsigned long long hwm_kb = status_kb(status, "VmHWM:");
    unsigned long long data_kb = status_kb(status, "VmData:");
    *(DWORD *)(p + 0) = PMC_SIZE;
    *(DWORD *)(p + 4) = (DWORD)page_faults((pid_t)pid);
    *(uint64_t *)(p + 8) = (hwm_kb ? hwm_kb * 1024 : resident * (unsigned long long)page); /* PeakWorkingSetSize */
    *(uint64_t *)(p + 16) = resident * (unsigned long long)page;                            /* WorkingSetSize */
    *(uint64_t *)(p + 56) = data_kb * 1024;                                                 /* PagefileUsage */
    *(uint64_t *)(p + 64) = data_kb * 1024;                                                 /* PeakPagefileUsage */
    if (cb >= 80)
        *(uint64_t *)(p + 72) = data_kb * 1024;                                             /* PrivateUsage */
    return TRUE;
}

API(kernel32, BOOL, SetPriorityClass, (HANDLE h, DWORD cls))
{
    int pid = aw_process_pid(h);
    if (!pid)
        return fail(ERR_INVALID_HANDLE), FALSE;
    int nice;
    switch (cls) {
    case 0x00000100: nice = -20; break; /* REALTIME_PRIORITY_CLASS */
    case 0x00000080: nice = -10; break; /* HIGH_PRIORITY_CLASS */
    case 0x00008000: nice = -5; break;  /* ABOVE_NORMAL_PRIORITY_CLASS */
    case 0x00000020: nice = 0; break;   /* NORMAL_PRIORITY_CLASS */
    case 0x00004000: nice = 5; break;   /* BELOW_NORMAL_PRIORITY_CLASS */
    case 0x00000040: nice = 10; break;  /* IDLE_PRIORITY_CLASS */
    default:
        return fail(ERR_INVALID_PARAMETER), FALSE;
    }
    if (setpriority(PRIO_PROCESS, (id_t)pid, nice) != 0)
        return fail(errno == EPERM || errno == EACCES ? ERR_ACCESS_DENIED : aw_errno_to_win(errno)), FALSE;
    aw_set_last_error(0);
    return TRUE;
}
