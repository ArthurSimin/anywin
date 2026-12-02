/* kernel32: the user's geographic location (GEOID) and the preferred UI languages.
 *
 * The runtime presents one locale, en-US (see k32_locale.c), so the user's location is the United
 * States and the one preferred UI language is en-US. GetGeoInfo answers for every country in the
 * table below, in English; the table is a subset of the Windows GEOID list. */
#include "aw.h"
#include "k32.h"

#define ERR_INVALID_PARAMETER 87
#define ERR_INSUFFICIENT_BUFFER 122
#define ERR_INVALID_FLAGS 1004

#define GEOCLASS_NATION 16
#define GEOCLASS_REGION 14
#define GEOCLASS_ALL 0

#define GEO_NATION 0x01
#define GEO_LATITUDE 0x02
#define GEO_LONGITUDE 0x03
#define GEO_ISO2 0x04
#define GEO_ISO3 0x05
#define GEO_FRIENDLYNAME 0x08
#define GEO_OFFICIALNAME 0x09
#define GEO_ISO_UN_NUMBER 0x0C

#define MUI_LANGUAGE_ID 0x4
#define MUI_LANGUAGE_NAME 0x8
#define MUI_UI_FALLBACK 0x30 /* MERGE_SYSTEM_FALLBACK | MERGE_USER_FALLBACK */
#define MUI_COMPLEX_SCRIPT_FILTER 0x100
#define MUI_CONSOLE_FILTER 0x200

#define GEOID_US 244

static const struct geo {
    int id;
    const char *iso2, *iso3, *un, *name, *lat, *lon;
} geos[] = {
    {244, "US", "USA", "840", "United States", "39.44", "-98.96"},
    {242, "GB", "GBR", "826", "United Kingdom", "54.00", "-2.00"},
    {39, "CA", "CAN", "124", "Canada", "60.00", "-95.00"},
    {12, "AU", "AUS", "036", "Australia", "-25.73", "134.49"},
    {183, "NZ", "NZL", "554", "New Zealand", "-41.00", "174.00"},
    {94, "DE", "DEU", "276", "Germany", "51.16", "10.45"},
    {84, "FR", "FRA", "250", "France", "46.23", "2.21"},
    {217, "ES", "ESP", "724", "Spain", "40.46", "-3.75"},
    {118, "IT", "ITA", "380", "Italy", "41.87", "12.57"},
    {193, "PT", "PRT", "620", "Portugal", "39.40", "-8.22"},
    {176, "NL", "NLD", "528", "Netherlands", "52.13", "5.29"},
    {21, "BE", "BEL", "056", "Belgium", "50.50", "4.47"},
    {14, "AT", "AUT", "040", "Austria", "47.52", "14.55"},
    {223, "CH", "CHE", "756", "Switzerland", "46.82", "8.23"},
    {221, "SE", "SWE", "752", "Sweden", "60.13", "18.64"},
    {177, "NO", "NOR", "578", "Norway", "60.47", "8.47"},
    {61, "DK", "DNK", "208", "Denmark", "56.26", "9.50"},
    {77, "FI", "FIN", "246", "Finland", "61.92", "25.75"},
    {68, "IE", "IRL", "372", "Ireland", "53.41", "-8.24"},
    {191, "PL", "POL", "616", "Poland", "51.92", "19.15"},
    {75, "CZ", "CZE", "203", "Czech Republic", "49.82", "15.47"},
    {108, "HU", "HUN", "348", "Hungary", "47.16", "19.50"},
    {98, "GR", "GRC", "300", "Greece", "39.07", "21.82"},
    {203, "RU", "RUS", "643", "Russia", "61.52", "105.32"},
    {241, "UA", "UKR", "804", "Ukraine", "48.38", "31.17"},
    {235, "TR", "TUR", "792", "Turkey", "38.96", "35.24"},
    {122, "JP", "JPN", "392", "Japan", "36.20", "138.25"},
    {134, "KR", "KOR", "410", "Korea", "35.91", "127.77"},
    {45, "CN", "CHN", "156", "China", "35.86", "104.20"},
    {113, "IN", "IND", "356", "India", "20.59", "78.96"},
    {32, "BR", "BRA", "076", "Brazil", "-14.24", "-51.93"},
    {11, "AR", "ARG", "032", "Argentina", "-38.42", "-63.62"},
    {166, "MX", "MEX", "484", "Mexico", "23.63", "-102.55"},
    {209, "ZA", "ZAF", "710", "South Africa", "-30.56", "22.94"},
};

