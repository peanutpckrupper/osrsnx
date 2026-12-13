/* SPDX-License-Identifier: MIT
 * osrsnx: sockets and name resolution.
 *
 * libnx serves sockets through the console's FreeBSD-derived bsd service.
 * The engine uses Linux's layout of struct sockaddr (a 16-bit family, no
 * length byte) and Linux's numbers for families, options and flags, so each
 * call translates them. Constants on the libnx side come from its headers.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <switch.h>

#include "osrsnx.h"
#include "shim.h"

/* ---- families ---- */

static int family_from_bionic(int f) {
    switch (f) {
    case B_AF_UNSPEC: return AF_UNSPEC;
    case B_AF_INET:   return AF_INET;
    case B_AF_INET6:  return AF_INET6;
    case B_AF_UNIX:   return AF_UNIX;
    default:          return -1;
    }
}

static int family_to_bionic(int f) {
    if (f == AF_INET) return B_AF_INET;
    if (f == AF_INET6) return B_AF_INET6;
    if (f == AF_UNIX) return B_AF_UNIX;
    return B_AF_UNSPEC;
}

/* ---- addresses ---- */

/// Converts a bionic address into a libnx one. Returns its length, or 0.
static socklen_t addr_from_bionic(const struct b_sockaddr* in, b_socklen_t in_len, struct sockaddr_storage* out) {
    memset(out, 0, sizeof(*out));
    if (!in || in_len < sizeof(uint16_t))
        return 0;
    if (in->sa_family == B_AF_INET && in_len >= sizeof(struct b_sockaddr_in)) {
        const struct b_sockaddr_in* b = (const void*)in;
        struct sockaddr_in* s = (struct sockaddr_in*)out;
#ifndef OSRSNX_HOST
        s->sin_len = sizeof(*s);
#endif
        s->sin_family = AF_INET;
        s->sin_port = b->sin_port;
        s->sin_addr.s_addr = b->sin_addr;
        return sizeof(*s);
    }
    if (in->sa_family == B_AF_INET6 && in_len >= sizeof(struct b_sockaddr_in6)) {
        const struct b_sockaddr_in6* b = (const void*)in;
        struct sockaddr_in6* s = (struct sockaddr_in6*)out;
        s->sin6_family = AF_INET6;
        s->sin6_port = b->sin6_port;
        s->sin6_flowinfo = b->sin6_flowinfo;
        memcpy(&s->sin6_addr, b->sin6_addr, 16);
        s->sin6_scope_id = b->sin6_scope_id;
        return sizeof(*s);
    }
    return 0;
}

/// Converts a libnx address into a bionic one, truncated to *out_len as
/// Linux does; *out_len becomes the full length.
static void addr_to_bionic(const struct sockaddr* in, struct b_sockaddr* out, b_socklen_t* out_len) {
    if (!out || !out_len)
        return;
    struct b_sockaddr_storage tmp;
    memset(&tmp, 0, sizeof(tmp));
    b_socklen_t len = 0;
    if (in->sa_family == AF_INET) {
        const struct sockaddr_in* s = (const void*)in;
        struct b_sockaddr_in* b = (void*)&tmp;
        b->sin_family = B_AF_INET;
        b->sin_port = s->sin_port;
        b->sin_addr = s->sin_addr.s_addr;
        len = sizeof(*b);
    } else if (in->sa_family == AF_INET6) {
        const struct sockaddr_in6* s = (const void*)in;
        struct b_sockaddr_in6* b = (void*)&tmp;
        b->sin6_family = B_AF_INET6;
        b->sin6_port = s->sin6_port;
        b->sin6_flowinfo = s->sin6_flowinfo;
        memcpy(b->sin6_addr, &s->sin6_addr, 16);
        b->sin6_scope_id = s->sin6_scope_id;
        len = sizeof(*b);
    } else {
        tmp.ss_family = B_AF_UNSPEC;
        len = sizeof(uint16_t);
    }
    memcpy(out, &tmp, *out_len < len ? *out_len : len);
    *out_len = len;
}

static int fail_newlib(void) {
    bionic_set_errno_from_newlib();
    return -1;
}

/* ---- sockets ---- */

