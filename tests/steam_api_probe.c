/* Steam API bridge regression probe. Every value is checked against what the client under test
 * reports (tests/steamclient_fake.c, or a real Steam client when STEAM_TEST_APPID is set), so a
 * hard-coded ownership, identity or app id answer fails the probe.
 *
 * The init version list is the one Geometry Dash 2.2 passes (read out of its PE image): the SDK's
 * STEAM*_INTERFACE_VERSION macros, several of which are literal macro-name strings. A real client
 * answers exactly this list, and the bridge must validate and forward it unchanged.
 *
 * Usage: steam_api_probe <mode> [expected-appid]
 *   fake      initialise against the fake client and check every forwarded value
 *   nosteam   a program relinked without --steam must refuse Steam support and name --steam
 *   mismatch  SteamAppId disagrees with the client's app id
 *   noappid   no SteamAppId and no steam_appid.txt
 *   badver    the client lacks an interface the game was compiled against
 *   real      a real client: init must succeed (77 when it is not running)
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>

typedef unsigned int HSteamUser;

/* Geometry Dash 2.2's SteamInternal_SteamAPI_Init argument, verbatim. */
static const char gd_versions[] =
    "SteamController008\0"
    "SteamFriends018\0"
    "STEAMHTMLSURFACE_INTERFACE_VERSION_005\0"
    "STEAMHTTP_INTERFACE_VERSION003\0"
    "SteamInput007\0"
    "STEAMINVENTORY_INTERFACE_V003\0"
    "SteamMatchMakingServers003\0"
    "SteamMatchMaking009\0"
    "STEAMMUSIC_INTERFACE_VERSION001\0"
    "SteamNetworkingMessages002\0"
    "SteamNetworkingSockets013\0"
    "SteamNetworking006\0"
    "STEAMPARENTALSETTINGS_INTERFACE_VERSION001\0"
    "SteamParties002\0"
    "STEAMREMOTEPLAY_INTERFACE_VERSION004\0"
    "STEAMREMOTESTORAGE_INTERFACE_VERSION016\0"
    "STEAMSCREENSHOTS_INTERFACE_VERSION003\0"
    "STEAMUGC_INTERFACE_VERSION021\0"
    "STEAMUSERSTATS_INTERFACE_VERSION013\0"
    "SteamUser023\0"
    "STEAMVIDEO_INTERFACE_V007\0";

static int fails;

static void check(const char *what, int cond)
{
    printf("%s %s\n", cond ? "ok" : "FAIL", what);
    fails += !cond;
}

/* CCallbackBase layout: vptr, uint8 flags, 3 bytes padding, int callback id. */
typedef struct {
    void **vtable;
    unsigned char flags;
    unsigned char pad[3];
    int id;
    int called;
    int got;
} test_callback;

static void test_cb_run(void *self, void *param)
{
    test_callback *c = self;
    c->called++;
    c->got = *(int *)param;
}

/* When set, the shutdown callback calls this (SteamAPI_Shutdown) before returning, so Shutdown runs
 * from inside RunCallbacks' dispatch and must not deadlock on the run lock RunCallbacks holds. */
static void (*g_shutdown)(void);
static int shutdown_cb_ran;

static void test_cb_shutdown(void *self, void *param)
{
    test_cb_run(self, param);
    shutdown_cb_ran = 1;
    if (g_shutdown)
        g_shutdown();
}

static void *test_cb_vt[3] = {(void *)test_cb_run, 0, 0};
static void *test_cb_shutdown_vt[3] = {(void *)test_cb_shutdown, 0, 0};

/* The bridge's CSteamID hidden-return thunk must preserve RSI, which the Windows x64 ABI makes
 * callee-saved. A sentinel loaded into RSI around the GetSteamID call catches a thunk that saves it
 * to the wrong frame slot, where the native method overwrites it. The asm supplies the MSVC member
 * register state (this in rcx, result buffer in rdx), exactly as the direct call below does. */
