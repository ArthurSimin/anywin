/* exe (a): foo.dll (and through it bar.dll) in the static import closure */
#include <windows.h>
#include <stdio.h>

__declspec(dllimport) int foo_add(int, int);
__declspec(dllimport) int foo_uses_bar(void);
__declspec(dllimport) int foo_fwd_bar(void); /* forwarded export: resolves to bar.bar_value */

static DWORD WINAPI worker(LPVOID arg)
{
    (void)arg;
    puts("worker");
    return 0;
}

int main(void)
{
    puts("main start");
    HANDLE t = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
    int a = foo_add(2, 3), b = foo_uses_bar(), c = foo_fwd_bar();
    printf("add=%d uses_bar=%d fwd=%d\n", a, b, c);
    puts("main end");
    return 0;
}
