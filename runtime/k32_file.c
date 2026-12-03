/* kernel32: file handle queries and updates, ANSI wrappers of the wide file APIs, console input,
 * overlapped result lookup and the std-handle table. Handles are H_FILE objects over fds (see file.c);
 * pipes and sockets are H_FILE objects too, so they answer the same calls. */
#include "aw.h"
#include "k32.h"
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <sys/stat.h>
#include <unistd.h>

#define ERR_FILE_NOT_FOUND 2
#define ERR_ACCESS_DENIED 5
#define ERR_INVALID_HANDLE 6
#define ERR_INVALID_PARAMETER 87
#define FILE_TYPE_DISK 1
#define FILE_TYPE_CHAR 2
#define FILE_TYPE_PIPE 3
#define HANDLE_FLAG_INHERIT 0x1

/* kernel32.c and file.c export these; declared here for the wrappers below */
HANDLE WINAPI __aw_kernel32_FindFirstFileExW(const WCHAR *name, DWORD level, void *data, DWORD op, void *filter,
                                             DWORD flags);
BOOL WINAPI __aw_kernel32_FindNextFileW(HANDLE h, void *data);
DWORD WINAPI __aw_kernel32_GetTempPathW(DWORD len, WCHAR *buf);
DWORD WINAPI __aw_kernel32_GetCurrentDirectoryW(DWORD len, WCHAR *buf);

/* WIN32_FIND_DATAA and WIN32_FIND_DATAW share one layout apart from the string element type */
typedef struct {
    DWORD dwFileAttributes;
    FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime;
    DWORD nFileSizeHigh, nFileSizeLow, dwReserved0, dwReserved1;
    WCHAR cFileName[260];
    WCHAR cAlternateFileName[14];
} FIND_DATA_WL;

typedef struct {
    DWORD dwFileAttributes;
    FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime;
    DWORD nFileSizeHigh, nFileSizeLow, dwReserved0, dwReserved1;
    char cFileName[260];
    char cAlternateFileName[14];
} FIND_DATA_AL;

static DWORD fail_err(DWORD e)
{
    aw_set_last_error(e);
    return 0;
}

static DWORD fail_errno(void)
{
    return fail_err(aw_errno_to_win(errno));
}

static int file_fd(HANDLE h)
{
    int fd = aw_handle_fd(h);
    if (fd < 0)
        aw_set_last_error(ERR_INVALID_HANDLE);
    return fd;
}

API(kernel32, BOOL, GetFileSizeEx, (HANDLE h, LONGLONG *size))
{
    int fd = file_fd(h);
    struct stat st;
    if (fd < 0)
        return FALSE;
    if (fstat(fd, &st) != 0) {
        fail_errno();
        return FALSE;
    }
    if (size)
        *size = S_ISREG(st.st_mode) ? (LONGLONG)st.st_size : 0;
    return TRUE;
}

API(kernel32, BOOL, SetFilePointerEx, (HANDLE h, LONGLONG dist, LONGLONG *newpos, DWORD method))
{
    int fd = file_fd(h);
    if (fd < 0)
        return FALSE;
    int whence = method == 0 ? SEEK_SET : method == 1 ? SEEK_CUR : method == 2 ? SEEK_END : -1;
    if (whence < 0) {
        aw_set_last_error(ERR_INVALID_PARAMETER);
        return FALSE;
    }
    off_t r = lseek(fd, (off_t)dist, whence);
    if (r < 0) {
        fail_errno();
        return FALSE;
    }
    if (newpos)
        *newpos = (LONGLONG)r;
    return TRUE;
}

API(kernel32, BOOL, SetEndOfFile, (HANDLE h))
{
    int fd = file_fd(h);
    if (fd < 0)
        return FALSE;
    off_t pos = lseek(fd, 0, SEEK_CUR);
    if (pos < 0 || ftruncate(fd, pos) != 0) {
        fail_errno();
        return FALSE;
    }
    return TRUE;
}

