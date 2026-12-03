/* Probe for thread and process priorities: SetThreadPriority / GetThreadPriority (levels, a thread
 * that has not started yet, background mode), SetPriorityClass / GetPriorityClass (classes,
 * background mode, REALTIME without the right to reach nice -20), new threads and child processes
 * starting at their own priority instead of their creator's, and the primary-thread handle of a
 * child process. Levels and classes become nice values (runtime/sync.c "priorities"); the expected
 * values are computed from the nice this probe starts with and the lowest nice it may set
 * (CAP_SYS_NICE, else RLIMIT_NICE), so the probe holds under any limits.
 * Usage: k32_thread_priority_probe <path of this program>   (it starts itself as a child process)
 * Prints "name=ok|FAIL" per check; ends with failures=N. */
#include <windows.h>
#include <stdio.h>
#include <string.h>

#ifndef THREAD_MODE_BACKGROUND_BEGIN
#define THREAD_MODE_BACKGROUND_BEGIN 0x00010000
#define THREAD_MODE_BACKGROUND_END 0x00020000
#endif
#ifndef PROCESS_MODE_BACKGROUND_BEGIN
#define PROCESS_MODE_BACKGROUND_BEGIN 0x00100000
#define PROCESS_MODE_BACKGROUND_END 0x00200000
#endif
#ifndef ERROR_THREAD_MODE_ALREADY_BACKGROUND
#define ERROR_THREAD_MODE_ALREADY_BACKGROUND 400
#define ERROR_THREAD_MODE_NOT_BACKGROUND 401
#define ERROR_PROCESS_MODE_ALREADY_BACKGROUND 402
#define ERROR_PROCESS_MODE_NOT_BACKGROUND 403
#endif

static int fails;
static int home;  /* the nice this process started with */
static int floor_; /* the lowest nice it may set */

static void check(const char *what, int ok)
{
    printf("%s=%s\n", what, ok ? "ok" : "FAIL");
    if (!ok)
        fails++;
}
static void checkn(const char *what, int got, int want)
{
    if (got == want)
        printf("%s=ok\n", what);
    else {
        printf("%s=FAIL (got %d, want %d)\n", what, got, want);
        fails++;
    }
}

static int dec(const char *p, const char **end)
{
    int neg = *p == '-', v = 0;
    if (neg)
        p++;
    while (*p >= '0' && *p <= '9')
        v = v * 10 + (*p++ - '0');
    if (end)
        *end = p;
    return neg ? -v : v;
}

/* the nice of thread tid of this process (field 19 of its stat; the name, field 2, may hold spaces) */
static int nice_of(DWORD tid)
{
    char path[64], buf[1024];
    snprintf(path, sizeof path, "/proc/self/task/%lu/stat", (unsigned long)tid);
    FILE *f = fopen(path, "r");
    if (!f)
        return 999;
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    const char *p = strrchr(buf, ')');
    if (!p)
        return 999;
    int field = 2;
    for (; *p; p++)
        if (*p == ' ' && ++field == 19)
            return dec(p + 1, NULL);
    return 999;
}

/* CAP_SYS_NICE (bit 23 of CapEff) allows any nice; else 20 - RLIMIT_NICE */
static int read_floor(void)
{
    char line[256];
    FILE *f = fopen("/proc/self/status", "r");
    if (f) {
        int cap = 0;
        while (fgets(line, sizeof line, f))
            if (!strncmp(line, "CapEff:", 7)) {
                const char *p = line + 7;
                while (*p == ' ' || *p == '\t')
                    p++;
                size_t len = strcspn(p, "\r\n");
                if (len > 5) { /* bit 23 is in the sixth hex digit from the right */
                    char c = p[len - 6];
                    int d = c >= 'a' ? c - 'a' + 10 : c >= 'A' ? c - 'A' + 10 : c - '0';
                    cap = (d >> 3) & 1;
                }
            }
        fclose(f);
        if (cap)
            return -20;
    }
    int fl = 20;
    f = fopen("/proc/self/limits", "r");
    if (f) {
        while (fgets(line, sizeof line, f))
            if (!strncmp(line, "Max nice priority", 17)) {
                const char *p = line + 17;
                while (*p == ' ')
                    p++;
                if (!strncmp(p, "unlimited", 9))
                    fl = -20;
                else {
                    int r = dec(p, NULL);
                    fl = r >= 40 ? -20 : 20 - r;
                }
            }
        fclose(f);
    }
    return fl;
}

