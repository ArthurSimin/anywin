/* hlsl2c: compile one HLSL entry point to DXBC with d3dcompiler_47 and print it as a C array.
 *
 * Used once, at development time, to produce the shader bytecode embedded in tests/d3d11_*_probe.c
 * (the test itself needs no shader compiler).  It is a Windows program; any d3dcompiler_47 works,
 * e.g. Wine's:
 *   x86_64-w64-mingw32-gcc -O2 -o hlsl2c.exe tools/d3d/hlsl2c.c -ld3dcompiler_47
 *   WINEPREFIX=/tmp/pfx wine hlsl2c.exe shader.hlsl vs_main vs_4_0 g_vs > vs.inc
 */
#include <stdio.h>
#include <stdlib.h>
#include <d3dcompiler.h>

int main(int argc, char **argv)
{
    if (argc != 5) {
        fprintf(stderr, "usage: hlsl2c FILE.hlsl ENTRY TARGET ARRAY_NAME\n");
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f) {
        perror(argv[1]);
        return 1;
    }
    static char src[1 << 16];
    size_t n = fread(src, 1, sizeof src, f);
    fclose(f);
    ID3DBlob *code = NULL, *err = NULL;
    HRESULT hr = D3DCompile(src, n, argv[1], NULL, NULL, argv[2], argv[3], D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
    if (FAILED(hr)) {
        fprintf(stderr, "D3DCompile failed 0x%08lx: %s\n", (unsigned long)hr,
                err ? (const char *)err->lpVtbl->GetBufferPointer(err) : "");
        return 1;
    }
    const unsigned char *p = code->lpVtbl->GetBufferPointer(code);
    size_t len = code->lpVtbl->GetBufferSize(code);
    printf("/* %s, entry %s, target %s: %u bytes of DXBC (tools/d3d/hlsl2c.c) */\n", argv[1], argv[2], argv[3],
           (unsigned)len);
    printf("static const unsigned char %s[%u] = {", argv[4], (unsigned)len);
    for (size_t i = 0; i < len; i++)
        printf("%s0x%02x,", i % 16 ? " " : "\n    ", p[i]);
    printf("\n};\n");
    return 0;
}
