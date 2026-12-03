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

/* ---- GetLogicalProcessorInformationEx --------------------------------------------------- */
/* PROCESSOR_RELATIONSHIP / NUMA_NODE_RELATIONSHIP / GROUP_RELATIONSHIP with one GROUP_AFFINITY are
 * 48 bytes each; CACHE_RELATIONSHIP is 56.  The runtime presents a single processor group, so
 * processors beyond the 64th are not described (as in the non-Ex call above). */
#define REL_CORE 0
#define REL_NUMA 1
#define REL_CACHE 2
#define REL_PACKAGE 3
#define REL_GROUP 4
#define REL_ALL 0xffff
#define REL_CORE_HDR 24 /* relationship header (8) + fields before GroupCount */
#define REL_NUMA_HDR 24
#define REL_GROUP_HDR 24
#define REL_ENTRY 48
#define CACHE_ENTRY 56
#define GROUP_AFFINITY_BYTES 16

static uint64_t cpus_mask(void)
{
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    if (n < 1)
        n = 1;
    if (n > 64)
        n = 64;
    return n >= 64 ? ~(uint64_t)0 : (((uint64_t)1 << n) - 1);
}

static void put_hdr(uint8_t *p, DWORD rel, DWORD size)
{
    *(DWORD *)(p + 0) = rel;
    *(DWORD *)(p + 4) = size;
}

/* GroupCount sits just before the 8-aligned GROUP_AFFINITY array */
static void put_group_mask(uint8_t *p, DWORD entry, DWORD group_count_off, DWORD mask_off, uint64_t mask,
                           DWORD group_count)
{
    *(WORD *)(p + entry + group_count_off) = (WORD)group_count;
    *(uint64_t *)(p + entry + mask_off) = mask;
}

/* one entry per online logical processor: this runtime does not report SMT siblings, so each
 * "core" is one logical processor, exactly what Windows reports on a machine without SMT */
static DWORD emit_cores(uint8_t *p, DWORD off)
{
    uint64_t all = cpus_mask();
    for (int cpu = 0; cpu < 64; cpu++) {
        if (!(all & (1ull << cpu)))
            continue;
        if (p) {
            put_hdr(p + off, REL_CORE, REL_ENTRY);
            p[off + 8] = 0;  /* Flags: no SMT relationship claimed */
            p[off + 9] = 0;  /* EfficiencyClass */
            memset(p + off + 10, 0, 14); /* Reserved[20] */
            put_group_mask(p, off, REL_CORE_HDR + 6, REL_CORE_HDR + 8, 1ull << cpu, 1);
        }
        off += REL_ENTRY;
    }
    return off;
}

static DWORD emit_one_covering_all(uint8_t *p, DWORD off, DWORD rel)
{
    if (p) {
        put_hdr(p + off, rel, REL_ENTRY);
        if (rel == REL_NUMA) {
            *(DWORD *)(p + off + 8) = 0; /* NodeNumber */
            memset(p + off + 12, 0, 18);
            put_group_mask(p, off, 8 + 22, 8 + 24, cpus_mask(), 1);
        } else if (rel == REL_GROUP) {
            *(WORD *)(p + off + 8) = 1;  /* MaximumGroupCount */
            *(WORD *)(p + off + 10) = 1; /* ActiveGroupCount */
            memset(p + off + 12, 0, 20);
            put_group_mask(p, off, 8 + 22, 8 + 24, cpus_mask(), 1);
        } else { /* REL_PACKAGE */
            p[off + 8] = 0;
            p[off + 9] = 0;
            memset(p + off + 10, 0, 14);
            put_group_mask(p, off, 8 + 22, 8 + 24, cpus_mask(), 1);
        }
    }
    return off + REL_ENTRY;
}

static int read_num(const char *path, long *v)
{
    char b[64];
    if (read_text(path, b, sizeof b) != 0)
        return 0;
    *v = strtol(b, NULL, 10);
    return 1;
}

/* The caches of cpu0, straight out of /sys (level, type, size and the CPUs sharing it). */
static DWORD emit_caches(uint8_t *p, DWORD off)
{
    for (int idx = 0; idx < 8; idx++) {
        char path[96], type[32] = {0};
        long level = 0;
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu0/cache/index%d/level", idx);
        if (!read_num(path, &level))
            continue;
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu0/cache/index%d/type", idx);
        if (read_text(path, type, sizeof type) != 0)
            continue;
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu0/cache/index%d/size", idx);
        char sz[32] = {0};
        if (read_text(path, sz, sizeof sz) != 0)
            continue;
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu0/cache/index%d/shared_cpu_list", idx);
        char shared[256] = {0};
        if (read_text(path, shared, sizeof shared) != 0)
            continue;
        int cache_type = !strcmp(type, "Data") ? 2 : !strcmp(type, "Instruction") ? 1 : 0;
        uint64_t mask = parse_cpulist(shared);
        if (p) {
            uint8_t *e = p + off;
            put_hdr(e, REL_CACHE, CACHE_ENTRY);
            e[8] = (uint8_t)level;                    /* Level */
            e[9] = 0;                                 /* Associativity */
            *(WORD *)(e + 10) = 0;                    /* LineSize */
            *(DWORD *)(e + 12) = parse_size(sz);      /* CacheSize */
            *(DWORD *)(e + 16) = (DWORD)cache_type;   /* Type */
            memset(e + 20, 0, 18);                    /* Reserved[18] */
            put_group_mask(e, 0, 8 + 30, 8 + 32, mask ? mask : 1ull, 1);
        }
        off += CACHE_ENTRY;
    }
    return off;
}

/* Emits every relationship in `rel`; with p == NULL only the size is accumulated. */
static DWORD emit_relations(DWORD rel, uint8_t *p, DWORD off)
{
    if (rel == REL_ALL || rel == REL_CORE)
        off = emit_cores(p, off);
    if (rel == REL_ALL || rel == REL_CACHE)
        off = emit_caches(p, off);
    if (rel == REL_ALL || rel == REL_NUMA)
        off = emit_one_covering_all(p, off, REL_NUMA);
    if (rel == REL_ALL || rel == REL_PACKAGE)
        off = emit_one_covering_all(p, off, REL_PACKAGE);
    if (rel == REL_ALL || rel == REL_GROUP)
        off = emit_one_covering_all(p, off, REL_GROUP);
    return off;
}

API(kernel32, BOOL, GetLogicalProcessorInformationEx, (DWORD rel, void *buf, DWORD *len))
{
    if (!len || (rel != REL_ALL && rel > REL_GROUP)) {
        aw_set_last_error(ERR_INVALID_PARAMETER);
        return FALSE;
    }
    DWORD need = emit_relations(rel, NULL, 0);
    if (!buf || *len < need) {
        *len = need;
        aw_set_last_error(ERR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    *len = emit_relations(rel, buf, 0);
    return TRUE;
}
