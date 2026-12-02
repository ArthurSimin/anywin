/* Probe for timer queues, registered waits, thread lookup and a set of small kernel32 services:
 * CreateTimerQueue/CreateTimerQueueTimer/ChangeTimerQueueTimer/DeleteTimerQueueTimer/
 * DeleteTimerQueueEx, RegisterWaitForSingleObject/UnregisterWait(Ex), OpenThread,
 * SetThreadIdealProcessor, Get/SetThreadPriorityBoost, FreeLibraryAndExitThread, GetPriorityClass,
 * ReadProcessMemory, VirtualQueryEx, IsBadReadPtr/IsBadWritePtr/IsBadCodePtr, HeapSetInformation,
 * SetHandleCount, CallNamedPipeA, LCMapStringA, GetStringTypeA and __chkstk.
 * Built without a CRT (-nostdlib -e entry). Prints "name=ok|FAIL" per check; ends with failures=N.
 * Every wait is bounded; the timings are a few milliseconds. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

void *memset(void *d, int c, size_t n) { unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { unsigned char *p = d; const unsigned char *q = s; while (n--) *p++ = *q++; return d; }
int memcmp(const void *a, const void *b, size_t n) { const unsigned char *p = a, *q = b; for (; n; n--, p++, q++) if (*p != *q) return *p - *q; return 0; }

static HANDLE out;
static int fails;

static DWORD slen(const char *s) { DWORD n = 0; while (s[n]) n++; return n; }
static void put(const char *s) { DWORD w; WriteFile(out, s, slen(s), &w, NULL); }
static void putu(unsigned long long v)
{
    char b[24]; int i = 23; b[i] = 0;
    do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v);
    put(b + i);
}
static void check(const char *what, int ok)
{
    put(what);
    if (ok) put("=ok\n");
    else { put("=FAIL\n"); fails++; }
}
static void checkv(const char *what, int ok, unsigned long long got)
{
    put(what);
    if (ok) put("=ok\n");
    else { put("=FAIL (got "); putu(got); put(")\n"); fails++; }
}

/* ---- helpers ---- */
struct ctx {
    volatile LONG n;
    volatile LONG fired;  /* TimerOrWaitFired of the last callback */
    HANDLE started;       /* auto-reset: set on every callback, may be NULL */
    HANDLE gate;          /* manual-reset: the callback blocks on it when non-NULL */
};

static VOID CALLBACK cb(PVOID p, BOOLEAN fired)
{
    struct ctx *c = p;
    c->fired = fired;
    InterlockedIncrement(&c->n);
    if (c->started)
        SetEvent(c->started);
    if (c->gate)
        WaitForSingleObject(c->gate, 5000);
}

/* wait (bounded) until the counter reaches n */
static int reach(volatile LONG *v, LONG n)
{
    for (int i = 0; i < 5000; i++) {
        if (*v >= n)
            return 1;
        Sleep(1);
    }
    return 0;
}

static HANDLE mkev(BOOL manual) { return CreateEventW(NULL, manual, FALSE, NULL); }

