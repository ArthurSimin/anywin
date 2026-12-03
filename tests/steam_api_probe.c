/* Steam API bridge regression probe. Resolves the steam_api64 entry points the way a game would
 * see them, initialises against the running Steam client and reads the logged-in user. Skips (77)
 * when there is no Steam client, so it is meaningful on a developer machine and harmless in CI. */
#include <windows.h>
#include <stdio.h>

typedef unsigned int HSteamUser;

int main(void)
{
    HMODULE h = LoadLibraryA("steam_api64.dll");
    if (!h) {
        printf("steam_api: SKIP (no steam_api64 module)\n");
        return 77;
    }
    int (*init)(const char *, char *) = (void *)GetProcAddress(h, "SteamInternal_SteamAPI_Init");
    HSteamUser (*getuser)(void) = (void *)GetProcAddress(h, "SteamAPI_GetHSteamUser");
    void *(*findif)(HSteamUser, const char *) =
        (void *)GetProcAddress(h, "SteamInternal_FindOrCreateUserInterface");
    void (*shut)(void) = (void *)GetProcAddress(h, "SteamAPI_Shutdown");
    if (!init || !getuser || !findif) {
        printf("steam_api: SKIP (entry points not resolved)\n");
        return 77;
    }

    char err[1024] = {0};
    int rc = init(NULL, err);
    if (rc != 0) {
        printf("steam_api: SKIP (no Steam client: rc=%d %s)\n", rc, err);
        return 77;
    }

    int fails = 0;
    HSteamUser u = getuser();
    printf("%s SteamAPI_GetHSteamUser nonzero\n", u ? "ok" : "FAIL");
    fails += !u;

    void *user = findif(u, "SteamUser023");
    printf("%s FindOrCreateUserInterface(SteamUser023)\n", user ? "ok" : "FAIL");
    fails += !user;

    if (user) {
        void **vt = *(void ***)user;
        unsigned long long (*getid)(void *) = (void *)vt[2]; /* ISteamUser::GetSteamID */
        unsigned long long id = getid(user);
        printf("%s SteamUser::GetSteamID nonzero\n", id ? "ok" : "FAIL");
        fails += !id;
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