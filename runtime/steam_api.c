/* steam_api64: the Steamworks client API over the running native Linux Steam client.
 *
 * The bundled Windows steam_api64.dll reaches Steam through Valve's Windows IPC, which has no
 * counterpart outside Wine, so the exported entry points forward to the native steamclient.so.
 * Nothing synthesizes an ownership, identity or language value: the client's answer is returned.
 *
 * FindOrCreateUserInterface returns a shim whose vtable holds generated thunks that shift the
 * Windows argument registers into the SysV ones and jump to the same native vtable slot, so every
 * method of every interface reaches the client. The thunks assume scalar/pointer arguments and
 * returns; the float- and double-taking ISteamUserStats methods and GetSteamID (CSteamID by hidden
 * return pointer) get dedicated thunks. The hidden-return thunk implements the MSVC x64 member ABI
 * (this in rcx, result buffer in rdx), which is what the games this targets are built with.
 * steamclient.so is dlopen'ed; see AGENTS.md. */
#include "aw.h"
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sys/mman.h>

#pragma weak dlopen
#pragma weak dlsym
#pragma weak _DYNAMIC
extern char _DYNAMIC[] __attribute__((weak));

/* tool/anywin.c defines this (--defsym) only for a relink with --steam. A program that is dynamic
 * for another reason (OpenGL, Vulkan) must still not reach the Steam client unless the user asked
 * for it, so the flag is checked before anything is loaded. */
extern char __anywin_steam[] __attribute__((weak));

#define STEAM_MS __attribute__((ms_abi))

typedef unsigned int HSteamPipe;
typedef unsigned int HSteamUser;

typedef void *(*CreateInterfaceFn)(const char *, int *);
typedef unsigned int (*CreatePipeFn)(void *);
typedef int (*ReleasePipeFn)(void *, unsigned int);
typedef unsigned int (*ConnectFn)(void *, unsigned int);
typedef void (*ReleaseUserFn)(void *, unsigned int, unsigned int);
typedef void *(*GenericFn)(void *, unsigned int, unsigned int, const char *);
typedef void (*RunFrameFn)(void *);
typedef unsigned int (*AppIdFn)(void *);

typedef struct {
    HSteamUser m_hSteamUser;
    int m_iCallback;
    unsigned char *m_pubParam;
    int m_cubParam;
} CallbackMsg_t;

typedef int (*BGetCallbackFn)(unsigned int, CallbackMsg_t *, int *);
typedef int (*FreeLastCallbackFn)(unsigned int);

/* ESteamAPIInitResult, steam_api.h */
enum {
    INIT_OK = 0,
    INIT_FAILED = 1,
    INIT_NO_CLIENT = 2,
    INIT_VERSION_MISMATCH = 3,
};

#define STEAM_ERR_MAX 1024 /* the error buffer every exported entry point takes */
#define CTX_DATA_OFF 0x10  /* native interface pointer stored behind the shim data */

static void *g_lib;
static void *g_client;
static void **g_client_vt;
static HSteamPipe g_pipe;
static HSteamUser g_user;
static _Atomic int g_inited;
static unsigned long long g_steamid;
static BGetCallbackFn p_BGetCallback;
static FreeLastCallbackFn p_FreeLastCallback;
static pthread_mutex_t g_state_lock = PTHREAD_MUTEX_INITIALIZER;

/* SteamInternal_ContextInit keeps a generation counter so accessors re-run after Shutdown. */
static unsigned long g_ctx_generation = 1;

/* ---- ms_abi -> SysV forwarding thunks --------------------------------- */
#define FWD_SLOTS 192

static void **g_fwd_vt;
static void *g_fp_slot[3]; /* ISteamUserStats slots 3-5, which may carry a float and/or double */
static void *g_sret_slot;  /* ISteamUser::GetSteamID, which returns CSteamID by hidden pointer */
static void *g_thunk_mem;
static size_t g_thunk_bytes;

static unsigned char *put_bytes(unsigned char *p, const void *b, size_t n)
{
    memcpy(p, b, n);
    return p + n;
}
#define EMIT(...)                                                                                          \
    do {                                                                                                   \
        static const unsigned char bytes_[] = {__VA_ARGS__};                                               \
        p = put_bytes(p, bytes_, sizeof bytes_);                                                           \
    } while (0)

/* Windows x64: this=rcx, arg1=rdx, arg2=r8, arg3=r9, arg4=[rsp+0x28], arg5=[rsp+0x30], ...
 * SysV x64:     this=rdi, arg1=rsi, arg2=rdx, arg3=rcx, arg4=r8, arg5=r9, arg6=[rsp+8], ...
 *
 * The stack arguments are not rewritten in place: [rsp+0x28] belongs to the caller when the
 * method takes fewer than four stack arguments. The thunk builds a private SysV frame below the
 * return address, copies the eight possible stack arguments there, saves the registers Windows
 * makes callee-saved (rdi, rsi, xmm6-xmm15) and returns through a shared restore stub that puts
 * rsp and those registers back. The caller's frame is never touched. */
