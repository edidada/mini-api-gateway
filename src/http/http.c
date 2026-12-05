/* http.c - HTTP/1.x parser and serialiser. */

#include "gw_http.h"

#include <ctype.h>
#include <time.h>

/* ------------------------------------------------------------------ reader */

void gw_reader_init(gw_conn *conn, gw_reader *r)
{
    memset(r, 0, sizeof(*r));
    r->conn = conn;
}

void gw_reader_init_mem(const void *data, size_t len, gw_reader *r)
{
    memset(r, 0, sizeof(*r));
    r->mem = (const unsigned char *)data;
    r->mem_len = len;
    r->mem_mode = 1;
}

static int gw_reader_fill(gw_reader *r)
{
    gw_ssize_t n;

    if (r->pos < r->len) {
        return 0;
    }
    if (r->eof) {
        return -1;
    }
    r->pos = 0;
    r->len = 0;
    n = gw_conn_read(r->conn, r->buf, sizeof(r->buf));
    if (n <= 0) {
        r->eof = 1;
        if (n < 0) {
            r->error = 1;
        }
        return -1;
    }
    r->len = (size_t)n;
    return 0;
}

gw_ssize_t gw_reader_read(gw_reader *r, void *buf, size_t len)
{
    size_t avail;
    size_t n;

    if (len == 0) {
        return 0;
    }
    avail = r->len - r->pos;
    if (avail == 0) {
        if (r->mem_mode) {
            size_t left = r->mem_len - r->mem_pos;
            if (left == 0) {
                r->eof = 1;
                return 0;
            }
            n = len < left ? len : left;
            memcpy(buf, r->mem + r->mem_pos, n);
            r->mem_pos += n;
            return (gw_ssize_t)n;
        }
        if (gw_reader_fill(r) != 0) {
            return 0;
        }
        avail = r->len - r->pos;
    }
    n = len < avail ? len : avail;
    memcpy(buf, r->buf + r->pos, n);
    r->pos += n;
    return (gw_ssize_t)n;
}

int gw_reader_read_exact(gw_reader *r, void *buf, size_t len)
{
    char *p = (char *)buf;
    size_t off = 0;

    while (off < len) {
        gw_ssize_t n = gw_reader_read(r, p + off, len - off);
        if (n <= 0) {
            return -1;
        }
        off += (size_t)n;
    }
    return 0;
}

int gw_reader_readline(gw_reader *r, char *out, size_t outsz)
{
    size_t off = 0;

    if (outsz == 0) {
        return -1;
    }
    for (;;) {
        char ch;
        gw_ssize_t n = gw_reader_read(r, &ch, 1);
        if (n <= 0) {
            return -1;
        }
        if (ch == '\n') {
            break;
        }
        if (ch == '\r') {
            continue;
        }
        if (off + 1 >= outsz) {
            return -1;
        }
        out[off++] = ch;
    }
    out[off] = '\0';
    return 0;
}

int gw_reader_read_until_eof(gw_reader *r, gw_buf *out, size_t max)
{
    char tmp[4096];

    for (;;) {
        gw_ssize_t n = gw_reader_read(r, tmp, sizeof(tmp));
        if (n < 0) {
            return -1;
        }
        if (n == 0) {
            return 0;
        }
        if (out->len + (size_t)n > max) {
            return -2;
        }
        if (gw_buf_append(out, tmp, (size_t)n) != 0) {
            return -1;
        }
    }
}

/* ------------------------------------------------------------ life cycle */

void gw_request_init(gw_request *req)
{
    memset(req, 0, sizeof(*req));
}

void gw_request_free(gw_request *req)
{
    size_t i;

    free(req->target);
    free(req->path);
    free(req->query);
    for (i = 0; i < req->nheaders; i++) {
        free(req->headers[i].name);
        free(req->headers[i].value);
    }
    free(req->headers);
    free(req->body);
    memset(req, 0, sizeof(*req));
}

void gw_response_init(gw_response *resp)
{
    memset(resp, 0, sizeof(*resp));
    gw_buf_init(&resp->body, 0);
}

