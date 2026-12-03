/* A deliberately unhelpful stand-in for the native Steam client, used by tests/steam_api.sh.
 *
 * The bridge must forward every interface call to this library and never invent a value. The
 * answers here are chosen so a fabricated result cannot pass: the user is not logged on, owns
 * nothing, and the app id, country, language, persona and SteamID are all distinctive.
 *
 * Every value is read out of the native object the method is called on, so a bridge that passes
 * the wrong `this` (for example the forwarding shim instead of the native object) gets the wrong
 * answer instead of silently working.
 *
 * The interface version strings are the ones Geometry Dash 2.2 passes (they are the SDK's
 * STEAM*_INTERFACE_VERSION macros, some of which are literal macro names rather than the friendly
 * "SteamApps009" spelling), so the test exercises the same protocol as a real game.
 *
 * Build: cc -shared -fPIC -O2 -o steamclient.so tests/steamclient_fake.c
 */
#include <stdint.h>
#include <string.h>

#ifndef FAKE_APPID
#define FAKE_APPID 424242u
#endif
#define FAKE_STEAMID 76561190000000001ull
#define FAKE_USER 9u
#define FAKE_PIPE 7u
#define FAKE_CALLBACK_ID 4242
#define FAKE_SHUTDOWN_CALLBACK_ID 4243
#define FAKE_COUNTRY "ZZ"
#define FAKE_LANGUAGE "fake-language"
#define FAKE_PERSONA "fake-persona"
#define FAKE_SERVER_TIME 111u
#define FAKE_UNIVERSE 4u

typedef struct {
    void **vtable;
    unsigned int appid;
    unsigned int user;
    unsigned int pipe;
    unsigned int server_time;
    unsigned int universe;
    unsigned long long steamid;
    const char *country;
    const char *language;
    const char *persona;
} object;

/* ---- ISteamUser023 ---- */
static unsigned int user_huser(void *self) { return ((object *)self)->user; }
static int user_logged_on(void *self) { (void)self; return 0; }
static unsigned long long user_steamid(void *self) { return ((object *)self)->steamid; }

static void *user_vt[8] = {
    [0] = (void *)user_huser,
    [1] = (void *)user_logged_on,
    [2] = (void *)user_steamid,
};

/* ---- ISteamUtils011 ---- */
static unsigned int utils_universe(void *self) { return ((object *)self)->universe; }
static unsigned int utils_server_time(void *self) { return ((object *)self)->server_time; }
static const char *utils_country(void *self) { return ((object *)self)->country; }
static unsigned int utils_appid(void *self) { return ((object *)self)->appid; }
/* Exercises the SysV arg4/arg5 registers (Windows stack arguments 4 and 5). */
static unsigned int utils_sum5(void *self, unsigned int a, unsigned int b, unsigned int c,
                               unsigned int d, unsigned int e)
{
    (void)self;
    return a + b + c + d + e;
}

static void *utils_vt[40] = {
    [2] = (void *)utils_universe,
    [3] = (void *)utils_server_time,
    [4] = (void *)utils_country,
    [8] = (void *)utils_appid,
    [20] = (void *)utils_sum5,
};

/* ---- ISteamApps009 ---- */
static int apps_subscribed(void *self) { (void)self; return 0; }
static const char *apps_language(void *self) { return ((object *)self)->language; }
static int apps_subscribed_app(void *self, unsigned int app) { (void)self; (void)app; return 0; }
static int apps_dlc_installed(void *self, unsigned int app) { (void)self; (void)app; return 0; }
static int apps_app_installed(void *self, unsigned int app) { (void)self; (void)app; return 0; }

static void *apps_vt[24] = {
    [0] = (void *)apps_subscribed,
    [4] = (void *)apps_language,
    [6] = (void *)apps_subscribed_app,
    [7] = (void *)apps_dlc_installed,
    [19] = (void *)apps_app_installed,
};

/* ---- ISteamUserStats013: slot 3 takes an int, slot 4 a float, slot 5 a float and a double. The
 * records let the probe see whether the bridge moved the FP registers the way SysV expects. */
static float stats_float;
static double stats_double;
static int stats_int;
static int stats_setstat_int(void *self, const char *name, int v)
{
    (void)self;
    (void)name;
    stats_int = v;
    return 1;
}
static int stats_setstat(void *self, const char *name, float v)
{
    (void)self;
    (void)name;
    stats_float = v;
    return 1;
}
static int stats_avgrate(void *self, const char *name, float rate, double total)
{
    (void)self;
    (void)name;
    stats_float = rate;
    stats_double = total;
    return 1;
}
static float stats_getf(void *self)
{
    (void)self;
    return stats_float;
}
static double stats_getd(void *self)
{
    (void)self;
    return stats_double;
}
static int stats_getint(void *self)
{
    (void)self;
    return stats_int;
}
static void *stats_vt[12] = {
    [3] = (void *)stats_setstat_int,
    [4] = (void *)stats_setstat,
    [5] = (void *)stats_avgrate,
    [8] = (void *)stats_getf,
    [9] = (void *)stats_getd,
    [10] = (void *)stats_getint,
};
static object stats_obj = {stats_vt};

/* ---- ISteamFriends018 ---- */
static const char *friends_persona(void *self) { return ((object *)self)->persona; }
static void *friends_vt[8] = {[0] = (void *)friends_persona};

