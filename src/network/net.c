/* net.c - portable TCP helpers. */

#include "gw_net.h"

#include <ctype.h>

int gw_socket_valid(gw_socket_t s)
{
    return s != GW_INVALID_SOCKET;
}

int gw_socket_set_nonblock(gw_socket_t s, int on)
{
#if defined(GW_OS_WINDOWS)
    u_long mode = on ? 1UL : 0UL;
    return ioctlsocket(s, FIONBIO, &mode) == 0 ? 0 : -1;
#else
    int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0) {
        return -1;
    }
    if (on) {
        flags |= O_NONBLOCK;
    } else {
        flags &= ~O_NONBLOCK;
    }
    return fcntl(s, F_SETFL, flags) == 0 ? 0 : -1;
#endif
}

int gw_socket_set_timeouts(gw_socket_t s, int recv_ms, int send_ms)
{
#if defined(GW_OS_WINDOWS)
    DWORD v;
    v = (DWORD)(recv_ms > 0 ? recv_ms : 0);
    if (setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&v, sizeof(v)) != 0) {
        return -1;
    }
    v = (DWORD)(send_ms > 0 ? send_ms : 0);
    if (setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&v, sizeof(v)) != 0) {
        return -1;
    }
#else
    struct timeval tv;
    tv.tv_sec = (recv_ms > 0 ? recv_ms : 0) / 1000;
    tv.tv_usec = (long)((recv_ms > 0 ? recv_ms : 0) % 1000) * 1000L;
    if (setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) != 0) {
        return -1;
    }
    tv.tv_sec = (send_ms > 0 ? send_ms : 0) / 1000;
    tv.tv_usec = (long)((send_ms > 0 ? send_ms : 0) % 1000) * 1000L;
    if (setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) != 0) {
        return -1;
    }
#endif
    return 0;
}

int gw_socket_set_nodelay(gw_socket_t s)
{
    int one = 1;
    return setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, (gw_socklen_t)sizeof(one)) == 0
               ? 0
               : -1;
}

int gw_socket_set_reuseaddr(gw_socket_t s)
{
    int one = 1;
    return setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, (gw_socklen_t)sizeof(one)) == 0
               ? 0
               : -1;
}

int gw_addr_parse(const char *text, int default_port, gw_addr *out, char *err, size_t errlen)
{
    char host[128];
    char service[16];
    const char *colon;
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    int rc;

    memset(out, 0, sizeof(*out));
    if (text == NULL || *text == '\0') {
        if (err != NULL && errlen > 0) {
            snprintf(err, errlen, "empty address");
        }
        return -1;
    }

    host[0] = '\0';
    service[0] = '\0';

    if (text[0] == '[') {
        /* [::1]:8080 */
        colon = strchr(text, ']');
        if (colon == NULL) {
            if (err != NULL && errlen > 0) {
                snprintf(err, errlen, "malformed IPv6 address '%s'", text);
            }
            return -1;
        }
        if ((size_t)(colon - text) >= sizeof(host)) {
            return -1;
        }
        memcpy(host, text + 1, (size_t)(colon - text - 1));
        host[colon - text - 1] = '\0';
        if (colon[1] == ':') {
            snprintf(service, sizeof(service), "%s", colon + 2);
        }
    } else {
        colon = strrchr(text, ':');
        if (colon != NULL && strchr(text, ':') == colon) {
            size_t hlen = (size_t)(colon - text);
            if (hlen >= sizeof(host)) {
                return -1;
            }
            memcpy(host, text, hlen);
            host[hlen] = '\0';
            snprintf(service, sizeof(service), "%s", colon + 1);
        } else if (colon == NULL) {
            snprintf(host, sizeof(host), "%s", text);
        } else {
            /* Bare IPv6 literal without port. */
            snprintf(host, sizeof(host), "%s", text);
        }
    }

    if (service[0] == '\0') {
        snprintf(service, sizeof(service), "%d", default_port);
    } else {
        char *endp = NULL;
        long p = strtol(service, &endp, 10);
        if (endp == service || *endp != '\0' || p < 0 || p > 65535) {
            if (err != NULL && errlen > 0) {
                snprintf(err, errlen, "invalid port '%s'", service);
            }
            return -1;
        }
    }

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    if (host[0] == '\0') {
        hints.ai_flags = AI_PASSIVE;
    }
    rc = getaddrinfo(host[0] != '\0' ? host : NULL, service, &hints, &res);
    if (rc != 0 || res == NULL) {
        if (err != NULL && errlen > 0) {
            snprintf(err, errlen, "cannot resolve '%s': %s", text, gai_strerror(rc));
        }
        if (res != NULL) {
            freeaddrinfo(res);
        }
        return -1;
    }
    gw_addr_from_sockaddr(out, res->ai_addr, (gw_socklen_t)res->ai_addrlen);
    freeaddrinfo(res);
    return 0;
}

