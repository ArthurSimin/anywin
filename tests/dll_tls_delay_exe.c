/* exe with delay-load imports: delayed.dll is present, absent.dll is never shipped */
#include <windows.h>
#include <stdio.h>

__declspec(dllimport) int delay_add(int, int);
__declspec(dllimport) int absent_add(int, int);

int main(int argc, char **argv)
{
    if (argc > 1)
        return absent_add(1, 2); /* the delay-load of a missing DLL */
    printf("delay_add=%d\n", delay_add(2, 3));
    return 0;
}
