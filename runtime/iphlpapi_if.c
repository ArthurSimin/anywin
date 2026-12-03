/* iphlpapi: interface names and indexes, the MIB interface table (from /sys/class/net),
 * and NET_LUID conversion. A NET_LUID encodes the interface index and type the way Windows
 * lays it out (NetLuidIndex at bit 24, IfType at bit 48). */
#include "aw.h"
#include "k32.h"
#include <dirent.h>
#include <net/if.h>
#include <stdlib.h>
#include <unistd.h>

#define ERR_INVALID_PARAMETER 87
#define ERR_NOT_ENOUGH_MEMORY 8
#define ERR_FILE_NOT_FOUND 2
#define IF_TYPE_ETHERNET 6
#define IF_TYPE_LOOPBACK 24
#define IF_TYPE_WIFI 71
#define ROW_SIZE 1352

API(iphlpapi, UINT, if_nametoindex, (const char *name)) { return name ? if_nametoindex(name) : 0; }

API(iphlpapi, char *, if_indextoname, (UINT index, char *buf))
{
    char tmp[IF_NAMESIZE];
    if (!buf || !if_indextoname(index, tmp))
        return NULL;
    memcpy(buf, tmp, strlen(tmp) + 1);
    return buf;
}

API(iphlpapi, DWORD, ConvertInterfaceLuidToNameW, (const uint64_t *luid, WCHAR *name, size_t len))
{
    if (!luid || !name)
        return ERR_INVALID_PARAMETER;
    char tmp[IF_NAMESIZE];
    UINT index = (UINT)((*luid >> 24) & 0xffffff);
    if (!index || !if_indextoname(index, tmp))
        return ERR_FILE_NOT_FOUND;
    WCHAR *w = aw_u2w(tmp, -1);
    size_t n = w ? aw_wcslen(w) : 0;
    if (!w || len < n + 1) {
        free(w);
        return 111; /* ERROR_BUFFER_OVERFLOW */
    }
    memcpy(name, w, (n + 1) * sizeof(WCHAR));
    free(w);
    return 0;
}

static int sys_read(const char *ifname, const char *file, char *out, size_t cap)
{
    char path[256];
    snprintf(path, sizeof path, "/sys/class/net/%s/%s", ifname, file);
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    size_t n = fread(out, 1, cap - 1, f);
    fclose(f);
    while (n && (out[n - 1] == '\n' || out[n - 1] == ' '))
        n--;
    out[n] = 0;
    return 1;
}

static uint64_t sys_u64(const char *ifname, const char *file, uint64_t dflt)
{
    char b[64];
    if (!sys_read(ifname, file, b, sizeof b))
        return dflt;
    char *e;
    long long v = strtoll(b, &e, 0);
    return e == b || v < 0 ? dflt : (uint64_t)v;
}

