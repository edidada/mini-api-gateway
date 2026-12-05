/* conn.c - blocking connection I/O with optional OpenSSL TLS. */

#include "gw_conn.h"

#if defined(GW_WITH_TLS)
#include <openssl/ssl.h>
#include <openssl/err.h>
static SSL_CTX *g_ssl_ctx = NULL;
#endif

void gw_conn_init(gw_conn *c, gw_socket_t fd, int timeout_ms)
{
    c->fd = fd;
    c->timeout_ms = timeout_ms;
    c->tls_active = 0;
    c->ssl = NULL;
}

#if defined(GW_WITH_TLS)
int gw_tls_global_init(const char *cert, const char *key, char *err, size_t errlen)
{
    SSL_library_init();
    SSL_load_error_strings();
    OpenSSL_add_all_algorithms();

    g_ssl_ctx = SSL_CTX_new(TLS_server_method());
    if (g_ssl_ctx == NULL) {
        if (err != NULL && errlen > 0) {
            snprintf(err, errlen, "SSL_CTX_new failed");
        }
        return -1;
    }
    SSL_CTX_set_min_proto_version(g_ssl_ctx, TLS1_2_VERSION);
    SSL_CTX_set_options(g_ssl_ctx, SSL_OP_NO_COMPRESSION);
    SSL_CTX_set_mode(g_ssl_ctx, SSL_MODE_RELEASE_BUFFERS);
    if (SSL_CTX_use_certificate_chain_file(g_ssl_ctx, cert) != 1) {
        if (err != NULL && errlen > 0) {
            snprintf(err, errlen, "cannot load certificate '%s'", cert != NULL ? cert : "");
        }
        SSL_CTX_free(g_ssl_ctx);
        g_ssl_ctx = NULL;
        return -1;
    }
    if (SSL_CTX_use_PrivateKey_file(g_ssl_ctx, key, SSL_FILETYPE_PEM) != 1) {
        if (err != NULL && errlen > 0) {
            snprintf(err, errlen, "cannot load private key '%s'", key != NULL ? key : "");
        }
        SSL_CTX_free(g_ssl_ctx);
        g_ssl_ctx = NULL;
        return -1;
    }
    if (SSL_CTX_check_private_key(g_ssl_ctx) != 1) {
        if (err != NULL && errlen > 0) {
            snprintf(err, errlen, "certificate/private key mismatch");
        }
        SSL_CTX_free(g_ssl_ctx);
        g_ssl_ctx = NULL;
        return -1;
    }
    return 0;
}

void gw_tls_global_cleanup(void)
{
    if (g_ssl_ctx != NULL) {
        SSL_CTX_free(g_ssl_ctx);
        g_ssl_ctx = NULL;
    }
}

int gw_tls_is_enabled(void)
{
    return g_ssl_ctx != NULL;
}

const char *gw_tls_backend(void)
{
    return "openssl " OPENSSL_VERSION_TEXT;
}
#else
int gw_tls_global_init(const char *cert, const char *key, char *err, size_t errlen)
{
    (void)cert;
    (void)key;
    if (err != NULL && errlen > 0) {
        snprintf(err, errlen, "TLS support not compiled in (build with -DMINIGW_WITH_TLS=ON)");
    }
    return -1;
}

void gw_tls_global_cleanup(void)
{
}

int gw_tls_is_enabled(void)
{
    return 0;
}

const char *gw_tls_backend(void)
{
    return "none";
}
#endif

int gw_conn_server_handshake(gw_conn *c, char *err, size_t errlen)
{
#if defined(GW_WITH_TLS)
    SSL *ssl;
    int rc;

    if (g_ssl_ctx == NULL) {
        return 0;
    }
    ssl = SSL_new(g_ssl_ctx);
    if (ssl == NULL) {
        return -1;
    }
    SSL_set_fd(ssl, (int)c->fd);
    rc = SSL_accept(ssl);
    if (rc != 1) {
        long e = SSL_get_error(ssl, rc);
        if (err != NULL && errlen > 0) {
            snprintf(err, errlen, "TLS handshake failed (%ld)", e);
        }
        SSL_free(ssl);
        return -1;
    }
    c->ssl = ssl;
    c->tls_active = 1;
    return 0;
#else
    (void)c;
    (void)err;
    (void)errlen;
    return 0;
#endif
}

gw_ssize_t gw_conn_read(gw_conn *c, void *buf, size_t len)
{
    if (len == 0) {
        return 0;
    }
#if defined(GW_WITH_TLS)
    if (c->tls_active && c->ssl != NULL) {
        int n = SSL_read((SSL *)c->ssl, buf, (int)(len > 0x7FFFFFFF ? 0x7FFFFFFF : len));
        if (n <= 0) {
            int e = SSL_get_error((SSL *)c->ssl, n);
            if (e == SSL_ERROR_ZERO_RETURN) {
                return 0;
            }
            if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
                return -1;
            }
            return n == 0 ? 0 : -1;
        }
        return (gw_ssize_t)n;
    }
#else
    (void)c;
#endif
    return (gw_ssize_t)recv(c->fd, (char *)buf, (int)len, 0);
}

gw_ssize_t gw_conn_write(gw_conn *c, const void *buf, size_t len)
{
    if (len == 0) {
        return 0;
    }
#if defined(GW_WITH_TLS)
    if (c->tls_active && c->ssl != NULL) {
        int n = SSL_write((SSL *)c->ssl, buf, (int)(len > 0x7FFFFFFF ? 0x7FFFFFFF : len));
        if (n <= 0) {
            return -1;
        }
        return (gw_ssize_t)n;
    }
#else
    (void)c;
#endif
    return (gw_ssize_t)send(c->fd, (const char *)buf, (int)len, 0);
}

