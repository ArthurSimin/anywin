/* Win32 waits and locks under contention: events (auto/manual), semaphores with several waiters,
 * mutex ownership and recursion, WaitForMultipleObjects any/all, timeouts, thread handles,
 * SRW locks (exclusive + shared), condition variables and critical sections. */
#include <windows.h>
#include <stdio.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static HANDLE sem, ev_auto, ev_manual, done_sem;
static volatile LONG consumed, woke_manual;

static DWORD WINAPI sem_consumer(void *arg)
{
    for (;;) {
        DWORD r = WaitForSingleObject(sem, INFINITE);
        if (r != WAIT_OBJECT_0)
            return 1;
        if (InterlockedIncrement(&consumed) > 20000)
            break;
    }
    return 0;
}

static DWORD WINAPI manual_waiter(void *arg)
{
    WaitForSingleObject(ev_manual, INFINITE);
    InterlockedIncrement(&woke_manual);
    return 0;
}

static DWORD WINAPI auto_waiter(void *arg)
{
    DWORD r = WaitForSingleObject(ev_auto, 2000);
    ReleaseSemaphore(done_sem, 1, NULL);
    return r;
}

static SRWLOCK srw = SRWLOCK_INIT;
static CONDITION_VARIABLE cv = CONDITION_VARIABLE_INIT;
static CRITICAL_SECTION cs;
static volatile long long counter, shared_sum;
static volatile int queue_items, produced_all;
static long long cs_counter;

static DWORD WINAPI srw_worker(void *arg)
{
    for (int i = 0; i < 100000; i++) {
        if (i % 8 == 0) {
            AcquireSRWLockShared(&srw);
            shared_sum += counter & 1;
            ReleaseSRWLockShared(&srw);
        } else {
            AcquireSRWLockExclusive(&srw);
            counter++;
            ReleaseSRWLockExclusive(&srw);
        }
    }
    return 0;
}

static DWORD WINAPI cv_consumer(void *arg)
{
    int got = 0;
    AcquireSRWLockExclusive(&srw);
    for (;;) {
        while (!queue_items && !produced_all)
            SleepConditionVariableSRW(&cv, &srw, INFINITE, 0);
        if (!queue_items && produced_all)
            break;
        queue_items--;
        got++;
    }
    ReleaseSRWLockExclusive(&srw);
    return got;
}

static DWORD WINAPI cs_worker(void *arg)
{
    for (int i = 0; i < 100000; i++) {
        EnterCriticalSection(&cs);
        EnterCriticalSection(&cs); /* recursion */
        cs_counter++;
        LeaveCriticalSection(&cs);
        LeaveCriticalSection(&cs);
    }
    return 0;
}

static DWORD WINAPI mutex_holder(void *arg)
{
    HANDLE m = arg;
    WaitForSingleObject(m, INFINITE);
    Sleep(100);
    ReleaseMutex(m);
    return 0;
}

