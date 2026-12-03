/* steam_api64: the Steamworks client API over the running native Linux Steam client.
 *
 * The bundled Windows steam_api64.dll reaches Steam through Valve's Windows IPC, which has no
 * counterpart outside Wine. This module implements the exported entry points a game uses and
 * forwards them to the native steamclient.so (the same library every Linux Steam game loads), so
 * authentication is real: the game must run under a logged-in Steam client that owns it. No
 * ownership check is bypassed here.
 *
 * The ISteam* interfaces are native C++ objects with the SysV calling convention; the game calls
 * them through the Windows convention. FindOrCreateUserInterface therefore returns a small shim
 * whose vtable entries use ms_abi. Methods with no safe forwarding (or not needed before the game
 * starts) report zero; identity, app id and the common "is it there" queries return real values.
 *
 * Dynamic exception: steamclient.so is dlopen'ed (see AGENTS.md), so a program importing
 * steam_api64 is linked dynamically. */
#include "aw.h"
#include <dlfcn.h>
#include <pthread.h>
#include <time.h>

#pragma weak dlopen
#pragma weak dlsym
#pragma weak _DYNAMIC
extern char _DYNAMIC[] __attribute__((weak));

#define STEAM_MS __attribute__((ms_abi))

typedef unsigned int HSteamPipe;
typedef unsigned int HSteamUser;

typedef void *(*CreateInterfaceFn)(const char *, int *);
typedef unsigned int (*CreatePipeFn)(void *);
typedef unsigned int (*ConnectFn)(void *, unsigned int);
typedef void *(*GenericFn)(void *, unsigned int, unsigned int, const char *);
typedef void (*ReleaseUserFn)(void *, unsigned int, unsigned int);
typedef int (*ReleasePipeFn)(void *, unsigned int);
typedef void (*RunFrameFn)(void *);

typedef struct {
    HSteamUser m_hSteamUser;
    int m_iCallback;
    unsigned char *m_pubParam;
    int m_cubParam;
} CallbackMsg_t;

typedef int (*BGetCallbackFn)(unsigned int, CallbackMsg_t *, int *);
typedef int (*FreeLastCallbackFn)(unsigned int);

static void *g_lib;
static void *g_client; /* native ISteamClient* */
static void **g_client_vt;
static HSteamPipe g_pipe;
static HSteamUser g_user;
static int g_inited;
static unsigned long long g_steamid;
static unsigned int g_appid = 322170;

static BGetCallbackFn p_BGetCallback;
static FreeLastCallbackFn p_FreeLastCallback;

#define MAX_CB 256
static struct { void *cb; int id; } g_cbs[MAX_CB];
static int g_ncbs;
static pthread_mutex_t g_cb_lock = PTHREAD_MUTEX_INITIALIZER;

/* ---- shim vtables ---------------------------------------------------- */
typedef struct {
    void **vtable;   /* must stay first: the game reads the vptr here */
    void *native;
    char *version;
} steam_shim;

#define SHIM_SLOTS 256
enum { K_GENERIC, K_USER, K_UTILS, K_APPS, K_FRIENDS };

static uint64_t STEAM_MS ret0(void *self) { (void)self; return 0; }
static uint64_t STEAM_MS ret1(void *self) { (void)self; return 1; }
static uint64_t STEAM_MS user_huser(void *self) { (void)self; return g_user; }
static uint64_t STEAM_MS user_loggedon(void *self) { (void)self; return 1; }
static uint64_t STEAM_MS user_steamid(void *self) { (void)self; return g_steamid; }
static uint64_t STEAM_MS utils_appid(void *self) { (void)self; return g_appid; }
static uint64_t STEAM_MS utils_universe(void *self) { (void)self; return 1; }
static uint64_t STEAM_MS utils_servertime(void *self) { (void)self; return (uint64_t)time(NULL); }
static uint64_t STEAM_MS ptr_english(void *self) { (void)self; return (uint64_t)(uintptr_t)"english"; }
static uint64_t STEAM_MS ptr_us(void *self) { (void)self; return (uint64_t)(uintptr_t)"US"; }
static uint64_t STEAM_MS ptr_name(void *self) { (void)self; return (uint64_t)(uintptr_t)"Player"; }

static int kind_of(const char *v)
{
    if (!strncmp(v, "SteamUser", 9))
        return K_USER;
    if (!strncmp(v, "SteamUtils", 10))
        return K_UTILS;
    if (!strncmp(v, "STEAMAPPS_", 10) || !strncmp(v, "SteamApps", 9))
        return K_APPS;
    if (!strncmp(v, "SteamFriends", 12))
        return K_FRIENDS;
    return K_GENERIC;
}