/* ---- timer queues ---- */
static void test_timer_queue(void)
{
    struct ctx c = {0};
    HANDLE q = CreateTimerQueue(), t = NULL;
    check("tq_create", q != NULL);

    /* one-shot: fires once, with TimerOrWaitFired TRUE */
    c.started = mkev(FALSE);
    check("tq_oneshot_create", CreateTimerQueueTimer(&t, q, cb, &c, 5, 0, 0) && t);
    check("tq_oneshot_fires", WaitForSingleObject(c.started, 5000) == WAIT_OBJECT_0 && c.fired == 1);
    Sleep(40);
    checkv("tq_oneshot_once", c.n == 1, c.n);
    check("tq_oneshot_delete_blocking", DeleteTimerQueueTimer(q, t, INVALID_HANDLE_VALUE));

    /* periodic, then a blocking delete: no callback runs or starts afterwards */
    memset(&c, 0, sizeof c);
    check("tq_periodic_create", CreateTimerQueueTimer(&t, q, cb, &c, 2, 3, 0));
    check("tq_periodic_runs", reach(&c.n, 4));
    check("tq_periodic_delete_blocking", DeleteTimerQueueTimer(q, t, INVALID_HANDLE_VALUE));
    LONG snap = c.n;
    Sleep(30);
    checkv("tq_periodic_stopped", c.n == snap, c.n);

    /* WT_EXECUTEONLYONCE overrides the period */
    memset(&c, 0, sizeof c);
    CreateTimerQueueTimer(&t, q, cb, &c, 2, 2, WT_EXECUTEONLYONCE);
    reach(&c.n, 1);
    Sleep(30);
    checkv("tq_onlyonce", c.n == 1, c.n);
    DeleteTimerQueueTimer(q, t, INVALID_HANDLE_VALUE);

    /* a timer created with a far due time fires after ChangeTimerQueueTimer */
    memset(&c, 0, sizeof c);
    CreateTimerQueueTimer(&t, q, cb, &c, 100000, 0, 0);
    Sleep(20);
    checkv("tq_not_fired_yet", c.n == 0, c.n);
    check("tq_change", ChangeTimerQueueTimer(q, t, 2, 3));
    check("tq_change_fires_periodic", reach(&c.n, 3));
    check("tq_change_to_idle", ChangeTimerQueueTimer(q, t, INFINITE, 0));
    Sleep(15); /* a callback queued before the change may still land */
    snap = c.n;
    Sleep(30);
    checkv("tq_change_to_idle_stops", c.n == snap, c.n);
    /* a one-shot that already fired can be re-armed */
    memset(&c, 0, sizeof c);
    ChangeTimerQueueTimer(q, t, 2, 0);
    check("tq_rearm_oneshot", reach(&c.n, 1));
    DeleteTimerQueueTimer(q, t, INVALID_HANDLE_VALUE);

    /* delete while the callback is running: FALSE + ERROR_IO_PENDING, the event follows the callback */
    struct ctx g = {0};
    g.started = mkev(FALSE);
    g.gate = mkev(TRUE);
    CreateTimerQueueTimer(&t, q, cb, &g, 1, 0, 0);
    WaitForSingleObject(g.started, 5000);
    SetLastError(0);
    BOOL r = DeleteTimerQueueTimer(q, t, NULL);
    check("tq_delete_running_pending", !r && GetLastError() == ERROR_IO_PENDING);
    SetEvent(g.gate);

    struct ctx g2 = {0};
    g2.started = mkev(FALSE);
    g2.gate = mkev(TRUE);
    HANDLE done = mkev(TRUE);
    CreateTimerQueueTimer(&t, q, cb, &g2, 1, 0, 0);
    WaitForSingleObject(g2.started, 5000);
    SetLastError(0);
    r = DeleteTimerQueueTimer(q, t, done);
    check("tq_delete_event_pending", !r && GetLastError() == ERROR_IO_PENDING);
    check("tq_delete_event_not_yet", WaitForSingleObject(done, 20) == WAIT_TIMEOUT);
    SetEvent(g2.gate);
    check("tq_delete_event_signaled", WaitForSingleObject(done, 5000) == WAIT_OBJECT_0);

    /* delete with a completion event when nothing is running succeeds at once */
    memset(&c, 0, sizeof c);
    CreateTimerQueueTimer(&t, q, cb, &c, 100000, 0, 0);
    ResetEvent(done);
    check("tq_delete_idle_event", DeleteTimerQueueTimer(q, t, done) && WaitForSingleObject(done, 5000) == WAIT_OBJECT_0);

    /* the default queue */
    memset(&c, 0, sizeof c);
    check("tq_default_queue", CreateTimerQueueTimer(&t, NULL, cb, &c, 2, 0, 0) && reach(&c.n, 1));
    DeleteTimerQueueTimer(NULL, t, INVALID_HANDLE_VALUE);

    /* bad arguments */
    SetLastError(0);
    check("tq_null_callback", !CreateTimerQueueTimer(&t, q, NULL, NULL, 1, 0, 0) && GetLastError() == ERROR_INVALID_PARAMETER);

    /* deleting the queue blocks for, and cancels, all its timers */
    struct ctx a = {0}, b = {0};
    CreateTimerQueueTimer(&t, q, cb, &a, 1, 2, 0);
    CreateTimerQueueTimer(&t, q, cb, &b, 1, 2, 0);
    reach(&a.n, 3);
    reach(&b.n, 3);
    check("tq_delete_queue_blocking", DeleteTimerQueueEx(q, INVALID_HANDLE_VALUE));
    LONG sa = a.n, sb = b.n;
    Sleep(30);
    check("tq_delete_queue_stops_timers", a.n == sa && b.n == sb);

    /* deleting a queue with a callback running and an event: returns at once, signals at the end */
    struct ctx g3 = {0};
    g3.started = mkev(FALSE);
    g3.gate = mkev(TRUE);
    HANDLE q2 = CreateTimerQueue(), qdone = mkev(TRUE);
    CreateTimerQueueTimer(&t, q2, cb, &g3, 1, 0, 0);
    WaitForSingleObject(g3.started, 5000);
    check("tq_delete_queue_event", DeleteTimerQueueEx(q2, qdone));
    check("tq_delete_queue_event_waits", WaitForSingleObject(qdone, 20) == WAIT_TIMEOUT);
    SetEvent(g3.gate);
    check("tq_delete_queue_event_signaled", WaitForSingleObject(qdone, 5000) == WAIT_OBJECT_0);

    /* DeleteTimerQueue (no event) on an idle queue */
    check("tq_delete_queue_plain", DeleteTimerQueue(CreateTimerQueue()));
}

