/* exe (c): the DLL name is computed at run time, so no string scan can see "foo.dll" */
#include <windows.h>
#include <stdio.h>

typedef int (*int2_fn)(int, int);

int main(void)
{
    /* "foo.dll" XOR 0x5a, decoded here */
    static const unsigned char enc[] = {0x3c, 0x35, 0x35, 0x74, 0x3e, 0x36, 0x36, 0x5a};
    char name[16];
    for (int i = 0; i < 8; i++)
        name[i] = (char)(enc[i] ^ 0x5a);
    HMODULE h = LoadLibraryA(name);
    if (!h) {
        printf("computed load failed err=%lu\n", (unsigned long)GetLastError());
        return 0;
    }
    int2_fn add = (int2_fn)GetProcAddress(h, "foo_add");
    printf("computed add=%d\n", add(2, 3));
    return 0;
}
