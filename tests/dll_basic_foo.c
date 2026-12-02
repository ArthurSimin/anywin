/* fixture foo.dll: imports bar.dll statically; its exports are listed in dll_basic_foo.def */
#include <windows.h>
#include <stdio.h>

int bar_value(void);

int foo_add(int a, int b) { return a + b; }
int foo_uses_bar(void) { return bar_value() + 1; }
int foo_ord_fn(void) { return 700; }
int foo_ordonly(void) { return 900; }

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID reserved)
{
    (void)h;
    switch (reason) {
    case DLL_PROCESS_ATTACH: printf("foo ATTACH reserved=%d\n", reserved != NULL); break;
    case DLL_PROCESS_DETACH: printf("foo DETACH reserved=%d\n", reserved != NULL); break;
    case DLL_THREAD_ATTACH: printf("foo THREAD_ATTACH\n"); break;
    case DLL_THREAD_DETACH: printf("foo THREAD_DETACH\n"); break;
    }
    return TRUE;
}