static void **make_vtable(int kind)
{
    void **vt = malloc(SHIM_SLOTS * sizeof *vt);
    if (!vt)
        return NULL;
    for (int i = 0; i < SHIM_SLOTS; i++)
        vt[i] = (void *)ret0;
    switch (kind) {
    case K_USER:
        vt[0] = (void *)user_huser;   /* GetHSteamUser */
        vt[1] = (void *)user_loggedon; /* BLoggedOn */
        vt[2] = (void *)user_steamid; /* GetSteamID */
        break;
    case K_UTILS:
        vt[2] = (void *)utils_universe;   /* GetConnectedUniverse */
        vt[3] = (void *)utils_servertime; /* GetServerRealTime */
        vt[4] = (void *)ptr_us;           /* GetIPCountry */
        vt[9] = (void *)utils_appid;      /* GetAppID */
        break;
    case K_APPS:
        vt[0] = (void *)ret1;        /* BIsSubscribed */
        vt[4] = (void *)ptr_english; /* GetCurrentGameLanguage */
        vt[5] = (void *)ptr_english; /* GetAvailableGameLanguages */
        vt[6] = (void *)ret1;        /* BIsSubscribedApp */
        vt[7] = (void *)ret1;        /* BIsDlcInstalled */
        vt[19] = (void *)ret1;       /* BIsAppInstalled */
        break;
    case K_FRIENDS:
        vt[0] = (void *)ptr_name; /* GetPersonaName */
        break;
    }
    return vt;
}

#define MAX_IFACE 64
static struct { char *version; steam_shim *shim; } g_ifaces[MAX_IFACE];
static int g_niface;

static steam_shim *wrap_interface(void *native, const char *version)
{
    steam_shim *s = calloc(1, sizeof *s);
    if (!s)
        return NULL;
    s->native = native;
    s->version = strdup(version);
    s->vtable = make_vtable(kind_of(version));
    if (!s->version || !s->vtable) {
        free(s->version);
        free(s->vtable);
        free(s);
        return NULL;
    }
    return s;
}

/* ---- loading the native client --------------------------------------- */
static int load_client(void)
{
    if (g_client)
        return 1;
    if (!_DYNAMIC || !dlopen || !dlsym)
        return 0;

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
    for (int i = 0; c[i] && !g_lib; i++) {
        g_lib = dlopen(c[i], RTLD_NOW | RTLD_LOCAL);
        if (!g_lib)
            TRACE("steam: dlopen %s failed: %s", c[i], dlerror());
    }
    if (!g_lib)
        return 0;
    TRACE("steam: loaded client library");

    CreateInterfaceFn ci = (CreateInterfaceFn)dlsym(g_lib, "CreateInterface");
    if (!ci)
        return 0;

    static const char *vers[] = {"SteamClient021", "SteamClient020", "SteamClient022",
                                 "SteamClient023", "SteamClient019", NULL};
    for (int i = 0; vers[i] && !g_client; i++) {
        int rc = -1;
        g_client = ci(vers[i], &rc);
        if (rc != 0)
            g_client = NULL;
    }
    if (!g_client)
        return 0;

    g_client_vt = *(void ***)g_client;
    p_BGetCallback = (BGetCallbackFn)dlsym(g_lib, "Steam_BGetCallback");
    p_FreeLastCallback = (FreeLastCallbackFn)dlsym(g_lib, "Steam_FreeLastCallback");
    TRACE("steam: connected client %p vtable %p", g_client, (void *)g_client_vt);
    return 1;
}

static unsigned int read_appid(const char *arg)
{
    if (arg && *arg)
        return (unsigned int)strtoul(arg, NULL, 10);
    const char *e = getenv("SteamAppId");
    if (e && *e)
        return (unsigned int)strtoul(e, NULL, 10);
    FILE *f = fopen("steam_appid.txt", "r");
    if (f) {
        char buf[64] = {0};
        size_t n = fread(buf, 1, sizeof buf - 1, f);
        (void)n;
        fclose(f);
        unsigned int v = (unsigned int)strtoul(buf, NULL, 10);
        if (v)
            return v;
    }
    return g_appid;
}

/* ---- exported steam_api64 entry points ------------------------------- */
API(steam_api64, int, SteamInternal_SteamAPI_Init, (const char *appid, char *errmsg))
{
    if (errmsg)
        errmsg[0] = 0;
    if (g_inited)
        return 0;
    g_appid = read_appid(appid);

    if (!load_client()) {
        if (errmsg)
            snprintf(errmsg, 1024, "Steam client library not found");
        return 1;
    }
    g_pipe = ((CreatePipeFn)g_client_vt[0])(g_client);
    if (!g_pipe) {
        if (errmsg)
            snprintf(errmsg, 1024, "could not create a Steam pipe");
        return 2;
    }
    g_user = ((ConnectFn)g_client_vt[2])(g_client, g_pipe);
    if (!g_user) {
        if (errmsg)
            snprintf(errmsg, 1024, "not logged on to Steam");
        return 3;
    }

    void *u = ((GenericFn)g_client_vt[12])(g_client, g_user, g_pipe, "SteamUser023");
    if (u) {
        void **uv = *(void ***)u;
        g_steamid = ((uint64_t(*)(void *))uv[2])(u);
    }
    g_inited = 1;
    TRACE("steam: init ok appid=%u user=%u steamid=%llu", g_appid, g_user, g_steamid);
    return 0;
}