static unsigned char *emit_xmm_mem(unsigned char *p, int store, int reg, uint32_t disp)
{
    unsigned char op[4];
    int n = 0;
    op[n++] = 0xf3;
    if (reg >= 8)
        op[n++] = 0x44; /* REX.R */
    op[n++] = 0x0f;
    op[n++] = store ? 0x7f : 0x6f; /* movdqu m128,xmm / movdqu xmm,m128 */
    p = put_bytes(p, op, (size_t)n);
    unsigned char modrm = (unsigned char)(0x84 | ((reg & 7) << 3)); /* [rsp+disp32] */
    p = put_bytes(p, &modrm, 1);
    unsigned char sib = 0x24;
    p = put_bytes(p, &sib, 1);
    p = put_bytes(p, &disp, sizeof disp);
    return p;
}

/* Steamworks has exactly two methods with floating-point arguments: ISteamUserStats::SetStat
 * (const char *, float) and UpdateAvgRateStat (const char *, float, double), and their game-server
 * counterparts. Windows passes those by position (float in xmm2, double in xmm3) while SysV packs
 * them (xmm0, xmm1), so those slots need the extra two moves below. Emitting them together with
 * the normal integer shuffle keeps every slot safe whether it is the float form or an integer /
 * pointer method that occupies the same index in another interface version. */
static unsigned char *emit_thunk(unsigned char *p, unsigned slot, void *restore, int fp)
{
    uint32_t off = slot * 8;
    uint64_t restore_addr = (uint64_t)(uintptr_t)restore;

    EMIT(0x48, 0x81, 0xec, 0x20, 0x01, 0x00, 0x00); /* sub rsp,0x120 */
    for (int j = 0; j < 8; j++) {
        /* mov rax,[rsp+0x158+8j]  (caller's stack arguments, above our frame) */
        EMIT(0x48, 0x8b, 0x84, 0x24);
        uint32_t src = 0x158 + 8 * j;
        p = put_bytes(p, &src, sizeof src);
        /* mov [rsp+0x08+8j],rax  (SysV stack arguments) */
        EMIT(0x48, 0x89, 0x84, 0x24);
        uint32_t dst = 0x08 + 8 * j;
        p = put_bytes(p, &dst, sizeof dst);
    }
    EMIT(0x48, 0x8d, 0x84, 0x24, 0x20, 0x01, 0x00, 0x00); /* lea rax,[rsp+0x120] */
    EMIT(0x48, 0x89, 0x44, 0x24, 0x48);                   /* mov [rsp+0x48],rax (entry rsp) */
    EMIT(0x48, 0x89, 0x7c, 0x24, 0x50);                   /* mov [rsp+0x50],rdi */
    EMIT(0x48, 0x89, 0x74, 0x24, 0x58);                   /* mov [rsp+0x58],rsi */
    for (int r = 6; r < 16; r++)
        p = emit_xmm_mem(p, 1, r, 0x60 + 16 * (uint32_t)(r - 6)); /* movdqu [rsp+..],xmm */
    EMIT(0x48, 0xb8); /* movabs rax,restore */
    p = put_bytes(p, &restore_addr, sizeof restore_addr);
    EMIT(0x48, 0x89, 0x04, 0x24); /* mov [rsp],rax */

    /* The shim (rcx) holds the native object at +8. Load the method while keeping the object
     * for `this`: the frame setup above clobbered rax, so the object is read now. */
    EMIT(0x4c, 0x8b, 0x59, 0x08); /* mov r11,[rcx+8]  native object */
    EMIT(0x4c, 0x89, 0xd8);       /* mov rax,r11 */
    EMIT(0x4d, 0x8b, 0x1b);       /* mov r11,[r11]    native vtable */
    EMIT(0x4d, 0x8b, 0x9b);       /* mov r11,[r11+off] */
    p = put_bytes(p, &off, sizeof off);

    EMIT(0x48, 0x89, 0xc7);             /* mov rdi,rax (this = native object) */
    EMIT(0x48, 0x89, 0xd6);             /* mov rsi,rdx (arg1) */
    EMIT(0x4c, 0x89, 0xc2);             /* mov rdx,r8  (arg2) */
    EMIT(0x4c, 0x89, 0xc9);             /* mov rcx,r9  (arg3) */
    if (fp) {
        EMIT(0x0f, 0x28, 0xc2);         /* movaps xmm0,xmm2 (float in argument position 2) */
        EMIT(0x0f, 0x28, 0xcb);         /* movaps xmm1,xmm3 (double in argument position 3) */
    }
    /* The frame is 0x120 below the entry rsp, so the caller's stack arguments are at +0x148/+0x150. */
    EMIT(0x4c, 0x8b, 0x84, 0x24, 0x48, 0x01, 0x00, 0x00); /* mov r8,[rsp+0x148] (arg4) */
    EMIT(0x4c, 0x8b, 0x8c, 0x24, 0x50, 0x01, 0x00, 0x00); /* mov r9,[rsp+0x150] (arg5) */
    EMIT(0x41, 0xff, 0xe3);             /* jmp r11 */
    return p;
}