API(kernel32, DWORD, GetFileType, (HANDLE h))
{
    int fd = file_fd(h);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) != 0)
        return 0; /* FILE_TYPE_UNKNOWN */
    if (isatty(fd) || S_ISCHR(st.st_mode))
        return FILE_TYPE_CHAR;
    if (S_ISFIFO(st.st_mode) || S_ISSOCK(st.st_mode))
        return FILE_TYPE_PIPE;
    return FILE_TYPE_DISK;
}

API(kernel32, BOOL, FlushFileBuffers, (HANDLE h))
{
    int fd = file_fd(h);
    if (fd < 0)
        return FALSE;
    /* pipes, sockets and terminals have nothing to flush to the disk */
    if (fsync(fd) != 0 && errno != EINVAL && errno != EROFS)
        return fail_errno(), FALSE;
    return TRUE;
}

API(kernel32, BOOL, SetHandleInformation, (HANDLE h, DWORD mask, DWORD flags))
{
    aw_object *o = aw_handle_object(h);
    if (!o)
        return fail_err(ERR_INVALID_HANDLE), FALSE;
    if (mask & HANDLE_FLAG_INHERIT)
        *aw_obj_inherit(o) = (flags & HANDLE_FLAG_INHERIT) ? 1 : 0;
    return TRUE;
}

/* OVERLAPPED: Internal (NTSTATUS) at +0, InternalHigh (bytes transferred) at +8, hEvent at +24.
 * Reads and writes complete before they return, so their result is always final. Requests that
 * finish later (ReadDirectoryChangesW) leave Internal at STATUS_PENDING until they complete and
 * then signal hEvent. */
#define STATUS_PENDING 0x103u
#define STATUS_CANCELLED 0xC0000120u
#define ERR_IO_INCOMPLETE 996
#define ERR_OPERATION_ABORTED 995
DWORD WINAPI __aw_kernel32_WaitForSingleObject(HANDLE h, DWORD ms);

API(kernel32, BOOL, GetOverlappedResult, (HANDLE h, void *ov, DWORD *transferred, BOOL wait))
{
    if (!ov || !aw_handle_object(h))
        return fail_err(ERR_INVALID_HANDLE), FALSE;
    volatile uint64_t *status = (volatile uint64_t *)((char *)ov + 0);
    if (*status == STATUS_PENDING) {
        if (!wait)
            return fail_err(ERR_IO_INCOMPLETE), FALSE;
        /* the low bit of hEvent only says "no completion port packet" */
        HANDLE ev = (HANDLE)(*(uintptr_t *)((char *)ov + 24) & ~(uintptr_t)1);
        while (*status == STATUS_PENDING) {
            if (ev && aw_handle_object(ev))
                __aw_kernel32_WaitForSingleObject(ev, 50);
            else
                usleep(10000); /* no event to wait on: check every 10 ms */
        }
    }
    uint64_t st = *status;
    if (st) {
        if (transferred)
            *transferred = 0;
        return fail_err(st == STATUS_CANCELLED ? ERR_OPERATION_ABORTED : aw_errno_to_win(EIO)), FALSE;
    }
    if (transferred)
        *transferred = (DWORD)*(uint64_t *)((char *)ov + 8);
    return TRUE;
}

/* ---- std handles ----------------------------------------------------------- */
void aw_set_std_handle(int which, HANDLE h);

API(kernel32, BOOL, SetStdHandle, (DWORD which, HANDLE h))
{
    int idx = which == (DWORD)-10 ? 0 : which == (DWORD)-11 ? 1 : which == (DWORD)-12 ? 2 : -1;
    if (idx < 0)
        return fail_err(ERR_INVALID_PARAMETER), FALSE;
    aw_set_std_handle(idx, h);
    return TRUE;
}