/* the runtime's rule (aw_nice_allowed): clamp to [floor, 19], or nothing moves when even the nice
 * the threads started at (h) is below the floor */
static int allowed_from(int want, int h)
{
    if (floor_ > h)
        return h;
    if (want < floor_)
        want = floor_;
    if (want < -20)
        want = -20;
    if (want > 19)
        want = 19;
    return want;
}
static int allowed(int want) { return allowed_from(want, home); }

static DWORD class_of_nice(int n)
{
    if (n <= -15)
        return REALTIME_PRIORITY_CLASS;
    if (n <= -8)
        return HIGH_PRIORITY_CLASS;
    if (n < 0)
        return ABOVE_NORMAL_PRIORITY_CLASS;
    if (n == 0)
        return NORMAL_PRIORITY_CLASS;
    if (n < 10)
        return BELOW_NORMAL_PRIORITY_CLASS;
    return IDLE_PRIORITY_CLASS;
}

static volatile LONG seen_nice = 999;
static DWORD WINAPI report(void *arg)
{
    (void)arg;
    seen_nice = nice_of(GetCurrentThreadId());
    return 0;
}

static HANDLE stop;
static DWORD WINAPI waiter(void *arg)
{
    (void)arg;
    WaitForSingleObject(stop, 10000);
    return 0;
}

/* starts this program as a child that reports its main thread's nice (exit code - 100) after a
 * second; set_class / level (if not 99) go through its process and primary-thread handles */
