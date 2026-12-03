/* net_resolv: host name, service, protocol and user-name lookups with no glibc NSS.
 *
 * The runtime is linked into a static ELF.  In a static binary glibc's getaddrinfo, getpwuid,
 * getservbyname and friends dlopen libnss_* modules from the *host's* glibc at run time, which pulls
 * a second libc into the process (and crashes when the host glibc differs, or when nsswitch.conf
 * names modules such as libnss_resolve).  So the runtime never calls them.  This file does the same
 * jobs from the standard files:
 *
 *   users      /etc/passwd
 *   services   /etc/services    (small built-in table when the file does not exist)
 *   protocols  /etc/protocols   (small built-in table when the file does not exist)
 *   hosts      numeric addresses, /etc/hosts, "localhost", then a DNS stub resolver: UDP to the
 *              nameservers of /etc/resolv.conf (127.0.0.1 if none; systemd-resolved is 127.0.0.53),
 *              A and AAAA in one exchange, search/domain/ndots/timeout/attempts honoured, TCP retry
 *              of a truncated reply, PTR for getnameinfo.
 *
 * What is lost compared with glibc NSS (nsswitch.conf is ignored, "files" then "dns" is fixed):
 *   - mDNS / .local names (nss-mdns), LLMNR, systemd's nss-resolve / nss-myhostname special names,
 *   - LDAP, NIS, SSSD, winbind and any other user, group or host source: users come from the local
 *     /etc/passwd only (the callers fall back to $USER / $HOME),
 *   - /etc/host.conf and the rest of resolv.conf options (rotate, use-vc, edns0, sortlist ...),
 *   - RES_OPTIONS (LOCALDOMAIN is honoured), DNSSEC validation (the nameserver does it),
 *   - the RFC 6724 address sort is reduced to "reachable first, IPv6 before IPv4" (a connected UDP
 *     socket decides reachability, as glibc does), with no prefix-length / scope tie-breaks.
 * Everything else keeps glibc's results: socktype/protocol fan-out, AI_* flags, EAI_* codes.
 */
#define _GNU_SOURCE
#include "net_resolv.h"
#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

/* ---- small file helpers -------------------------------------------------------------------- */
/* Reads one line (cut to cap-1 bytes; the rest of an over-long line is dropped). */
static int next_line(FILE *f, char *buf, size_t cap)
{
    if (!fgets(buf, (int)cap, f))
        return 0;
    size_t n = strlen(buf);
    if (n == cap - 1 && buf[n - 1] != '\n') {
        int c;
        while ((c = getc(f)) != EOF && c != '\n')
            ;
    }
    return 1;
}

/* Splits a configuration line into whitespace-separated tokens, dropping a '#' comment. */
static int split_ws(char *line, char **tok, int max)
{
    char *h = strchr(line, '#');
    if (h)
        *h = 0;
    int n = 0;
    char *p = line;
    while (n < max) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
            p++;
        if (!*p)
            break;
        tok[n++] = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r')
            p++;
        if (*p)
            *p++ = 0;
    }
    return n;
}

static void copy_str(char *dst, size_t cap, const char *src)
{
    size_t n = strnlen(src, cap - 1);
    memcpy(dst, src, n);
    dst[n] = 0;
}

/* ---- users: /etc/passwd -------------------------------------------------------------------- */
int aw_getpwuid(uid_t uid, aw_passwd *out)
{
    FILE *f = fopen("/etc/passwd", "re");
    if (!f)
        return -1;
    char line[1024];
    int rc = -1;
    while (next_line(f, line, sizeof line)) {
        if (line[0] == '#' || line[0] == '+' || line[0] == '-' || line[0] == '\n')
            continue;
        char *fld[7];
        int n = 0;
        char *p = line;
        fld[n++] = p;
        while (n < 7 && (p = strchr(p, ':'))) {
            *p++ = 0;
            fld[n++] = p;
        }
        if (n < 6)
            continue;
        char *nl = strpbrk(fld[n - 1], "\r\n");
        if (nl)
            *nl = 0;
        char *end;
        unsigned long u = strtoul(fld[2], &end, 10);
        if (end == fld[2] || *end || (uid_t)u != uid)
            continue;
        memset(out, 0, sizeof *out);
        copy_str(out->name, sizeof out->name, fld[0]);
        copy_str(out->dir, sizeof out->dir, fld[5]);
        copy_str(out->shell, sizeof out->shell, n > 6 ? fld[6] : "");
        out->uid = uid;
        out->gid = (gid_t)strtoul(fld[3], NULL, 10);
        rc = 0;
        break;
    }
    fclose(f);
    return rc;
}

/* ---- services: /etc/services --------------------------------------------------------------- */
typedef struct {
    const char *name;
    int port;
    int proto; /* 1 tcp, 2 udp, 3 both */
    const char *alias;
} svc_ent;

static const svc_ent svc_tab[] = {
    {"echo", 7, 3, NULL},          {"discard", 9, 3, "sink"},     {"daytime", 13, 3, NULL},
    {"ftp-data", 20, 1, NULL},     {"ftp", 21, 1, NULL},          {"ssh", 22, 1, NULL},
    {"telnet", 23, 1, NULL},       {"smtp", 25, 1, "mail"},       {"time", 37, 3, "timserver"},
    {"domain", 53, 3, "nameserver"}, {"bootps", 67, 2, NULL},     {"bootpc", 68, 2, NULL},
    {"tftp", 69, 2, NULL},         {"gopher", 70, 1, NULL},       {"finger", 79, 1, NULL},
    {"http", 80, 1, "www"},        {"kerberos", 88, 3, "kerberos5"}, {"pop3", 110, 1, "pop-3"},
    {"sunrpc", 111, 3, "portmapper"}, {"nntp", 119, 1, "readnews"}, {"ntp", 123, 2, NULL},
    {"netbios-ns", 137, 2, NULL},  {"netbios-dgm", 138, 2, NULL}, {"netbios-ssn", 139, 1, NULL},
    {"imap2", 143, 1, "imap"},     {"snmp", 161, 2, NULL},        {"snmp-trap", 162, 2, "snmptrap"},
    {"bgp", 179, 1, NULL},         {"irc", 194, 3, NULL},         {"ldap", 389, 3, NULL},
    {"https", 443, 3, NULL},       {"microsoft-ds", 445, 3, NULL}, {"submissions", 465, 1, "smtps"},
    {"syslog", 514, 2, NULL},      {"submission", 587, 1, NULL},  {"ldaps", 636, 3, NULL},
    {"rsync", 873, 1, NULL},       {"imaps", 993, 1, NULL},       {"pop3s", 995, 1, NULL},
    {"ms-sql-s", 1433, 3, NULL},   {"mysql", 3306, 1, NULL},      {"ms-wbt-server", 3389, 1, NULL},
    {"postgresql", 5432, 1, "postgres"}, {"http-alt", 8080, 1, "webcache"},
};