void gw_response_free(gw_response *resp)
{
    size_t i;

    for (i = 0; i < resp->nheaders; i++) {
        free(resp->headers[i].name);
        free(resp->headers[i].value);
    }
    free(resp->headers);
    gw_buf_free(&resp->body);
    memset(resp, 0, sizeof(*resp));
}

/* ------------------------------------------------------------- accessors */

static int gw_headers_add(gw_http_header **arr, size_t *n, size_t *cap, const char *name,
                          const char *value)
{
    gw_http_header *p;

    if (*n == *cap) {
        size_t ncap = *cap == 0 ? 8 : *cap * 2;
        p = (gw_http_header *)realloc(*arr, ncap * sizeof(gw_http_header));
        if (p == NULL) {
            return -1;
        }
        *arr = p;
        *cap = ncap;
    }
    (*arr)[*n].name = gw_str_dup(name);
    (*arr)[*n].value = gw_str_dup(value != NULL ? value : "");
    if ((*arr)[*n].name == NULL || (*arr)[*n].value == NULL) {
        free((*arr)[*n].name);
        free((*arr)[*n].value);
        return -1;
    }
    (*n)++;
    return 0;
}

static int gw_headers_find(const gw_http_header *arr, size_t n, const char *name)
{
    size_t i;

    for (i = 0; i < n; i++) {
        if (gw_str_ieq(arr[i].name, name)) {
            return (int)i;
        }
    }
    return -1;
}

const char *gw_req_header_value(const gw_request *req, const char *name)
{
    int i = gw_headers_find(req->headers, req->nheaders, name);
    return i >= 0 ? req->headers[i].value : NULL;
}

int gw_req_header_set(gw_request *req, const char *name, const char *value)
{
    int i = gw_headers_find(req->headers, req->nheaders, name);

    if (i >= 0) {
        char *v = gw_str_dup(value != NULL ? value : "");
        if (v == NULL) {
            return -1;
        }
        free(req->headers[i].value);
        req->headers[i].value = v;
        return 0;
    }
    return gw_headers_add(&req->headers, &req->nheaders, &req->headers_cap, name, value);
}

void gw_req_header_remove(gw_request *req, const char *name)
{
    int i = gw_headers_find(req->headers, req->nheaders, name);

    if (i >= 0) {
        free(req->headers[i].name);
        free(req->headers[i].value);
        memmove(&req->headers[i], &req->headers[i + 1],
                (req->nheaders - (size_t)i - 1) * sizeof(gw_http_header));
        req->nheaders--;
    }
}

const char *gw_resp_header_value(const gw_response *resp, const char *name)
{
    int i = gw_headers_find(resp->headers, resp->nheaders, name);
    return i >= 0 ? resp->headers[i].value : NULL;
}

int gw_resp_set_header(gw_response *resp, const char *name, const char *value)
{
    int i = gw_headers_find(resp->headers, resp->nheaders, name);

    if (i >= 0) {
        char *v = gw_str_dup(value != NULL ? value : "");
        if (v == NULL) {
            return -1;
        }
        free(resp->headers[i].value);
        resp->headers[i].value = v;
        return 0;
    }
    return gw_headers_add(&resp->headers, &resp->nheaders, &resp->headers_cap, name, value);
}

void gw_resp_remove_header(gw_response *resp, const char *name)
{
    int i = gw_headers_find(resp->headers, resp->nheaders, name);

    if (i >= 0) {
        free(resp->headers[i].name);
        free(resp->headers[i].value);
        memmove(&resp->headers[i], &resp->headers[i + 1],
                (resp->nheaders - (size_t)i - 1) * sizeof(gw_http_header));
        resp->nheaders--;
    }
}

void gw_resp_set_body(gw_response *resp, const void *body, size_t len)
{
    gw_buf_reset(&resp->body);
    if (len > 0) {
        gw_buf_append(&resp->body, body, len);
    }
}

void gw_resp_set_text(gw_response *resp, int status, const char *content_type, const void *body,
                      size_t len)
{
    resp->status = status;
    gw_resp_remove_header(resp, "Content-Type");
    gw_resp_set_header(resp, "Content-Type", content_type != NULL ? content_type : "text/plain");
    gw_resp_set_body(resp, body, len);
}