static int getsteamid_preserves_rsi(void *iface, unsigned long long *out)
{
    void *fnv = (void *)(*(void ***)iface)[2];
    unsigned char ok;
    __asm__ volatile("movq %[fn], %%r11\n\t"
                     "movq %[iface], %%rcx\n\t"
                     "movq %[out], %%rdx\n\t"
                     "movl $0x1234abcd, %%esi\n\t"
                     "callq *%%r11\n\t"
                     "cmpl $0x1234abcd, %%esi\n\t"
                     "sete %[ok]\n\t"
                     : [ok] "=q"(ok)
                     : [fn] "m"(fnv), [iface] "m"(iface), [out] "m"(out)
                     : "rax", "rcx", "rdx", "rsi", "r8", "r9", "r10", "r11", "xmm0", "xmm1",
                       "xmm2", "xmm3", "xmm4", "xmm5", "memory");
    return ok;
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "fake";
    HMODULE h = LoadLibraryA("steam_api64.dll");
    if (!h) {
        printf("steam_api: SKIP (no steam_api64 module)\n");
        return 77;
    }
    int (*init)(const char *, char *) = (void *)GetProcAddress(h, "SteamInternal_SteamAPI_Init");
    HSteamUser (*getuser)(void) = (void *)GetProcAddress(h, "SteamAPI_GetHSteamUser");
    HSteamUser (*getpipe)(void) = (void *)GetProcAddress(h, "SteamAPI_GetHSteamPipe");
    void *(*findif)(HSteamUser, const char *) =
        (void *)GetProcAddress(h, "SteamInternal_FindOrCreateUserInterface");
    void (*shut)(void) = (void *)GetProcAddress(h, "SteamAPI_Shutdown");
    void (*reg)(void *, int) = (void *)GetProcAddress(h, "SteamAPI_RegisterCallback");
    void (*unreg)(void *, int) = (void *)GetProcAddress(h, "SteamAPI_UnregisterCallback");
    void (*run)(void) = (void *)GetProcAddress(h, "SteamAPI_RunCallbacks");
    if (!init || !getuser || !findif) {
        printf("steam_api: SKIP (entry points not resolved)\n");
        return 77;
    }

    char err[1024] = {0};
    int rc;
    if (!strcmp(mode, "badver")) {
        static const char versions[] = "SteamUtils011\0NoSuchInterface001\0";
        rc = init(versions, err);
    } else {
        rc = init(gd_versions, err);
    }
    printf("init_rc=%d\ninit_err=%s\n", rc, err);

    if (!strcmp(mode, "nosteam")) {
        check("a program without --steam refuses Steam support", rc == 2);
        check("the error names --steam", strstr(err, "--steam") != NULL);
        return fails ? 1 : 0;
    }
    if (!strcmp(mode, "noappid")) {
        /* The real DLL accepts a NULL error buffer; GD passes one, and writing through it crashed. */
        check("a NULL error buffer is accepted", init(gd_versions, NULL) == 1);
        check("a missing app id fails init", rc == 1);
        check("the error names steam_appid.txt", strstr(err, "steam_appid.txt") != NULL);
        return fails ? 1 : 0;
    }
    if (!strcmp(mode, "mismatch")) {
        check("an app id mismatch fails init", rc == 1);
        check("the error reports both ids", strstr(err, "app id mismatch") && strstr(err, "424242"));
        return fails ? 1 : 0;
    }
    if (!strcmp(mode, "badver")) {
        check("a missing interface is a version mismatch", rc == 3);
        check("the error names the missing interface", strstr(err, "NoSuchInterface001") != NULL);
        return fails ? 1 : 0;
    }
    if (rc != 0) {
        if (!strcmp(mode, "real") && rc == 2) {
            printf("steam_api: SKIP (no Steam client)\n");
            return 77;
        }
        check("init succeeds", 0);
        return 1;
    }

    HSteamUser u = getuser();
    check("GetHSteamUser is the client's user handle", strcmp(mode, "real") ? u == 9 : u != 0);

    void *utils = findif(u, "SteamUtils011");
    void *user = findif(u, "SteamUser023");
    void *apps = findif(u, "STEAMAPPS_INTERFACE_VERSION009");
    void *friends = findif(u, "SteamFriends018");
    void *stats = findif(u, "STEAMUSERSTATS_INTERFACE_VERSION013");
    check("SteamUtils011 is available", utils != NULL);
    check("SteamUser023 is available", user != NULL);
    check("STEAMAPPS_INTERFACE_VERSION009 is available", apps != NULL);
    check("SteamFriends018 is available", friends != NULL);
    check("STEAMUSERSTATS_INTERFACE_VERSION013 is available", stats != NULL);
    if (!utils || !user || !apps || !friends)
        return 1;

    unsigned int appid = ((unsigned int (*)(void *))(*(void ***)utils)[8])(utils);
    unsigned int server_time = ((unsigned int (*)(void *))(*(void ***)utils)[3])(utils);
    int universe = ((int (*)(void *))(*(void ***)utils)[2])(utils);
    const char *country = ((const char *(*)(void *))(*(void ***)utils)[4])(utils);
    const char *language = ((const char *(*)(void *))(*(void ***)apps)[4])(apps);
    const char *persona = ((const char *(*)(void *))(*(void ***)friends)[0])(friends);
    int logged_on = ((unsigned char (*)(void *))(*(void ***)user)[1])(user);
    /* ISteamUser::GetSteamID returns CSteamID; the Windows x64 ABI writes that value through a
     * hidden pointer passed in rdx, with `this` still in rcx. Declaring the second argument as the
     * result buffer makes the compiler pass rcx=shim, rdx=&steamid, the same register state an
     * MSVC-compiled game produces. */
    unsigned long long steamid = 0;
    ((void (*)(void *, unsigned long long *))(*(void ***)user)[2])(user, &steamid);
    int rsi_ok = getsteamid_preserves_rsi(user, &steamid);
    int subscribed = ((unsigned char (*)(void *))(*(void ***)apps)[0])(apps);
    int subscribed_app = ((unsigned char (*)(void *, unsigned int))(*(void ***)apps)[6])(apps, 322170);
    int dlc = ((unsigned char (*)(void *, unsigned int))(*(void ***)apps)[7])(apps, 322170);
    int installed = ((unsigned char (*)(void *, unsigned int))(*(void ***)apps)[19])(apps, 322170);

    printf("appid=%u\nserver_time=%u\nuniverse=%d\ncountry=%s\nlanguage=%s\npersona=%s\n"
           "logged_on=%d\nsteamid=%llu\nsubscribed=%d\nsubscribed_app=%d\ndlc=%d\ninstalled=%d\n",
           appid, server_time, universe, country ? country : "(null)", language ? language : "(null)",
           persona ? persona : "(null)", logged_on, steamid, subscribed, subscribed_app, dlc, installed);
    check("GetSteamID preserves RSI across the hidden-return thunk", rsi_ok);

    if (!strcmp(mode, "fake")) {
        unsigned int fake_want = argc > 2 ? (unsigned int)strtoul(argv[2], NULL, 10) : 424242;
        check("GetAppID comes from the client", appid == fake_want);
        check("GetServerRealTime comes from the client", server_time == 111);
        check("GetConnectedUniverse comes from the client", universe == 4);
        check("GetIPCountry comes from the client", country && !strcmp(country, "ZZ"));
        check("GetCurrentGameLanguage comes from the client", language && !strcmp(language, "fake-language"));
        check("GetPersonaName comes from the client", persona && !strcmp(persona, "fake-persona"));
        check("BLoggedOn is not forced true", logged_on == 0);
        check("GetSteamID comes from the client", steamid == 76561190000000001ull);
        check("BIsSubscribed is not forced true", subscribed == 0);
        check("BIsSubscribedApp is not forced true", subscribed_app == 0);
        check("BIsDlcInstalled is not forced true", dlc == 0);
        check("BIsAppInstalled is not forced true", installed == 0);
        check("GetHSteamPipe is the client's pipe handle", getpipe && getpipe() == 7);
        unsigned int sum5 = ((unsigned int (*)(void *, unsigned, unsigned, unsigned, unsigned, unsigned))(*(void ***)utils)[20])(
            utils, 1, 2, 3, 4, 5);
        check("a five-argument method forwards every argument", sum5 == 15);
        /* ISteamUserStats::SetStat(int), SetStat(float) and UpdateAvgRateStat(const char *, float,
         * double) pass their arguments in different register files. The integer-only checks above
         * would not notice a forwarder that drops the float and double. */
        if (stats) {
            int seti = ((int (*)(void *, const char *, int))(*(void ***)stats)[3])(stats, "fake", 7);
            int goti = ((int (*)(void *))(*(void ***)stats)[10])(stats);
            check("SetStat(int) forwards the integer", seti == 1 && goti == 7);
            int set = ((int (*)(void *, const char *, float))(*(void ***)stats)[4])(stats, "fake", 1.5f);
            float gotf = ((float (*)(void *))(*(void ***)stats)[8])(stats);
            check("SetStat(float) forwards the float", set == 1 && gotf == 1.5f);
            int avg = ((int (*)(void *, const char *, float, double))(*(void ***)stats)[5])(stats, "fake",
                                                                                             0.25f, 2.5);
            gotf = ((float (*)(void *))(*(void ***)stats)[8])(stats);
            double gotd = ((double (*)(void *))(*(void ***)stats)[9])(stats);
            check("UpdateAvgRateStat forwards the float and double", avg == 1 && gotf == 0.25f && gotd == 2.5);
        }
    } else {
        check("the real client reports a nonzero SteamID", steamid != 0);
        check("the real client reports a nonzero user handle", u != 0);
        check("the real client reports a two-letter country", country && strlen(country) == 2);
        check("the real client reports a language", language && *language);
        check("the real client reports a persona", persona && *persona);
        if (argc > 2) {
            unsigned int want = (unsigned int)strtoul(argv[2], NULL, 10);
            check("GetAppID matches SteamAppId", appid == want);
        }
    }

    if (!strcmp(mode, "fake") && reg && unreg && run && shut) {
        test_callback cb;
        memset(&cb, 0, sizeof cb);
        cb.vtable = test_cb_vt;
        reg(&cb, 4242);
        check("RegisterCallback sets the registered flag", (cb.flags & 1) != 0);

        /* The fake hands out a second message with a second id; its callback calls
         * SteamAPI_Shutdown from inside the dispatch. Shutdown must recognise the dispatching
         * thread and not take g_run_lock, which RunCallbacks already owns; if it did, this probe
         * would hang and the test script's timeout would fail it. */
        g_shutdown = shut;
        shutdown_cb_ran = 0;
        test_callback scb;
        memset(&scb, 0, sizeof scb);
        scb.vtable = test_cb_shutdown_vt;
        reg(&scb, 4243);

        run();
        check("RunCallbacks dispatches the client's callback", cb.called == 1 && cb.got == 1234);
        check("SteamAPI_Shutdown from inside a dispatch returns without deadlocking",
              shutdown_cb_ran == 1 && scb.called == 1);
        check("SteamAPI_Shutdown from inside a dispatch completes", getuser() == 0);

        unreg(&cb, 4242);
        check("UnregisterCallback clears the registered flag", (cb.flags & 1) == 0);
    }

    if (shut)
        shut();
    if (fails) {
        printf("steam_api: %d failure(s)\n", fails);
        return 1;
    }
    printf("steam_api: ok\n");
    return 0;
}
