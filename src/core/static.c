/* static.c - safe path resolution and sendfile style delivery. */

#include "gw_static.h"

static const char *mime_for(const char *path)
{
    static const struct {
        const char *ext;
        const char *type;
    } table[] = {{".html", "text/html; charset=utf-8"},
                 {".htm", "text/html; charset=utf-8"},
                 {".css", "text/css; charset=utf-8"},
                 {".js", "application/javascript"},
                 {".mjs", "application/javascript"},
                 {".json", "application/json"},
                 {".png", "image/png"},
                 {".jpg", "image/jpeg"},
                 {".jpeg", "image/jpeg"},
                 {".gif", "image/gif"},
                 {".svg", "image/svg+xml"},
                 {".ico", "image/x-icon"},
                 {".txt", "text/plain; charset=utf-8"},
                 {".xml", "application/xml"},
                 {".wasm", "application/wasm"},
                 {".pdf", "application/pdf"},
                 {".mp4", "video/mp4"},
                 {".woff2", "font/woff2"},
                 {NULL, NULL}};
    size_t i;
    size_t len = strlen(path);

    for (i = 0; table[i].ext != NULL; i++) {
        size_t el = strlen(table[i].ext);
        if (len >= el && gw_str_ieq(path + len - el, table[i].ext)) {
            return table[i].type;
        }
    }
    return "application/octet-stream";
}

int gw_static_serve(gw_exchange *ex, const char *root, const char *url_path)
{
    char decoded[2048];
    char normalized[2048];
    char full[4096];
    FILE *fp;
    long size;
    gw_response *resp = ex->resp;
    int head_only = gw_str_eq(ex->req->method, "HEAD");

    if (gw_url_decode(url_path, decoded, sizeof(decoded)) < 0) {
        gw_resp_set_text(resp, 400, "application/json", "{\"error\":\"bad path\"}",
                         strlen("{\"error\":\"bad path\"}"));
        return 0;
    }

    /* Resolve dot segments and reject traversal. */
    {
        char *cursor = decoded;
        const char *seg;
        size_t oi = 0;
        normalized[0] = '\0';
        while ((seg = gw_next_token(&cursor, '/')) != NULL) {
            if (gw_str_eq(seg, ".")) {
                continue;
            }
            if (gw_str_eq(seg, "..")) {
                gw_resp_set_text(resp, 403, "application/json", "{\"error\":\"forbidden\"}",
                                 strlen("{\"error\":\"forbidden\"}"));
                return 0;
            }
            if (oi + strlen(seg) + 2 >= sizeof(normalized)) {
                gw_resp_set_text(resp, 414, "application/json", "{\"error\":\"path too long\"}",
                                 strlen("{\"error\":\"path too long\"}"));
                return 0;
            }
            normalized[oi++] = '/';
            memcpy(normalized + oi, seg, strlen(seg));
            oi += strlen(seg);
            normalized[oi] = '\0';
        }
        if (oi == 0 || (url_path[0] != '\0' && url_path[strlen(url_path) - 1] == '/')) {
            snprintf(normalized + oi, sizeof(normalized) - oi, "/index.html");
        }
    }

    snprintf(full, sizeof(full), "%s%s", root, normalized);
    fp = fopen(full, "rb");
    if (fp == NULL) {
        gw_resp_set_text(resp, 404, "application/json", "{\"error\":\"not found\"}",
                         strlen("{\"error\":\"not found\"}"));
        return 0;
    }
    if (fseek(fp, 0, SEEK_END) != 0 || (size = ftell(fp)) < 0 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        gw_resp_set_text(resp, 500, "application/json", "{\"error\":\"read failed\"}",
                         strlen("{\"error\":\"read failed\"}"));
        return 0;
    }

    resp->status = 200;
    gw_resp_set_header(resp, "Content-Type", mime_for(normalized));
    gw_resp_set_header(resp, "Cache-Control", "public, max-age=60");
    gw_resp_set_header(resp, "Accept-Ranges", "bytes");

    {
        gw_buf head;
        char date[64];
        char headbuf[1024];
        int n;
        gw_http_date_now(date, sizeof(date));
        n = snprintf(headbuf, sizeof(headbuf),
                     "HTTP/1.1 200 OK\r\nDate: %s\r\nServer: minigw\r\nContent-Type: %s\r\n"
                     "Content-Length: %ld\r\nCache-Control: public, max-age=60\r\n"
                     "Connection: %s\r\n\r\n",
                     date, mime_for(normalized), size, ex->req->keep_alive ? "keep-alive" : "close");
        gw_buf_init(&head, 0);
        gw_buf_append(&head, headbuf, n > 0 ? (size_t)n : 0);
        if (gw_conn_write_all(ex->conn, head.data, head.len) != 0) {
            gw_buf_free(&head);
            fclose(fp);
            ex->response_sent = 1;
            return 0;
        }
        gw_buf_free(&head);
    }

    if (!head_only && size > 0 && gw_send_file(ex->conn, fp, 0, size) != 0) {
        GW_LOGW("static: failed to send %s", full);
    }
    fclose(fp);
    ex->response_sent = 1;
    ex->status = 200;
    return 0;
}
