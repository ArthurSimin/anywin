/* exe for the DLL SEH part: __try around calls into sehdll.dll (built by clang) */
#include <windows.h>
#include <stdio.h>
__declspec(dllimport) int seh_raise_in_dll(DWORD code);
__declspec(dllimport) int seh_fault_through(volatile int *p);
int main(void)
{
    printf("inside=%d\n", seh_raise_in_dll(0xE0000001));
    __try {
        int r = seh_fault_through(NULL);
        printf("not reached %d\n", r);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        printf("exe caught fault in dll code=%lx\n", (unsigned long)GetExceptionCode());
    }
    puts("done");
    return 0;
}