/* ISteamUser::GetSteamID returns CSteamID, a class with user-defined constructors. The Windows x64
 * ABI returns such a value through a hidden pointer the caller passes in rdx (rcx still holds
 * `this`), whereas the native SysV method returns the 64-bit SteamID in rax. The generic thunk
 * ignores rdx, so the Windows caller would read uninitialised memory. This variant keeps the hidden
 * pointer across the native call and stores rax through it.
 *
 * The frame is below the return address and never touches the caller's stack. 0xb8 keeps rsp
 * 16-byte aligned for the native call while holding the hidden pointer, the Windows callee-saved
 * rdi and rsi, and the Windows callee-saved xmm6-xmm15 (all of which the SysV method may clobber).
 * Layout: [rsp] hidden pointer, [rsp+8] rdi, [rsp+0x10..0xb0) xmm6-xmm15, [rsp+0xb0] rsi. */
static unsigned char *emit_sret_thunk(unsigned char *p, unsigned slot)
{
    uint32_t off = slot * 8;
    EMIT(0x48, 0x81, 0xec, 0xb8, 0x00, 0x00, 0x00); /* sub rsp,0xb8 */
    EMIT(0x48, 0x89, 0x14, 0x24);                   /* mov [rsp],rdx      hidden result pointer */
    EMIT(0x48, 0x89, 0x7c, 0x24, 0x08);             /* mov [rsp+8],rdi    Windows callee-saved */
    EMIT(0x48, 0x89, 0xb4, 0x24, 0xb0, 0x00, 0x00, 0x00); /* mov [rsp+0xb0],rsi Windows callee-saved */
    for (int r = 6; r < 16; r++)
        p = emit_xmm_mem(p, 1, r, 0x10 + 16 * (uint32_t)(r - 6)); /* movdqu [rsp+..],xmm */
    /* The shim holds the native object at +8; its own vtable at +0 is the wrapped table this thunk
     * already lives in, so the method must be read through the native object, exactly as the generic
     * thunk does, or the call would land back on this thunk. */
    EMIT(0x4c, 0x8b, 0x59, 0x08); /* mov r11,[rcx+8]   native object */
    EMIT(0x4c, 0x89, 0xdf);       /* mov rdi,r11       this = native object */
    EMIT(0x4d, 0x8b, 0x1b);       /* mov r11,[r11]     native vtable */
    EMIT(0x4d, 0x8b, 0x9b);       /* mov r11,[r11+off] native method */
    p = put_bytes(p, &off, sizeof off);
    EMIT(0x41, 0xff, 0xd3);       /* call r11 */
    EMIT(0x48, 0x8b, 0x14, 0x24); /* mov rdx,[rsp]     reload the hidden pointer */
    EMIT(0x48, 0x89, 0x02);       /* mov [rdx],rax     write the native result */
    EMIT(0x48, 0x89, 0xd0);       /* mov rax,rdx       return the buffer, as MSVC does */
    for (int r = 6; r < 16; r++)
        p = emit_xmm_mem(p, 0, r, 0x10 + 16 * (uint32_t)(r - 6)); /* movdqu xmm,[rsp+..] */
    EMIT(0x48, 0x8b, 0xb4, 0x24, 0xb0, 0x00, 0x00, 0x00); /* mov rsi,[rsp+0xb0] */
    EMIT(0x48, 0x8b, 0x7c, 0x24, 0x08);             /* mov rdi,[rsp+8] */
    EMIT(0x48, 0x81, 0xc4, 0xb8, 0x00, 0x00, 0x00); /* add rsp,0xb8 */
    EMIT(0xc3);                   /* ret */
    return p;
}

