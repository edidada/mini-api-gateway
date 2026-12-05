/* gw_net.h - sockets, addresses and CIDR helpers. */
#ifndef GW_NET_H
#define GW_NET_H

#include "gw_common.h"

typedef struct gw_addr {
    int family; /* AF_INET / AF_INET6 */
    struct sockaddr_storage ss;
    gw_socklen_t slen;
    char host[128]; /* numeric address */
    int port;
} gw_addr;

int gw_socket_valid(gw_socket_t s);
int gw_socket_set_nonblock(gw_socket_t s, int on);
int gw_socket_set_timeouts(gw_socket_t s, int recv_ms, int send_ms);
int gw_socket_set_nodelay(gw_socket_t s);
int gw_socket_set_reuseaddr(gw_socket_t s);

int gw_addr_parse(const char *text, int default_port, gw_addr *out, char *err, size_t errlen);
void gw_addr_from_sockaddr(gw_addr *out, const struct sockaddr *sa, gw_socklen_t slen);
int gw_addr_eq(const gw_addr *a, const gw_addr *b);
/* Formats as "ip:port" (IPv6 in brackets). */
int gw_addr_format(const gw_addr *a, char *buf, size_t n);
int gw_addr_ip(const gw_addr *a, char *buf, size_t n);

typedef struct gw_listener {
    gw_socket_t fd;
    char host[64];
    int port;
} gw_listener;

int gw_listener_open(const char *host, int port, int backlog, gw_listener *out, char *err,
                     size_t errlen);
void gw_listener_close(gw_listener *l);
/* Non-blocking accept. Returns GW_INVALID_SOCKET with *would_block=1 when idle. */
gw_socket_t gw_listener_accept(gw_listener *l, gw_addr *peer, int *would_block);

gw_socket_t gw_tcp_connect(const gw_addr *addr, int timeout_ms, char *err, size_t errlen);

/* ------------------------------------------------------------------ CIDR */

typedef struct gw_cidr {
    int family;
    unsigned char addr[16];
    int bits;
    char text[64];
} gw_cidr;

int gw_cidr_parse(const char *text, gw_cidr *out);
int gw_cidr_match(const gw_cidr *cidr, const gw_addr *addr);

#endif /* GW_NET_H */