/* ---- console input ----------------------------------------------------------- */
API(kernel32, BOOL, ReadConsoleW, (HANDLE h, WCHAR *buf, DWORD n, DWORD *nread, void *ctl))
{
    (void)ctl;
    if (nread)
        *nread = 0;
    int fd = file_fd(h);
    if (fd < 0)
        return FALSE;
    /* line input: bytes up to and including a newline, decoded from UTF-8 */
    size_t cap = (size_t)n * 4 + 1, got = 0;
    char *tmp = malloc(cap);
    if (!tmp)
        return fail_err(8), FALSE;
    while (got < cap - 1) {
        ssize_t r = read(fd, tmp + got, 1);
        if (r < 0 && errno == EINTR)
            continue;
        if (r < 0) {
            free(tmp);
            return fail_errno(), FALSE;
        }
        if (r == 0)
            break;
        if (tmp[got++] == '\n')
            break;
    }
    int wn = aw_u2w_buf(tmp, (int)got, buf, (int)n);
    free(tmp);
    if (nread)
        *nread = (DWORD)(wn < 0 ? 0 : wn);
    return TRUE;
}

/* ---- deletion ----------------------------------------------------------------- */
API(kernel32, BOOL, DeleteFileA, (const char *name))
{
    if (!name)
        return fail_err(ERR_INVALID_PARAMETER), FALSE;
    char *u = aw_unix_path(name);
    struct stat st;
    if (!u)
        return fail_err(ERR_INVALID_PARAMETER), FALSE;
    if (stat(u, &st) == 0 && S_ISDIR(st.st_mode)) {
        free(u);
        return fail_err(ERR_ACCESS_DENIED), FALSE;
    }
    int r = unlink(u);
    int e = errno;
    free(u);
    if (r != 0)
        return fail_err(aw_errno_to_win(e)), FALSE;
    return TRUE;
}

/* ---- find, ANSI forms over the wide implementation ------------------------ */
static void find_to_a(const FIND_DATA_WL *w, FIND_DATA_AL *a)
{
    memcpy(a, w, offsetof(FIND_DATA_WL, cFileName));
    char *n = aw_w2u(w->cFileName, -1);
    snprintf(a->cFileName, sizeof a->cFileName, "%s", n ? n : "");
    free(n);
    char *alt = aw_w2u(w->cAlternateFileName, -1);
    snprintf(a->cAlternateFileName, sizeof a->cAlternateFileName, "%s", alt ? alt : "");
    free(alt);
}

API(kernel32, HANDLE, FindFirstFileW, (const WCHAR *name, FIND_DATA_WL *data))
{
    return __aw_kernel32_FindFirstFileExW(name, 0, data, 0, NULL, 0);
}

API(kernel32, HANDLE, FindFirstFileA, (const char *name, FIND_DATA_AL *data))
{
    if (!name)
        return fail_err(ERR_INVALID_PARAMETER), INVALID_HANDLE_VALUE;
    WCHAR *w = aw_u2w(name, -1);
    FIND_DATA_WL wd;
    HANDLE h = __aw_kernel32_FindFirstFileExW(w, 0, &wd, 0, NULL, 0);
    free(w);
    if (h != INVALID_HANDLE_VALUE && data)
        find_to_a(&wd, data);
    return h;
}

API(kernel32, HANDLE, FindFirstFileExA, (const char *name, DWORD level, FIND_DATA_AL *data, DWORD op, void *filter,
                                         DWORD flags))
{
    if (!name || !data || level > 1) /* FindExInfoStandard and FindExInfoBasic both fill WIN32_FIND_DATA */
        return fail_err(ERR_INVALID_PARAMETER), INVALID_HANDLE_VALUE;
    WCHAR *w = aw_u2w(name, -1);
    FIND_DATA_WL wd;
    HANDLE h = __aw_kernel32_FindFirstFileExW(w, level, &wd, op, filter, flags);
    free(w);
    if (h != INVALID_HANDLE_VALUE)
        find_to_a(&wd, data);
    return h;
}