int gw_conn_write_all(gw_conn *c, const void *buf, size_t len)
{
    const char *p = (const char *)buf;
    size_t off = 0;

    while (off < len) {
        gw_ssize_t n = gw_conn_write(c, p + off, len - off);
        if (n <= 0) {
            return -1;
        }
        off += (size_t)n;
    }
    return 0;
}

gw_ssize_t gw_conn_writev(gw_conn *c, const gw_iovec *vec, int nvec)
{
    size_t total = 0;
    int i;

    for (i = 0; i < nvec; i++) {
        total += vec[i].len;
    }
    if (total == 0) {
        return 0;
    }
#if defined(GW_WITH_TLS)
    if (c->tls_active && c->ssl != NULL) {
        /* TLS records are streamed; gather into one buffer. */
        gw_buf tmp;
        gw_ssize_t written;
        if (gw_buf_init(&tmp, total) != 0) {
            return -1;
        }
        for (i = 0; i < nvec; i++) {
            if (gw_buf_append(&tmp, vec[i].base, vec[i].len) != 0) {
                gw_buf_free(&tmp);
                return -1;
            }
        }
        written = gw_conn_write(c, tmp.data, tmp.len);
        gw_buf_free(&tmp);
        return written;
    }
#endif
#if defined(GW_OS_WINDOWS)
    {
        WSABUF bufs[8];
        DWORD sent = 0;
        int n = nvec > 8 ? 8 : nvec;
        if (n <= 0) {
            return -1;
        }
        for (i = 0; i < n; i++) {
            bufs[i].buf = (char *)vec[i].base;
            bufs[i].len = (ULONG)vec[i].len;
        }
        if (WSASend(c->fd, bufs, (DWORD)n, &sent, 0, NULL, NULL) == SOCKET_ERROR) {
            return -1;
        }
        return (gw_ssize_t)sent;
    }
#else
    {
        struct iovec iov[8];
        int n = nvec > 8 ? 8 : nvec;
        ssize_t rc;
        if (n <= 0) {
            return -1;
        }
        for (i = 0; i < n; i++) {
            iov[i].iov_base = (void *)vec[i].base;
            iov[i].iov_len = vec[i].len;
        }
        rc = writev(c->fd, iov, n);
        return (gw_ssize_t)rc;
    }
#endif
}

void gw_conn_close(gw_conn *c)
{
    if (c == NULL) {
        return;
    }
#if defined(GW_WITH_TLS)
    if (c->ssl != NULL) {
        SSL_shutdown((SSL *)c->ssl);
        SSL_free((SSL *)c->ssl);
        c->ssl = NULL;
    }
#endif
    if (gw_socket_valid(c->fd)) {
        gw_socket_close(c->fd);
        c->fd = GW_INVALID_SOCKET;
    }
    c->tls_active = 0;
}

int gw_send_file(gw_conn *c, FILE *fp, long long offset, long long len)
{
#if defined(GW_OS_WINDOWS)
    HANDLE h;
    (void)offset;
#endif

#if defined(GW_WITH_TLS)
    if (c->tls_active) {
        char buf[65536];
        long long left = len;
        if (fseek(fp, (long)offset, SEEK_SET) != 0) {
            return -1;
        }
        while (left > 0) {
            size_t want = (size_t)(left > (long long)sizeof(buf) ? (long long)sizeof(buf) : left);
            size_t rd = fread(buf, 1, want, fp);
            if (rd == 0) {
                return -1;
            }
            if (gw_conn_write_all(c, buf, rd) != 0) {
                return -1;
            }
            left -= (long long)rd;
        }
        return 0;
    }
#endif

#if defined(__linux__)
    {
        off_t off = (off_t)offset;
        long long left = len;
        while (left > 0) {
            ssize_t n = sendfile(c->fd, fileno(fp), &off, (size_t)left);
            if (n <= 0) {
                return -1;
            }
            left -= (long long)n;
        }
        return 0;
    }
#elif defined(__APPLE__)
    {
        off_t off = (off_t)offset;
        long long left = len;
        while (left > 0) {
            off_t chunk = (off_t)left;
            int rc = sendfile(fileno(fp), c->fd, off, &chunk, NULL, 0);
            if (rc != 0 || chunk <= 0) {
                return -1;
            }
            off += chunk;
            left -= (long long)chunk;
        }
        return 0;
    }
#elif defined(GW_OS_WINDOWS)
    h = (HANDLE)_get_osfhandle(_fileno(fp));
    if (h != INVALID_HANDLE_VALUE) {
        OVERLAPPED ov;
        memset(&ov, 0, sizeof(ov));
        ov.Offset = (DWORD)(offset & 0xFFFFFFFFLL);
        ov.OffsetHigh = (DWORD)((unsigned long long)offset >> 32);
        if (TransmitFile(c->fd, h, (DWORD)(len > 0x7FFFFFFF ? 0x7FFFFFFF : len), 0, &ov, NULL, 0)) {
            return 0;
        }
    }
    /* fall through to buffered copy */
#endif
    {
        char buf[65536];
        long long left = len;
        if (fseek(fp, (long)offset, SEEK_SET) != 0) {
            return -1;
        }
        while (left > 0) {
            size_t want = (size_t)(left > (long long)sizeof(buf) ? (long long)sizeof(buf) : left);
            size_t rd = fread(buf, 1, want, fp);
            if (rd == 0) {
                return -1;
            }
            if (gw_conn_write_all(c, buf, rd) != 0) {
                return -1;
            }
            left -= (long long)rd;
        }
        return 0;
    }
}
