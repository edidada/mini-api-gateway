/* gw_conn.h - connection abstraction (plain TCP or TLS). */
#ifndef GW_CONN_H
#define GW_CONN_H

#include "gw_net.h"

typedef struct gw_iovec {
    const void *base;
    size_t len;
} gw_iovec;

typedef struct gw_conn {
    gw_socket_t fd;
    int timeout_ms;
    int tls_active;
    void *ssl;
} gw_conn;

void gw_conn_init(gw_conn *c, gw_socket_t fd, int timeout_ms);
/* Performs the TLS handshake when TLS support is compiled in and configured. */
int gw_conn_server_handshake(gw_conn *c, char *err, size_t errlen);

gw_ssize_t gw_conn_read(gw_conn *c, void *buf, size_t len);
gw_ssize_t gw_conn_write(gw_conn *c, const void *buf, size_t len);
gw_ssize_t gw_conn_writev(gw_conn *c, const gw_iovec *vec, int nvec);
int gw_conn_write_all(gw_conn *c, const void *buf, size_t len);
void gw_conn_close(gw_conn *c);

/* Zero copy file transfer where the platform supports it. */
int gw_send_file(gw_conn *c, FILE *fp, long long offset, long long len);

int gw_tls_global_init(const char *cert, const char *key, char *err, size_t errlen);
void gw_tls_global_cleanup(void);
int gw_tls_is_enabled(void);
const char *gw_tls_backend(void);

#endif /* GW_CONN_H */