int b_socket(int domain, int type, int protocol) {
    const int flags = type & (B_SOCK_NONBLOCK | B_SOCK_CLOEXEC);
    const int base_type = type & ~(B_SOCK_NONBLOCK | B_SOCK_CLOEXEC);
    if (domain == B_AF_UNIX) {
        // Horizon has no local sockets; a connected pair is all the engine
        // can use one for, and socketpair() provides that.
        LOGW("socket(AF_UNIX, %d): not supported", type);
        errno = 97; // EAFNOSUPPORT
        return -1;
    }
    const int fam = family_from_bionic(domain);
    if (fam < 0) {
        errno = 97;
        return -1;
    }
    // SOCK_STREAM and SOCK_DGRAM, and the IPPROTO_ values, are the same.
    int fd = socket(fam, base_type, protocol);
    if (fd < 0)
        return fail_newlib();
    if (fd >= FD_INTERNAL_BASE) {
        close(fd);
        LOGE("socket: newlib returned descriptor %d, which collides with internal descriptors", fd);
        errno = 24; // EMFILE
        return -1;
    }
    fd_mark_socket(fd, true);
    if (flags & B_SOCK_NONBLOCK)
        fcntl(fd, F_SETFL, O_NONBLOCK);
    return fd;
}

int b_connect(int fd, const struct b_sockaddr* addr, b_socklen_t len) {
    struct sockaddr_storage ss;
    socklen_t sl = addr_from_bionic(addr, len, &ss);
    if (!sl) {
        errno = EINVAL;
        return -1;
    }
    return connect(fd, (struct sockaddr*)&ss, sl) == 0 ? 0 : fail_newlib();
}

int b_bind(int fd, const struct b_sockaddr* addr, b_socklen_t len) {
    struct sockaddr_storage ss;
    socklen_t sl = addr_from_bionic(addr, len, &ss);
    if (!sl) {
        errno = EINVAL;
        return -1;
    }
    return bind(fd, (struct sockaddr*)&ss, sl) == 0 ? 0 : fail_newlib();
}

int b_listen(int fd, int backlog) {
    return listen(fd, backlog) == 0 ? 0 : fail_newlib();
}

int b_accept(int fd, struct b_sockaddr* addr, b_socklen_t* len) {
    struct sockaddr_storage ss;
    socklen_t sl = sizeof(ss);
    int nfd = accept(fd, (struct sockaddr*)&ss, &sl);
    if (nfd < 0)
        return fail_newlib();
    fd_mark_socket(nfd, true);
    if (addr && len)
        addr_to_bionic((struct sockaddr*)&ss, addr, len);
    return nfd;
}

int b_getsockname(int fd, struct b_sockaddr* addr, b_socklen_t* len) {
    struct sockaddr_storage ss;
    socklen_t sl = sizeof(ss);
    if (getsockname(fd, (struct sockaddr*)&ss, &sl) != 0)
        return fail_newlib();
    addr_to_bionic((struct sockaddr*)&ss, addr, len);
    return 0;
}

int b_getpeername(int fd, struct b_sockaddr* addr, b_socklen_t* len) {
    struct sockaddr_storage ss;
    socklen_t sl = sizeof(ss);
    if (getpeername(fd, (struct sockaddr*)&ss, &sl) != 0)
        return fail_newlib();
    addr_to_bionic((struct sockaddr*)&ss, addr, len);
    return 0;
}

static int msg_flags_from_bionic(int f) {
    int out = 0;
    if (f & B_MSG_OOB)       out |= MSG_OOB;
    if (f & B_MSG_PEEK)      out |= MSG_PEEK;
    if (f & B_MSG_DONTROUTE) out |= MSG_DONTROUTE;
    if (f & B_MSG_DONTWAIT)  out |= MSG_DONTWAIT;
    if (f & B_MSG_WAITALL)   out |= MSG_WAITALL;
    if (f & B_MSG_EOR)       out |= MSG_EOR;
    // MSG_NOSIGNAL: Horizon never raises SIGPIPE.
    return out;
}

ssize_t b_send(int fd, const void* buf, size_t len, int flags) {
    if (fd_is_internal(fd)) {
        extern ssize_t b_write(int, const void*, size_t);
        return b_write(fd, buf, len);
    }
    ssize_t n = send(fd, buf, len, msg_flags_from_bionic(flags));
    return n >= 0 ? n : fail_newlib();
}

ssize_t b_recv(int fd, void* buf, size_t len, int flags) {
    if (fd_is_internal(fd)) {
        extern ssize_t b_read(int, void*, size_t);
        if (flags & B_MSG_PEEK) {
            LOGE("recv(MSG_PEEK) on an internal socket pair is not supported");
            errno = EINVAL;
            return -1;
        }
        return b_read(fd, buf, len);
    }
    ssize_t n = recv(fd, buf, len, msg_flags_from_bionic(flags));
    return n >= 0 ? n : fail_newlib();
}

ssize_t b_sendto(int fd, const void* buf, size_t len, int flags, const struct b_sockaddr* addr, b_socklen_t alen) {
    if (!addr)
        return b_send(fd, buf, len, flags);
    struct sockaddr_storage ss;
    socklen_t sl = addr_from_bionic(addr, alen, &ss);
    if (!sl) {
        errno = EINVAL;
        return -1;
    }
    ssize_t n = sendto(fd, buf, len, msg_flags_from_bionic(flags), (struct sockaddr*)&ss, sl);
    return n >= 0 ? n : fail_newlib();
}