/* ----------------------------------------------------------------- parse */

const char *gw_http_status_text(int status)
{
    switch (status) {
    case 100: return "Continue";
    case 200: return "OK";
    case 201: return "Created";
    case 202: return "Accepted";
    case 204: return "No Content";
    case 206: return "Partial Content";
    case 301: return "Moved Permanently";
    case 302: return "Found";
    case 304: return "Not Modified";
    case 307: return "Temporary Redirect";
    case 308: return "Permanent Redirect";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 409: return "Conflict";
    case 411: return "Length Required";
    case 413: return "Payload Too Large";
    case 415: return "Unsupported Media Type";
    case 421: return "Misdirected Request";
    case 429: return "Too Many Requests";
    case 431: return "Request Header Fields Too Large";
    case 451: return "Unavailable For Legal Reasons";
    case 500: return "Internal Server Error";
    case 501: return "Not Implemented";
    case 502: return "Bad Gateway";
    case 503: return "Service Unavailable";
    case 504: return "Gateway Timeout";
    default: return "Unknown";
    }
}

static int gw_http_parse_content_length(const char *v, long long *out)
{
    char *end = NULL;
    long long n;

    if (v == NULL) {
        return -1;
    }
    n = strtoll(v, &end, 10);
    if (end == v || n < 0) {
        return -1;
    }
    while (end != NULL && (*end == ' ' || *end == '\t')) {
        end++;
    }
    if (end != NULL && *end != '\0') {
        return -1;
    }
    *out = n;
    return 0;
}

static int gw_http_has_token(const char *value, const char *token)
{
    char buf[256];
    char *cursor;
    const char *t;

    if (value == NULL) {
        return 0;
    }
    snprintf(buf, sizeof(buf), "%s", value);
    cursor = buf;
    while ((t = gw_next_token(&cursor, ',')) != NULL) {
        if (gw_str_ieq(t, token)) {
            return 1;
        }
    }
    return 0;
}

int gw_http_parse_target(const char *target, char **path, char **query)
{
    const char *p = target;
    const char *q;

    *path = NULL;
    *query = NULL;
    if (target == NULL || *target == '\0') {
        *path = gw_str_dup("/");
        return *path != NULL ? 0 : -1;
    }
    if (gw_str_prefix(p, "http://") || gw_str_prefix(p, "https://")) {
        const char *slash = strchr(p + (p[4] == 's' ? 8 : 7), '/');
        p = slash != NULL ? slash : "/";
    }
    q = strchr(p, '?');
    if (q != NULL) {
        *path = gw_str_ndup(p, (size_t)(q - p));
        *query = gw_str_dup(q + 1);
        if (*path == NULL || *query == NULL) {
            free(*path);
            free(*query);
            return -1;
        }
    } else {
        *path = gw_str_dup(p);
        if (*path == NULL) {
            return -1;
        }
    }
    return 0;
}

static int gw_http_read_chunked(gw_reader *r, gw_buf *out, size_t max)
{
    char line[128];

    for (;;) {
        char *end = NULL;
        unsigned long long size;

        if (gw_reader_readline(r, line, sizeof(line)) != 0) {
            return -1;
        }
        size = strtoull(line, &end, 16);
        if (end == line) {
            return -3;
        }
        if (size == 0) {
            /* Trailer section. */
            for (;;) {
                if (gw_reader_readline(r, line, sizeof(line)) != 0) {
                    return -1;
                }
                if (line[0] == '\0') {
                    return 0;
                }
            }
        }
        if (out->len + (size_t)size > max) {
            return -2;
        }
        if (gw_buf_reserve(out, (size_t)size) != 0) {
            return -1;
        }
        if (gw_reader_read_exact(r, out->data + out->len, (size_t)size) != 0) {
            return -1;
        }
        out->len += (size_t)size;
        out->data[out->len] = '\0';
        if (gw_reader_readline(r, line, sizeof(line)) != 0) {
            return -1;
        }
    }
}