static void fill_row(uint8_t *row, const char *name)
{
    char b[128];
    uint32_t index = (uint32_t)sys_u64(name, "ifindex", 0);
    uint32_t ltype = (uint32_t)sys_u64(name, "type", 1); /* ARPHRD_ETHER 1, ARPHRD_LOOPBACK 772 */
    char wl[8];
    uint32_t iftype = ltype == 772 ? IF_TYPE_LOOPBACK : IF_TYPE_ETHERNET;
    int wireless = sys_read(name, "wireless/status", wl, sizeof wl) || sys_read(name, "phy80211/name", wl, sizeof wl);
    if (wireless)
        iftype = IF_TYPE_WIFI;
    int hw = sys_read(name, "device/uevent", b, sizeof b) || wireless;
    *(uint64_t *)row = ((uint64_t)index << 24) | ((uint64_t)iftype << 48);
    *(uint32_t *)(row + 8) = index;
    *(uint32_t *)(row + 12) = 0x41574e49; /* InterfaceGuid {41574e49-0000-0000-0000-<index>} */
    *(uint32_t *)(row + 24) = index;
    int n = aw_u2w_buf(name, -1, (WCHAR *)(row + 28), 256);
    ((WCHAR *)(row + 28))[n < 0 ? 0 : n] = 0;
    n = aw_u2w_buf(name, -1, (WCHAR *)(row + 542), 256);
    ((WCHAR *)(row + 542))[n < 0 ? 0 : n] = 0;
    unsigned mac[6] = {0};
    if (sys_read(name, "address", b, sizeof b) &&
        sscanf(b, "%x:%x:%x:%x:%x:%x", &mac[0], &mac[1], &mac[2], &mac[3], &mac[4], &mac[5]) == 6) {
        *(uint32_t *)(row + 1056) = 6;
        for (int i = 0; i < 6; i++)
            row[1060 + i] = row[1092 + i] = (uint8_t)mac[i];
    }
    *(uint32_t *)(row + 1124) = (uint32_t)sys_u64(name, "mtu", 1500);
    *(uint32_t *)(row + 1128) = iftype;
    *(uint32_t *)(row + 1136) = iftype == IF_TYPE_LOOPBACK ? 17 : wireless ? 16 : 0; /* NDIS medium */
    *(uint32_t *)(row + 1140) = iftype == IF_TYPE_LOOPBACK ? 0 : wireless ? 9 : 14;  /* physical medium */
    *(uint32_t *)(row + 1144) = iftype == IF_TYPE_LOOPBACK ? 1 : 2;                 /* loopback / broadcast */
    row[1152] = (uint8_t)((hw ? 1 : 0) | (hw ? 4 : 0));                              /* hardware, connector */
    int up = 1;
    if (sys_read(name, "operstate", b, sizeof b))
        up = strcmp(b, "down") && strcmp(b, "lowerlayerdown") && strcmp(b, "notpresent");
    *(uint32_t *)(row + 1156) = up ? 1 : 2;                                          /* IfOperStatusUp / Down */
    *(uint32_t *)(row + 1160) = (sys_u64(name, "flags", 1) & 1) ? 1 : 2;             /* admin up / down */
    *(uint32_t *)(row + 1164) = up ? 1 : 2;                                          /* connected / disconnected */
    *(uint32_t *)(row + 1184) = 1;                                                   /* dedicated */
    uint64_t mbit = sys_u64(name, "speed", 0);
    if (mbit > 0 && mbit < 1000000)
        *(uint64_t *)(row + 1192) = *(uint64_t *)(row + 1200) = mbit * 1000000ull;
    *(uint64_t *)(row + 1208) = sys_u64(name, "statistics/rx_bytes", 0);
    *(uint64_t *)(row + 1216) = sys_u64(name, "statistics/rx_packets", 0);
    *(uint64_t *)(row + 1224) = sys_u64(name, "statistics/multicast", 0);
    *(uint64_t *)(row + 1232) = sys_u64(name, "statistics/rx_dropped", 0);
    *(uint64_t *)(row + 1240) = sys_u64(name, "statistics/rx_errors", 0);
    *(uint64_t *)(row + 1280) = sys_u64(name, "statistics/tx_bytes", 0);
    *(uint64_t *)(row + 1288) = sys_u64(name, "statistics/tx_packets", 0);
    *(uint64_t *)(row + 1304) = sys_u64(name, "statistics/tx_dropped", 0);
    *(uint64_t *)(row + 1312) = sys_u64(name, "statistics/tx_errors", 0);
}

/* MIB_IF_TABLE2: ULONG NumEntries, then MIB_IF_ROW2 entries from offset 8 */
API(iphlpapi, DWORD, GetIfTable2Ex, (int level, void **table))
{
    if (!table || level < 0 || level > 2)
        return ERR_INVALID_PARAMETER;
    char names[64][IF_NAMESIZE];
    int n = 0;
    DIR *d = opendir("/sys/class/net");
    if (d) {
        struct dirent *e;
        while (n < 64 && (e = readdir(d)))
            if (e->d_name[0] != '.' && strlen(e->d_name) < IF_NAMESIZE)
                strcpy(names[n++], e->d_name);
        closedir(d);
    }
    uint8_t *t = calloc(1, 8 + (size_t)(n ? n : 1) * ROW_SIZE);
    if (!t)
        return ERR_NOT_ENOUGH_MEMORY;
    *(uint32_t *)t = (uint32_t)n;
    for (int i = 0; i < n; i++)
        fill_row(t + 8 + (size_t)i * ROW_SIZE, names[i]);
    *table = t;
    return 0;
}

API(iphlpapi, void, FreeMibTable, (void *table)) { free(table); }

/* ConvertInterfaceIndexToLuid: the same encoding GetIfTable2 and GetAdaptersAddresses report. */
API(iphlpapi, DWORD, ConvertInterfaceIndexToLuid, (UINT index, uint64_t *luid))
{
    if (!index || !luid)
        return ERR_INVALID_PARAMETER;
    char name[IF_NAMESIZE];
    if (!if_indextoname(index, name))
        return ERR_FILE_NOT_FOUND;
    uint32_t iftype = IF_TYPE_ETHERNET;
    char t[16];
    if (sys_read(name, "type", t, sizeof t) && atoi(t) == 772)
        iftype = IF_TYPE_LOOPBACK;
    *luid = ((uint64_t)index << 24) | ((uint64_t)iftype << 48);
    return 0;
}