/* ---- registered waits ---- */
static void test_register_wait(void)
{
    struct ctx c = {0};
    HANDLE ev = mkev(FALSE), w = NULL;

    /* signal: callback with TimerOrWaitFired FALSE, and the wait re-arms by itself */
    c.started = mkev(FALSE);
    check("rw_register", RegisterWaitForSingleObject(&w, ev, cb, &c, INFINITE, WT_EXECUTEDEFAULT) && w);
    Sleep(15);
    checkv("rw_idle", c.n == 0, c.n);
    SetEvent(ev);
    check("rw_signal_fires", reach(&c.n, 1) && c.fired == 0);
    SetEvent(ev);
    check("rw_rearms", reach(&c.n, 2));
    check("rw_unregister_blocking", UnregisterWaitEx(w, INVALID_HANDLE_VALUE));
    SetEvent(ev);
    Sleep(30);
    checkv("rw_no_call_after_unregister", c.n == 2, c.n);

    /* timeout with WT_EXECUTEONLYONCE: once, fired TRUE */
    memset(&c, 0, sizeof c);
    ev = mkev(FALSE);
    RegisterWaitForSingleObject(&w, ev, cb, &c, 10, WT_EXECUTEONLYONCE);
    check("rw_timeout_fires", reach(&c.n, 1) && c.fired == 1);
    Sleep(50);
    checkv("rw_timeout_once", c.n == 1, c.n);
    check("rw_unregister_after_once", UnregisterWaitEx(w, INVALID_HANDLE_VALUE));

    /* signal with WT_EXECUTEONLYONCE: one call although the event stays signaled (manual reset) */
    memset(&c, 0, sizeof c);
    HANDLE mev = mkev(TRUE);
    SetEvent(mev);
    RegisterWaitForSingleObject(&w, mev, cb, &c, INFINITE, WT_EXECUTEONLYONCE);
    check("rw_once_signal", reach(&c.n, 1) && c.fired == 0);
    Sleep(40);
    checkv("rw_once_not_repeated", c.n == 1, c.n);
    UnregisterWait(w);

    /* without ONLYONCE the timeout restarts after every callback */
    memset(&c, 0, sizeof c);
    ev = mkev(FALSE);
    RegisterWaitForSingleObject(&w, ev, cb, &c, 5, WT_EXECUTEDEFAULT);
    check("rw_timeout_repeats", reach(&c.n, 3));
    check("rw_unregister_repeating", UnregisterWaitEx(w, INVALID_HANDLE_VALUE));
    LONG snap = c.n;
    Sleep(30);
    checkv("rw_repeat_stopped", c.n == snap, c.n);

    /* unregistered before the signal: never called */
    memset(&c, 0, sizeof c);
    ev = mkev(FALSE);
    RegisterWaitForSingleObject(&w, ev, cb, &c, INFINITE, 0);
    check("rw_unregister_idle", UnregisterWait(w));
    SetEvent(ev);
    Sleep(30);
    checkv("rw_unregistered_silent", c.n == 0, c.n);

    /* unregister while the callback runs */
    struct ctx g = {0};
    g.started = mkev(FALSE);
    g.gate = mkev(TRUE);
    ev = mkev(FALSE);
    RegisterWaitForSingleObject(&w, ev, cb, &g, INFINITE, WT_EXECUTEONLYONCE);
    SetEvent(ev);
    WaitForSingleObject(g.started, 5000);
    SetLastError(0);
    BOOL r = UnregisterWaitEx(w, NULL);
    check("rw_unregister_running_pending", !r && GetLastError() == ERROR_IO_PENDING);
    SetEvent(g.gate);

    struct ctx g2 = {0};
    g2.started = mkev(FALSE);
    g2.gate = mkev(TRUE);
    HANDLE done = mkev(TRUE);
    RegisterWaitForSingleObject(&w, ev, cb, &g2, INFINITE, WT_EXECUTEONLYONCE);
    SetEvent(ev);
    WaitForSingleObject(g2.started, 5000);
    r = UnregisterWaitEx(w, done);
    check("rw_unregister_event_pending", !r && WaitForSingleObject(done, 20) == WAIT_TIMEOUT);
    SetEvent(g2.gate);
    check("rw_unregister_event_signaled", WaitForSingleObject(done, 5000) == WAIT_OBJECT_0);

    /* bad arguments */
    SetLastError(0);
    check("rw_null_callback", !RegisterWaitForSingleObject(&w, ev, NULL, NULL, 1, 0) && GetLastError() == ERROR_INVALID_PARAMETER);
}