static int build_forwarders(void)
{
    if (g_fwd_vt)
        return 1;
    /* One thunk is ~320 bytes (it saves 10 XMM registers and the SysV frame); a generous slot
     * keeps the code generator from writing past the mapping if emit_thunk grows again. The
     * used length is checked below, so under-allocating is a clean failure, not memory damage. */
    const size_t per_slot = 512;
    size_t bytes = FWD_SLOTS * per_slot + 512;
    void *mem = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED)
        return 0;
    void **vt = malloc(FWD_SLOTS * sizeof *vt);
    if (!vt) {
        munmap(mem, bytes);
        return 0;
    }

    /* Shared return path. On entry rsp points at the first SysV stack argument (the native
     * function's ret popped the stub address); everything saved by the thunk is 8 bytes lower. */
    unsigned char *p = mem;
    for (int r = 6; r < 16; r++)
        p = emit_xmm_mem(p, 0, r, 0x58 + 16 * (uint32_t)(r - 6)); /* movdqu xmm,[rsp+..] */
    EMIT(0x48, 0x8b, 0x7c, 0x24, 0x48); /* mov rdi,[rsp+0x48] */
    EMIT(0x48, 0x8b, 0x74, 0x24, 0x50); /* mov rsi,[rsp+0x50] */
    EMIT(0x48, 0x8b, 0x64, 0x24, 0x40); /* mov rsp,[rsp+0x40] */
    EMIT(0xc3);                         /* ret */
    for (int i = 0; i < FWD_SLOTS; i++) {
        if ((size_t)(p - (unsigned char *)mem) + per_slot > bytes) {
            munmap(mem, bytes);
            free(vt);
            return 0;
        }
        vt[i] = p;
        p = emit_thunk(p, (unsigned)i, mem, 0);
    }
    void *fp[3] = {NULL, NULL, NULL};
    for (int k = 0; k < 3; k++) {
        if ((size_t)(p - (unsigned char *)mem) + per_slot > bytes) {
            munmap(mem, bytes);
            free(vt);
            return 0;
        }
        fp[k] = p; /* native slots 3, 4 and 5 */
        p = emit_thunk(p, (unsigned)(3 + k), mem, 1);
    }
    /* ISteamUser::GetSteamID (slot 2) returns CSteamID through a Windows hidden pointer. */
    if ((size_t)(p - (unsigned char *)mem) + per_slot > bytes) {
        munmap(mem, bytes);
        free(vt);
        return 0;
    }
    void *sret = p;
    p = emit_sret_thunk(p, 2);
    size_t used = (size_t)(p - (unsigned char *)mem);
    size_t page = 4096;
    size_t mapped = (used + page - 1) & ~(page - 1);
    if (mprotect(mem, mapped, PROT_READ | PROT_EXEC) != 0) {
        munmap(mem, bytes);
        free(vt);
        return 0;
    }
    __builtin___clear_cache((char *)mem, (char *)p);
    g_fwd_vt = vt;
    for (int k = 0; k < 3; k++)
        g_fp_slot[k] = fp[k];
    g_sret_slot = sret;
    g_thunk_mem = mem;
    g_thunk_bytes = mapped;
    return 1;
}

/* The shim is what the game sees. Its first member is the vptr the game reads; the thunks get the
 * native object from the second member. */
typedef struct {
    void **vtable;
    void *native;
    char *version;
} steam_iface;

#define MAX_IFACE 64
static struct { char *version; steam_iface *shim; } g_ifaces[MAX_IFACE];
static int g_niface;

/* "SteamUser023" is ISteamUser; "SteamUserStats..." is not, and neither are the uppercase macro
 * names. Only the version the game actually requests gets the GetSteamID hidden-return thunk. */
static int is_steam_user_version(const char *version)
{
    return !strncmp(version, "SteamUser", 9) && version[9] >= '0' && version[9] <= '9';
}

static steam_iface *wrap_interface(void *native, const char *version)
{
    steam_iface *s = calloc(1, sizeof *s);
    if (!s)
        return NULL;
    s->version = strdup(version);
    if (!s->version) {
        free(s);
        return NULL;
    }
    s->native = native;
    /* A per-interface vtable lets the float-taking stats methods get a shuffle that also moves the
     * FP registers. Slots 3-5 cover both possible ISteamUserStats layouts (with or without the
     * private RequestCurrentStats slot): the extra moves are harmless for an integer method.
     * ISteamUser's GetSteamID (slot 2) returns CSteamID and needs the hidden-return thunk. */
    void **vt = malloc(FWD_SLOTS * sizeof *vt);
    if (!vt) {
        free(s->version);
        free(s);
        return NULL;
    }
    memcpy(vt, g_fwd_vt, FWD_SLOTS * sizeof *vt);
    if (!strncmp(version, "STEAMUSERSTATS_INTERFACE_VERSION", 32))
        for (int k = 0; k < 3; k++)
            vt[3 + k] = g_fp_slot[k];
    else if (is_steam_user_version(version))
        vt[2] = g_sret_slot;
    s->vtable = vt;
    return s;
}