int gw_http_read_request(gw_reader *r, gw_request *req, const gw_http_limits *lim, char *err,
                         size_t errlen)
{
    char line[8192];
    int total_header_bytes = 0;
    char *sp1;
    char *sp2;
    char *p;
    const char *te;
    const char *cl;
    const char *conn;

    gw_request_init(req);

    if (gw_reader_readline(r, line, sizeof(line)) != 0) {
        if (err != NULL && errlen > 0) {
            snprintf(err, errlen, r->eof ? "connection closed" : "read failed");
        }
        return 1;
    }
    /* Tolerate a leading empty line (allowed by RFC 7230 for robustness). */
    if (line[0] == '\0') {
        if (gw_reader_readline(r, line, sizeof(line)) != 0) {
            return 1;
        }
    }

    sp1 = strchr(line, ' ');
    if (sp1 == NULL) {
        if (err != NULL && errlen > 0) {
            snprintf(err, errlen, "malformed request line");
        }
        return -3;
    }
    *sp1 = '\0';
    sp2 = strchr(sp1 + 1, ' ');
    if (sp2 == NULL) {
        if (err != NULL && errlen > 0) {
            snprintf(err, errlen, "malformed request line");
        }
        return -3;
    }
    *sp2 = '\0';

    p = line;
    while (*p != '\0') {
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z'))) {
            if (err != NULL && errlen > 0) {
                snprintf(err, errlen, "invalid method");
            }
            return -3;
        }
        p++;
    }
    if (strlen(line) >= sizeof(req->method)) {
        return -3;
    }
    for (p = line; *p != '\0'; p++) {
        *p = (char)toupper((unsigned char)*p);
    }
    snprintf(req->method, sizeof(req->method), "%s", line);

    snprintf(req->version, sizeof(req->version), "%s", sp2 + 1);
    if (!gw_str_prefix(req->version, "HTTP/1.")) {
        if (err != NULL && errlen > 0) {
            snprintf(err, errlen, "unsupported protocol '%s'", req->version);
        }
        return -3;
    }

    req->target = gw_str_dup(sp1 + 1);
    if (req->target == NULL) {
        return -1;
    }

    for (;;) {
        char *colon;
        char *name;
        char *value;

        if (gw_reader_readline(r, line, sizeof(line)) != 0) {
            if (err != NULL && errlen > 0) {
                snprintf(err, errlen, "truncated headers");
            }
            return -1;
        }
        if (line[0] == '\0') {
            break;
        }
        total_header_bytes += (int)strlen(line) + 2;
        if (total_header_bytes > lim->max_header_bytes) {
            if (err != NULL && errlen > 0) {
                snprintf(err, errlen, "header block too large");
            }
            return -2;
        }
        if (req->nheaders >= (size_t)lim->max_headers) {
            if (err != NULL && errlen > 0) {
                snprintf(err, errlen, "too many headers");
            }
            return -2;
        }
        colon = strchr(line, ':');
        if (colon == NULL) {
            if (err != NULL && errlen > 0) {
                snprintf(err, errlen, "malformed header line");
            }
            return -3;
        }
        *colon = '\0';
        name = gw_str_trim(line);
        value = gw_str_trim(colon + 1);
        if (*name == '\0') {
            return -3;
        }
        if (gw_headers_add(&req->headers, &req->nheaders, &req->headers_cap, name, value) != 0) {
            return -1;
        }
    }

    conn = gw_req_header_value(req, "Connection");
    if (gw_str_ieq(req->version, "HTTP/1.1")) {
        req->keep_alive = !gw_http_has_token(conn, "close");
    } else {
        req->keep_alive = gw_http_has_token(conn, "keep-alive");
    }

    if (gw_str_eq(req->method, "GET") || gw_str_eq(req->method, "HEAD") ||
        gw_str_eq(req->method, "DELETE") || gw_str_eq(req->method, "OPTIONS")) {
        /* Bodies on these methods are legal; fall through to framing. */
    }

    te = gw_req_header_value(req, "Transfer-Encoding");
    cl = gw_req_header_value(req, "Content-Length");
    if (te != NULL && gw_http_has_token(te, "chunked")) {
        gw_buf body;
        int rc;
        req->chunked = 1;
        if (gw_buf_init(&body, 0) != 0) {
            return -1;
        }
        rc = gw_http_read_chunked(r, &body, lim->max_body_bytes);
        if (rc != 0) {
            gw_buf_free(&body);
            if (err != NULL && errlen > 0) {
                snprintf(err, errlen, rc == -2 ? "request body too large" : "invalid chunked body");
            }
            return rc == -2 ? -2 : -3;
        }
        req->body = body.data;
        req->body_len = body.len;
        req->content_length = (long long)body.len;
    } else if (cl != NULL) {
        long long len;
        if (gw_http_parse_content_length(cl, &len) != 0 || len < 0) {
            if (err != NULL && errlen > 0) {
                snprintf(err, errlen, "invalid content-length");
            }
            return -3;
        }
        if ((size_t)len > lim->max_body_bytes) {
            if (err != NULL && errlen > 0) {
                snprintf(err, errlen, "request body too large");
            }
            return -2;
        }
        req->content_length = len;
        if (len > 0) {
            req->body = (char *)malloc((size_t)len + 1);
            if (req->body == NULL) {
                return -1;
            }
            if (gw_reader_read_exact(r, req->body, (size_t)len) != 0) {
                if (err != NULL && errlen > 0) {
                    snprintf(err, errlen, "truncated request body");
                }
                return -1;
            }
            req->body[len] = '\0';
            req->body_len = (size_t)len;
        }
    }

    if (gw_http_parse_target(req->target, &req->path, &req->query) != 0) {
        return -1;
    }
    gw_addr_ip(&req->peer, req->client_ip, sizeof(req->client_ip));
    return 0;
}