/* ---- threads ---- */
static HANDLE t_go;
static DWORD WINAPI waiter(LPVOID p)
{
    (void)p;
    WaitForSingleObject(t_go, 5000);
    return 5;
}

static DWORD WINAPI lib_exit(LPVOID p)
{
    HMODULE m = LoadLibraryA("kernel32.dll");
    FreeLibraryAndExitThread(m, 7);
    return 99; /* not reached */
}

static void test_threads(void)
{
    /* the main thread and a created thread can be opened by id */
    DWORD me = GetCurrentThreadId();
    HANDLE h = OpenThread(THREAD_ALL_ACCESS, FALSE, me);
    check("openthread_self", h != NULL && GetThreadId(h) == me);
    if (h) CloseHandle(h);

    t_go = mkev(TRUE);
    DWORD tid = 0;
    HANDLE ct = CreateThread(NULL, 0, waiter, NULL, 0, &tid);
    HANDLE oh = OpenThread(SYNCHRONIZE | THREAD_QUERY_INFORMATION, FALSE, tid);
    check("openthread_created", oh != NULL && GetThreadId(oh) == tid);
    CloseHandle(ct); /* the id stays openable through the thread's lifetime, not via the first handle */
    HANDLE oh2 = OpenThread(SYNCHRONIZE, FALSE, tid);
    check("openthread_after_close", oh2 != NULL);
    check("openthread_running", WaitForSingleObject(oh, 0) == WAIT_TIMEOUT);

    /* a registered wait on the thread handle fires when the thread ends */
    struct ctx c = {0};
    HANDLE w = NULL;
    check("rw_on_thread", RegisterWaitForSingleObject(&w, oh, cb, &c, INFINITE, WT_EXECUTEONLYONCE));
    SetEvent(t_go);
    check("openthread_wait_exit", WaitForSingleObject(oh, 5000) == WAIT_OBJECT_0);
    DWORD code = 0;
    check("openthread_exitcode", GetExitCodeThread(oh, &code) && code == 5);
    check("rw_on_thread_fired", reach(&c.n, 1) && c.fired == 0);
    UnregisterWaitEx(w, INVALID_HANDLE_VALUE);
    SetLastError(0);
    check("openthread_gone", OpenThread(SYNCHRONIZE, FALSE, tid) == NULL && GetLastError() == ERROR_INVALID_PARAMETER);
    SetLastError(0);
    check("openthread_bad_id", OpenThread(SYNCHRONIZE, FALSE, 0x7ffffff0) == NULL && GetLastError() == ERROR_INVALID_PARAMETER);
    CloseHandle(oh);
    CloseHandle(oh2);

    /* scheduling hints */
    HANDLE cur = GetCurrentThread();
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    DWORD prev = SetThreadIdealProcessor(cur, 0);
    check("ideal_set", prev != (DWORD)-1);
    check("ideal_query", SetThreadIdealProcessor(cur, 0xff) == 0);
    if (si.dwNumberOfProcessors > 1) {
        check("ideal_returns_previous", SetThreadIdealProcessor(cur, 1) == 0 && SetThreadIdealProcessor(cur, 0xff) == 1);
        SetThreadIdealProcessor(cur, 0);
    }
    check("ideal_invalid", SetThreadIdealProcessor(cur, 100000) == (DWORD)-1);
    BOOL dis = TRUE;
    check("boost_default_enabled", GetThreadPriorityBoost(cur, &dis) && dis == FALSE);
    check("boost_disable", SetThreadPriorityBoost(cur, TRUE) && GetThreadPriorityBoost(cur, &dis) && dis == TRUE);
    SetThreadPriorityBoost(cur, FALSE);
    check("boost_bad_handle", !GetThreadPriorityBoost((HANDLE)0x7ff0, &dis));

    /* FreeLibraryAndExitThread ends the thread with the given code */
    HANDLE lt = CreateThread(NULL, 0, lib_exit, NULL, 0, NULL);
    check("freelibexit_ends", WaitForSingleObject(lt, 5000) == WAIT_OBJECT_0);
    code = 0;
    check("freelibexit_code", GetExitCodeThread(lt, &code) && code == 7);
    CloseHandle(lt);
}

