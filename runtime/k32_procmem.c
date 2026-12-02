/* kernel32: reading and probing memory. ReadProcessMemory, VirtualQueryEx and the IsBad*Ptr
 * family. Nothing here touches the memory it is asked about directly: reads go through
 * process_vm_readv (which fails with EFAULT instead of raising SIGSEGV) and permission checks
 * read the kernel's own mapping table, /proc/self/maps, so no fault handler is involved. */
#define _GNU_SOURCE
#include "aw.h"
#include "k32.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <unistd.h>

#define ERR_ACCESS_DENIED 5
#define ERR_INVALID_HANDLE 6
#define ERR_INVALID_PARAMETER 87
#define ERR_PARTIAL_COPY 299

int aw_process_pid(HANDLE h); /* k32_proc.c */
SIZE_T WINAPI __aw_kernel32_VirtualQuery(const void *addr, void *buf, SIZE_T len);

static DWORD fail(DWORD e)
{
    aw_set_last_error(e);
    return 0;
}

/* Copy up to n bytes from address `from` of process pid; returns the count copied (a short count
 * when an unmapped page is reached) or -1 with errno set when not even the first byte could be
 * read. process_vm_readv is used first; where the kernel or a sandbox refuses it, /proc/PID/mem. */
static ssize_t remote_read(pid_t pid, uintptr_t from, void *buf, size_t n)
{
    size_t got = 0;
    while (got < n) {
        struct iovec l = {(char *)buf + got, n - got}, r = {(void *)(from + got), n - got};
        ssize_t k = process_vm_readv(pid, &l, 1, &r, 1, 0);
        if (k < 0) {
            if (errno == EINTR)
                continue;
            if (errno == ENOSYS || errno == EPERM) {
                char path[64];
                snprintf(path, sizeof path, "/proc/%d/mem", (int)pid);
                int fd = open(path, O_RDONLY | O_CLOEXEC);
                if (fd >= 0) {
                    k = pread(fd, (char *)buf + got, n - got, (off_t)(from + got));
                    int e = errno;
                    close(fd);
                    errno = e;
                }
            }
            if (k < 0) {
                if (got)
                    break; /* partial: the caller sees the short count */
                return -1;
            }
        }
        if (k == 0)
            break;
        got += (size_t)k;
    }
    return (ssize_t)got;
}

API(kernel32, BOOL, ReadProcessMemory, (HANDLE h, const void *base, void *buf, SIZE_T size, SIZE_T *nread))
{
    int pid = aw_process_pid(h);
    if (nread)
        *nread = 0;
    if (!pid)
        return fail(aw_handle_object(h) || h == (HANDLE)-2 ? ERR_ACCESS_DENIED : ERR_INVALID_HANDLE), FALSE;
    if (!size)
        return TRUE;
    if (!buf)
        return fail(ERR_INVALID_PARAMETER), FALSE;
    ssize_t k = remote_read((pid_t)pid, (uintptr_t)base, buf, size);
    if (k < 0) {
        int e = errno;
        return fail(e == EFAULT || e == EIO ? ERR_PARTIAL_COPY : e == EPERM || e == EACCES ? ERR_ACCESS_DENIED :
                    aw_errno_to_win(e)), FALSE;
    }
    if (nread)
        *nread = (SIZE_T)k;
    if ((size_t)k < size)
        return fail(ERR_PARTIAL_COPY), FALSE;
    return TRUE;
}

/* The current process is answered with VirtualQuery. Another process's address space would have
 * to be read from /proc/PID/maps; that is not done, and the query fails cleanly. */
API(kernel32, SIZE_T, VirtualQueryEx, (HANDLE h, const void *addr, void *buf, SIZE_T len))
{
    int pid = aw_process_pid(h);
    if (!pid)
        return fail(ERR_INVALID_HANDLE);
    if (pid != (int)getpid())
        return fail(ERR_ACCESS_DENIED);
    return __aw_kernel32_VirtualQuery(addr, buf, len);
}

/* ---- IsBad*Ptr ------------------------------------------------------------------------- */
/* Does [lo, hi) lie wholly in mappings with the wanted permissions? Reads /proc/self/maps (sorted
 * by address) with plain read(2), so it neither allocates stdio buffers nor takes locks. */
static int range_has_perm(uintptr_t lo, uintptr_t hi, int want_r, int want_w, int want_x)
{
    int fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return 1; /* cannot tell: do not report a pointer bad on a guess */
    char buf[8192];
    char line[512];
    size_t ll = 0;
    uintptr_t cur = lo;
    int ok = 1, done = 0;
    ssize_t k;
    while (!done && (k = read(fd, buf, sizeof buf)) > 0) {
        for (ssize_t i = 0; i < k && !done; i++) {
            if (buf[i] != '\n') {
                if (ll < sizeof line - 1)
                    line[ll++] = buf[i];
                continue;
            }
            line[ll] = 0;
            ll = 0;
            unsigned long s, e;
            char perm[8] = {0};
            if (sscanf(line, "%lx-%lx %7s", &s, &e, perm) != 3 || e <= cur)
                continue;
            if (s > cur) { /* a hole before the next mapping */
                ok = 0;
                done = 1;
            } else if ((want_r && perm[0] != 'r') || (want_w && perm[1] != 'w') || (want_x && perm[2] != 'x')) {
                ok = 0;
                done = 1;
            } else {
                cur = e;
                if (cur >= hi)
                    done = 1;
            }
        }
    }
    close(fd);
    return ok && cur >= hi;
}

/* Readable? One byte per page through process_vm_readv for short ranges (a system call each),
 * the maps table for long ones. Execute-only pages are not readable, as on Linux generally. */
static int readable(uintptr_t p, size_t n)
{
    uintptr_t pg = (uintptr_t)sysconf(_SC_PAGESIZE);
    uintptr_t end = p + n;
    if (end < p)
        return 0;
    if (n / pg > 16)
        return range_has_perm(p, end, 1, 0, 0);
    for (uintptr_t a = p; a < end; a = (a & ~(pg - 1)) + pg) {
        char c;
        struct iovec l = {&c, 1}, r = {(void *)a, 1};
        if (process_vm_readv(getpid(), &l, 1, &r, 1, 0) != 1) {
            if (errno == ENOSYS || errno == EPERM)
                return range_has_perm(p, end, 1, 0, 0);
            return 0;
        }
    }
    return 1;
}

/* TRUE when the pointer is bad. A zero length is never bad. */
API(kernel32, BOOL, IsBadReadPtr, (const void *p, UINT_PTR n))
{
    if (!n)
        return FALSE;
    if (!p)
        return TRUE;
    return !readable((uintptr_t)p, n);
}

API(kernel32, BOOL, IsBadWritePtr, (void *p, UINT_PTR n))
{
    if (!n)
        return FALSE;
    if (!p || (uintptr_t)p + n < (uintptr_t)p)
        return TRUE;
    return !range_has_perm((uintptr_t)p, (uintptr_t)p + n, 1, 1, 0);
}

/* Windows tests that the first byte of the code can be read; here an executable page counts too. */
API(kernel32, BOOL, IsBadCodePtr, (const void *p))
{
    if (!p)
        return TRUE;
    uintptr_t a = (uintptr_t)p;
    return !(readable(a, 1) || range_has_perm(a, a + 1, 0, 0, 1));
}
