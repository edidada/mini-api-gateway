/* gw_http.h - HTTP/1.x message parsing and serialisation. */
#ifndef GW_HTTP_H
#define GW_HTTP_H

#include "gw_common.h"
#include "gw_conn.h"

#define GW_METHOD_GET 0x0001u
#define GW_METHOD_HEAD 0x0002u
#define GW_METHOD_POST 0x0004u
#define GW_METHOD_PUT 0x0008u
#define GW_METHOD_DELETE 0x0010u
#define GW_METHOD_PATCH 0x0020u
#define GW_METHOD_OPTIONS 0x0040u
#define GW_METHOD_TRACE 0x0080u
#define GW_METHOD_CONNECT 0x0100u
#define GW_METHOD_ANY 0xFFFFu

typedef struct gw_http_header {
    char *name;
    char *value;
} gw_http_header;

typedef struct gw_request {
    char method[16];
    char *target; /* raw request target, owned */
    char *path;   /* path part, owned */
    char *query;  /* query string without '?', owned or NULL */
    char version[16];
    gw_http_header *headers;
    size_t nheaders;
    size_t headers_cap;
    char *body;
    size_t body_len;
    long long content_length;
    int keep_alive;
    int chunked;
    gw_addr peer;
    char client_ip[64];
    char request_id[40];
} gw_request;

typedef struct gw_response {
    int status;
    gw_http_header *headers;
    size_t nheaders;
    size_t headers_cap;
    gw_buf body;
} gw_response;

typedef struct gw_http_limits {
    int max_header_bytes;
    int max_headers;
    size_t max_body_bytes;
} gw_http_limits;

/* ---------------------------------------------------------------- reader */

typedef struct gw_reader {
    gw_conn *conn;
    const unsigned char *mem;
    size_t mem_len;
    size_t mem_pos;
    int mem_mode;
    unsigned char buf[8192];
    size_t pos;
    size_t len;
    int eof;
    int error;
} gw_reader;

void gw_reader_init(gw_conn *conn, gw_reader *r);
void gw_reader_init_mem(const void *data, size_t len, gw_reader *r);
gw_ssize_t gw_reader_read(gw_reader *r, void *buf, size_t len);
int gw_reader_read_exact(gw_reader *r, void *buf, size_t len);
int gw_reader_readline(gw_reader *r, char *out, size_t outsz);
int gw_reader_read_until_eof(gw_reader *r, gw_buf *out, size_t max);

/* ------------------------------------------------------------ life cycle */

void gw_request_init(gw_request *req);
void gw_request_free(gw_request *req);
void gw_response_init(gw_response *resp);
void gw_response_free(gw_response *resp);

/* ------------------------------------------------------------- accessors */

const char *gw_req_header_value(const gw_request *req, const char *name);
int gw_req_header_set(gw_request *req, const char *name, const char *value);
void gw_req_header_remove(gw_request *req, const char *name);
const char *gw_resp_header_value(const gw_response *resp, const char *name);
int gw_resp_set_header(gw_response *resp, const char *name, const char *value);
void gw_resp_remove_header(gw_response *resp, const char *name);
void gw_resp_set_body(gw_response *resp, const void *body, size_t len);
void gw_resp_set_text(gw_response *resp, int status, const char *content_type, const void *body,
                      size_t len);

/* ----------------------------------------------------------------- parse */

/* Returns 0 on success, 1 when the peer closed before sending anything. */
int gw_http_read_request(gw_reader *r, gw_request *req, const gw_http_limits *lim, char *err,
                         size_t errlen);
/* Returns 0 on success. no_body skips body framing (HEAD / 204 / 304). */
int gw_http_read_response(gw_reader *r, gw_response *resp, size_t max_body, int no_body, char *err,
                          size_t errlen);

/* ----------------------------------------------------------------- write */

int gw_http_write_response(gw_conn *c, gw_response *resp, int keep_alive, int head_only, char *err,
                           size_t errlen);
int gw_http_send_error(gw_conn *c, int status, const char *request_id, const char *message,
                       int keep_alive);

/* ----------------------------------------------------------------- misc */

const char *gw_http_status_text(int status);
unsigned int gw_http_method_bit(const char *method);
int gw_http_is_idempotent(const char *method);
int gw_http_parse_target(const char *target, char **path, char **query);
int gw_url_decode(const char *in, char *out, size_t outlen);
int gw_url_encode(const char *in, char *out, size_t outlen);
void gw_http_date_now(char *buf, size_t n);
int gw_http_header_is_hop_by_hop(const char *name);

#endif /* GW_HTTP_H */