/* ---- process and memory ---- */
static int dummy_fn(void) { return 1; }

static void test_memory(void)
{
    DWORD pc = GetPriorityClass(GetCurrentProcess()); /* follows the nice value the test runs with */
    checkv("priorityclass_valid", pc == NORMAL_PRIORITY_CLASS || pc == ABOVE_NORMAL_PRIORITY_CLASS ||
                                      pc == BELOW_NORMAL_PRIORITY_CLASS || pc == HIGH_PRIORITY_CLASS ||
                                      pc == IDLE_PRIORITY_CLASS || pc == REALTIME_PRIORITY_CLASS, pc);
    SetLastError(0);
    check("priorityclass_bad_handle", GetPriorityClass((HANDLE)0x7ff0) == 0 && GetLastError() == ERROR_INVALID_HANDLE);

    char src[16] = "readprocmem!";
    char dst[16];
    SIZE_T nr = 99;
    memset(dst, 0, sizeof dst);
    check("rpm_self", ReadProcessMemory(GetCurrentProcess(), src, dst, 13, &nr) && nr == 13 && memcmp(src, dst, 13) == 0);
    nr = 99;
    SetLastError(0);
    check("rpm_unmapped", !ReadProcessMemory(GetCurrentProcess(), (void *)16, dst, 8, &nr) && nr == 0 &&
                              GetLastError() == ERROR_PARTIAL_COPY);
    check("rpm_zero_size", ReadProcessMemory(GetCurrentProcess(), (void *)16, dst, 0, &nr));
    SetLastError(0);
    check("rpm_bad_handle", !ReadProcessMemory((HANDLE)0x7ff0, src, dst, 4, &nr) && GetLastError() == ERROR_INVALID_HANDLE);

    /* a read that runs into an unmapped page is a partial copy */
    unsigned char *base = VirtualAlloc(NULL, 8192, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    VirtualFree(base + 4096, 4096, MEM_DECOMMIT);
    char big[64];
    nr = 0;
    SetLastError(0);
    check("rpm_partial", !ReadProcessMemory(GetCurrentProcess(), base + 4096 - 16, big, 64, &nr) && nr == 16 &&
                             GetLastError() == ERROR_PARTIAL_COPY);

    MEMORY_BASIC_INFORMATION a, b;
    memset(&a, 0, sizeof a);
    memset(&b, 0, sizeof b);
    SIZE_T ra = VirtualQuery(src, &a, sizeof a), rb = VirtualQueryEx(GetCurrentProcess(), src, &b, sizeof b);
    check("vqex_self", ra == rb && rb == sizeof b && a.BaseAddress == b.BaseAddress && a.RegionSize == b.RegionSize &&
                           b.State == MEM_COMMIT);
    SetLastError(0);
    check("vqex_bad_handle", VirtualQueryEx((HANDLE)0x7ff0, src, &b, sizeof b) == 0 && GetLastError() == ERROR_INVALID_HANDLE);

    /* IsBad*Ptr */
    check("isbad_stack_read", !IsBadReadPtr(src, sizeof src));
    check("isbad_stack_write", !IsBadWritePtr(src, sizeof src));
    check("isbad_null", IsBadReadPtr(NULL, 4) && IsBadWritePtr(NULL, 4) && IsBadCodePtr((FARPROC)NULL));
    check("isbad_zero_length", !IsBadReadPtr(NULL, 0) && !IsBadWritePtr(NULL, 0));
    check("isbad_low_address", IsBadReadPtr((void *)16, 4) && IsBadWritePtr((void *)16, 4));
    check("isbad_rw_page", !IsBadReadPtr(base, 4096) && !IsBadWritePtr(base, 4096));
    check("isbad_decommitted", IsBadReadPtr(base + 4096, 1) && IsBadWritePtr(base + 4096, 1));
    check("isbad_straddles_decommitted", IsBadReadPtr(base + 4090, 16) && IsBadWritePtr(base + 4090, 16));
    check("isbad_just_before", !IsBadReadPtr(base + 4090, 6) && !IsBadWritePtr(base + 4090, 6));
    DWORD old;
    VirtualProtect(base, 4096, PAGE_READONLY, &old);
    check("isbad_readonly", !IsBadReadPtr(base, 4096) && IsBadWritePtr(base, 4096));
    VirtualProtect(base, 4096, PAGE_NOACCESS, &old);
    check("isbad_noaccess", IsBadReadPtr(base, 1) && IsBadWritePtr(base, 1) && IsBadCodePtr((FARPROC)base));
    VirtualFree(base, 0, MEM_RELEASE);
    check("isbad_released", IsBadReadPtr(base, 1));
    check("isbad_code", !IsBadCodePtr((FARPROC)dummy_fn));

    /* long ranges take the mapping-table path */
    unsigned char *lg = VirtualAlloc(NULL, 64 * 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    check("isbad_long_ok", !IsBadReadPtr(lg, 64 * 4096) && !IsBadWritePtr(lg, 64 * 4096));
    VirtualFree(lg + 40 * 4096, 4096, MEM_DECOMMIT);
    check("isbad_long_hole", IsBadReadPtr(lg, 64 * 4096) && IsBadWritePtr(lg, 64 * 4096));
    check("isbad_long_below_hole", !IsBadReadPtr(lg, 40 * 4096));
    VirtualFree(lg, 0, MEM_RELEASE);

    /* legacy heap and handle calls */
    HANDLE heap = GetProcessHeap();
    check("heapsetinfo_termination", HeapSetInformation(heap, HeapEnableTerminationOnCorruption, NULL, 0));
    ULONG lfh = 2;
    check("heapsetinfo_compat", HeapSetInformation(heap, HeapCompatibilityInformation, &lfh, sizeof lfh));
    SetLastError(0);
    check("heapsetinfo_bad_class", !HeapSetInformation(heap, (HEAP_INFORMATION_CLASS)99, NULL, 0) && GetLastError() == ERROR_INVALID_PARAMETER);
    check("sethandlecount", SetHandleCount(100) == 100);
}

/* ---- named pipe call ---- */
static HANDLE srv_ready;
static DWORD WINAPI pipe_server(LPVOID p)
{
    (void)p;
    HANDLE np = CreateNamedPipeA("\\\\.\\pipe\\anywin_tp_call", PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 256, 256, 0, NULL);
    SetEvent(srv_ready);
    if (np == INVALID_HANDLE_VALUE)
        return 1;
    char buf[16];
    DWORD n = 0, w = 0;
    if (ConnectNamedPipe(np, NULL) || GetLastError() == ERROR_PIPE_CONNECTED) {
        if (ReadFile(np, buf, 4, &n, NULL) && n == 4 && memcmp(buf, "ping", 4) == 0)
            WriteFile(np, "pong!", 5, &w, NULL);
        FlushFileBuffers(np);
        DisconnectNamedPipe(np);
    }
    CloseHandle(np);
    return 0;
}

static void test_pipe(void)
{
    SetLastError(0);
    char buf[16];
    DWORD n = 77;
    check("callnamedpipe_missing", !CallNamedPipeA("\\\\.\\pipe\\anywin_tp_nosuch", "x", 1, buf, 16, &n, 0) &&
                                       GetLastError() == ERROR_FILE_NOT_FOUND);
    srv_ready = mkev(FALSE);
    HANDLE st = CreateThread(NULL, 0, pipe_server, NULL, 0, NULL);
    WaitForSingleObject(srv_ready, 5000);
    memset(buf, 0, sizeof buf);
    n = 0;
    check("callnamedpipe", CallNamedPipeA("\\\\.\\pipe\\anywin_tp_call", "ping", 4, buf, 16, &n, 2000) && n == 5 &&
                               memcmp(buf, "pong!", 5) == 0);
    WaitForSingleObject(st, 5000);
    CloseHandle(st);
}

/* ---- ANSI string mapping ---- */
static int seq(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }

static void test_strings(void)
{
    char buf[32];
    int n = LCMapStringA(LOCALE_USER_DEFAULT, LCMAP_UPPERCASE, "Hello w\xc3\xa9", -1, buf, sizeof buf);
    checkv("lcmapa_upper", n == 10 && seq(buf, "HELLO W\xc3\x89"), n);
    n = LCMapStringA(LOCALE_USER_DEFAULT, LCMAP_LOWERCASE, "MiXeD", -1, buf, sizeof buf);
    check("lcmapa_lower", n == 6 && seq(buf, "mixed"));
    memset(buf, '#', sizeof buf);
    n = LCMapStringA(LOCALE_USER_DEFAULT, LCMAP_UPPERCASE, "abc", 3, buf, sizeof buf);
    check("lcmapa_explicit_length", n == 3 && memcmp(buf, "ABC#", 4) == 0);
    check("lcmapa_size_query", LCMapStringA(LOCALE_USER_DEFAULT, LCMAP_UPPERCASE, "abc", -1, NULL, 0) == 4);
    SetLastError(0);
    check("lcmapa_small_buffer", LCMapStringA(LOCALE_USER_DEFAULT, LCMAP_UPPERCASE, "abcdef", -1, buf, 3) == 0 &&
                                     GetLastError() == ERROR_INSUFFICIENT_BUFFER);
    n = LCMapStringA(LOCALE_USER_DEFAULT, 0, "Same", -1, buf, sizeof buf);
    check("lcmapa_no_case_flag_copies", n == 5 && seq(buf, "Same"));
    SetLastError(0);
    check("lcmapa_null_source", LCMapStringA(LOCALE_USER_DEFAULT, LCMAP_UPPERCASE, NULL, 3, buf, sizeof buf) == 0 &&
                                    GetLastError() == ERROR_INVALID_PARAMETER);

    WORD t[8];
    memset(t, 0, sizeof t);
    check("stringtypea", GetStringTypeA(LOCALE_USER_DEFAULT, CT_CTYPE1, "aB1 !", 5, t));
    check("stringtypea_lower", (t[0] & C1_LOWER) && (t[0] & C1_ALPHA) && !(t[0] & C1_UPPER));
    check("stringtypea_upper", (t[1] & C1_UPPER) && (t[1] & C1_ALPHA));
    check("stringtypea_digit", (t[2] & C1_DIGIT) && !(t[2] & C1_ALPHA));
    check("stringtypea_space", (t[3] & C1_SPACE) && (t[3] & C1_BLANK));
    check("stringtypea_punct", (t[4] & C1_PUNCT) && !(t[4] & C1_ALPHA));
    memset(t, 0, sizeof t);
    check("stringtypea_nul_terminated", GetStringTypeA(LOCALE_USER_DEFAULT, CT_CTYPE1, "a", -1, t) && (t[0] & C1_LOWER) && (t[1] & C1_CNTRL));
    memset(t, 0, sizeof t);
    check("stringtypea_multibyte", GetStringTypeA(LOCALE_USER_DEFAULT, CT_CTYPE1, "\xc3\xa9x", 3, t) &&
                                       (t[0] & C1_LOWER) && t[0] == t[1] && (t[2] & C1_LOWER));
    SetLastError(0);
    check("stringtypea_bad_type", !GetStringTypeA(LOCALE_USER_DEFAULT, 0x1234, "a", 1, t));
}

/* ---- __chkstk ---- */
/* probe_chkstk(fn): sets every register, calls fn with rax = 0x20000 and checks that all of them
 * except r10/r11 (and the flags) and rsp came back unchanged. Returns 1 on success. */
int probe_chkstk(void *fn);
__asm__(".text\n"
        ".globl probe_chkstk\n"
        "probe_chkstk:\n"
        "\tpush %rbx\n\tpush %rsi\n\tpush %rdi\n\tpush %r12\n\tpush %r13\n\tpush %r14\n\tpush %r15\n\tpush %rbp\n"
        "\tmov %rcx, %r14\n"
        "\tmov %rsp, %r13\n"
        "\tmov $0xB1, %rbx\n\tmov $0xB2, %rsi\n\tmov $0xB3, %rdi\n\tmov $0xB4, %r12\n\tmov $0xB5, %r15\n\tmov $0xB6, %rbp\n"
        "\tmov $0xC1, %rcx\n\tmov $0xC2, %rdx\n\tmov $0xC3, %r8\n\tmov $0xC4, %r9\n"
        "\tmov $0x20000, %rax\n"
        "\tcall *%r14\n"
        "\tcmp %rsp, %r13\n\tjne 9f\n"
        "\tcmp $0x20000, %rax\n\tjne 9f\n"
        "\tcmp $0xB1, %rbx\n\tjne 9f\n\tcmp $0xB2, %rsi\n\tjne 9f\n\tcmp $0xB3, %rdi\n\tjne 9f\n"
        "\tcmp $0xB4, %r12\n\tjne 9f\n\tcmp $0xB5, %r15\n\tjne 9f\n\tcmp $0xB6, %rbp\n\tjne 9f\n"
        "\tcmp $0xC1, %rcx\n\tjne 9f\n\tcmp $0xC2, %rdx\n\tjne 9f\n\tcmp $0xC3, %r8\n\tjne 9f\n\tcmp $0xC4, %r9\n\tjne 9f\n"
        "\tmov $1, %eax\n\tjmp 8f\n"
        "9:\n\txor %eax, %eax\n"
        "8:\n"
        "\tpop %rbp\n\tpop %r15\n\tpop %r14\n\tpop %r13\n\tpop %r12\n\tpop %rdi\n\tpop %rsi\n\tpop %rbx\n\tret\n");

static void test_chkstk(void)
{
    FARPROC fn = GetProcAddress(GetModuleHandleA("ntdll.dll"), "__chkstk");
    check("chkstk_exported", fn != NULL);
    if (fn)
        check("chkstk_preserves_registers", probe_chkstk((void *)fn) == 1);
}

void entry(void)
{
    out = GetStdHandle(STD_OUTPUT_HANDLE);
    test_timer_queue();
    test_register_wait();
    test_threads();
    test_memory();
    test_pipe();
    test_strings();
    test_chkstk();
    put("failures=");
    putu((unsigned)fails);
    put("\n");
    ExitProcess(fails ? 1 : 0);
}