API(kernel32, BOOL, FindNextFileA, (HANDLE h, FIND_DATA_AL *data))
{
    FIND_DATA_WL wd;
    if (!__aw_kernel32_FindNextFileW(h, &wd))
        return FALSE;
    if (data)
        find_to_a(&wd, data);
    return TRUE;
}

/* ---- Windows directory-relative names --------------------------------------- */
/* Returns the length needed for `s` (with the terminating NUL) or copies it when it fits. */
static DWORD copy_ansi(const char *s, DWORD len, char *buf)
{
    DWORD need = (DWORD)strlen(s) + 1;
    if (len < need)
        return need;
    memcpy(buf, s, need);
    return need - 1;
}

API(kernel32, UINT, GetSystemDirectoryA, (char *buf, UINT len))
{
    return copy_ansi("C:\\Windows\\System32", len, buf);
}

API(kernel32, UINT, GetSystemDirectoryW, (WCHAR *buf, UINT len))
{
    static const char sys[] = "C:\\Windows\\System32";
    UINT need = (UINT)sizeof sys; /* with the terminating NUL */
    if (!buf || len < need)
        return need;
    for (UINT i = 0; i < need; i++)
        buf[i] = (WCHAR)(unsigned char)sys[i];
    return need - 1;
}

BOOL WINAPI __aw_kernel32_GetComputerNameExW(DWORD type, WCHAR *buf, DWORD *size);

API(kernel32, BOOL, GetComputerNameExA, (DWORD type, char *buf, DWORD *size))
{
    WCHAR w[512];
    DWORD wn = 512;
    if (!size)
        return fail_err(ERR_INVALID_PARAMETER), FALSE;
    if (!__aw_kernel32_GetComputerNameExW(type, w, &wn))
        return FALSE;
    char *u = aw_w2u(w, -1);
    if (!u)
        return fail_err(8), FALSE;
    DWORD n = (DWORD)strlen(u);
    BOOL ok = TRUE;
    if (!buf || *size <= n) {
        *size = n + 1;
        aw_set_last_error(234); /* ERROR_MORE_DATA */
        ok = FALSE;
    } else {
        memcpy(buf, u, n + 1);
        *size = n;
    }
    free(u);
    return ok;
}

API(kernel32, UINT, GetWindowsDirectoryA, (char *buf, UINT len))
{
    return copy_ansi("C:\\Windows", len, buf);
}

API(kernel32, DWORD, GetCurrentDirectoryA, (DWORD len, char *buf))
{
    WCHAR wbuf[4096];
    DWORD n = __aw_kernel32_GetCurrentDirectoryW(4096, wbuf);
    if (!n)
        return 0;
    char *u = aw_w2u(wbuf, -1);
    DWORD r = copy_ansi(u ? u : "", len, buf);
    free(u);
    return r;
}

API(kernel32, DWORD, GetTempPathA, (DWORD len, char *buf))
{
    WCHAR wbuf[4096];
    DWORD n = __aw_kernel32_GetTempPathW(4096, wbuf);
    if (!n)
        return 0;
    char *u = aw_w2u(wbuf, -1);
    DWORD r = copy_ansi(u ? u : "", len, buf);
    free(u);
    return r;
}

/* ---- windows directory (wide) and temporary names --------------------------------------- */
API(kernel32, UINT, GetWindowsDirectoryW, (WCHAR *buf, UINT len))
{
    static const char dir[] = "C:\\Windows";
    UINT need = (UINT)sizeof dir; /* with the terminating NUL */
    if (!buf || len < need)
        return need;
    for (UINT i = 0; i < need; i++)
        buf[i] = (WCHAR)(unsigned char)dir[i];
    return need - 1;
}

/* GetTempFileNameW: "tmp" + a 4-digit hex number + ".tmp" in the given directory (or the
 * temporary directory).  The file is created, and an explicit `unique` value that is taken fails
 * as on Windows. */
