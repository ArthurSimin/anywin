/* exe for the TLS fixture: two threads started after tlsmod.dll is loaded */
#include <windows.h>
#include <stdio.h>

__declspec(dllimport) int tls_get(void);
__declspec(dllimport) void tls_set(int);
__declspec(dllimport) int tls_bump(void);
__declspec(dllimport) LONG tls_proc_attach(void);
__declspec(dllimport) LONG tls_thread_attach(void);

static int results[2];

static DWORD WINAPI worker(LPVOID arg)
{
    int id = (int)(INT_PTR)arg;
    int ok = tls_get() == 7;       /* the template value, per thread */
    tls_set(100 + id);
    ok = ok && tls_get() == 100 + id;
    ok = ok && tls_bump() == 1 && tls_bump() == 2;
    results[id] = ok;
    return 0;
}

int main(void)
{
    printf("proc_attach=%ld\n", (long)tls_proc_attach());
    printf("main before=%d\n", tls_get());
    tls_set(1);
    printf("main after=%d\n", tls_get());
    HANDLE t[2];
    for (int i = 0; i < 2; i++)
        t[i] = CreateThread(NULL, 0, worker, (LPVOID)(INT_PTR)i, 0, NULL);
    WaitForMultipleObjects(2, t, TRUE, INFINITE);
    for (int i = 0; i < 2; i++) {
        CloseHandle(t[i]);
        printf("thread %d: %s\n", i, results[i] ? "ok" : "FAILED");
    }
    printf("main still=%d bump=%d\n", tls_get(), tls_bump());
    printf("thread_attach=%ld\n", (long)tls_thread_attach());
    return 0;
}