/* ---- loading the native client --------------------------------------- */
static int load_client(void)
{
    if (g_client)
        return 1;
    if (!_DYNAMIC || !dlopen || !dlsym) {
        TRACE("steam: this build is static; Steam needs a dynamic ELF");
        return 0;
    }

    char p1[4096], p2[4096], p3[4096];
    const char *home = getenv("HOME");
    const char *over = getenv("ANYWIN_STEAMCLIENT");
    const char *c[8];
    int n = 0;
    if (over && *over)
        c[n++] = over;
    if (home) {
        snprintf(p1, sizeof p1, "%s/.local/share/Steam/linux64/steamclient.so", home);
        c[n++] = p1;
        snprintf(p2, sizeof p2, "%s/.local/share/Steam/steamrt64/steamclient.so", home);
        c[n++] = p2;
        snprintf(p3, sizeof p3, "%s/.steam/steam/linux64/steamclient.so", home);
        c[n++] = p3;
    }
    c[n++] = "steamclient.so";
    c[n] = NULL;
    const char *loaded = NULL;
    for (int i = 0; c[i] && !g_lib; i++) {
        g_lib = dlopen(c[i], RTLD_NOW | RTLD_LOCAL);
        if (g_lib)
            loaded = c[i];
        else
            TRACE("steam: dlopen %s failed: %s", c[i], dlerror());
    }
    if (!g_lib)
        return 0;
    TRACE("steam: loaded %s", loaded);

    CreateInterfaceFn ci = (CreateInterfaceFn)dlsym(g_lib, "CreateInterface");
    if (!ci)
        return 0;

    static const char *vers[] = {"SteamClient021", "SteamClient020", "SteamClient022",
                                 "SteamClient023", "SteamClient019", NULL};
    for (int i = 0; vers[i] && !g_client; i++) {
        int rc = -1;
        void *p = ci(vers[i], &rc);
        if (p && rc == 0)
            g_client = p;
    }
    if (!g_client)
        return 0;

    g_client_vt = *(void ***)g_client;
    p_BGetCallback = (BGetCallbackFn)dlsym(g_lib, "Steam_BGetCallback");
    p_FreeLastCallback = (FreeLastCallbackFn)dlsym(g_lib, "Steam_FreeLastCallback");
    TRACE("steam: connected client %p", g_client);
    return 1;
}

/* The Windows DLL reads the app id from SteamAppId (set by the Steam client when it launches a
 * game) or steam_appid.txt next to the executable. There is deliberately no built-in default. */
static unsigned int read_appid(char *err, size_t errlen)
{
    const char *e = getenv("SteamAppId");
    if (e && *e) {
        unsigned int v = (unsigned int)strtoul(e, NULL, 10);
        if (v)
            return v;
    }
    FILE *f = fopen("steam_appid.txt", "r");
    if (f) {
        char buf[64] = {0};
        fread(buf, 1, sizeof buf - 1, f);
        fclose(f);
        unsigned int v = (unsigned int)strtoul(buf, NULL, 10);
        if (v)
            return v;
        if (err)
            snprintf(err, errlen, "steam_appid.txt does not contain an app id");
        return 0;
    }
    if (err)
        snprintf(err, errlen, "steam_appid.txt is missing and SteamAppId is not set");
    return 0;
}

static void release_pipe(HSteamPipe pipe, HSteamUser user)
{
    if (!g_client_vt || !g_client)
        return;
    if (user)
        ((ReleaseUserFn)g_client_vt[4])(g_client, pipe, user);
    if (pipe)
        ((ReleasePipeFn)g_client_vt[1])(g_client, pipe);
}

