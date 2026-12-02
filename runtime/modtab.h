/*
 * Module table: the contract between the relinker (tool/anywin.c, which EMITS it) and the
 * runtime (runtime/modules.c, kernel32.c, seh.c, start.c, which CONSUME it).
 * Pinned by the orchestrator; change it only together with both sides.
 *
 * OWNERSHIP RULES
 *  - Image bases are assigned AT BUILD TIME by the relinker. Every embedded module is laid out
 *    at a non-overlapping `base` (its preferred base when free, else a free 64 KiB-aligned
 *    slot) and its base relocations (.reloc) are applied into the emitted ELF bytes by the tool.
 *    THERE IS NO RUNTIME RELOCATION and no runtime PE loader.
 *  - Every static import of an embedded module is resolved by the tool at link time:
 *      system DLL        -> IAT slot = symbol __aw_<module>_<func>   (as today)
 *      embedded DLL      -> IAT slot = absolute address (target base + export RVA)
 *      forwarded export  -> chased by the tool to its final target (embedded address or system
 *                           symbol). A forwarder to a DLL that is neither embedded nor system,
 *                           or an import of a name an embedded DLL does not export, is a
 *                           LINK-TIME ERROR (tool dies), never a runtime NULL.
 *  - Delay-load descriptors: targets that are system DLLs are bound statically (as today).
 *    Targets that are EMBEDDED modules are NOT bound: the IAT keeps the (relocated) original
 *    thunk addresses, so the PE's own `__delayLoadHelper2` runs. That helper lives inside the
 *    PE (MinGW/MSVC link it in) and calls LoadLibrary (all variants) and GetProcAddress, which resolve embedded
 *    modules first. The runtime (Agent B) owns the failure path: a miss returns NULL /
 *    ERROR_MOD_NOT_FOUND (126), and with ANYWIN_STRICT=1 logs the exact module name.
 *  - Resolution order at runtime, for LoadLibrary, GetModuleHandle, GetProcAddress, FreeLibrary (all variants):
 *    embedded modules (MOD_APP) first, then the native fake system modules (MOD_NATIVE_FAKE).
 *    MOD_SYSTEM is RESERVED for a future --real-system-dlls mode: declared, never populated.
 *  - HMODULE of an embedded module == its `base` (address of its PE headers, which stay mapped).
 *  - COM (DllGetClassObject / CoCreateInstance) is OUT OF SCOPE.
 *
 * SYMBOLS emitted by the tool into the generated image.S (always, even with --no-dlls):
 *    const aw_module  __aw_modules[];   index 0 is ALWAYS the exe
 *    const uint32_t   __aw_nmodules;
 *  Legacy symbols stay valid and describe the exe only: __aw_image_base, __aw_image_size,
 *  __aw_image_entry, __aw_image_subsystem.
 */
#ifndef AW_MODTAB_H
#define AW_MODTAB_H
#include <stdint.h>

enum aw_mod_class {
    MOD_APP = 0,         /* embedded PE image (the exe or a relinked DLL); only class the tool emits */
    MOD_SYSTEM = 1,      /* RESERVED: real system DLL (future --real-system-dlls). Unused. */
    MOD_NATIVE_FAKE = 2  /* runtime-emulated system module (the existing kernel32.c fakes); never in __aw_modules */
};

enum {
    AW_MODF_EXE = 1,     /* the program itself (index 0) */
    AW_MODF_DLL = 2,     /* a relinked DLL */
    AW_MODF_STATIC = 4   /* in the exe's static import closure: loaded at process start; others load on demand */
};

/* why a module is in the image (also printed by `anywin --list`) */
enum { AW_WHY_EXE = 0, AW_WHY_IMPORT = 1, AW_WHY_STRING = 2, AW_WHY_BUNDLE = 3, AW_WHY_BUNDLE_ALL = 4 };

typedef struct aw_module {
    uint32_t cls;                     /* enum aw_mod_class: always MOD_APP in the emitted table */
    uint32_t flags;                   /* AW_MODF_* */
    uint64_t base;                    /* final image base: PE headers at this VA, sections at base+rva */
    uint32_t size;                    /* SizeOfImage */
    uint32_t entry_rva;               /* exe: AddressOfEntryPoint. DLL: DllMain (CRT startup) or 0 = none */
    const char *name;                 /* basename as found on disk ("Foo.dll"; the exe's own name at [0]) */
    uint32_t export_rva, export_size; /* data directory 0 (0 if none). Forwarders are strings inside it. */
    uint32_t pdata_rva, pdata_size;   /* data directory 3 (RUNTIME_FUNCTION table; may be 0) */
    uint32_t tls_rva, tls_size;       /* data directory 9 (IMAGE_TLS_DIRECTORY64; VAs already relocated) */
    uint32_t why;                     /* AW_WHY_* */
    uint32_t ndeps;                   /* embedded modules this one statically imports (not delay-load) */
    const uint32_t *deps;             /* their indices in __aw_modules, import order, no dups, no self */
    uint64_t reserved;                /* 0 */
} aw_module;

extern const aw_module __aw_modules[];
extern const uint32_t __aw_nmodules;

/* DllMain ordering (computed by the runtime, not the tool): post-order DFS over `deps`, import
 * order, dependencies first, for ATTACH; reverse of the attach order for DETACH. Static
 * (AW_MODF_STATIC) modules attach at startup before the exe's TLS callbacks/entry point (exe's
 * own entry is NOT called through DllMain); others attach on LoadLibrary with their not-yet-loaded
 * deps first. lpvReserved: non-NULL for static attach and for DETACH at process exit, NULL
 * otherwise. */
#endif