static void svc_fill(aw_servent *out, const char *name, int port_host, const char *proto)
{
    memset(out, 0, sizeof *out);
    snprintf(out->name, sizeof out->name, "%s", name);
    snprintf(out->proto, sizeof out->proto, "%s", proto);
    out->port = htons((uint16_t)port_host);
}

/* name != NULL: look up by name or alias; otherwise by port (host order).  proto NULL = any. */
static int svc_find(const char *name, int port_host, const char *proto, aw_servent *out)
{
    FILE *f = fopen("/etc/services", "re");
    if (!f) {
        for (size_t i = 0; i < sizeof svc_tab / sizeof *svc_tab; i++) {
            const svc_ent *e = &svc_tab[i];
            int hit = name ? !strcmp(name, e->name) || (e->alias && !strcmp(name, e->alias)) : port_host == e->port;
            if (!hit)
                continue;
            for (int k = 1; k <= 2; k++) {
                const char *pn = k == 1 ? "tcp" : "udp";
                if ((e->proto & k) && (!proto || !strcmp(proto, pn))) {
                    svc_fill(out, e->name, e->port, pn);
                    return 0;
                }
            }
        }
        return -1;
    }
    char line[1024], *tok[16];
    int rc = -1;
    while (rc && next_line(f, line, sizeof line)) {
        int n = split_ws(line, tok, 16);
        if (n < 2)
            continue;
        char *slash = strchr(tok[1], '/');
        if (!slash)
            continue;
        *slash++ = 0;
        char *end;
        long port = strtol(tok[1], &end, 10);
        if (end == tok[1] || *end || port < 0 || port > 65535)
            continue;
        if (proto && strcmp(proto, slash))
            continue;
        int hit = !name && port == port_host;
        for (int i = 0; name && i < n && !hit; i++)
            hit = i != 1 && !strcmp(name, tok[i]); /* tok[1] is the port/proto token */
        if (!hit)
            continue;
        svc_fill(out, tok[0], (int)port, slash);
        rc = 0;
    }
    fclose(f);
    return rc;
}

int aw_getservbyname(const char *name, const char *proto, aw_servent *out)
{
    return name ? svc_find(name, 0, proto, out) : -1;
}

int aw_getservbyport(int port_net, const char *proto, aw_servent *out)
{
    return svc_find(NULL, ntohs((uint16_t)port_net), proto, out);
}

/* ---- protocols: /etc/protocols ------------------------------------------------------------- */
static const struct {
    const char *name;
    int number;
    const char *alias;
} proto_tab[] = {
    {"ip", 0, "IP"},         {"icmp", 1, "ICMP"},      {"igmp", 2, "IGMP"},          {"ipencap", 4, "IP-ENCAP"},
    {"tcp", 6, "TCP"},       {"udp", 17, "UDP"},       {"ipv6", 41, "IPv6"},         {"gre", 47, "GRE"},
    {"esp", 50, "IPSEC-ESP"}, {"ah", 51, "IPSEC-AH"},  {"ipv6-icmp", 58, "IPv6-ICMP"}, {"sctp", 132, "SCTP"},
    {"udplite", 136, "UDPLite"}, {"raw", 255, "RAW"},
};

static int proto_find(const char *name, int number, aw_protoent *out)
{
    FILE *f = fopen("/etc/protocols", "re");
    memset(out, 0, sizeof *out);
    if (!f) {
        for (size_t i = 0; i < sizeof proto_tab / sizeof *proto_tab; i++) {
            int hit = name ? !strcmp(name, proto_tab[i].name) || !strcmp(name, proto_tab[i].alias)
                           : number == proto_tab[i].number;
            if (hit) {
                snprintf(out->name, sizeof out->name, "%s", proto_tab[i].name);
                out->number = proto_tab[i].number;
                return 0;
            }
        }
        return -1;
    }
    char line[1024], *tok[16];
    int rc = -1;
    while (rc && next_line(f, line, sizeof line)) {
        int n = split_ws(line, tok, 16);
        if (n < 2)
            continue;
        char *end;
        long num = strtol(tok[1], &end, 10);
        if (end == tok[1] || *end)
            continue;
        int hit = !name && num == number;
        for (int i = 0; name && i < n && !hit; i++)
            hit = i != 1 && !strcmp(name, tok[i]);
        if (!hit)
            continue;
        snprintf(out->name, sizeof out->name, "%s", tok[0]);
        out->number = (int)num;
        rc = 0;
    }
    fclose(f);
    return rc;
}

int aw_getprotobyname(const char *name, aw_protoent *out) { return name ? proto_find(name, 0, out) : -1; }
int aw_getprotobynumber(int number, aw_protoent *out) { return proto_find(NULL, number, out); }

/* ---- resolved addresses -------------------------------------------------------------------- */
typedef struct {
    int family; /* AF_INET or AF_INET6 */
    uint8_t a[16];
    uint32_t scope; /* IPv6 scope id, from "addr%if" */
} raddr;

#define MAXADDR 48
typedef struct {
    raddr addr[MAXADDR];
    int n;
    char canon[256]; /* canonical name: first /etc/hosts name, or owner name of the first DNS record */
    char ptr[256];   /* PTR target */
} hostres;

static void res_add(hostres *r, int family, const uint8_t *a, const char *owner)
{
    if (r->n >= MAXADDR)
        return;
    raddr *x = &r->addr[r->n++];
    memset(x, 0, sizeof *x);
    x->family = family;
    memcpy(x->a, a, family == AF_INET ? 4 : 16);
    if (owner && !r->canon[0])
        snprintf(r->canon, sizeof r->canon, "%s", owner);
}

