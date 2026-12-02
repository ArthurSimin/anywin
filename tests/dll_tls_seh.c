/* fixture sehdll.dll (clang: __try in a DLL): an exception handled inside the DLL, and a fault that
 * unwinds through DLL frames to the exe (per-module unwind tables, seh.c) */
#include <windows.h>
__declspec(dllexport) int seh_raise_in_dll(DWORD code)
{
    int r = 0;
    __try {
        RaiseException(code, 0, 0, NULL);
        r = 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        r = 2;
    }
    return r;
}
__declspec(dllexport) int seh_fault_through(volatile int *p) { return *p + 1; }