ssize_t b_recvfrom(int fd, void* buf, size_t len, int flags, struct b_sockaddr* addr, b_socklen_t* alen) {
    if (!addr)
        return b_recv(fd, buf, len, flags);
    struct sockaddr_storage ss;
    socklen_t sl = sizeof(ss);
    ssize_t n = recvfrom(fd, buf, len, msg_flags_from_bionic(flags), (struct sockaddr*)&ss, &sl);
    if (n < 0)
        return fail_newlib();
    addr_to_bionic((struct sockaddr*)&ss, addr, alen);
    return n;
}

int b_shutdown(int fd, int how) {
    if (fd_is_internal(fd))
        return 0;
    return shutdown(fd, how) == 0 ? 0 : fail_newlib();   // SHUT_RD/WR/RDWR are 0/1/2 on both
}

/* ---- options ---- */

/// Maps a Linux (level, option) to libnx's. Returns false if there is none.
static bool sockopt_from_bionic(int level, int opt, int* out_level, int* out_opt) {
    if (level == B_SOL_SOCKET) {
        *out_level = SOL_SOCKET;
        switch (opt) {
        case B_SO_REUSEADDR: *out_opt = SO_REUSEADDR; return true;
        case B_SO_TYPE:      *out_opt = SO_TYPE; return true;
        case B_SO_ERROR:     *out_opt = SO_ERROR; return true;
        case B_SO_DONTROUTE: *out_opt = SO_DONTROUTE; return true;
        case B_SO_BROADCAST: *out_opt = SO_BROADCAST; return true;
        case B_SO_SNDBUF:    *out_opt = SO_SNDBUF; return true;
        case B_SO_RCVBUF:    *out_opt = SO_RCVBUF; return true;
        case B_SO_KEEPALIVE: *out_opt = SO_KEEPALIVE; return true;
        case B_SO_OOBINLINE: *out_opt = SO_OOBINLINE; return true;
        case B_SO_LINGER:    *out_opt = SO_LINGER; return true;
        case B_SO_REUSEPORT: *out_opt = SO_REUSEPORT; return true;
        case B_SO_RCVLOWAT:  *out_opt = SO_RCVLOWAT; return true;
        case B_SO_SNDLOWAT:  *out_opt = SO_SNDLOWAT; return true;
        case B_SO_RCVTIMEO:  *out_opt = SO_RCVTIMEO; return true;
        case B_SO_SNDTIMEO:  *out_opt = SO_SNDTIMEO; return true;
        default: return false;
        }
    }
    if (level == B_IPPROTO_TCP) {
        *out_level = IPPROTO_TCP;
        switch (opt) {
        case B_TCP_NODELAY:   *out_opt = TCP_NODELAY; return true;
        case B_TCP_MAXSEG:    *out_opt = TCP_MAXSEG; return true;
        case B_TCP_KEEPIDLE:  *out_opt = TCP_KEEPIDLE; return true;
        case B_TCP_KEEPINTVL: *out_opt = TCP_KEEPINTVL; return true;
        case B_TCP_KEEPCNT:   *out_opt = TCP_KEEPCNT; return true;
        default: return false;
        }
    }
    if (level == B_IPPROTO_IP) {
        *out_level = IPPROTO_IP;
        if (opt == B_IP_TOS) { *out_opt = IP_TOS; return true; }
        return false;
    }
    if (level == B_IPPROTO_IPV6) {
        *out_level = IPPROTO_IPV6;
        if (opt == B_IPV6_V6ONLY) { *out_opt = IPV6_V6ONLY; return true; }
        return false;
    }
    return false;
}

int b_setsockopt(int fd, int level, int opt, const void* val, b_socklen_t len) {
    int l, o;
    if (!sockopt_from_bionic(level, opt, &l, &o)) {
        LOGW("setsockopt(%d, level %d, option %d): no Horizon equivalent (ENOPROTOOPT)", fd, level, opt);
        errno = 92; // ENOPROTOOPT
        return -1;
    }
    return setsockopt(fd, l, o, val, len) == 0 ? 0 : fail_newlib();
}

int b_getsockopt(int fd, int level, int opt, void* val, b_socklen_t* len) {
    int l, o;
    if (!sockopt_from_bionic(level, opt, &l, &o)) {
        LOGW("getsockopt(%d, level %d, option %d): no Horizon equivalent (ENOPROTOOPT)", fd, level, opt);
        errno = 92;
        return -1;
    }
    socklen_t sl = *len;
    if (getsockopt(fd, l, o, val, &sl) != 0)
        return fail_newlib();
    *len = sl;
    if (level == B_SOL_SOCKET && opt == B_SO_ERROR && sl >= sizeof(int))
        *(int*)val = bionic_errno_from_newlib(*(int*)val);
    return 0;
}