void gw_addr_from_sockaddr(gw_addr *out, const struct sockaddr *sa, gw_socklen_t slen)
{
    memset(out, 0, sizeof(*out));
    out->family = sa->sa_family;
    out->slen = slen;
    if ((size_t)slen <= sizeof(out->ss)) {
        memcpy(&out->ss, sa, (size_t)slen);
    }
    gw_addr_ip(out, out->host, sizeof(out->host));
    if (sa->sa_family == AF_INET) {
        out->port = ntohs(((const struct sockaddr_in *)sa)->sin_port);
    } else if (sa->sa_family == AF_INET6) {
        out->port = ntohs(((const struct sockaddr_in6 *)sa)->sin6_port);
    }
}

int gw_addr_eq(const gw_addr *a, const gw_addr *b)
{
    if (a->family != b->family || a->port != b->port) {
        return 0;
    }
    if (a->family == AF_INET) {
        const struct sockaddr_in *x = (const struct sockaddr_in *)&a->ss;
        const struct sockaddr_in *y = (const struct sockaddr_in *)&b->ss;
        return x->sin_addr.s_addr == y->sin_addr.s_addr;
    }
    if (a->family == AF_INET6) {
        const struct sockaddr_in6 *x = (const struct sockaddr_in6 *)&a->ss;
        const struct sockaddr_in6 *y = (const struct sockaddr_in6 *)&b->ss;
        return memcmp(&x->sin6_addr, &y->sin6_addr, sizeof(x->sin6_addr)) == 0;
    }
    return 0;
}

int gw_addr_ip(const gw_addr *a, char *buf, size_t n)
{
    const void *src;
    if (a->family == AF_INET) {
        src = &((const struct sockaddr_in *)&a->ss)->sin_addr;
    } else if (a->family == AF_INET6) {
        src = &((const struct sockaddr_in6 *)&a->ss)->sin6_addr;
    } else {
        snprintf(buf, n, "0.0.0.0");
        return -1;
    }
    if (inet_ntop(a->family, src, buf, (gw_socklen_t)n) == NULL) {
        snprintf(buf, n, "unknown");
        return -1;
    }
    return 0;
}

int gw_addr_format(const gw_addr *a, char *buf, size_t n)
{
    char ip[64];
    gw_addr_ip(a, ip, sizeof(ip));
    if (a->family == AF_INET6) {
        return snprintf(buf, n, "[%s]:%d", ip, a->port);
    }
    return snprintf(buf, n, "%s:%d", ip, a->port);
}

int gw_listener_open(const char *host, int port, int backlog, gw_listener *out, char *err,
                     size_t errlen)
{
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    struct addrinfo *it;
    char service[16];
    int rc;
    gw_socket_t fd = GW_INVALID_SOCKET;

    memset(out, 0, sizeof(*out));
    out->fd = GW_INVALID_SOCKET;
    out->port = port;
    snprintf(out->host, sizeof(out->host), "%s", host != NULL ? host : "0.0.0.0");
    snprintf(service, sizeof(service), "%d", port);

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags = AI_PASSIVE;
    rc = getaddrinfo((host != NULL && host[0] != '\0') ? host : NULL, service, &hints, &res);
    if (rc != 0 || res == NULL) {
        if (err != NULL && errlen > 0) {
            snprintf(err, errlen, "getaddrinfo(%s:%d): %s", host != NULL ? host : "*", port,
                     gai_strerror(rc));
        }
        return -1;
    }

    for (it = res; it != NULL; it = it->ai_next) {
        int one = 1;
        fd = socket(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (!gw_socket_valid(fd)) {
            continue;
        }
        gw_socket_set_reuseaddr(fd);
        if (it->ai_family == AF_INET6) {
            setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&one, (gw_socklen_t)sizeof(one));
        }
        if (bind(fd, it->ai_addr, it->ai_addrlen) == 0 && listen(fd, backlog) == 0) {
            break;
        }
        gw_socket_close(fd);
        fd = GW_INVALID_SOCKET;
    }
    freeaddrinfo(res);

    if (!gw_socket_valid(fd)) {
        if (err != NULL && errlen > 0) {
            snprintf(err, errlen, "cannot listen on %s:%d", out->host, port);
        }
        return -1;
    }
    gw_socket_set_nonblock(fd, 1);
    out->fd = fd;
    return 0;
}

void gw_listener_close(gw_listener *l)
{
    if (l != NULL && gw_socket_valid(l->fd)) {
        gw_socket_close(l->fd);
        l->fd = GW_INVALID_SOCKET;
    }
}

gw_socket_t gw_listener_accept(gw_listener *l, gw_addr *peer, int *would_block)
{
    struct sockaddr_storage ss;
    gw_socklen_t slen = (gw_socklen_t)sizeof(ss);
    gw_socket_t fd;

    if (would_block != NULL) {
        *would_block = 0;
    }
    memset(&ss, 0, sizeof(ss));
    fd = accept(l->fd, (struct sockaddr *)&ss, &slen);
    if (!gw_socket_valid(fd)) {
        int e = gw_socket_errno();
        if (would_block != NULL && (e == GW_EWOULDBLOCK || e == GW_EINPROGRESS || e == GW_EINTR)) {
            *would_block = 1;
        }
        return GW_INVALID_SOCKET;
    }
    if (peer != NULL) {
        gw_addr_from_sockaddr(peer, (struct sockaddr *)&ss, slen);
    }
    return fd;
}