static int is_v4_loopback(const uint8_t *a) { return a[0] == 127; }
static int is_v6_loopback(const uint8_t *a)
{
    static const uint8_t lo[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    return !memcmp(a, lo, 16);
}
static int addr_is_loopback(const raddr *x)
{
    return x->family == AF_INET ? is_v4_loopback(x->a) : is_v6_loopback(x->a);
}

/* Parses an IPv4 (inet_aton forms, like glibc) or IPv6 literal.  *scope receives "%if" of an IPv6 one. */
static int parse_numeric(const char *s, raddr *out)
{
    memset(out, 0, sizeof *out);
    size_t n = strlen(s);
    if (!n)
        return 0;
    if (strspn(s, "0123456789abcdefABCDEFxX.") == n) {
        struct in_addr ia;
        if (inet_aton(s, &ia)) {
            out->family = AF_INET;
            memcpy(out->a, &ia, 4);
            return 1;
        }
    }
    if (strchr(s, ':')) {
        char buf[64];
        const char *pct = strchr(s, '%');
        size_t l = pct ? (size_t)(pct - s) : n;
        if (l >= sizeof buf)
            return 0;
        memcpy(buf, s, l);
        buf[l] = 0;
        if (inet_pton(AF_INET6, buf, out->a) == 1) {
            out->family = AF_INET6;
            if (pct && pct[1]) {
                char *end;
                unsigned long v = strtoul(pct + 1, &end, 10);
                out->scope = *end ? if_nametoindex(pct + 1) : (uint32_t)v;
                if (!out->scope)
                    return 0;
            }
            return 1;
        }
    }
    return 0;
}

/* ---- /etc/hosts ---------------------------------------------------------------------------- */
/* Forward (name != NULL): adds every address listed for the name.  Reverse (rev != NULL): stores the
 * first name of the line that lists the address in r->ptr. */
static void hosts_scan(const char *name, const raddr *rev, int want4, int want6, hostres *r)
{
    FILE *f = fopen("/etc/hosts", "re");
    if (!f)
        return;
    char line[1024], *tok[24];
    while (next_line(f, line, sizeof line)) {
        int n = split_ws(line, tok, 24);
        raddr a;
        if (n < 2 || !parse_numeric(tok[0], &a))
            continue;
        if (rev) {
            if (a.family == rev->family && !memcmp(a.a, rev->a, a.family == AF_INET ? 4 : 16)) {
                snprintf(r->ptr, sizeof r->ptr, "%s", tok[1]);
                break;
            }
            continue;
        }
        if ((a.family == AF_INET && !want4) || (a.family == AF_INET6 && !want6))
            continue;
        for (int i = 1; i < n; i++)
            if (!strcasecmp(name, tok[i])) {
                res_add(r, a.family, a.a, tok[1]);
                break;
            }
    }
    fclose(f);
}

/* ---- /etc/resolv.conf ---------------------------------------------------------------------- */
#define MAXNS 3
#define MAXSEARCH 6
typedef struct {
    struct sockaddr_storage ns[MAXNS];
    socklen_t nslen[MAXNS];
    int nns;
    char search[MAXSEARCH][256];
    int nsearch;
    int ndots, timeout, attempts;
} resconf;

static void conf_add_search(resconf *rc, const char *d)
{
    size_t l = strlen(d);
    while (l && d[l - 1] == '.')
        l--;
    if (!l || l >= sizeof rc->search[0] || rc->nsearch >= MAXSEARCH)
        return;
    memcpy(rc->search[rc->nsearch], d, l);
    rc->search[rc->nsearch++][l] = 0;
}

static void conf_load(resconf *rc)
{
    memset(rc, 0, sizeof *rc);
    rc->ndots = 1;
    rc->timeout = 5;
    rc->attempts = 2;
    int have_search = 0;
    FILE *f = fopen("/etc/resolv.conf", "re");
    char line[1024], *tok[MAXSEARCH + 2];
    while (f && next_line(f, line, sizeof line)) {
        int n = split_ws(line, tok, MAXSEARCH + 2);
        if (n < 2)
            continue;
        if (!strcmp(tok[0], "nameserver") && rc->nns < MAXNS) {
            raddr a;
            if (!parse_numeric(tok[1], &a))
                continue;
            struct sockaddr_storage *ss = &rc->ns[rc->nns];
            memset(ss, 0, sizeof *ss);
            if (a.family == AF_INET) {
                struct sockaddr_in *s4 = (struct sockaddr_in *)ss;
                s4->sin_family = AF_INET;
                s4->sin_port = htons(53);
                memcpy(&s4->sin_addr, a.a, 4);
                rc->nslen[rc->nns++] = sizeof *s4;
            } else {
                struct sockaddr_in6 *s6 = (struct sockaddr_in6 *)ss;
                s6->sin6_family = AF_INET6;
                s6->sin6_port = htons(53);
                memcpy(&s6->sin6_addr, a.a, 16);
                s6->sin6_scope_id = a.scope;
                rc->nslen[rc->nns++] = sizeof *s6;
            }
        } else if (!strcmp(tok[0], "search") || !strcmp(tok[0], "domain")) {
            rc->nsearch = 0; /* the last one wins */
            have_search = 1;
            for (int i = 1; i < (strcmp(tok[0], "domain") ? n : 2); i++)
                conf_add_search(rc, tok[i]);
        } else if (!strcmp(tok[0], "options")) {
            for (int i = 1; i < n; i++) {
                int v;
                if (sscanf(tok[i], "ndots:%d", &v) == 1)
                    rc->ndots = v < 0 ? 0 : v > 15 ? 15 : v;
                else if (sscanf(tok[i], "timeout:%d", &v) == 1)
                    rc->timeout = v < 1 ? 1 : v > 30 ? 30 : v;
                else if (sscanf(tok[i], "attempts:%d", &v) == 1)
                    rc->attempts = v < 1 ? 1 : v > 5 ? 5 : v;
            }
        }
    }
    if (f)
        fclose(f);
    if (!rc->nns) {
        struct sockaddr_in *s4 = (struct sockaddr_in *)&rc->ns[0];
        memset(s4, 0, sizeof *s4);
        s4->sin_family = AF_INET;
        s4->sin_port = htons(53);
        s4->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        rc->nslen[0] = sizeof *s4;
        rc->nns = 1;
    }
    const char *env = getenv("LOCALDOMAIN");
    if (env && *env) {
        char tmp[512], *t[MAXSEARCH];
        snprintf(tmp, sizeof tmp, "%s", env);
        int n = split_ws(tmp, t, MAXSEARCH);
        rc->nsearch = 0;
        for (int i = 0; i < n; i++)
            conf_add_search(rc, t[i]);
    } else if (!have_search) {
        char host[256];
        if (!gethostname(host, sizeof host - 1)) {
            host[sizeof host - 1] = 0;
            char *dot = strchr(host, '.');
            if (dot)
                conf_add_search(rc, dot + 1);
        }
    }
}

/* ---- DNS wire format and transport --------------------------------------------------------- */
enum { DNS_OK, DNS_NONE, DNS_FAIL, DNS_TIMEOUT };
enum { T_A = 1, T_PTR = 12, T_AAAA = 28 };

typedef struct {
    uint16_t id;
    int qtype;
    int len;
    int done;
    uint8_t pkt[300];
} dnsq;

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static uint16_t rand16(void)
{
    uint16_t v;
    if (getrandom(&v, sizeof v, 0) != (ssize_t)sizeof v) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        v = (uint16_t)(ts.tv_nsec ^ (ts.tv_sec << 7) ^ (unsigned)getpid());
    }
    return v;
}