/* ---- exported steam_api64 entry points ------------------------------- */
API(steam_api64, int, SteamInternal_SteamAPI_Init, (const char *versions, char *errmsg))
{
    if (errmsg)
        errmsg[0] = 0;
    pthread_mutex_lock(&g_state_lock);
    if (g_inited) {
        pthread_mutex_unlock(&g_state_lock);
        return INIT_OK;
    }
    if (!__anywin_steam) {
        TRACE("steam: not linked in; relink with --steam");
        if (errmsg)
            snprintf(errmsg, STEAM_ERR_MAX, "Steam support was not linked in; relink with --steam");
        pthread_mutex_unlock(&g_state_lock);
        return INIT_NO_CLIENT;
    }

    if (!_DYNAMIC) {
        TRACE("steam: this build is static; Steam needs a dynamic ELF");
        if (errmsg)
            snprintf(errmsg, STEAM_ERR_MAX,
                     "Steam needs a dynamic ELF; this build is static, so omit --static");
        pthread_mutex_unlock(&g_state_lock);
        return INIT_NO_CLIENT;
    }
    unsigned int appid = read_appid(errmsg, STEAM_ERR_MAX);
    if (!appid) {
        pthread_mutex_unlock(&g_state_lock);
        return INIT_FAILED;
    }
    if (!build_forwarders()) {
        if (errmsg)
            snprintf(errmsg, STEAM_ERR_MAX, "could not build the interface forwarders");
        pthread_mutex_unlock(&g_state_lock);
        return INIT_FAILED;
    }
    if (!load_client()) {
        if (errmsg)
            snprintf(errmsg, STEAM_ERR_MAX, "%s",
                     !_DYNAMIC ? "Steam needs a dynamic ELF; this build is static, so omit --static"
                               : "Steam is not running (steamclient.so not found)");
        pthread_mutex_unlock(&g_state_lock);
        return INIT_NO_CLIENT;
    }

    HSteamPipe pipe = ((CreatePipeFn)g_client_vt[0])(g_client);
    if (!pipe) {
        if (errmsg)
            snprintf(errmsg, STEAM_ERR_MAX, "could not create a Steam pipe");
        pthread_mutex_unlock(&g_state_lock);
        return INIT_NO_CLIENT;
    }
    HSteamUser user = ((ConnectFn)g_client_vt[2])(g_client, pipe);
    if (!user) {
        release_pipe(pipe, 0);
        if (errmsg)
            snprintf(errmsg, STEAM_ERR_MAX, "Steam is running but no user is logged on");
        pthread_mutex_unlock(&g_state_lock);
        return INIT_NO_CLIENT;
    }

    /* The SDK passes the NUL-separated list of interface versions it was compiled against. Ask the
     * client for every one of them: a missing interface is exactly the version mismatch the real
     * DLL reports, and it is also how the SteamUtils version is discovered. */
    void *utils = NULL;
    if (versions && *versions) {
        for (const char *v = versions; *v; v += strlen(v) + 1) {
            void *iface = ((GenericFn)g_client_vt[12])(g_client, user, pipe, v);
            if (!iface) {
                release_pipe(pipe, user);
                if (errmsg)
                    snprintf(errmsg, STEAM_ERR_MAX, "Steam client does not provide %s", v);
                pthread_mutex_unlock(&g_state_lock);
                return INIT_VERSION_MISMATCH;
            }
            if (!utils && !strncmp(v, "SteamUtils", 10))
                utils = iface;
        }
    }
    if (!utils)
        utils = ((GenericFn)g_client_vt[12])(g_client, user, pipe, "SteamUtils011");
    if (!utils) {
        release_pipe(pipe, user);
        if (errmsg)
            snprintf(errmsg, STEAM_ERR_MAX, "Steam client does not provide SteamUtils");
        pthread_mutex_unlock(&g_state_lock);
        return INIT_VERSION_MISMATCH;
    }

    /* ISteamUtils::GetAppID is slot 8 (after the two "seconds since" calls, universe, server
     * time, country, image size, image data and battery power). */
    unsigned int client_appid = ((AppIdFn)(*(void ***)utils)[8])(utils);
    if (client_appid != appid) {
        release_pipe(pipe, user);
        if (errmsg)
            snprintf(errmsg, STEAM_ERR_MAX, "app id mismatch: game has %u, Steam client has %u", appid,
                     client_appid);
        pthread_mutex_unlock(&g_state_lock);
        return INIT_FAILED;
    }

    void *u = ((GenericFn)g_client_vt[12])(g_client, user, pipe, "SteamUser023");
    if (u)
        g_steamid = ((unsigned long long (*)(void *))(*(void ***)u)[2])(u);

    g_pipe = pipe;
    g_user = user;
    g_inited = 1;
    TRACE("steam: init ok appid=%u user=%u steamid=%llu", appid, user, g_steamid);
    pthread_mutex_unlock(&g_state_lock);
    return INIT_OK;
}

API(steam_api64, void *, SteamInternal_ContextInit, (void *data))
{
    if (!data)
        return NULL;
    void **d = data;
    /* Layout: { void (*fn)(void *ctx); uintptr_t generation; void *ctx; } */
    if (d[1] != (void *)g_ctx_generation || !d[2]) {
        if (d[0])
            ((void(STEAM_MS *)(void *))d[0])((char *)data + CTX_DATA_OFF);
        d[1] = (void *)g_ctx_generation;
    }
    return (char *)data + CTX_DATA_OFF;
}

API(steam_api64, void *, SteamInternal_FindOrCreateUserInterface, (HSteamUser user, const char *version))
{
    if (!version)
        return NULL;
    pthread_mutex_lock(&g_state_lock);
    if (!g_inited || !g_client) {
        pthread_mutex_unlock(&g_state_lock);
        return NULL;
    }
    for (int i = 0; i < g_niface; i++)
        if (!strcmp(g_ifaces[i].version, version)) {
            void *p = g_ifaces[i].shim;
            pthread_mutex_unlock(&g_state_lock);
            return p;
        }

    void *native = ((GenericFn)g_client_vt[12])(g_client, user, g_pipe, version);
    if (!native) {
        TRACE("steam: no native interface for %s", version);
        pthread_mutex_unlock(&g_state_lock);
        return NULL;
    }
    steam_iface *s = wrap_interface(native, version);
    if (!s) {
        pthread_mutex_unlock(&g_state_lock);
        return NULL;
    }
    if (g_niface < MAX_IFACE) {
        g_ifaces[g_niface].version = s->version;
        g_ifaces[g_niface].shim = s;
        g_niface++;
    } else {
        /* The cache is full; do not return a shim the next lookup cannot find. */
        free(s->version);
        free(s);
        pthread_mutex_unlock(&g_state_lock);
        return NULL;
    }
    TRACE("steam: interface %s -> %p", version, native);
    pthread_mutex_unlock(&g_state_lock);
    return s;
}

API(steam_api64, unsigned int, SteamAPI_GetHSteamUser, (void)) { return g_user; }

API(steam_api64, unsigned int, SteamAPI_GetHSteamPipe, (void)) { return g_pipe; }

