/* ws2_32: WSASocketW and WSADuplicateSocketW. Sockets are file descriptors. A duplicate is a
 * dup() of the descriptor left inheritable (no CLOEXEC), so a process started afterwards with
 * CreateProcess finds the same descriptor number; WSAPROTOCOL_INFOW carries that number with a
 * magic tag, and WSASocketW given such a record adopts the descriptor. */
#include "aw.h"
#include "k32.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

#define INVALID_SOCKET ((uintptr_t)~(uintptr_t)0)
#define WSAEINVAL 10022
#define WSAENOTSOCK 10038
#define WSAEPROTOTYPE 10041
#define FROM_PROTOCOL_INFO (-1)
#define AW_DUP_MAGIC 0x41574453u /* "AWDS" */

/* WSAPROTOCOL_INFOW (628 bytes): offsets of the fields used here */
#define PI_CATALOG 40
#define PI_FAMILY 76
#define PI_TYPE 88
#define PI_PROTOCOL 92
#define PI_RESERVED 112
#define PI_SIZE 628

uintptr_t WINAPI __aw_ws2_32_socket(int af, int type, int protocol);
void WINAPI __aw_ws2_32_WSASetLastError(int e);

static int fd_family(int fd)
{
    int v = 0;
    socklen_t l = sizeof v;
    if (getsockopt(fd, SOL_SOCKET, SO_DOMAIN, &v, &l) != 0)
        return -1;
    return v == AF_INET ? 2 : v == AF_INET6 ? 23 : v == AF_UNIX ? 1 : v;
}

API(ws2_32, int, WSADuplicateSocketW, (uintptr_t s, DWORD pid, void *info))
{
    (void)pid;
    if (!info) {
        __aw_ws2_32_WSASetLastError(WSAEINVAL);
        return -1;
    }
    int fd = (int)s, type = 0, proto = 0;
    socklen_t l = sizeof type;
    if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &l) != 0) {
        __aw_ws2_32_WSASetLastError(WSAENOTSOCK);
        return -1;
    }
    l = sizeof proto;
    getsockopt(fd, SOL_SOCKET, SO_PROTOCOL, &proto, &l);
    int dup_fd = fcntl(fd, F_DUPFD, 3); /* no CLOEXEC: survives exec into the target process */
    if (dup_fd < 0) {
        __aw_ws2_32_WSASetLastError(WSAEINVAL);
        return -1;
    }
    uint8_t *p = info;
    memset(p, 0, PI_SIZE);
    *(DWORD *)(p + PI_CATALOG) = AW_DUP_MAGIC;
    *(int *)(p + PI_FAMILY) = fd_family(fd);
    *(int *)(p + PI_TYPE) = type;
    *(int *)(p + PI_PROTOCOL) = proto;
    *(DWORD *)(p + PI_RESERVED) = (DWORD)dup_fd;
    return 0;
}

API(ws2_32, uintptr_t, WSASocketW, (int af, int type, int protocol, void *info, DWORD group, DWORD flags))
{
    (void)group;
    (void)flags;
    if (info && *(DWORD *)((uint8_t *)info + PI_CATALOG) == AW_DUP_MAGIC) {
        int fd = (int)*(DWORD *)((uint8_t *)info + PI_RESERVED);
        int t = 0;
        socklen_t l = sizeof t;
        if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &t, &l) != 0) {
            __aw_ws2_32_WSASetLastError(WSAEINVAL);
            return INVALID_SOCKET;
        }
        fcntl(fd, F_SETFD, FD_CLOEXEC); /* the adopted descriptor behaves like one from socket() */
        return (uintptr_t)fd;
    }
    if (info) {
        const uint8_t *p = info;
        if (af == FROM_PROTOCOL_INFO)
            af = *(const int *)(p + PI_FAMILY);
        if (type == FROM_PROTOCOL_INFO)
            type = *(const int *)(p + PI_TYPE);
        if (protocol == FROM_PROTOCOL_INFO)
            protocol = *(const int *)(p + PI_PROTOCOL);
    }
    if (af == FROM_PROTOCOL_INFO || type == FROM_PROTOCOL_INFO) {
        __aw_ws2_32_WSASetLastError(WSAEINVAL);
        return INVALID_SOCKET;
    }
    return __aw_ws2_32_socket(af, type, protocol);
}

/* The protocol info record's fields used above all precede the protocol name, so the ANSI and
 * wide layouts (WSAPROTOCOL_INFOA / W) are interchangeable here. WSA_FLAG_OVERLAPPED needs nothing:
 * every socket is usable for overlapped calls (they complete inside the call). */
API(ws2_32, uintptr_t, WSASocketA, (int af, int type, int protocol, void *info, DWORD group, DWORD flags))
{
    return __aw_ws2_32_WSASocketW(af, type, protocol, info, group, flags);
}

/* {ULONG len; char *buf} */
typedef struct {
    DWORD len;
    char *buf;
} WSABUF_L;

extern int WINAPI __aw_ws2_32_send(uintptr_t s, const char *buf, int len, int flags);
extern int WINAPI __aw_ws2_32_shutdown(uintptr_t s, int how);

/* Sends the optional buffer, then shuts the sending direction down (SD_SEND). */
API(ws2_32, int, WSASendDisconnect, (uintptr_t s, const WSABUF_L *buffer))
{
    if (buffer && buffer->len && buffer->buf) {
        if (__aw_ws2_32_send(s, buffer->buf, (int)buffer->len, 0) < 0)
            return -1;
    }
    return __aw_ws2_32_shutdown(s, 1 /* SD_SEND */);
}