/* Encodes a dotted name as DNS labels; returns the length or -1. */
static int dn_put(uint8_t *p, size_t cap, const char *name)
{
    size_t o = 0;
    const char *s = name;
    while (*s) {
        const char *dot = strchr(s, '.');
        size_t l = dot ? (size_t)(dot - s) : strlen(s);
        if (l == 0 || l > 63 || o + l + 2 > cap)
            return -1;
        p[o++] = (uint8_t)l;
        memcpy(p + o, s, l);
        o += l;
        s += l;
        if (*s == '.')
            s++;
    }
    if (o + 1 > cap)
        return -1;
    p[o++] = 0;
    return (int)o;
}

/* Decodes a (possibly compressed) name at off; returns the offset after it in the message or -1. */
static int dn_get(const uint8_t *b, int n, int off, char *out, int cap)
{
    int pos = off, end = -1, hops = 0, o = 0;
    for (;;) {
        if (pos >= n)
            return -1;
        int c = b[pos];
        if (c == 0) {
            if (end < 0)
                end = pos + 1;
            break;
        }
        if ((c & 0xc0) == 0xc0) {
            if (pos + 1 >= n)
                return -1;
            if (end < 0)
                end = pos + 2;
            pos = ((c & 0x3f) << 8) | b[pos + 1];
            if (++hops > 32)
                return -1;
            continue;
        }
        if (c & 0xc0)
            return -1;
        if (pos + 1 + c > n || o + c + 2 > cap)
            return -1;
        if (o)
            out[o++] = '.';
        memcpy(out + o, b + pos + 1, (size_t)c);
        o += c;
        pos += 1 + c;
    }
    out[o] = 0;
    return end;
}

static int dns_build(dnsq *q, const char *qname)
{
    uint8_t *p = q->pkt;
    memset(p, 0, 12);
    p[0] = (uint8_t)(q->id >> 8);
    p[1] = (uint8_t)q->id;
    p[2] = 0x01; /* RD */
    p[5] = 1;    /* QDCOUNT */
    int l = dn_put(p + 12, sizeof q->pkt - 16, qname);
    if (l < 0)
        return -1;
    int o = 12 + l;
    p[o++] = 0;
    p[o++] = (uint8_t)q->qtype;
    p[o++] = 0;
    p[o++] = 1; /* IN */
    q->len = o;
    return 0;
}

/* Validates a reply to q and collects its answers into out.  Returns the RCODE, or -1 if the message
 * is not an answer to this query.  *tc is set for a truncated reply (not parsed). */
static int dns_parse(const uint8_t *b, int n, const dnsq *q, const char *qname, hostres *out, int *tc)
{
    if (n < 12 || ((b[0] << 8) | b[1]) != q->id || !(b[2] & 0x80))
        return -1;
    int rcode = b[3] & 15, qd = (b[4] << 8) | b[5], an = (b[6] << 8) | b[7];
    char nm[256];
    if (qd != 1)
        return -1;
    int off = dn_get(b, n, 12, nm, sizeof nm);
    if (off < 0 || off + 4 > n || strcasecmp(nm, qname) || ((b[off] << 8) | b[off + 1]) != q->qtype)
        return -1;
    off += 4;
    *tc = (b[2] & 0x02) != 0;
    if (*tc || rcode)
        return rcode;
    for (int i = 0; i < an; i++) {
        off = dn_get(b, n, off, nm, sizeof nm);
        if (off < 0 || off + 10 > n)
            break;
        int type = (b[off] << 8) | b[off + 1], cls = (b[off + 2] << 8) | b[off + 3];
        int rdl = (b[off + 8] << 8) | b[off + 9];
        off += 10;
        if (off + rdl > n)
            break;
        if (cls == 1 && type == q->qtype) {
            if (type == T_A && rdl == 4)
                res_add(out, AF_INET, b + off, nm);
            else if (type == T_AAAA && rdl == 16)
                res_add(out, AF_INET6, b + off, nm);
            else if (type == T_PTR && !out->ptr[0]) {
                char t[256];
                if (dn_get(b, n, off, t, sizeof t) >= 0)
                    memcpy(out->ptr, t, sizeof t);
            }
        }
        off += rdl;
    }
    return 0;
}

static int read_full(int fd, uint8_t *p, int n)
{
    while (n > 0) {
        ssize_t r = recv(fd, p, (size_t)n, 0);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            return -1;
        p += r;
        n -= (int)r;
    }
    return 0;
}