int gw_http_read_response(gw_reader *r, gw_response *resp, size_t max_body, int no_body, char *err,
                          size_t errlen)
{
    char line[8192];
    int total_header_bytes = 0;
    char *sp;

    gw_response_init(resp);

    if (gw_reader_readline(r, line, sizeof(line)) != 0) {
        if (err != NULL && errlen > 0) {
            snprintf(err, errlen, "no response from upstream");
        }
        return -1;
    }
    if (!gw_str_prefix(line, "HTTP/1.")) {
        if (err != NULL && errlen > 0) {
            snprintf(err, errlen, "invalid status line");
        }
        return -1;
    }
    sp = strchr(line, ' ');
    if (sp == NULL) {
        return -1;
    }
    resp->status = atoi(sp + 1);
    if (resp->status < 100 || resp->status > 599) {
        return -1;
    }

    for (;;) {
        char *colon;
        char *name;
        char *value;

        if (gw_reader_readline(r, line, sizeof(line)) != 0) {
            if (err != NULL && errlen > 0) {
                snprintf(err, errlen, "truncated upstream headers");
            }
            return -1;
        }
        if (line[0] == '\0') {
            break;
        }
        total_header_bytes += (int)strlen(line) + 2;
        if (total_header_bytes > 64 * 1024) {
            return -1;
        }
        colon = strchr(line, ':');
        if (colon == NULL) {
            return -1;
        }
        *colon = '\0';
        name = gw_str_trim(line);
        value = gw_str_trim(colon + 1);
        if (gw_headers_add(&resp->headers, &resp->nheaders, &resp->headers_cap, name, value) != 0) {
            return -1;
        }
    }

    if (no_body || resp->status == 204 || resp->status == 304 || resp->status < 200) {
        return 0;
    }

    {
        const char *te = gw_resp_header_value(resp, "Transfer-Encoding");
        if (te != NULL && gw_http_has_token(te, "chunked")) {
            int rc = gw_http_read_chunked(r, &resp->body, max_body);
            if (rc != 0) {
                if (err != NULL && errlen > 0) {
                    snprintf(err, errlen, rc == -2 ? "upstream body too large" : "invalid chunked response");
                }
                return -1;
            }
            return 0;
        }
    }

    {
        const char *cl = gw_resp_header_value(resp, "Content-Length");
        if (cl != NULL) {
            long long len;
            if (gw_http_parse_content_length(cl, &len) != 0 || len < 0) {
                return -1;
            }
            if ((size_t)len > max_body) {
                if (err != NULL && errlen > 0) {
                    snprintf(err, errlen, "upstream body too large");
                }
                return -1;
            }
            if (len > 0) {
                if (gw_buf_reserve(&resp->body, (size_t)len) != 0) {
                    return -1;
                }
                if (gw_reader_read_exact(r, resp->body.data, (size_t)len) != 0) {
                    return -1;
                }
                resp->body.len = (size_t)len;
                resp->body.data[resp->body.len] = '\0';
            }
            return 0;
        }
    }

    /* No framing: read until the upstream closes (HTTP/1.0 style). */
    if (gw_reader_read_until_eof(r, &resp->body, max_body) != 0) {
        if (err != NULL && errlen > 0) {
            snprintf(err, errlen, "upstream body too large");
        }
        return -1;
    }
    return 0;
}

