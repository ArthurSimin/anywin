/* kernel32: hardware topology and memory size from /sys and /proc: logical processor information
 * (cores, caches, packages, NUMA nodes), the highest NUMA node number and the installed memory.
 *
 * Processor masks are the 64-bit mask of processor group 0, so only logical processors 0..63 are
 * described; a machine with more reports the first 64 (anywin presents a single processor group). */
#include "aw.h"
#include "k32.h"
#include <errno.h>
#include <sched.h>
#include <unistd.h>

#define ERR_INSUFFICIENT_BUFFER 122
#define ERR_INVALID_PARAMETER 87

static DWORD fail(DWORD e)
{
    aw_set_last_error(e);
    return 0;
}

/* ---- small /sys readers ---- */
static int read_text(const char *path, char *buf, size_t cap)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    size_t n = fread(buf, 1, cap - 1, f);
    fclose(f);
    buf[n] = 0;
    while (n && (buf[n - 1] == '\n' || buf[n - 1] == ' '))
        buf[--n] = 0;
    return 0;
}

/* "0-3,8,10-11" to a bit mask of processors 0..63 */
static uint64_t parse_cpulist(const char *s)
{
    uint64_t m = 0;
    while (*s) {
        char *end;
        long a = strtol(s, &end, 10);
        if (end == s)
            break;
        long b = a;
        if (*end == '-')
            b = strtol(end + 1, &end, 10);
        for (long i = a; i <= b && i < 64; i++)
            if (i >= 0)
                m |= 1ull << i;
        if (*end != ',')
            break;
        s = end + 1;
    }
    return m;
}

static uint64_t cpulist_file(const char *path)
{
    char b[512];
    return read_text(path, b, sizeof b) == 0 ? parse_cpulist(b) : 0;
}

/* "32K", "1024K", "8M" to bytes */
static uint32_t parse_size(const char *s)
{
    char *end;
    unsigned long v = strtoul(s, &end, 10);
    if (*end == 'K' || *end == 'k')
        v <<= 10;
    else if (*end == 'M' || *end == 'm')
        v <<= 20;
    else if (*end == 'G' || *end == 'g')
        v <<= 30;
    return (uint32_t)v;
}

/* ---- SYSTEM_LOGICAL_PROCESSOR_INFORMATION (32 bytes on x64) ---- */
enum { RelCore = 0, RelNuma = 1, RelCache = 2, RelPackage = 3 };
typedef struct {
    uint64_t mask;
    DWORD relationship;
    DWORD pad;
    union {
        struct { BYTE flags; } core;
        struct { DWORD node; } numa;
        struct { BYTE level, assoc; WORD line; DWORD size; DWORD type; } cache; /* 0 unified, 1 instr, 2 data, 3 trace */
        uint64_t reserved[2];
    } u;
} SLPI;

static SLPI *tab;
static size_t tab_n;
static pthread_once_t tab_once = PTHREAD_ONCE_INIT;

static void add(SLPI e)
{
    SLPI *n = realloc(tab, (tab_n + 1) * sizeof *tab);
    if (!n)
        return;
    tab = n;
    tab[tab_n++] = e;
}

static int mask_seen(uint64_t mask, DWORD rel, int level, int type)
{
    for (size_t i = 0; i < tab_n; i++)
        if (tab[i].mask == mask && tab[i].relationship == rel &&
            (rel != RelCache || (tab[i].u.cache.level == level && (int)tab[i].u.cache.type == type)))
            return 1;
    return 0;
}

static uint64_t online_mask(void)
{
    uint64_t m = cpulist_file("/sys/devices/system/cpu/online");
    if (!m) { /* no /sys: use the processors this process may run on */
        cpu_set_t cs;
        if (sched_getaffinity(0, sizeof cs, &cs) == 0)
            for (int i = 0; i < 64 && i < CPU_SETSIZE; i++)
                if (CPU_ISSET(i, &cs))
                    m |= 1ull << i;
    }
    if (!m) {
        long n = sysconf(_SC_NPROCESSORS_ONLN);
        m = n >= 64 ? ~0ull : n > 0 ? (1ull << n) - 1 : 1;
    }
    return m;
}