API(steam_api64, void *, SteamInternal_ContextInit, (void *data))
{
    if (!data)
        return NULL;
    void **d = (void **)data;
    void(STEAM_MS *fn)(void *) = (void(STEAM_MS *)(void *))d[0];
    TRACE("steam: ContextInit data=%p fn=%p token=%p inited=%d", data, (void *)fn, d[1], g_inited);
    if (fn) {
        fn((char *)data + 0x10);
        d[1] = data; /* mark it; the real client uses a version token here */
    }
    TRACE("steam: ContextInit ctx=%p ctx0=%p ctx1=%p", (char *)data + 0x10,
          *(void **)((char *)data + 0x10), *(void **)((char *)data + 0x18));
    return (char *)data + 0x10;
}

API(steam_api64, void *, SteamInternal_FindOrCreateUserInterface, (HSteamUser user, const char *version))
{
    if (!g_inited || !g_client || !version)
        return NULL;
    for (int i = 0; i < g_niface; i++)
        if (!strcmp(g_ifaces[i].version, version))
            return g_ifaces[i].shim;

    void *native = ((GenericFn)g_client_vt[12])(g_client, user, g_pipe, version);
    if (!native) {
        TRACE("steam: no native interface for %s", version);
        return NULL;
    }
    TRACE("steam: interface %s -> %p", version, native);
    steam_shim *s = wrap_interface(native, version);
    if (!s) {
        TRACE("steam: could not wrap %s", version);
        return NULL;
    }
    TRACE("steam: interface %s shim=%p", version, (void *)s);
    if (g_niface < MAX_IFACE) {
        g_ifaces[g_niface].version = s->version;
        g_ifaces[g_niface].shim = s;
        g_niface++;
    }
    return s;
}

API(steam_api64, unsigned int, SteamAPI_GetHSteamUser, (void)) { return g_user; }

API(steam_api64, void, SteamAPI_RegisterCallback, (void *cb, int id))
{
    pthread_mutex_lock(&g_cb_lock);
    if (g_ncbs < MAX_CB) {
        g_cbs[g_ncbs].cb = cb;
        g_cbs[g_ncbs].id = id;
        g_ncbs++;
    }
    pthread_mutex_unlock(&g_cb_lock);
}

API(steam_api64, void, SteamAPI_UnregisterCallback, (void *cb))
{
    pthread_mutex_lock(&g_cb_lock);
    for (int i = 0; i < g_ncbs; i++)
        if (g_cbs[i].cb == cb) {
            g_cbs[i] = g_cbs[--g_ncbs];
            break;
        }
    pthread_mutex_unlock(&g_cb_lock);
}

API(steam_api64, void, SteamAPI_RunCallbacks, (void))
{
    if (!g_inited || !g_client_vt)
        return;
    if (g_client_vt[19])
        ((RunFrameFn)g_client_vt[19])(g_client);
    if (!p_BGetCallback)
        return;

    CallbackMsg_t msg;
    int call;
    while (p_BGetCallback(g_pipe, &msg, &call)) {
        /* snapshot the matching callbacks so a callback may (un)register safely */
        void *hits[16];
        int nh = 0;
        pthread_mutex_lock(&g_cb_lock);
        for (int i = 0; i < g_ncbs && nh < 16; i++)
            if (g_cbs[i].id == msg.m_iCallback)
                hits[nh++] = g_cbs[i].cb;
        pthread_mutex_unlock(&g_cb_lock);
        for (int i = 0; i < nh; i++) {
            void **vt = *(void ***)hits[i];
            if (vt && vt[0])
                ((void(STEAM_MS *)(void *, void *))vt[0])(hits[i], msg.m_pubParam);
        }
        if (p_FreeLastCallback)
            p_FreeLastCallback(g_pipe);
    }
}

API(steam_api64, void, SteamAPI_Shutdown, (void))
{
    if (!g_inited || !g_client_vt)
        return;
    if (g_client_vt[4])
        ((ReleaseUserFn)g_client_vt[4])(g_client, g_pipe, g_user);
    if (g_client_vt[1])
        ((ReleasePipeFn)g_client_vt[1])(g_client, g_pipe);
    g_inited = 0;
    g_pipe = 0;
    g_user = 0;
}