/* One query over TCP (RFC 1035 4.2.2), for a reply that did not fit in UDP.  Returns the reply length. */
static int tcp_exchange(const resconf *rc, int si, const dnsq *q, uint8_t *buf, int cap)
{
    int fd = socket(rc->ns[si].ss_family, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    struct timeval tv = {rc->timeout, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    int len = -1;
    uint8_t m[sizeof q->pkt + 2], hdr[2];
    m[0] = (uint8_t)(q->len >> 8);
    m[1] = (uint8_t)q->len;
    memcpy(m + 2, q->pkt, (size_t)q->len);
    if (connect(fd, (const struct sockaddr *)&rc->ns[si], rc->nslen[si]) == 0 &&
        send(fd, m, (size_t)q->len + 2, MSG_NOSIGNAL) == q->len + 2 && !read_full(fd, hdr, 2)) {
        int rl = (hdr[0] << 8) | hdr[1];
        if (rl >= 12 && rl <= cap && !read_full(fd, buf, rl))
            len = rl;
    }
    close(fd);
    return len;
}

/* Sends the unanswered queries to server si over UDP and collects replies until every one has an
 * answer from this server or the timeout expires.  Marks answered queries done. */
static void udp_round(const resconf *rc, int si, const char *qname, dnsq *q, int nq, hostres *out, int *nxdomain,
                      int *got_reply)
{
    int fd = socket(rc->ns[si].ss_family, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return;
    if (connect(fd, (const struct sockaddr *)&rc->ns[si], rc->nslen[si]) < 0) {
        close(fd);
        return;
    }
    int waiting = 0, replied[2] = {0, 0}, refused = 0;
    for (int i = 0; i < nq; i++) {
        if (!q[i].done && !refused && send(fd, q[i].pkt, (size_t)q[i].len, MSG_NOSIGNAL) == q[i].len)
            waiting++;
        else {
            replied[i] = 1; /* done already, or not sent */
            refused |= !q[i].done && errno == ECONNREFUSED;
        }
    }
    if (refused) /* an ICMP port unreachable from an earlier send: nothing listens, try the next server */
        waiting = 0;
    long long deadline = now_ms() + (long long)rc->timeout * 1000;
    while (waiting > 0 && !*nxdomain) {
        long long left = deadline - now_ms();
        if (left <= 0)
            break;
        struct pollfd pfd = {fd, POLLIN, 0};
        int pr = poll(&pfd, 1, (int)left);
        if (pr < 0 && errno == EINTR)
            continue;
        if (pr <= 0)
            break;
        uint8_t buf[4096];
        ssize_t n = recv(fd, buf, sizeof buf, 0);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN)
                continue;
            break; /* ECONNREFUSED: nothing listens there, go to the next server */
        }
        for (int i = 0; i < nq; i++) {
            int tc = 0;
            if (n < 12 || replied[i] || ((buf[0] << 8) | buf[1]) != q[i].id)
                continue;
            int rcode = dns_parse(buf, (int)n, &q[i], qname, out, &tc);
            if (rcode < 0)
                break; /* not an answer to this query: ignore */
            *got_reply = 1;
            if (tc) {
                uint8_t *tb = malloc(65535);
                int tl = tb ? tcp_exchange(rc, si, &q[i], tb, 65535) : -1;
                rcode = tl < 0 ? 2 : dns_parse(tb, tl, &q[i], qname, out, &tc);
                if (tc)
                    rcode = 2;
                free(tb);
            }
            replied[i] = 1;
            waiting--;
            if (rcode == 0)
                q[i].done = 1;
            else if (rcode == 3)
                *nxdomain = 1; /* the name does not exist: no point asking for the other type */
            break;             /* any other RCODE (SERVFAIL, REFUSED ...): another server may know */
        }
    }
    close(fd);
}

/* Asks the configured servers for qtypes of qname.  DNS_OK when something was found, DNS_NONE for
 * NXDOMAIN or an empty answer, DNS_FAIL when servers answered but with errors, DNS_TIMEOUT when no
 * server answered at all. */
static int dns_ask(const resconf *rc, const char *qname, const int *qtypes, int nq, hostres *out)
{
    dnsq q[2];
    uint16_t base = rand16();
    if (nq < 1 || nq > 2)
        return DNS_NONE;
    for (int i = 0; i < nq; i++) {
        q[i].id = (uint16_t)(base + i);
        q[i].qtype = qtypes[i];
        q[i].done = 0;
        if (dns_build(&q[i], qname) < 0)
            return DNS_NONE;
    }
    int nx = 0, got = 0;
    for (int att = 0; att < rc->attempts && !nx; att++)
        for (int si = 0; si < rc->nns && !nx; si++) {
            int pending = 0;
            for (int i = 0; i < nq; i++)
                pending += !q[i].done;
            if (!pending)
                goto finished;
            udp_round(rc, si, qname, q, nq, out, &nx, &got);
        }
finished:;
    int pending = 0;
    for (int i = 0; i < nq; i++)
        pending += !q[i].done;
    if (out->n > 0 || out->ptr[0])
        return DNS_OK;
    if (nx || !pending)
        return DNS_NONE;
    return got ? DNS_FAIL : DNS_TIMEOUT;
}

/* Names to try for name, in the resolver's order (absolute, ndots, search list).  Returns the count. */
static int candidates(const char *name, const resconf *rc, char cand[][260])
{
    size_t len = strlen(name);
    int absolute = len && name[len - 1] == '.';
    if (absolute)
        len--;
    if (!len || len > 253)
        return 0;
    int dots = 0, nc = 0;
    for (size_t i = 0; i < len; i++)
        dots += name[i] == '.';
    if (absolute || dots >= rc->ndots)
        snprintf(cand[nc++], 260, "%.*s", (int)len, name);
    if (absolute)
        return nc;
    for (int i = 0; i < rc->nsearch; i++)
        if (len + 1 + strlen(rc->search[i]) <= 253)
            snprintf(cand[nc++], 260, "%.*s.%s", (int)len, name, rc->search[i]);
    if (dots < rc->ndots)
        snprintf(cand[nc++], 260, "%.*s", (int)len, name);
    return nc;
}

/* Forward DNS lookup with the search list.  Returns 0 or an EAI_* code. */
static int dns_lookup_host(const char *name, int want4, int want6, hostres *out)
{
    resconf rc;
    char cand[MAXSEARCH + 2][260];
    int types[2], nt = 0, tempfail = 0;
    if (want6)
        types[nt++] = T_AAAA;
    if (want4)
        types[nt++] = T_A;
    if (!nt)
        return EAI_NONAME;
    conf_load(&rc);
    int nc = candidates(name, &rc, cand);
    for (int i = 0; i < nc; i++) {
        memset(out, 0, sizeof *out);
        int st = dns_ask(&rc, cand[i], types, nt, out);
        if (st == DNS_OK)
            return 0;
        if (st == DNS_TIMEOUT)
            return EAI_AGAIN; /* no server answers: do not repeat the wait for every search suffix */
        if (st == DNS_FAIL)
            tempfail = 1;
    }
    memset(out, 0, sizeof *out);
    return tempfail ? EAI_AGAIN : EAI_NONAME;
}

/* ---- getaddrinfo --------------------------------------------------------------------------- */
typedef struct {
    struct addrinfo ai;
    struct sockaddr_storage ss;
} ainode;

void aw_freeaddrinfo(struct addrinfo *ai)
{
    while (ai) {
        struct addrinfo *next = ai->ai_next;
        free(ai->ai_canonname);
        free(ai); /* the node and its sockaddr are one allocation */
        ai = next;
    }
}

/* Does the host have a non-loopback address of each family?  (AI_ADDRCONFIG, same rules as glibc.) */
static void addrconfig(int *have4, int *have6)
{
    struct ifaddrs *ifa, *p;
    *have4 = *have6 = 0;
    if (getifaddrs(&ifa) != 0) {
        *have4 = *have6 = 1;
        return;
    }
    for (p = ifa; p; p = p->ifa_next) {
        if (!p->ifa_addr)
            continue;
        if (p->ifa_addr->sa_family == AF_INET) {
            const uint8_t *a = (const uint8_t *)&((struct sockaddr_in *)p->ifa_addr)->sin_addr;
            if (!(p->ifa_flags & IFF_LOOPBACK) && !is_v4_loopback(a))
                *have4 = 1;
        } else if (p->ifa_addr->sa_family == AF_INET6) {
            const uint8_t *a = ((struct sockaddr_in6 *)p->ifa_addr)->sin6_addr.s6_addr;
            int linklocal = a[0] == 0xfe && (a[1] & 0xc0) == 0x80;
            if (!(p->ifa_flags & IFF_LOOPBACK) && !is_v6_loopback(a) && !linklocal)
                *have6 = 1;
        }
    }
    freeifaddrs(ifa);
}

/* A connected UDP socket sends nothing but fails when the host has no route to the address. */
static int reachable(const raddr *x)
{
    struct sockaddr_storage ss;
    socklen_t sl;
    memset(&ss, 0, sizeof ss);
    if (x->family == AF_INET) {
        struct sockaddr_in *s4 = (struct sockaddr_in *)&ss;
        s4->sin_family = AF_INET;
        s4->sin_port = htons(9);
        memcpy(&s4->sin_addr, x->a, 4);
        sl = sizeof *s4;
    } else {
        struct sockaddr_in6 *s6 = (struct sockaddr_in6 *)&ss;
        s6->sin6_family = AF_INET6;
        s6->sin6_port = htons(9);
        memcpy(&s6->sin6_addr, x->a, 16);
        s6->sin6_scope_id = x->scope;
        sl = sizeof *s6;
    }
    int fd = socket(x->family, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return 0;
    int ok = connect(fd, (struct sockaddr *)&ss, sl) == 0;
    close(fd);
    return ok;
}

/* Stable sort: reachable before unreachable, IPv6 before IPv4 (RFC 6724 rules 1 and 6, reduced). */
static void sort_addrs(raddr *v, int n)
{
    int score[MAXADDR];
    int has4 = 0, has6 = 0;
    for (int i = 0; i < n; i++) {
        has4 |= v[i].family == AF_INET;
        has6 |= v[i].family == AF_INET6;
    }
    if (!has4 || !has6)
        return;
    for (int i = 0; i < n; i++)
        score[i] = (reachable(&v[i]) ? 2 : 0) + (v[i].family == AF_INET6);
    for (int i = 1; i < n; i++) {
        raddr x = v[i];
        int s = score[i], j = i;
        while (j > 0 && score[j - 1] < s) {
            v[j] = v[j - 1];
            score[j] = score[j - 1];
            j--;
        }
        v[j] = x;
        score[j] = s;
    }
}

static int is_localhost_name(const char *name)
{
    size_t l = strlen(name);
    if (l && name[l - 1] == '.')
        l--;
    return (l == 9 && !strncasecmp(name, "localhost", 9)) ||
           (l > 10 && !strncasecmp(name + l - 10, ".localhost", 10));
}

/* Host name -> addresses of the wanted families: /etc/hosts, built-in localhost, then DNS. */
static int lookup_name(const char *name, int family, int flags, hostres *r)
{
    int want4 = family != AF_INET6 || (flags & AI_V4MAPPED), want6 = family != AF_INET;
    int have4 = 1, have6 = 1;
    memset(r, 0, sizeof *r);
    if (flags & AI_ADDRCONFIG)
        addrconfig(&have4, &have6);
    hosts_scan(name, NULL, want4, want6, r);
    if (!r->n && is_localhost_name(name)) { /* containers often lack /etc/hosts */
        static const uint8_t lo4[4] = {127, 0, 0, 1};
        static const uint8_t lo6[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
        if (want6)
            res_add(r, AF_INET6, lo6, name);
        if (want4)
            res_add(r, AF_INET, lo4, name);
    }
    if (!r->n) {
        int rc = dns_lookup_host(name, want4 && have4, want6 && have6, r);
        if (rc)
            return rc;
    }
    /* AI_ADDRCONFIG drops families the host cannot use, except for loopback addresses */
    if (flags & AI_ADDRCONFIG) {
        int k = 0;
        for (int i = 0; i < r->n; i++) {
            const raddr *x = &r->addr[i];
            if ((x->family == AF_INET ? have4 : have6) || addr_is_loopback(x))
                r->addr[k++] = *x;
        }
        r->n = k;
    }
    return 0;
}

int aw_getaddrinfo(const char *node, const char *service, const struct addrinfo *hints, struct addrinfo **res)
{
    int flags = AI_V4MAPPED | AI_ADDRCONFIG, family = AF_UNSPEC, socktype = 0, proto = 0;
    if (hints) {
        flags = hints->ai_flags;
        family = hints->ai_family;
        socktype = hints->ai_socktype;
        proto = hints->ai_protocol;
    }
    if (flags & ~(AI_PASSIVE | AI_CANONNAME | AI_NUMERICHOST | AI_ADDRCONFIG | AI_V4MAPPED | AI_ALL | AI_NUMERICSERV))
        return EAI_BADFLAGS;
    if (node && node[0] == '*' && !node[1])
        node = NULL;
    if (service && service[0] == '*' && !service[1])
        service = NULL;
    if (!node && !service)
        return EAI_NONAME;
    if ((flags & AI_CANONNAME) && !node)
        return EAI_BADFLAGS;
    if (family != AF_UNSPEC && family != AF_INET && family != AF_INET6)
        return EAI_FAMILY;
    if (socktype != 0 && socktype != SOCK_STREAM && socktype != SOCK_DGRAM && socktype != SOCK_RAW)
        return EAI_SOCKTYPE;
    if (socktype == SOCK_RAW && service)
        return EAI_SERVICE; /* glibc: a service has no meaning for an explicitly requested raw socket */

    /* socktype / protocol pairs to return for every address, as glibc fans them out */
    struct {
        int socktype, proto, ok;
        uint16_t port; /* network order */
    } tl[3];
    int ntl = 0;
    if (!socktype && !proto) {
        tl[ntl].socktype = SOCK_STREAM, tl[ntl++].proto = IPPROTO_TCP;
        tl[ntl].socktype = SOCK_DGRAM, tl[ntl++].proto = IPPROTO_UDP;
        tl[ntl].socktype = SOCK_RAW, tl[ntl++].proto = 0;
    } else if (!socktype) {
        tl[ntl].socktype = proto == IPPROTO_TCP ? SOCK_STREAM : proto == IPPROTO_UDP ? SOCK_DGRAM : SOCK_RAW;
        tl[ntl++].proto = proto;
    } else {
        if ((socktype == SOCK_STREAM && proto == IPPROTO_UDP) || (socktype == SOCK_DGRAM && proto == IPPROTO_TCP))
            return EAI_SOCKTYPE;
        tl[ntl].socktype = socktype;
        tl[ntl++].proto =
            proto ? proto : socktype == SOCK_STREAM ? IPPROTO_TCP : socktype == SOCK_DGRAM ? IPPROTO_UDP : 0;
    }

    /* service -> port, per socktype (a service name has no meaning for a raw socket) */
    int numeric = 0, nok = 0;
    unsigned long pv = 0;
    if (service) {
        char *end;
        pv = strtoul(service, &end, 10);
        numeric = end != service && !*end;
        if (numeric && pv > 65535)
            return EAI_SERVICE;
        if (!numeric && (flags & AI_NUMERICSERV))
            return EAI_NONAME;
    }
    for (int i = 0; i < ntl; i++) {
        aw_servent se;
        tl[i].ok = 1;
        tl[i].port = 0;
        if (service && numeric)
            tl[i].port = htons((uint16_t)pv);
        else if (service && (tl[i].socktype == SOCK_RAW ||
                             aw_getservbyname(service, tl[i].socktype == SOCK_STREAM ? "tcp" : "udp", &se)))
            tl[i].ok = 0;
        else if (service)
            tl[i].port = (uint16_t)se.port;
        nok += tl[i].ok;
    }
    if (!nok)
        return EAI_SERVICE;

    /* addresses */
    hostres *hr = calloc(1, sizeof *hr);
    if (!hr)
        return EAI_MEMORY;
    raddr num;
    int rc = 0, sorted = 1;
    static const uint8_t v6any[16] = {0}, v6lo[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    static const uint8_t v4any[4] = {0, 0, 0, 0}, v4lo[4] = {127, 0, 0, 1};
    if (!node) {
        int pass = flags & AI_PASSIVE;
        sorted = 0;
        /* glibc's order: 0.0.0.0 before :: for a passive (bind) address, ::1 before 127.0.0.1 otherwise */
        if (!pass && family != AF_INET)
            res_add(hr, AF_INET6, v6lo, NULL);
        if (family != AF_INET6)
            res_add(hr, AF_INET, pass ? v4any : v4lo, NULL);
        if (pass && family != AF_INET)
            res_add(hr, AF_INET6, v6any, NULL);
    } else if (parse_numeric(node, &num)) {
        sorted = 0;
        if (num.family == AF_INET && family == AF_INET6) {
            if (flags & AI_V4MAPPED) { /* ::ffff:a.b.c.d */
                memset(&hr->addr[0], 0, sizeof hr->addr[0]);
                hr->addr[0].family = AF_INET6;
                hr->addr[0].a[10] = hr->addr[0].a[11] = 0xff;
                memcpy(hr->addr[0].a + 12, num.a, 4);
                hr->n = 1;
            } else
                rc = EAI_ADDRFAMILY;
        } else if (num.family == AF_INET6 && family == AF_INET)
            rc = EAI_ADDRFAMILY;
        else {
            hr->addr[0] = num;
            hr->n = 1;
        }
        snprintf(hr->canon, sizeof hr->canon, "%s", node);
    } else if (flags & AI_NUMERICHOST)
        rc = EAI_NONAME;
    else
        rc = lookup_name(node, family, flags, hr);
    if (rc) {
        free(hr);
        return rc;
    }

    /* AI_V4MAPPED: with AF_INET6 and no IPv6 address (or with AI_ALL), IPv4 ones come back mapped */
    if (node && family == AF_INET6) {
        raddr tmp[MAXADDR];
        int n6 = 0, n = 0;
        for (int i = 0; i < hr->n; i++)
            n6 += hr->addr[i].family == AF_INET6;
        for (int i = 0; i < hr->n; i++) {
            if (hr->addr[i].family == AF_INET6)
                tmp[n++] = hr->addr[i];
        }
        if ((flags & AI_V4MAPPED) && (!n6 || (flags & AI_ALL)))
            for (int i = 0; i < hr->n; i++)
                if (hr->addr[i].family == AF_INET) {
                    memset(&tmp[n], 0, sizeof tmp[n]);
                    tmp[n].family = AF_INET6;
                    tmp[n].a[10] = tmp[n].a[11] = 0xff;
                    memcpy(tmp[n].a + 12, hr->addr[i].a, 4);
                    n++;
                }
        memcpy(hr->addr, tmp, sizeof(raddr) * (size_t)n);
        hr->n = n;
    } else if (node && family == AF_INET) {
        int n = 0;
        for (int i = 0; i < hr->n; i++)
            if (hr->addr[i].family == AF_INET)
                hr->addr[n++] = hr->addr[i];
        hr->n = n;
    }
    if (!hr->n) {
        free(hr);
        return EAI_NONAME;
    }
    if (sorted)
        sort_addrs(hr->addr, hr->n);

    /* build the list: for every address, one node per socktype */
    struct addrinfo *head = NULL, **tail = &head;
    for (int i = 0; i < hr->n; i++)
        for (int t = 0; t < ntl; t++) {
            if (!tl[t].ok)
                continue;
            ainode *nd = calloc(1, sizeof *nd);
            if (!nd) {
                aw_freeaddrinfo(head);
                free(hr);
                return EAI_MEMORY;
            }
            const raddr *x = &hr->addr[i];
            nd->ai.ai_flags = flags;
            nd->ai.ai_family = x->family;
            nd->ai.ai_socktype = tl[t].socktype;
            nd->ai.ai_protocol = tl[t].proto;
            nd->ai.ai_addr = (struct sockaddr *)&nd->ss;
            if (x->family == AF_INET) {
                struct sockaddr_in *s4 = (struct sockaddr_in *)&nd->ss;
                s4->sin_family = AF_INET;
                s4->sin_port = tl[t].port;
                memcpy(&s4->sin_addr, x->a, 4);
                nd->ai.ai_addrlen = sizeof *s4;
            } else {
                struct sockaddr_in6 *s6 = (struct sockaddr_in6 *)&nd->ss;
                s6->sin6_family = AF_INET6;
                s6->sin6_port = tl[t].port;
                memcpy(&s6->sin6_addr, x->a, 16);
                s6->sin6_scope_id = x->scope;
                nd->ai.ai_addrlen = sizeof *s6;
            }
            if ((flags & AI_CANONNAME) && !head) {
                nd->ai.ai_canonname = strdup(hr->canon[0] ? hr->canon : node);
                if (!nd->ai.ai_canonname) {
                    free(nd);
                    aw_freeaddrinfo(head);
                    free(hr);
                    return EAI_MEMORY;
                }
            }
            *tail = &nd->ai;
            tail = &nd->ai.ai_next;
        }
    free(hr);
    *res = head;
    return head ? 0 : EAI_NONAME;
}

/* ---- getnameinfo --------------------------------------------------------------------------- */
/* Address -> name: /etc/hosts, built-in localhost, then a PTR query.  0 if a name was found. */
static int reverse_name(const raddr *x, char *name, size_t cap)
{
    raddr a = *x;
    hostres *r = calloc(1, sizeof *r);
    int found = 0;
    if (!r)
        return -1;
    if (a.family == AF_INET6 && !memcmp(a.a, "\0\0\0\0\0\0\0\0\0\0\xff\xff", 12)) { /* ::ffff:a.b.c.d */
        a.family = AF_INET;
        memmove(a.a, a.a + 12, 4);
    }
    hosts_scan(NULL, &a, 0, 0, r);
    if (!r->ptr[0] && !a.scope &&
        (a.family == AF_INET ? !memcmp(a.a, "\x7f\0\0\x01", 4) : is_v6_loopback(a.a)))
        snprintf(r->ptr, sizeof r->ptr, "localhost");
    if (!r->ptr[0]) {
        char rev[100], *p = rev;
        if (a.family == AF_INET) {
            snprintf(rev, sizeof rev, "%u.%u.%u.%u.in-addr.arpa", a.a[3], a.a[2], a.a[1], a.a[0]);
        } else {
            for (int i = 15; i >= 0; i--)
                p += sprintf(p, "%x.%x.", a.a[i] & 15, a.a[i] >> 4);
            strcpy(p, "ip6.arpa");
        }
        resconf rc;
        const int types[1] = {T_PTR};
        conf_load(&rc);
        if (dns_ask(&rc, rev, types, 1, r) != DNS_OK)
            r->ptr[0] = 0;
    }
    if (r->ptr[0]) {
        snprintf(name, cap, "%s", r->ptr);
        found = 1;
    }
    free(r);
    return found ? 0 : -1;
}

int aw_getnameinfo(const struct sockaddr *sa, socklen_t salen, char *host, socklen_t hostlen, char *serv,
                   socklen_t servlen, int flags)
{
    if (flags & ~(NI_NUMERICHOST | NI_NUMERICSERV | NI_NOFQDN | NI_NAMEREQD | NI_DGRAM))
        return EAI_BADFLAGS;
    if (!sa || salen < sizeof(sa_family_t))
        return EAI_FAMILY;
    raddr a;
    memset(&a, 0, sizeof a);
    uint16_t port_be;
    if (sa->sa_family == AF_INET && salen >= sizeof(struct sockaddr_in)) {
        const struct sockaddr_in *s4 = (const struct sockaddr_in *)sa;
        a.family = AF_INET;
        memcpy(a.a, &s4->sin_addr, 4);
        port_be = s4->sin_port;
    } else if (sa->sa_family == AF_INET6 && salen >= sizeof(struct sockaddr_in6)) {
        const struct sockaddr_in6 *s6 = (const struct sockaddr_in6 *)sa;
        a.family = AF_INET6;
        memcpy(a.a, &s6->sin6_addr, 16);
        a.scope = s6->sin6_scope_id;
        port_be = s6->sin6_port;
    } else
        return EAI_FAMILY;
    if ((!host || !hostlen) && (!serv || !servlen))
        return EAI_NONAME;

    if (host && hostlen) {
        char name[300];
        int found = !(flags & NI_NUMERICHOST) && !reverse_name(&a, name, sizeof name);
        if (!found) {
            if (flags & NI_NAMEREQD)
                return EAI_NONAME;
            inet_ntop(a.family, a.a, name, sizeof name);
            if (a.family == AF_INET6 && a.scope) {
                char ifn[IF_NAMESIZE];
                size_t l = strlen(name);
                if (!if_indextoname(a.scope, ifn))
                    snprintf(ifn, sizeof ifn, "%u", a.scope);
                snprintf(name + l, sizeof name - l, "%%%s", ifn);
            }
        } else if (flags & NI_NOFQDN) {
            char local[256], *dot = strchr(name, '.');
            if (dot && !gethostname(local, sizeof local - 1)) {
                local[sizeof local - 1] = 0;
                char *ld = strchr(local, '.');
                if (ld && !strcasecmp(ld + 1, dot + 1))
                    *dot = 0;
            }
        }
        if (strlen(name) + 1 > hostlen)
            return EAI_OVERFLOW;
        strcpy(host, name);
    }
    if (serv && servlen) {
        char sb[64];
        aw_servent se;
        if (!(flags & NI_NUMERICSERV) && !aw_getservbyport(port_be, (flags & NI_DGRAM) ? "udp" : "tcp", &se))
            snprintf(sb, sizeof sb, "%s", se.name);
        else
            snprintf(sb, sizeof sb, "%u", ntohs(port_be));
        if (strlen(sb) + 1 > servlen)
            return EAI_OVERFLOW;
        strcpy(serv, sb);
    }
    return 0;
}