/* ---- callbacks -------------------------------------------------------- */
/* CCallbackBase layout on x64: vptr, uint8 m_nCallbackFlags, 3 bytes padding, int m_iCallback.
 * The real DLL sets k_ECallbackFlagsRegistered so a destroyed callback unregisters itself. */
typedef struct {
    void **vtable;
    unsigned char flags;
    unsigned char pad[3];
    int callback_id;
} ccallback_base;

typedef struct cb_entry {
    void *cb;
    int id;
    int busy;
    int removed;
    int waiters;
    pthread_t owner;
    struct cb_entry *next;
} cb_entry;

static cb_entry *g_cbs;
/* Written by the thread inside RunCallbacks and read by SteamAPI_Shutdown from any thread, so they
 * are atomic: a plain read of a value another thread is writing is undefined behaviour. */
static _Atomic int g_dispatching;
/* A callback asked to shut down while the dispatch still owns the pipe; RunCallbacks releases the
 * pipe and the user once its message loop has finished with them. */
static _Atomic int g_shutdown_pending;
static _Atomic pthread_t g_dispatch_thread;
static pthread_mutex_t g_cb_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cb_cond = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t g_run_lock = PTHREAD_MUTEX_INITIALIZER;

/* Free every entry no dispatch or unregister is using. An entry that is busy is freed by the
 * dispatch that holds it; one with a waiter is freed by UnregisterCallback after it wakes. Called
 * with g_cb_lock held. */
static void cb_shutdown_locked(void)
{
    cb_entry **pp = &g_cbs;
    while (*pp) {
        cb_entry *e = *pp;
        e->removed = 1;
        if (!e->busy && e->waiters == 0) {
            *pp = e->next;
            free(e);
        } else {
            pp = &e->next;
        }
    }
}

static void cb_unlink_locked(cb_entry *e)
{
    cb_entry **pp = &g_cbs;
    while (*pp && *pp != e)
        pp = &(*pp)->next;
    if (*pp)
        *pp = e->next;
    free(e);
}

API(steam_api64, void, SteamAPI_RegisterCallback, (void *cb, int id))
{
    if (!cb)
        return;
    ccallback_base *base = cb;
    pthread_mutex_lock(&g_cb_lock);
    cb_entry *e = g_cbs;
    for (; e; e = e->next)
        if (e->cb == cb) {
            e->id = id;
            e->removed = 0;
            break;
        }
    if (!e) {
        e = calloc(1, sizeof *e);
        if (e) {
            e->cb = cb;
            e->id = id;
            e->next = g_cbs;
            g_cbs = e;
        }
    }
    if (e)
        base->flags |= 0x01; /* k_ECallbackFlagsRegistered */
    pthread_mutex_unlock(&g_cb_lock);
}

API(steam_api64, void, SteamAPI_UnregisterCallback, (void *cb))
{
    if (!cb)
        return;
    ccallback_base *base = cb;
    pthread_mutex_lock(&g_cb_lock);
    for (cb_entry *e = g_cbs; e; e = e->next)
        if (e->cb == cb) {
            e->removed = 1;
            e->waiters++;
            /* Wait until a dispatch that already holds this callback is done; the game frees the
             * object as soon as this returns. A callback unregistering itself must not wait. */
            while (e->busy && !pthread_equal(e->owner, pthread_self()))
                pthread_cond_wait(&g_cb_cond, &g_cb_lock);
            e->waiters--;
            /* Free only when no other unregister is still parked on this entry, or it would read
             * the freed entry after the broadcast. */
            if (!e->busy && e->waiters == 0)
                cb_unlink_locked(e);
            break;
        }
    base->flags &= (unsigned char)~0x01;
    pthread_mutex_unlock(&g_cb_lock);
}

static void dispatch_callback(CallbackMsg_t *msg)
{
    /* Collect every matching registration under g_cb_lock (growing on demand) and mark it busy so
     * UnregisterCallback cannot free it mid-dispatch; invoke them with the lock released. */
    pthread_t self = pthread_self();
    size_t cap = 8, nh = 0;
    cb_entry **hits = malloc(cap * sizeof *hits);
    if (!hits)
        return;

    pthread_mutex_lock(&g_cb_lock);
    for (cb_entry *e = g_cbs; e; e = e->next)
        if (!e->removed && e->id == msg->m_iCallback) {
            if (nh == cap) {
                size_t ncap = cap * 2;
                cb_entry **grown = realloc(hits, ncap * sizeof *grown);
                if (!grown)
                    break; /* out of memory: dispatch the entries already marked busy */
                hits = grown;
                cap = ncap;
            }
            e->busy++;
            e->owner = self;
            hits[nh++] = e;
        }
    pthread_mutex_unlock(&g_cb_lock);

    for (size_t i = 0; i < nh; i++) {
        cb_entry *e = hits[i];
        pthread_mutex_lock(&g_cb_lock);
        int removed = e->removed;
        pthread_mutex_unlock(&g_cb_lock);
        if (!removed) {
            ccallback_base *base = e->cb;
            if (base->vtable && base->vtable[0])
                ((void(STEAM_MS *)(void *, void *))base->vtable[0])(e->cb, msg->m_pubParam);
        }
        pthread_mutex_lock(&g_cb_lock);
        e->busy--;
        e->owner = (pthread_t)0;
        /* A remover waiting in UnregisterCallback frees the entry after it wakes; freeing it here
         * would leave that thread reading freed memory. Only the self-unregister case has no
         * waiter and is freed by the dispatch tail. */
        if (!e->busy && e->removed && e->waiters == 0)
            cb_unlink_locked(e);
        pthread_cond_broadcast(&g_cb_cond);
        pthread_mutex_unlock(&g_cb_lock);
    }
    free(hits);
}

