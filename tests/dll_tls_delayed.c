/* fixture delayed.dll, bound lazily by the exe (delay-load import) */
#include <windows.h>
__declspec(dllexport) int delay_add(int a, int b) { return a + b + 100; }