static void build_table(void)
{
    uint64_t online = online_mask();
    char path[160], b[256];

    /* cores: the processors that share one physical core are one entry */
    for (int cpu = 0; cpu < 64; cpu++) {
        if (!(online & (1ull << cpu)))
            continue;
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/topology/thread_siblings_list", cpu);
        uint64_t sib = cpulist_file(path);
        if (!sib) {
            snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/topology/core_cpus_list", cpu);
            sib = cpulist_file(path);
        }
        sib = (sib ? sib : 1ull << cpu) & online;
        if (!sib)
            sib = 1ull << cpu;
        if (mask_seen(sib, RelCore, 0, 0))
            continue;
        SLPI e = {.mask = sib, .relationship = RelCore};
        e.u.core.flags = (sib & (sib - 1)) ? 1 : 0; /* LTP_PC_SMT: more than one logical processor */
        add(e);
    }

    /* caches: each distinct (level, type, sharing set) once */
    for (int cpu = 0; cpu < 64; cpu++) {
        if (!(online & (1ull << cpu)))
            continue;
        for (int idx = 0; idx < 16; idx++) {
            snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cache/index%d/level", cpu, idx);
            if (read_text(path, b, sizeof b))
                break;
            int level = atoi(b);
            snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cache/index%d/type", cpu, idx);
            if (read_text(path, b, sizeof b))
                break;
            int type = !strcmp(b, "Instruction") ? 1 : !strcmp(b, "Data") ? 2 : !strcmp(b, "Unified") ? 0 : -1;
            if (type < 0)
                continue; /* not a cache the Windows structure can describe */
            snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cache/index%d/shared_cpu_list", cpu, idx);
            uint64_t sh = cpulist_file(path) & online;
            if (!sh)
                sh = 1ull << cpu;
            if (mask_seen(sh, RelCache, level, type))
                continue;
            SLPI e = {.mask = sh, .relationship = RelCache};
            e.u.cache.level = (BYTE)level;
            e.u.cache.type = (DWORD)type;
            snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cache/index%d/size", cpu, idx);
            e.u.cache.size = read_text(path, b, sizeof b) ? 0 : parse_size(b);
            snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cache/index%d/coherency_line_size", cpu, idx);
            e.u.cache.line = read_text(path, b, sizeof b) ? 64 : (WORD)atoi(b);
            snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cache/index%d/ways_of_associativity", cpu, idx);
            int ways = read_text(path, b, sizeof b) ? 0 : atoi(b);
            e.u.cache.assoc = (BYTE)(ways > 255 ? 255 : ways);
            add(e);
        }
    }

    /* NUMA nodes */
    int nodes = 0;
    for (int n = 0; n < 64; n++) {
        snprintf(path, sizeof path, "/sys/devices/system/node/node%d/cpulist", n);
        uint64_t m = cpulist_file(path) & online;
        if (!m)
            continue;
        SLPI e = {.mask = m, .relationship = RelNuma};
        e.u.numa.node = (DWORD)n;
        add(e);
        nodes++;
    }
    if (!nodes) {
        SLPI e = {.mask = online, .relationship = RelNuma};
        add(e);
    }

    /* packages (sockets) */
    for (int cpu = 0; cpu < 64; cpu++) {
        if (!(online & (1ull << cpu)))
            continue;
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/topology/package_cpus_list", cpu);
        uint64_t pk = cpulist_file(path);
        if (!pk) {
            snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/topology/core_siblings_list", cpu);
            pk = cpulist_file(path);
        }
        pk = (pk ? pk : online) & online;
        if (!pk)
            pk = 1ull << cpu;
        if (mask_seen(pk, RelPackage, 0, 0))
            continue;
        SLPI e = {.mask = pk, .relationship = RelPackage};
        add(e);
    }
}

API(kernel32, BOOL, GetLogicalProcessorInformation, (SLPI * buf, DWORD *len))
{
    if (!len)
        return fail(ERR_INVALID_PARAMETER), FALSE;
    pthread_once(&tab_once, build_table);
    DWORD need = (DWORD)(tab_n * sizeof(SLPI));
    if (!buf || *len < need) {
        *len = need;
        return fail(ERR_INSUFFICIENT_BUFFER), FALSE;
    }
    memcpy(buf, tab, need);
    *len = need;
    return TRUE;
}

/* Highest number among the online NUMA nodes; 0 on a single-node machine or without /sys */
API(kernel32, BOOL, GetNumaHighestNodeNumber, (ULONG * highest))
{
    if (!highest)
        return fail(ERR_INVALID_PARAMETER), FALSE;
    char b[256];
    ULONG hi = 0;
    if (read_text("/sys/devices/system/node/online", b, sizeof b) == 0) {
        for (const char *p = b; *p;) {
            char *end;
            long a = strtol(p, &end, 10);
            if (end == p)
                break;
            long z = a;
            if (*end == '-')
                z = strtol(end + 1, &end, 10);
            if (z > (long)hi)
                hi = (ULONG)z;
            if (*end != ',')
                break;
            p = end + 1;
        }
    }
    *highest = hi;
    return TRUE;
}

/* Installed physical memory in KiB. /proc/meminfo reports what the kernel manages, which is the
 * installed memory less firmware and kernel reservations; Windows reads the SMBIOS total instead,
 * so the value is rounded up to a whole MiB. */
API(kernel32, BOOL, GetPhysicallyInstalledSystemMemory, (uint64_t * kb))
{
    if (!kb)
        return fail(ERR_INVALID_PARAMETER), FALSE;
    FILE *f = fopen("/proc/meminfo", "r");
    char line[256];
    uint64_t v = 0;
    while (f && fgets(line, sizeof line, f))
        if (!strncmp(line, "MemTotal:", 9)) {
            v = strtoull(line + 9, NULL, 10);
            break;
        }
    if (f)
        fclose(f);
    if (!v) {
        long pages = sysconf(_SC_PHYS_PAGES), ps = sysconf(_SC_PAGESIZE);
        if (pages > 0 && ps > 0)
            v = (uint64_t)pages * (uint64_t)ps / 1024;
    }
    if (!v)
        return fail(50), FALSE; /* ERROR_NOT_SUPPORTED: the size cannot be determined */
    *kb = (v + 1023) / 1024 * 1024;
    return TRUE;
}