static const struct geo *find_geo(int id)
{
    for (size_t i = 0; i < sizeof geos / sizeof geos[0]; i++)
        if (geos[i].id == id)
            return &geos[i];
    return NULL;
}

API(kernel32, LONG, GetUserGeoID, (DWORD geoclass))
{
    if (geoclass != GEOCLASS_NATION && geoclass != GEOCLASS_REGION && geoclass != GEOCLASS_ALL)
        return -1; /* GEOID_NOT_AVAILABLE */
    return GEOID_US;
}

/* GetGeoInfoW: chars written including the NUL, or the size needed when buf is NULL or cch is 0 */
API(kernel32, int, GetGeoInfoW, (LONG geo, DWORD type, WCHAR *buf, int cch, WORD lang))
{
    (void)lang; /* names are English only */
    const struct geo *g = find_geo(geo);
    if (!g || cch < 0)
        return aw_set_last_error(ERR_INVALID_PARAMETER), 0;
    char tmp[32];
    const char *s;
    switch (type) {
    case GEO_NATION:
        snprintf(tmp, sizeof tmp, "%d", g->id);
        s = tmp;
        break;
    case GEO_LATITUDE: s = g->lat; break;
    case GEO_LONGITUDE: s = g->lon; break;
    case GEO_ISO2: s = g->iso2; break;
    case GEO_ISO3: s = g->iso3; break;
    case GEO_ISO_UN_NUMBER: s = g->un; break;
    case GEO_FRIENDLYNAME:
    case GEO_OFFICIALNAME: s = g->name; break;
    default:
        return aw_set_last_error(ERR_INVALID_FLAGS), 0;
    }
    int n = (int)strlen(s) + 1;
    if (!buf || cch == 0)
        return n;
    if (cch < n)
        return aw_set_last_error(ERR_INSUFFICIENT_BUFFER), 0;
    for (int i = 0; i < n; i++)
        buf[i] = (WCHAR)(unsigned char)s[i];
    return n;
}

API(kernel32, int, GetGeoInfoA, (LONG geo, DWORD type, char *buf, int cch, WORD lang))
{
    WCHAR w[64];
    int n = __aw_kernel32_GetGeoInfoW(geo, type, w, 64, lang);
    if (n <= 0)
        return 0;
    if (!buf || cch == 0)
        return n;
    if (cch < n)
        return aw_set_last_error(ERR_INSUFFICIENT_BUFFER), 0;
    for (int i = 0; i < n; i++)
        buf[i] = (char)w[i]; /* every geo string is ASCII */
    return n;
}

/* The list is one language, as a multi-string ending in an extra NUL. Without a buffer *cch gets the
 * size needed (in chars including both NULs); a buffer that is too small fails with
 * ERROR_INSUFFICIENT_BUFFER and *cch says how much is needed. */
API(kernel32, BOOL, GetUserPreferredUILanguages, (DWORD flags, ULONG *num, WCHAR *buf, ULONG *cch))
{
    if (!num || !cch || (flags & ~(DWORD)(MUI_LANGUAGE_ID | MUI_LANGUAGE_NAME | MUI_UI_FALLBACK |
                                          MUI_COMPLEX_SCRIPT_FILTER | MUI_CONSOLE_FILTER)) ||
        (flags & MUI_LANGUAGE_ID && flags & MUI_LANGUAGE_NAME) || (buf && !*cch))
        return aw_set_last_error(ERR_INVALID_PARAMETER), FALSE;
    const char *s = (flags & MUI_LANGUAGE_ID) ? "0409" : "en-US";
    ULONG n = (ULONG)strlen(s) + 2; /* the string, its NUL and the list's terminating NUL */
    *num = 1;
    if (!buf) {
        *cch = n;
        return TRUE;
    }
    if (*cch < n) {
        *cch = n;
        return aw_set_last_error(ERR_INSUFFICIENT_BUFFER), FALSE;
    }
    for (ULONG i = 0; i + 2 < n; i++)
        buf[i] = (WCHAR)(unsigned char)s[i];
    buf[n - 2] = 0;
    buf[n - 1] = 0;
    *cch = n;
    return TRUE;
}