static object user_obj = {user_vt, 0, FAKE_USER, FAKE_PIPE, 0, 0, FAKE_STEAMID};
static object utils_obj = {utils_vt, FAKE_APPID, FAKE_USER, FAKE_PIPE, FAKE_SERVER_TIME, FAKE_UNIVERSE,
                           0, FAKE_COUNTRY};
static object apps_obj = {apps_vt, 0, FAKE_USER, FAKE_PIPE, 0, 0, 0, 0, FAKE_LANGUAGE};
static object friends_obj = {friends_vt, 0, FAKE_USER, FAKE_PIPE, 0, 0, 0, 0, 0, FAKE_PERSONA};

/* The other interfaces in the game's init list only have to exist for validation; the probe
 * never calls them. A single no-op is enough for a vtable that must be non-NULL. */
static void noop(void) {}
static void *generic_vt[64] = {[0 ... 63] = (void *)noop};
static object generic_obj = {generic_vt};

static int is_gd_interface(const char *v)
{
    static const char *const known[] = {
        "SteamController008",
        "SteamFriends018",
        "STEAMHTMLSURFACE_INTERFACE_VERSION_005",
        "STEAMHTTP_INTERFACE_VERSION003",
        "SteamInput007",
        "STEAMINVENTORY_INTERFACE_V003",
        "SteamMatchMakingServers003",
        "SteamMatchMaking009",
        "STEAMMUSIC_INTERFACE_VERSION001",
        "SteamNetworkingMessages002",
        "SteamNetworkingSockets013",
        "SteamNetworking006",
        "STEAMPARENTALSETTINGS_INTERFACE_VERSION001",
        "SteamParties002",
        "STEAMREMOTEPLAY_INTERFACE_VERSION004",
        "STEAMREMOTESTORAGE_INTERFACE_VERSION016",
        "STEAMSCREENSHOTS_INTERFACE_VERSION003",
        "STEAMUGC_INTERFACE_VERSION021",
        "STEAMUSERSTATS_INTERFACE_VERSION013",
        "SteamUser023",
        "STEAMVIDEO_INTERFACE_V007",
        "SteamUtils011",
        "STEAMAPPS_INTERFACE_VERSION009",
        NULL,
    };
    for (int i = 0; known[i]; i++)
        if (!strcmp(v, known[i]))
            return 1;
    return 0;
}

/* ---- ISteamClient021 ---- */
static unsigned int client_create_pipe(void *self) { (void)self; return FAKE_PIPE; }
static int client_release_pipe(void *self, unsigned int pipe) { (void)self; (void)pipe; return 1; }
static unsigned int client_connect(void *self, unsigned int pipe) { (void)self; (void)pipe; return FAKE_USER; }
static void client_release_user(void *self, unsigned int pipe, unsigned int user)
{
    (void)self;
    (void)pipe;
    (void)user;
}
static void *client_generic(void *self, unsigned int user, unsigned int pipe, const char *version)
{
    (void)self;
    (void)user;
    (void)pipe;
    if (!strcmp(version, "SteamUtils011"))
        return &utils_obj;
    if (!strcmp(version, "SteamUser023"))
        return &user_obj;
    if (!strcmp(version, "SteamFriends018") || !strcmp(version, "SteamFriends015"))
        return &friends_obj;
    if (!strcmp(version, "STEAMUSERSTATS_INTERFACE_VERSION013"))
        return &stats_obj;
    if (!strcmp(version, "STEAMAPPS_INTERFACE_VERSION009") ||
        !strcmp(version, "STEAMAPPS_INTERFACE_VERSION008") || !strcmp(version, "SteamApps008"))
        return &apps_obj;
    if (is_gd_interface(version))
        return &generic_obj;
    return 0;
}
static void client_run_frame(void *self) { (void)self; }

static void *client_vt[32] = {
    [0] = (void *)client_create_pipe,
    [1] = (void *)client_release_pipe,
    [2] = (void *)client_connect,
    [4] = (void *)client_release_user,
    [12] = (void *)client_generic,
    [19] = (void *)client_run_frame,
};

static object client_obj = {client_vt};

void *CreateInterface(const char *version, int *ret)
{
    if (ret)
        *ret = 0;
    if (!strcmp(version, "SteamClient021"))
        return &client_obj;
    return 0;
}

/* ---- manual callback dispatch ---- */
typedef struct {
    unsigned int hSteamUser;
    int callback;
    unsigned char *param;
    int param_size;
} callback_msg;

static int payload = 1234;
static int sent;

/* Two messages: the probe's ordinary callback takes the first, and its shutdown callback (which
 * calls SteamAPI_Shutdown from inside the dispatch) takes the second. Both are handed out in one
 * RunCallbacks drain, so the probe hits the dispatcher-recognises-itself path. */
int Steam_BGetCallback(unsigned int pipe, callback_msg *msg, int *call)
{
    (void)pipe;
    if (sent >= 2)
        return 0;
    msg->hSteamUser = FAKE_USER;
    msg->callback = sent == 0 ? FAKE_CALLBACK_ID : FAKE_SHUTDOWN_CALLBACK_ID;
    msg->param = (unsigned char *)&payload;
    msg->param_size = (int)sizeof payload;
    if (call)
        *call = 1;
    sent++;
    return 1;
}

void Steam_FreeLastCallback(unsigned int pipe) { (void)pipe; }