gw_socket_t gw_tcp_connect(const gw_addr *addr, int timeout_ms, char *err, size_t errlen)
{
    gw_socket_t fd;
    int rc;
    fd_set wfds;
    fd_set efds;
    struct timeval tv;
    int so_error = 0;
    gw_socklen_t slen = (gw_socklen_t)sizeof(so_error);

    fd = socket(addr->family, SOCK_STREAM, IPPROTO_TCP);
    if (!gw_socket_valid(fd)) {
        if (err != NULL && errlen > 0) {
            snprintf(err, errlen, "socket() failed: %d", gw_socket_errno());
        }
        return GW_INVALID_SOCKET;
    }
    gw_socket_set_nonblock(fd, 1);
    rc = connect(fd, (const struct sockaddr *)&addr->ss, addr->slen);
    if (rc != 0) {
        int e = gw_socket_errno();
        if (e != GW_EINPROGRESS && e != GW_EWOULDBLOCK) {
            if (err != NULL && errlen > 0) {
                snprintf(err, errlen, "connect failed: %d", e);
            }
            gw_socket_close(fd);
            return GW_INVALID_SOCKET;
        }
        FD_ZERO(&wfds);
        FD_ZERO(&efds);
        FD_SET(fd, &wfds);
        FD_SET(fd, &efds);
        tv.tv_sec = (timeout_ms > 0 ? timeout_ms : 1000) / 1000;
        tv.tv_usec = (long)((timeout_ms > 0 ? timeout_ms : 1000) % 1000) * 1000L;
#if defined(GW_OS_WINDOWS)
        rc = select(0, NULL, &wfds, &efds, &tv);
#else
        rc = select(fd + 1, NULL, &wfds, &efds, &tv);
#endif
        if (rc <= 0) {
            if (err != NULL && errlen > 0) {
                snprintf(err, errlen, rc == 0 ? "connect timeout" : "select failed");
            }
            gw_socket_close(fd);
            return GW_INVALID_SOCKET;
        }
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, (char *)&so_error, &slen) != 0 || so_error != 0) {
            if (err != NULL && errlen > 0) {
                snprintf(err, errlen, "connect refused: %d", so_error);
            }
            gw_socket_close(fd);
            return GW_INVALID_SOCKET;
        }
    }
    gw_socket_set_nonblock(fd, 0);
    gw_socket_set_nodelay(fd);
    gw_socket_set_timeouts(fd, timeout_ms > 0 ? timeout_ms : 5000, timeout_ms > 0 ? timeout_ms : 5000);
    return fd;
}

/* ------------------------------------------------------------------ CIDR */

int gw_cidr_parse(const char *text, gw_cidr *out)
{
    char tmp[128];
    char *slash;
    int bits = -1;
    int family;
    unsigned char buf[16];

    memset(out, 0, sizeof(*out));
    if (text == NULL || *text == '\0') {
        return -1;
    }
    snprintf(tmp, sizeof(tmp), "%s", text);
    slash = strchr(tmp, '/');
    if (slash != NULL) {
        *slash = '\0';
        bits = atoi(slash + 1);
    }
    family = strchr(tmp, ':') != NULL ? AF_INET6 : AF_INET;
    if (inet_pton(family, tmp, buf) != 1) {
        return -1;
    }
    if (bits < 0) {
        bits = family == AF_INET ? 32 : 128;
    }
    if (bits > (family == AF_INET ? 32 : 128)) {
        return -1;
    }
    out->family = family;
    out->bits = bits;
    memcpy(out->addr, buf, family == AF_INET ? 4 : 16);
    snprintf(out->text, sizeof(out->text), "%s/%d", tmp, bits);
    return 0;
}

int gw_cidr_match(const gw_cidr *cidr, const gw_addr *addr)
{
    const unsigned char *ip;
    int full_bytes;
    int rest_bits;
    unsigned char mask;

    if (cidr->family != addr->family) {
        return 0;
    }
    if (addr->family == AF_INET) {
        ip = (const unsigned char *)&((const struct sockaddr_in *)&addr->ss)->sin_addr;
    } else if (addr->family == AF_INET6) {
        ip = (const unsigned char *)&((const struct sockaddr_in6 *)&addr->ss)->sin6_addr;
    } else {
        return 0;
    }
    full_bytes = cidr->bits / 8;
    rest_bits = cidr->bits % 8;
    if (full_bytes > 0 && memcmp(ip, cidr->addr, (size_t)full_bytes) != 0) {
        return 0;
    }
    if (rest_bits == 0) {
        return 1;
    }
    mask = (unsigned char)(0xFF << (8 - rest_bits));
    return (ip[full_bytes] & mask) == (cidr->addr[full_bytes] & mask);
}