/* ----------------------------------------------------------------- write */

void gw_http_date_now(char *buf, size_t n)
{
    time_t now = time(NULL);
    struct tm tmv;
#if defined(GW_OS_WINDOWS)
    gmtime_s(&tmv, &now);
#else
    gmtime_r(&now, &tmv);
#endif
    strftime(buf, n, "%a, %d %b %Y %H:%M:%S GMT", &tmv);
}

int gw_http_write_response(gw_conn *c, gw_response *resp, int keep_alive, int head_only, char *err,
                           size_t errlen)
{
    gw_buf head;
    char date[64];
    size_t i;
    size_t head_len;
    size_t body_len;
    gw_iovec vec[2];
    int rc = 0;
    const char *reason;

    if (resp->status <= 0) {
        resp->status = 200;
    }
    reason = gw_http_status_text(resp->status);
    gw_buf_init(&head, 256);
    gw_http_date_now(date, sizeof(date));

    gw_buf_printf(&head, "HTTP/1.1 %d %s\r\n", resp->status, reason);
    gw_buf_printf(&head, "Date: %s\r\n", date);
    gw_buf_printf(&head, "Server: minigw\r\n");
    if (resp->status != 204 && resp->status != 304) {
        gw_buf_printf(&head, "Content-Length: %zu\r\n", resp->body.len);
    }
    gw_buf_printf(&head, "Connection: %s\r\n", keep_alive ? "keep-alive" : "close");
    gw_buf_printf(&head, "X-Content-Type-Options: nosniff\r\n");

    for (i = 0; i < resp->nheaders; i++) {
        const char *name = resp->headers[i].name;
        const char *value = resp->headers[i].value;
        if (gw_str_ieq(name, "Content-Length") || gw_str_ieq(name, "Connection") ||
            gw_str_ieq(name, "Date") || gw_str_ieq(name, "Server") ||
            gw_str_ieq(name, "Transfer-Encoding") || gw_str_ieq(name, "Keep-Alive")) {
            continue;
        }
        gw_buf_printf(&head, "%s: %s\r\n", name, value);
    }
    gw_buf_puts(&head, "\r\n");

    head_len = head.len;
    body_len = head_only ? 0 : resp->body.len;
    vec[0].base = head.data;
    vec[0].len = head_len;
    vec[1].base = resp->body.data;
    vec[1].len = body_len;

    {
        gw_ssize_t n = gw_conn_writev(c, vec, 2);
        if (n < 0) {
            rc = -1;
        } else if ((size_t)n < head_len + body_len) {
            size_t sent = (size_t)n;
            if (sent < head_len) {
                if (gw_conn_write_all(c, head.data + sent, head_len - sent) != 0) {
                    rc = -1;
                } else if (body_len > 0 && gw_conn_write_all(c, resp->body.data, body_len) != 0) {
                    rc = -1;
                }
            } else {
                size_t body_sent = sent - head_len;
                if (body_sent < body_len &&
                    gw_conn_write_all(c, resp->body.data + body_sent, body_len - body_sent) != 0) {
                    rc = -1;
                }
            }
        }
    }

    if (rc != 0 && err != NULL && errlen > 0) {
        snprintf(err, errlen, "failed to write response");
    }
    gw_buf_free(&head);
    return rc;
}