/* ---- name resolution ---- */

static int ai_flags_from_bionic(int f) {
    // bionic uses the BSD values, as libnx does.
    return f;
}

int b_getaddrinfo(const char* node, const char* service, const struct b_addrinfo* hints, struct b_addrinfo** res) {
    struct addrinfo h, *r = NULL;
    memset(&h, 0, sizeof(h));
    if (hints) {
        h.ai_flags = ai_flags_from_bionic(hints->ai_flags);
        const int fam = family_from_bionic(hints->ai_family);
        h.ai_family = fam < 0 ? AF_UNSPEC : fam;
        h.ai_socktype = hints->ai_socktype;
        h.ai_protocol = hints->ai_protocol;
    }
    int rc = getaddrinfo(node, service, hints ? &h : NULL, &r);
    if (rc != 0) {
        LOGI("getaddrinfo(%s, %s) failed: %d (%s)", node ? node : "-", service ? service : "-", rc, gai_strerror(rc));
        if (rc == EAI_SYSTEM)
            bionic_set_errno_from_newlib();
        *res = NULL;
        return rc;   // the EAI_ values are the BSD ones on both
    }
    struct b_addrinfo* head = NULL;
    struct b_addrinfo** tail = &head;
    for (struct addrinfo* a = r; a; a = a->ai_next) {
        if (a->ai_family != AF_INET && a->ai_family != AF_INET6)
            continue;
        struct b_addrinfo* b = calloc(1, sizeof(*b) + sizeof(struct b_sockaddr_storage));
        if (!b)
            break;
        b->ai_flags = a->ai_flags;
        b->ai_family = family_to_bionic(a->ai_family);
        b->ai_socktype = a->ai_socktype;
        b->ai_protocol = a->ai_protocol;
        b->ai_addr = (struct b_sockaddr*)(b + 1);
        b->ai_addrlen = sizeof(struct b_sockaddr_storage);
        addr_to_bionic(a->ai_addr, b->ai_addr, &b->ai_addrlen);
        b->ai_canonname = a->ai_canonname ? strdup(a->ai_canonname) : NULL;
        *tail = b;
        tail = &b->ai_next;
    }
    freeaddrinfo(r);
    *res = head;
    if (!head)
        return EAI_NONAME;
    return 0;
}

void b_freeaddrinfo(struct b_addrinfo* ai) {
    while (ai) {
        struct b_addrinfo* next = ai->ai_next;
        free(ai->ai_canonname);
        free(ai);   // the address is in the same allocation
        ai = next;
    }
}

struct b_hostent {
    char* h_name;
    char** h_aliases;
    int h_addrtype;
    int h_length;
    char** h_addr_list;
};

struct b_hostent* b_gethostbyname(const char* name) {
    static __thread struct b_hostent he;
    struct hostent* h = gethostbyname(name);
    if (!h)
        return NULL;
    he.h_name = h->h_name;
    he.h_aliases = h->h_aliases;
    he.h_addrtype = family_to_bionic(h->h_addrtype);
    he.h_length = h->h_length;
    he.h_addr_list = h->h_addr_list;
    return &he;
}

void* b_getservbyname(const char* name, const char* proto) {
    // Horizon has no services database. The engine passes port numbers.
    LOGI("getservbyname(%s, %s): no services database", name, proto ? proto : "-");
    return NULL;
}

int b_inet_pton(int af, const char* src, void* dst) {
    const int fam = family_from_bionic(af);
    if (fam != AF_INET && fam != AF_INET6) {
        errno = 97;
        return -1;
    }
    int rc = inet_pton(fam, src, dst);
    if (rc < 0)
        bionic_set_errno_from_newlib();
    return rc;
}

const char* b_inet_ntop(int af, const void* src, char* dst, b_socklen_t size) {
    const int fam = family_from_bionic(af);
    if (fam != AF_INET && fam != AF_INET6) {
        errno = 97;
        return NULL;
    }
    const char* r = inet_ntop(fam, src, dst, size);
    if (!r)
        bionic_set_errno_from_newlib();
    return r;
}

unsigned b_if_nametoindex(const char* name) {
    (void)name;
    errno = 19; // ENODEV
    return 0;
}

int b_gethostname(char* name, size_t len) {
    const char host[] = "localhost";
    if (len < sizeof(host)) {
        errno = 36; // ENAMETOOLONG
        return -1;
    }
    memcpy(name, host, sizeof(host));
    return 0;
}
