/* fixture bar.dll: a leaf DLL that turns off thread notifications (DisableThreadLibraryCalls) */
#include <windows.h>
#include <stdio.h>

int bar_value(void) { return 42; }

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);
        printf("bar ATTACH reserved=%d\n", reserved != NULL);
    } else if (reason == DLL_PROCESS_DETACH) {
        printf("bar DETACH reserved=%d\n", reserved != NULL);
    } else {
        printf("bar UNEXPECTED thread reason %lu\n", (unsigned long)reason); /* must never print */
    }
    return TRUE;
}