int gw_http_send_error(gw_conn *c, int status, const char *request_id, const char *message,
                       int keep_alive)
{
    gw_response resp;
    gw_buf body;
    int rc;

    gw_response_init(&resp);
    gw_buf_init(&body, 128);
    resp.status = status;
    gw_buf_printf(&body, "{\"error\":\"%s\",\"status\":%d", gw_http_status_text(status), status);
    if (request_id != NULL && request_id[0] != '\0') {
        gw_buf_printf(&body, ",\"request_id\":\"%s\"", request_id);
    }
    if (message != NULL && message[0] != '\0') {
        gw_buf_printf(&body, ",\"message\":\"%s\"", message);
    }
    gw_buf_puts(&body, "}");
    gw_resp_set_header(&resp, "Content-Type", "application/json");
    gw_resp_set_body(&resp, body.data, body.len);
    rc = gw_http_write_response(c, &resp, keep_alive, 0, NULL, 0);
    gw_buf_free(&body);
    gw_response_free(&resp);
    return rc;
}

/* ----------------------------------------------------------------- misc */

unsigned int gw_http_method_bit(const char *method)
{
    if (method == NULL) {
        return 0;
    }
    if (gw_str_eq(method, "GET")) return GW_METHOD_GET;
    if (gw_str_eq(method, "HEAD")) return GW_METHOD_HEAD;
    if (gw_str_eq(method, "POST")) return GW_METHOD_POST;
    if (gw_str_eq(method, "PUT")) return GW_METHOD_PUT;
    if (gw_str_eq(method, "DELETE")) return GW_METHOD_DELETE;
    if (gw_str_eq(method, "PATCH")) return GW_METHOD_PATCH;
    if (gw_str_eq(method, "OPTIONS")) return GW_METHOD_OPTIONS;
    if (gw_str_eq(method, "TRACE")) return GW_METHOD_TRACE;
    if (gw_str_eq(method, "CONNECT")) return GW_METHOD_CONNECT;
    return 0;
}

int gw_http_is_idempotent(const char *method)
{
    return gw_str_eq(method, "GET") || gw_str_eq(method, "HEAD") || gw_str_eq(method, "PUT") ||
           gw_str_eq(method, "DELETE") || gw_str_eq(method, "OPTIONS");
}

int gw_url_decode(const char *in, char *out, size_t outlen)
{
    size_t oi = 0;

    if (in == NULL || outlen == 0) {
        return -1;
    }
    while (*in != '\0') {
        if (oi + 1 >= outlen) {
            return -1;
        }
        if (*in == '%' && isxdigit((unsigned char)in[1]) && isxdigit((unsigned char)in[2])) {
            char hex[3];
            hex[0] = in[1];
            hex[1] = in[2];
            hex[2] = '\0';
            out[oi++] = (char)strtol(hex, NULL, 16);
            in += 3;
        } else {
            out[oi++] = *in++;
        }
    }
    out[oi] = '\0';
    return (int)oi;
}

int gw_url_encode(const char *in, char *out, size_t outlen)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t oi = 0;

    while (*in != '\0') {
        unsigned char c = (unsigned char)*in;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/') {
            if (oi + 1 >= outlen) {
                return -1;
            }
            out[oi++] = (char)c;
        } else {
            if (oi + 3 >= outlen) {
                return -1;
            }
            out[oi++] = '%';
            out[oi++] = hex[c >> 4];
            out[oi++] = hex[c & 0x0F];
        }
        in++;
    }
    out[oi] = '\0';
    return (int)oi;
}

int gw_http_header_is_hop_by_hop(const char *name)
{
    static const char *names[] = {"connection",    "keep-alive", "proxy-authenticate",
                                  "proxy-authorization", "te",   "trailer",
                                  "transfer-encoding", "upgrade", NULL};
    int i;

    for (i = 0; names[i] != NULL; i++) {
        if (gw_str_ieq(name, names[i])) {
            return 1;
        }
    }
    return 0;
}
