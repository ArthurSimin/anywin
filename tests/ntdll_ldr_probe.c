/* PEB.Ldr probe (MinGW, no CRT): finds modules and functions the way code that avoids imports does.
 * Reads the PEB through gs:[0x60], walks InLoadOrderModuleList, InMemoryOrderModuleList and
 * InInitializationOrderModuleList, checks the order (exe, ntdll, kernel32), the names, DllBase against
 * GetModuleHandle, then parses kernel32's and ntdll's export directories by hand and calls what it
 * finds. A DLL loaded later (user32) is appended. KUSER_SHARED_DATA (0x7ffe0000) is read directly:
 * version fields, and time fields that track GetTickCount / GetSystemTimeAsFileTime. Prints "name=ok|FAIL" per check; ends with failures=N. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

void *memset(void *d, int c, size_t n) { unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }

static HANDLE out;
static int fails;

static DWORD slen(const char *s) { DWORD n = 0; while (s[n]) n++; return n; }
static void put(const char *s) { DWORD w; WriteFile(out, s, slen(s), &w, NULL); }
static void check(const char *what, int ok)
{
    put(what);
    if (ok) put("=ok\n");
    else { put("=FAIL\n"); fails++; }
}

typedef struct { USHORT Length, MaximumLength; WCHAR *Buffer; } USTR;
typedef struct ENTRY {
    LIST_ENTRY load, mem, init;
    void *base, *entry;
    ULONG size;
    USTR full, name;
} ENTRY;
#define FROM_MEM(e) ((ENTRY *)((char *)(e) - offsetof(ENTRY, mem)))
#define FROM_INIT(e) ((ENTRY *)((char *)(e) - offsetof(ENTRY, init)))

static int name_is(const USTR *u, const char *s)
{
    DWORD n = slen(s);
    if (u->Length != n * 2) return 0;
    for (DWORD i = 0; i < n; i++) {
        WCHAR c = u->Buffer[i];
        char d = s[i];
        if (c >= 'A' && c <= 'Z') c += 32;
        if (d >= 'A' && d <= 'Z') d += 32;
        if (c != (WCHAR)d) return 0;
    }
    return 1;
}

static int str_eq(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }

/* the export directory walk of shellcode and protection layers: binary search over sorted names */
static void *find_export(void *base, const char *fn)
{
    unsigned char *b = base;
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    IMAGE_DATA_DIRECTORY *dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dd->VirtualAddress) return NULL;
    IMAGE_EXPORT_DIRECTORY *ed = (IMAGE_EXPORT_DIRECTORY *)(b + dd->VirtualAddress);
    DWORD *names = (DWORD *)(b + ed->AddressOfNames), *funcs = (DWORD *)(b + ed->AddressOfFunctions);
    WORD *ords = (WORD *)(b + ed->AddressOfNameOrdinals);
    int lo = 0, hi = (int)ed->NumberOfNames - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        const char *n = (const char *)(b + names[mid]);
        const char *p = n, *q = fn;
        while (*p && *p == *q) p++, q++;
        int c = (unsigned char)*p - (unsigned char)*q;
        if (!c) return b + funcs[ords[mid]];
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    return NULL;
}

