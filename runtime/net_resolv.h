/* net_resolv: host name, service, protocol and user-name lookups that need no glibc NSS (net_resolv.c). */
#ifndef NET_RESOLV_H
#define NET_RESOLV_H
#include <netdb.h>
#include <sys/socket.h>
#include <sys/types.h>

/* getaddrinfo / getnameinfo with glibc's arguments and return codes (EAI_*), minus NSS.  The list
 * aw_getaddrinfo returns is freed with aw_freeaddrinfo, never with libc's freeaddrinfo. */
int aw_getaddrinfo(const char *node, const char *service, const struct addrinfo *hints, struct addrinfo **res);
void aw_freeaddrinfo(struct addrinfo *ai);
int aw_getnameinfo(const struct sockaddr *sa, socklen_t salen, char *host, socklen_t hostlen, char *serv,
                   socklen_t servlen, int flags);

/* /etc/services and /etc/protocols (built-in tables when the file is missing).  0 = found, -1 = not found. */
typedef struct {
    char name[64];
    char proto[16];
    int port; /* network byte order, as servent.s_port */
} aw_servent;
int aw_getservbyname(const char *name, const char *proto, aw_servent *out);
int aw_getservbyport(int port_net, const char *proto, aw_servent *out);

typedef struct {
    char name[64];
    int number;
} aw_protoent;
int aw_getprotobyname(const char *name, aw_protoent *out);
int aw_getprotobynumber(int number, aw_protoent *out);

/* /etc/passwd entry of a uid.  0 = found, -1 = not found. */
typedef struct {
    char name[64];
    char dir[256];
    char shell[128];
    uid_t uid;
    gid_t gid;
} aw_passwd;
int aw_getpwuid(uid_t uid, aw_passwd *out);

#endif