API(steam_api64, void, SteamAPI_RunCallbacks, (void))
{
    pthread_mutex_lock(&g_run_lock);
    if (!g_inited || !g_client_vt) {
        pthread_mutex_unlock(&g_run_lock);
        return;
    }
    if (g_client_vt[19])
        ((RunFrameFn)g_client_vt[19])(g_client);
    if (!p_BGetCallback) {
        pthread_mutex_unlock(&g_run_lock);
        return;
    }

    atomic_store_explicit(&g_dispatch_thread, pthread_self(), memory_order_release);
    atomic_store_explicit(&g_dispatching, 1, memory_order_release);
    CallbackMsg_t msg;
    int call;
    while (p_BGetCallback(g_pipe, &msg, &call)) {
        dispatch_callback(&msg);
        if (p_FreeLastCallback)
            p_FreeLastCallback(g_pipe);
    }
    atomic_store_explicit(&g_dispatching, 0, memory_order_release);
    if (atomic_load_explicit(&g_shutdown_pending, memory_order_acquire)) {
        /* A callback asked to shut down: the pipe stayed alive so this loop could free its last
         * message against it. Release it now that the loop is done, still under g_run_lock so no
         * other pump can acquire the lock and use the pipe while it is being released. Lock order
         * run -> state matches Shutdown, which drops g_state_lock before taking g_run_lock. */
        atomic_store_explicit(&g_shutdown_pending, 0, memory_order_release);
        pthread_mutex_lock(&g_state_lock);
        if (g_inited) {
            release_pipe(g_pipe, g_user);
            g_inited = 0;
            g_pipe = 0;
            g_user = 0;
            g_steamid = 0;
            g_niface = 0;
            g_ctx_generation++;
        }
        pthread_mutex_unlock(&g_state_lock);
    }
    pthread_mutex_unlock(&g_run_lock);
}

API(steam_api64, void, SteamAPI_Shutdown, (void))
{
    int dispatching = atomic_load_explicit(&g_dispatching, memory_order_acquire);
    pthread_t dispatch_thread = atomic_load_explicit(&g_dispatch_thread, memory_order_acquire);
    if (dispatching && pthread_equal(dispatch_thread, pthread_self())) {
        /* A callback called SteamAPI_Shutdown. RunCallbacks owns g_run_lock (taking it here would
         * deadlock) and is still using the pipe to read callbacks and free the message it holds, so
         * the pipe must not be released yet: mark the shutdown and let RunCallbacks do the teardown
         * once its loop has finished. The callback entries are released under the callback lock;
         * the dispatch that is running frees the one it holds once its busy count drops. A later
         * re-init can register callbacks again. */
        pthread_mutex_lock(&g_cb_lock);
        cb_shutdown_locked();
        pthread_mutex_unlock(&g_cb_lock);
        atomic_store_explicit(&g_shutdown_pending, 1, memory_order_release);
        return;
    }
    /* g_run_lock guards RunCallbacks' use of the pipe, so take it before releasing the pipe: a
     * RunCallbacks in another thread must not be inside p_BGetCallback on it. Lock order is
     * run -> state -> cb, matching RunCallbacks and dispatch_callback. */
    pthread_mutex_lock(&g_run_lock);
    pthread_mutex_lock(&g_state_lock);
    if (!g_inited || !g_client_vt) {
        pthread_mutex_unlock(&g_state_lock);
        pthread_mutex_unlock(&g_run_lock);
        return;
    }
    release_pipe(g_pipe, g_user);
    g_inited = 0;
    g_pipe = 0;
    g_user = 0;
    g_steamid = 0;
    /* The cached shims point at interfaces tied to the released pipe/user. Keep the allocations
     * (the game may still hold the pointers) but stop serving them: a re-init fetches fresh ones. */
    g_niface = 0;
    g_ctx_generation++;
    pthread_mutex_unlock(&g_state_lock);
    pthread_mutex_lock(&g_cb_lock);
    cb_shutdown_locked();
    pthread_mutex_unlock(&g_cb_lock);
    pthread_mutex_unlock(&g_run_lock);
}
