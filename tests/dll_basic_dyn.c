/* exe (b): LoadLibraryA("foo.dll") with a literal name (the string scan bundles it) */
#include <windows.h>
#include <stdio.h>

typedef int (*int2_fn)(int, int);
typedef int (*int0_fn)(void);

int main(void)
{
    HMODULE h = LoadLibraryA("foo.dll");
    printf("load=%d\n", h != NULL);
    if (!h)
        return 2;
    int2_fn add = (int2_fn)GetProcAddress(h, "foo_add");
    printf("by-name add=%d\n", add(2, 3));
    printf("by-ordinal 7=%d\n", ((int0_fn)GetProcAddress(h, MAKEINTRESOURCEA(7)))());
    printf("by-ordinal 9=%d\n", ((int0_fn)GetProcAddress(h, MAKEINTRESOURCEA(9)))());
    printf("forwarded=%d\n", ((int0_fn)GetProcAddress(h, "foo_fwd_bar"))());
    printf("handle by name=%d\n", GetModuleHandleA("FOO") == h);
    char path[512];
    GetModuleFileNameA(h, path, sizeof path);
    printf("file=%s\n", strrchr(path, '\\') + 1);
    HMODULE byaddr = NULL;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)GetProcAddress(h, "foo_add"), &byaddr);
    printf("handle by address=%d\n", byaddr == h);
    printf("forwarded to system=%d\n", GetProcAddress(h, "foo_fwd_sleep") != NULL);
    void *miss = GetProcAddress(h, "no_such_export");
    printf("missing proc=%d err=%lu\n", miss == NULL, (unsigned long)GetLastError());
    int freed = FreeLibrary(h);
    printf("free=%d\n", freed);
    puts("main end");
    return 0;
}