static int run_child(const char *self, DWORD flags, DWORD set_class, int level, DWORD *cls_before,
                     DWORD *cls_after, int *level_after)
{
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    char cmd[] = "k32_thread_priority_probe child";
    if (!CreateProcessA(self, cmd, NULL, NULL, FALSE, flags, NULL, NULL, &si, &pi))
        return 999;
    *cls_before = GetPriorityClass(pi.hProcess);
    if (set_class)
        SetPriorityClass(pi.hProcess, set_class);
    *cls_after = GetPriorityClass(pi.hProcess);
    if (level != 99)
        SetThreadPriority(pi.hThread, level);
    *level_after = GetThreadPriority(pi.hThread);
    DWORD code = 1099;
    if (WaitForSingleObject(pi.hProcess, 10000) != WAIT_OBJECT_0 || !GetExitCodeProcess(pi.hProcess, &code))
        code = 1099;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)code - 100;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc > 1 && !strcmp(argv[1], "child")) {
        Sleep(1000);
        return nice_of(GetCurrentThreadId()) + 100;
    }
    if (argc < 2) {
        printf("usage: k32_thread_priority_probe <path of this program>\n");
        return 2;
    }
    const char *self = argv[1];
    DWORD me = GetCurrentThreadId();
    HANDLE cur = GetCurrentThread(), proc = GetCurrentProcess();
    home = nice_of(me);
    floor_ = read_floor();
    printf("start nice %d, lowest nice %d\n", home, floor_);

    /* levels of the current thread; the class does not follow a thread's level */
    checkn("level_default", GetThreadPriority(cur), THREAD_PRIORITY_NORMAL);
    DWORD cls0 = class_of_nice(home);
    checkn("class_default", (int)GetPriorityClass(proc), (int)cls0);
    check("set_highest", SetThreadPriority(cur, THREAD_PRIORITY_HIGHEST));
    checkn("get_highest", GetThreadPriority(cur), THREAD_PRIORITY_HIGHEST);
    checkn("nice_highest", nice_of(me), allowed(home - 2));
    checkn("class_ignores_level", (int)GetPriorityClass(proc), (int)cls0);
    check("set_time_critical", SetThreadPriority(cur, THREAD_PRIORITY_TIME_CRITICAL));
    checkn("nice_time_critical", nice_of(me), allowed(home - 11));

    /* a new thread starts at NORMAL, not at its creator's level */
    HANDLE t = CreateThread(NULL, 0, report, NULL, 0, NULL);
    WaitForSingleObject(t, 5000);
    checkn("new_thread_nice", seen_nice, allowed(home));
    checkn("new_thread_level", GetThreadPriority(t), THREAD_PRIORITY_NORMAL);
    CloseHandle(t);

    /* a level set before the thread runs */
    seen_nice = 999;
    t = CreateThread(NULL, 0, report, NULL, CREATE_SUSPENDED, NULL);
    check("set_suspended", SetThreadPriority(t, THREAD_PRIORITY_ABOVE_NORMAL));
    ResumeThread(t);
    WaitForSingleObject(t, 5000);
    checkn("nice_suspended", seen_nice, allowed(home - 1));
    CloseHandle(t);

    /* another thread, down and back up */
    stop = CreateEventA(NULL, TRUE, FALSE, NULL);
    DWORD wt = 0;
    HANDLE w = CreateThread(NULL, 0, waiter, NULL, 0, &wt);
    check("set_other_lowest", SetThreadPriority(w, THREAD_PRIORITY_LOWEST));
    checkn("nice_other_lowest", nice_of(wt), allowed(home + 2));
    check("set_other_normal", SetThreadPriority(w, THREAD_PRIORITY_NORMAL));
    checkn("nice_other_normal", nice_of(wt), allowed(home));
    check("set_other_idle", SetThreadPriority(w, THREAD_PRIORITY_IDLE));
    checkn("nice_other_idle", nice_of(wt), allowed(home + 15));
    check("set_other_lowest_again", SetThreadPriority(w, THREAD_PRIORITY_LOWEST));
    checkn("get_other", GetThreadPriority(w), THREAD_PRIORITY_LOWEST);

    /* errors */
    SetLastError(0);
    check("get_bad_handle", GetThreadPriority((HANDLE)0x7ff0) == THREAD_PRIORITY_ERROR_RETURN &&
                                GetLastError() == ERROR_INVALID_HANDLE);
    SetLastError(0);
    check("set_bad_handle", !SetThreadPriority((HANDLE)0x7ff0, 0) && GetLastError() == ERROR_INVALID_HANDLE);
    SetLastError(0);
    check("set_level_16", !SetThreadPriority(cur, 16) && GetLastError() == ERROR_INVALID_PARAMETER);
    SetLastError(0);
    check("set_level_-16", !SetThreadPriority(cur, -16) && GetLastError() == ERROR_INVALID_PARAMETER);

    /* thread background mode: entered and left by the thread itself, once */
    check("set_normal", SetThreadPriority(cur, THREAD_PRIORITY_NORMAL));
    check("bg_begin", SetThreadPriority(cur, THREAD_MODE_BACKGROUND_BEGIN));
    checkn("nice_bg", nice_of(me), allowed(home + 15));
    checkn("bg_keeps_level", GetThreadPriority(cur), THREAD_PRIORITY_NORMAL);
    SetLastError(0);
    check("bg_begin_twice", !SetThreadPriority(cur, THREAD_MODE_BACKGROUND_BEGIN) &&
                                GetLastError() == ERROR_THREAD_MODE_ALREADY_BACKGROUND);
    check("bg_end", SetThreadPriority(cur, THREAD_MODE_BACKGROUND_END));
    checkn("nice_bg_end", nice_of(me), allowed(home));
    SetLastError(0);
    check("bg_end_twice", !SetThreadPriority(cur, THREAD_MODE_BACKGROUND_END) &&
                              GetLastError() == ERROR_THREAD_MODE_NOT_BACKGROUND);
    SetLastError(0);
    check("bg_other_thread", !SetThreadPriority(w, THREAD_MODE_BACKGROUND_BEGIN) &&
                                 GetLastError() == ERROR_INVALID_PARAMETER);

    /* classes: every thread moves with the class and keeps its level */
    check("class_below", SetPriorityClass(proc, BELOW_NORMAL_PRIORITY_CLASS));
    checkn("class_below_get", (int)GetPriorityClass(proc), BELOW_NORMAL_PRIORITY_CLASS);
    checkn("class_below_main", nice_of(me), allowed(5));
    checkn("class_below_other", nice_of(wt), allowed(5 + 2));
    checkn("class_keeps_level", GetThreadPriority(w), THREAD_PRIORITY_LOWEST);
    check("class_normal", SetPriorityClass(proc, NORMAL_PRIORITY_CLASS));
    checkn("class_normal_get", (int)GetPriorityClass(proc), NORMAL_PRIORITY_CLASS);
    checkn("class_normal_main", nice_of(me), allowed(0));
    checkn("class_normal_other", nice_of(wt), allowed(2));
    check("class_realtime", SetPriorityClass(proc, REALTIME_PRIORITY_CLASS));
    checkn("class_realtime_get", (int)GetPriorityClass(proc),
           floor_ == -20 ? REALTIME_PRIORITY_CLASS : HIGH_PRIORITY_CLASS); /* HIGH without the right */
    checkn("class_realtime_main", nice_of(me), allowed(floor_ == -20 ? -20 : -10));
    check("class_normal_again", SetPriorityClass(proc, NORMAL_PRIORITY_CLASS));
    SetLastError(0);
    check("class_bad", !SetPriorityClass(proc, 0x12345) && GetLastError() == ERROR_INVALID_PARAMETER);

    /* process background mode: at least the IDLE class, the class itself unchanged */
    check("pbg_begin", SetPriorityClass(proc, PROCESS_MODE_BACKGROUND_BEGIN));
    checkn("pbg_main", nice_of(me), allowed(10));
    checkn("pbg_other", nice_of(wt), allowed(10 + 2));
    checkn("pbg_keeps_class", (int)GetPriorityClass(proc), NORMAL_PRIORITY_CLASS);
    SetLastError(0);
    check("pbg_begin_twice", !SetPriorityClass(proc, PROCESS_MODE_BACKGROUND_BEGIN) &&
                                 GetLastError() == ERROR_PROCESS_MODE_ALREADY_BACKGROUND);
    check("pbg_end", SetPriorityClass(proc, PROCESS_MODE_BACKGROUND_END));
    checkn("pbg_end_main", nice_of(me), allowed(0));
    SetLastError(0);
    check("pbg_end_twice", !SetPriorityClass(proc, PROCESS_MODE_BACKGROUND_END) &&
                               GetLastError() == ERROR_PROCESS_MODE_NOT_BACKGROUND);
    SetEvent(stop);
    WaitForSingleObject(w, 5000);
    CloseHandle(w);

    /* child processes, created from a TIME_CRITICAL thread: they start at their class's nice. With
     * no class flag a child of a NORMAL process is NORMAL; its class and its primary thread's level
     * can be set through the handles CreateProcess returns. */
    check("set_time_critical_again", SetThreadPriority(cur, THREAD_PRIORITY_TIME_CRITICAL));
    DWORD before = 0, after = 0;
    int level = 0, start = allowed(0);
    int n = run_child(self, 0, BELOW_NORMAL_PRIORITY_CLASS, THREAD_PRIORITY_HIGHEST, &before, &after, &level);
    checkn("child_class", (int)before, NORMAL_PRIORITY_CLASS);
    checkn("child_class_set", (int)after, BELOW_NORMAL_PRIORITY_CLASS);
    checkn("child_level", level, THREAD_PRIORITY_HIGHEST);
    checkn("child_nice", n, allowed_from(5 - 2, start));
    n = run_child(self, IDLE_PRIORITY_CLASS, 0, 99, &before, &after, &level);
    checkn("child_idle_class", (int)before, IDLE_PRIORITY_CLASS);
    checkn("child_idle_level", level, THREAD_PRIORITY_NORMAL);
    checkn("child_idle_nice", n, allowed(10));
    SetThreadPriority(cur, THREAD_PRIORITY_NORMAL);

    printf("failures=%d\n", fails);
    return fails ? 1 : 0;
}