int main(void)
{
    HANDLE th[8];

    /* semaphore with 4 consumers: every release is consumed exactly once */
    sem = CreateSemaphoreA(NULL, 0, 1000000, NULL);
    for (int i = 0; i < 4; i++) th[i] = CreateThread(NULL, 0, sem_consumer, NULL, 0, NULL);
    for (int i = 0; i < 20000; i++) ReleaseSemaphore(sem, 1, NULL);
    ReleaseSemaphore(sem, 4, NULL); /* let each consumer pass the limit and exit */
    CHECK(WaitForMultipleObjects(4, th, TRUE, 10000) == WAIT_OBJECT_0, "semaphore consumers finish");
    CHECK(consumed == 20004, "consumed %ld", consumed);
    LONG prev = -1;
    CHECK(ReleaseSemaphore(sem, 1, &prev) && prev == 0, "semaphore drained, prev=%ld", prev);
    CHECK(!ReleaseSemaphore(sem, 1000000, NULL) && GetLastError() == ERROR_TOO_MANY_POSTS, "semaphore max");
    for (int i = 0; i < 4; i++) CloseHandle(th[i]);

    /* manual event wakes all waiters */
    ev_manual = CreateEventA(NULL, TRUE, FALSE, NULL);
    for (int i = 0; i < 5; i++) th[i] = CreateThread(NULL, 0, manual_waiter, NULL, 0, NULL);
    Sleep(50);
    CHECK(woke_manual == 0, "manual event: nobody before SetEvent");
    SetEvent(ev_manual);
    CHECK(WaitForMultipleObjects(5, th, TRUE, 5000) == WAIT_OBJECT_0, "manual event wakes all");
    CHECK(woke_manual == 5, "woke %ld", woke_manual);
    for (int i = 0; i < 5; i++) CloseHandle(th[i]);

    /* auto event: one SetEvent releases exactly one of three waiters */
    ev_auto = CreateEventA(NULL, FALSE, FALSE, NULL);
    done_sem = CreateSemaphoreA(NULL, 0, 10, NULL);
    for (int i = 0; i < 3; i++) th[i] = CreateThread(NULL, 0, auto_waiter, NULL, 0, NULL);
    Sleep(50);
    SetEvent(ev_auto);
    CHECK(WaitForSingleObject(done_sem, 1000) == WAIT_OBJECT_0, "auto event releases one");
    CHECK(WaitForSingleObject(done_sem, 300) == WAIT_TIMEOUT, "auto event releases only one");
    WaitForMultipleObjects(3, th, TRUE, 5000);
    int signaled = 0;
    for (int i = 0; i < 3; i++) {
        DWORD code = 99;
        GetExitCodeThread(th[i], &code);
        signaled += code == WAIT_OBJECT_0;
        CloseHandle(th[i]);
    }
    CHECK(signaled == 1, "auto event: %d waiters signaled", signaled);

    /* timeouts: 0 ms polls, 100 ms waits roughly 100 ms */
    HANDLE never = CreateEventA(NULL, TRUE, FALSE, NULL);
    CHECK(WaitForSingleObject(never, 0) == WAIT_TIMEOUT, "poll timeout");
    DWORD t0 = GetTickCount();
    CHECK(WaitForSingleObject(never, 100) == WAIT_TIMEOUT, "100 ms timeout");
    DWORD dt = GetTickCount() - t0;
    CHECK(dt >= 90 && dt < 400, "100 ms timeout took %lu ms", dt);

    /* wait-any returns the lowest signaled index; wait-all needs every object */
    HANDLE e3[3] = {CreateEventA(NULL, TRUE, FALSE, NULL), CreateEventA(NULL, TRUE, TRUE, NULL),
                    CreateEventA(NULL, TRUE, TRUE, NULL)};
    CHECK(WaitForMultipleObjects(3, e3, FALSE, 0) == WAIT_OBJECT_0 + 1, "wait any index");
    CHECK(WaitForMultipleObjects(3, e3, TRUE, 50) == WAIT_TIMEOUT, "wait all not ready");
    SetEvent(e3[0]);
    CHECK(WaitForMultipleObjects(3, e3, TRUE, 0) == WAIT_OBJECT_0, "wait all ready");

    /* mutex: recursion, ownership, another thread blocks until released */
    HANDLE m = CreateMutexA(NULL, FALSE, NULL);
    CHECK(WaitForSingleObject(m, 0) == WAIT_OBJECT_0 && WaitForSingleObject(m, 0) == WAIT_OBJECT_0, "mutex recursion");
    CHECK(ReleaseMutex(m) && ReleaseMutex(m), "mutex release twice");
    CHECK(!ReleaseMutex(m), "mutex not owned");
    th[0] = CreateThread(NULL, 0, mutex_holder, m, 0, NULL);
    Sleep(30);
    CHECK(WaitForSingleObject(m, 0) == WAIT_TIMEOUT, "mutex held by other thread");
    t0 = GetTickCount();
    CHECK(WaitForSingleObject(m, 2000) == WAIT_OBJECT_0, "mutex acquired after release");
    CHECK(GetTickCount() - t0 < 1000, "mutex wake latency");
    ReleaseMutex(m);
    CHECK(WaitForSingleObject(th[0], 2000) == WAIT_OBJECT_0, "thread handle signaled at exit");
    CloseHandle(th[0]);

    /* SRW: 4 threads, mixed exclusive/shared */
    for (int i = 0; i < 4; i++) th[i] = CreateThread(NULL, 0, srw_worker, NULL, 0, NULL);
    CHECK(WaitForMultipleObjects(4, th, TRUE, 30000) == WAIT_OBJECT_0, "srw workers finish");
    CHECK(counter == 4 * 87500, "srw counter %lld", counter);
    for (int i = 0; i < 4; i++) CloseHandle(th[i]);
    CHECK(TryAcquireSRWLockExclusive(&srw), "srw free after workers");
    CHECK(!TryAcquireSRWLockShared(&srw), "srw shared blocked by exclusive");
    ReleaseSRWLockExclusive(&srw);
    CHECK(TryAcquireSRWLockShared(&srw) && TryAcquireSRWLockShared(&srw), "srw two readers");
    CHECK(!TryAcquireSRWLockExclusive(&srw), "srw exclusive blocked by readers");
    ReleaseSRWLockShared(&srw);
    ReleaseSRWLockShared(&srw);

    /* condition variable producer / 3 consumers */
    for (int i = 0; i < 3; i++) th[i] = CreateThread(NULL, 0, cv_consumer, NULL, 0, NULL);
    for (int i = 0; i < 30000; i++) {
        AcquireSRWLockExclusive(&srw);
        queue_items++;
        ReleaseSRWLockExclusive(&srw);
        WakeConditionVariable(&cv);
    }
    AcquireSRWLockExclusive(&srw);
    produced_all = 1;
    ReleaseSRWLockExclusive(&srw);
    WakeAllConditionVariable(&cv);
    CHECK(WaitForMultipleObjects(3, th, TRUE, 30000) == WAIT_OBJECT_0, "cv consumers finish");
    DWORD total = 0;
    for (int i = 0; i < 3; i++) {
        DWORD got = 0;
        GetExitCodeThread(th[i], &got);
        total += got;
        CloseHandle(th[i]);
    }
    CHECK(total == 30000, "cv consumed %lu", total);
    AcquireSRWLockExclusive(&srw);
    t0 = GetTickCount();
    CHECK(!SleepConditionVariableSRW(&cv, &srw, 100, 0) && GetLastError() == ERROR_TIMEOUT, "cv timeout");
    dt = GetTickCount() - t0;
    CHECK(dt >= 90 && dt < 400, "cv timeout took %lu ms", dt);
    ReleaseSRWLockExclusive(&srw);

    /* critical sections: 4 threads with recursion */
    InitializeCriticalSection(&cs);
    for (int i = 0; i < 4; i++) th[i] = CreateThread(NULL, 0, cs_worker, NULL, 0, NULL);
    CHECK(WaitForMultipleObjects(4, th, TRUE, 30000) == WAIT_OBJECT_0, "cs workers finish");
    CHECK(cs_counter == 400000, "cs counter %lld", cs_counter);
    CHECK(GetCurrentThreadId() == GetCurrentThreadId() && GetCurrentThreadId() != 0, "thread id");

    printf("fails=%d\n", fails);
    return fails != 0;
}