void entry(void)
{
    out = GetStdHandle(STD_OUTPUT_HANDLE);
    unsigned char *peb = (unsigned char *)__readgsqword(0x60);
    unsigned char *ldr = *(unsigned char **)(peb + 0x18);
    check("peb_ldr_present", ldr != NULL);
    if (!ldr) goto done;
    check("ldr_initialized", *(ULONG *)ldr == 0x58 && ldr[4] == 1);

    LIST_ENTRY *load = (LIST_ENTRY *)(ldr + 0x10), *mem = (LIST_ENTRY *)(ldr + 0x20), *init = (LIST_ENTRY *)(ldr + 0x30);
    ENTRY *e0 = (ENTRY *)load->Flink, *e1 = (ENTRY *)e0->load.Flink, *e2 = (ENTRY *)e1->load.Flink;
    check("load_order_exe_first", e0->base == (void *)GetModuleHandleA(NULL));
    check("load_order_ntdll_second", name_is(&e1->name, "ntdll.dll") && e1->base == (void *)GetModuleHandleA("ntdll.dll"));
    check("load_order_kernel32_third", name_is(&e2->name, "kernel32.dll") && e2->base == (void *)GetModuleHandleA("kernel32.dll"));
    check("memory_order_exe_first", FROM_MEM(mem->Flink) == e0);
    check("init_order_ntdll_first", FROM_INIT(init->Flink) == e1); /* the exe is not in this list */
    check("full_name_is_path", e2->full.Length > e2->name.Length && e2->full.Buffer[1] == ':');
    check("exe_size", e0->size > 0x1000);

    /* walk back to the head through Blink: the list is circular and consistent */
    int n = 0, back_ok = 1;
    for (LIST_ENTRY *x = load->Flink; x != load && n < 1000; x = x->Flink, n++)
        if (x->Flink->Blink != x) back_ok = 0;
    check("load_list_circular", n >= 3 && n < 1000 && back_ok);

    /* kernel32's exports, parsed by hand, are the functions GetProcAddress returns */
    void *k32 = e2->base;
    void *gtc = find_export(k32, "GetTickCount");
    check("export_walk_finds_GetTickCount", gtc && gtc == (void *)GetProcAddress((HMODULE)k32, "GetTickCount"));
    DWORD (WINAPI *pGetTickCount)(void) = gtc;
    check("export_walk_call", pGetTickCount && pGetTickCount() != 0);
    void *glpa = find_export(k32, "GetProcAddress");
    check("export_walk_finds_GetProcAddress", glpa == (void *)GetProcAddress((HMODULE)k32, "GetProcAddress"));
    check("export_walk_missing_name", find_export(k32, "NoSuchFunctionAnywhere") == NULL);
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)((char *)k32 + ((IMAGE_DOS_HEADER *)k32)->e_lfanew);
    IMAGE_EXPORT_DIRECTORY *ed = (IMAGE_EXPORT_DIRECTORY *)((char *)k32 + nt->OptionalHeader.DataDirectory[0].VirtualAddress);
    check("export_dir_name", str_eq((const char *)k32 + ed->Name, "kernel32.dll"));
    check("image_size_covers_exports", nt->OptionalHeader.SizeOfImage >= nt->OptionalHeader.DataDirectory[0].VirtualAddress +
                                                                         nt->OptionalHeader.DataDirectory[0].Size);
    check("ntdll_export_walk", find_export(e1->base, "RtlPcToFileHeader") != NULL);

    /* a module loaded later is appended to the lists */
    HMODULE u32 = LoadLibraryA("user32.dll");
    ENTRY *last = (ENTRY *)load->Blink;
    check("loadlibrary_appends", u32 && last->base == (void *)u32 && name_is(&last->name, "user32.dll"));
    check("loadlibrary_appends_init", FROM_INIT(init->Blink) == last);
    /* KUSER_SHARED_DATA */
    {
        volatile unsigned char *k = (volatile unsigned char *)0x7ffe0000;
        check("kusd_version", *(volatile ULONG *)(k + 0x26c) == 10 && *(volatile ULONG *)(k + 0x270) == 0 &&
                                  *(volatile USHORT *)(k + 0x26a) == 9);
        check("kusd_build_matches_peb", *(volatile ULONG *)(k + 0x260) == *(USHORT *)(peb + 0x120));
        check("kusd_system_root", *(volatile WCHAR *)(k + 0x30) == 'C' && *(volatile WCHAR *)(k + 0x32) == ':');
        ULONG64 ticks = *(volatile ULONG64 *)(k + 0x320) & 0xffffffffffffull;
        ULONG mult = *(volatile ULONG *)(k + 0x4);
        ULONG from_kusd = (ULONG)((ticks * mult) >> 24), api = GetTickCount();
        LONG dt = (LONG)(api - from_kusd);
        check("kusd_tickcount_tracks_api", mult == 0x0fa00000 && dt >= -100 && dt <= 100);
        FILETIME ft;
        GetSystemTimeAsFileTime(&ft);
        ULONG64 now = ((ULONG64)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
        volatile ULONG *st = (volatile ULONG *)(k + 0x14);
        ULONG64 kt = ((ULONG64)st[1] << 32) | st[0];
        check("kusd_systemtime_tracks_api", kt <= now + 1000000 && now - kt < 1000000); /* within 100 ms */
        ULONG64 it0 = ((ULONG64)((volatile ULONG *)(k + 8))[1] << 32) | ((volatile ULONG *)(k + 8))[0];
        Sleep(50);
        ULONG64 it1 = ((ULONG64)((volatile ULONG *)(k + 8))[1] << 32) | ((volatile ULONG *)(k + 8))[0];
        check("kusd_interrupt_time_advances", it1 > it0);
        check("kusd_ret_instruction", *(volatile ULONG64 *)(k + 0x2f8) == 0xc3);
    }
done:
    put("failures=");
    char d[2] = {(char)('0' + (fails > 9 ? 9 : fails)), 0};
    put(d);
    put("\n");
    ExitProcess(fails ? 1 : 0);
}