API(kernel32, UINT, GetTempFileNameW, (const WCHAR *path, const WCHAR *prefix, UINT unique, WCHAR *out))
{
    WCHAR dir[MAX_PATH];
    if (!out || !prefix) {
        aw_set_last_error(ERR_INVALID_PARAMETER);
        return 0;
    }
    if (path && *path) {
        if (aw_wcslen(path) >= MAX_PATH - 14) {
            aw_set_last_error(123 /* ERROR_INVALID_NAME */);
            return 0;
        }
        memcpy(dir, path, (aw_wcslen(path) + 1) * sizeof(WCHAR));
    } else if (!__aw_kernel32_GetTempPathW(MAX_PATH, dir)) {
        return 0;
    }
    size_t dl = aw_wcslen(dir);
    int need_sep = dl && dir[dl - 1] != '\\' && dir[dl - 1] != '/';
    char pfx[4] = {'t', 'm', 'p', 0};
    for (int i = 0; i < 3 && prefix[i]; i++)
        pfx[i] = (char)(prefix[i] < 128 ? prefix[i] : 'x');
    for (UINT attempt = 0; attempt < 0x10000; attempt++) {
        UINT n = unique ? unique : (UINT)((aw_tick_ms() + attempt) & 0xFFFF);
        WCHAR cand[MAX_PATH];
        int pos = 0;
        for (size_t i = 0; i < dl && pos < MAX_PATH - 1; i++)
            cand[pos++] = dir[i];
        if (need_sep)
            cand[pos++] = '\\';
        for (int i = 0; i < 3 && pos < MAX_PATH - 1; i++)
            cand[pos++] = (WCHAR)(unsigned char)pfx[i];
        for (int i = 12; i >= 0 && pos < MAX_PATH - 1; i -= 4)
            cand[pos++] = (WCHAR)((n >> i) & 0xF) < 10 ? (WCHAR)('0' + ((n >> i) & 0xF))
                                                       : (WCHAR)('A' + ((n >> i) & 0xF) - 10);
        cand[pos++] = '.';
        cand[pos++] = 't';
        cand[pos++] = 'm';
        cand[pos++] = 'p';
        cand[pos] = 0;
        char *upath = aw_unix_pathW(cand);
        if (!upath)
            continue;
        int fd = open(upath, O_CREAT | O_EXCL | O_WRONLY, 0600);
        free(upath);
        if (fd >= 0) {
            close(fd);
            memcpy(out, cand, (size_t)(pos + 1) * sizeof(WCHAR));
            return n;
        }
        if (errno != EEXIST) {
            aw_set_last_error(aw_errno_to_win(errno));
            return 0;
        }
        if (unique)
            break; /* an explicitly requested name must fail when it is taken */
    }
    aw_set_last_error(183 /* ERROR_ALREADY_EXISTS */);
    return 0;
}

/* ReplaceFileW: the replacement takes the place of the replaced file; with a backup name the old
 * file is renamed to it first, and if the replacement cannot be moved the original is restored. */
API(kernel32, BOOL, ReplaceFileW,
    (const WCHAR *replaced, const WCHAR *replacement, const WCHAR *backup, DWORD flags, void *exclude,
     void *reserved))
{
    (void)flags;
    (void)exclude;
    (void)reserved;
    if (!replaced || !replacement) {
        aw_set_last_error(ERR_INVALID_PARAMETER);
        return FALSE;
    }
    char *from = aw_unix_pathW(replaced), *to = aw_unix_pathW(replacement);
    char *bak = backup ? aw_unix_pathW(backup) : NULL;
    BOOL ok = FALSE;
    if (!from || !to) {
        aw_set_last_error(8);
        goto out;
    }
    if (bak && rename(from, bak) != 0 && errno != ENOENT) {
        aw_set_last_error(aw_errno_to_win(errno));
        goto out;
    }
    if (rename(to, from) != 0) {
        int e = errno;
        if (bak)
            rename(bak, from); /* the replace did not happen: put the original back */
        aw_set_last_error(aw_errno_to_win(e));
        goto out;
    }
    ok = TRUE;
out:
    free(from);
    free(to);
    free(bak);
    return ok;
}
