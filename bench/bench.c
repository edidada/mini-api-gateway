/* bench.c - small HTTP load generator used for the performance notes.
 *
 * Usage: minigw-bench [-c concurrency] [-n requests per worker]
 *                     [-H host] [-p port] [-u path] [-k]
 * It speaks HTTP/1.1 directly so it can measure the gateway without any
 * extra tooling on the CI machines.
 */

#include "gw_common.h"
#include "gw_conn.h"
#include "gw_net.h"
#include "gw_platform.h"

typedef struct {
    gw_addr addr;
    const char *host_header;
    const char *path;
    int requests;
    int keepalive;
    long long *lat;
    int failures;
    int ok;
} bench_worker;

/* Returns the offset just past the CRLFCRLF terminating the header block. */
static size_t find_header_end(const char *data, size_t len)
{
    size_t i;
    for (i = 3; i < len; i++) {
        if (data[i - 3] == '\r' && data[i - 2] == '\n' && data[i - 1] == '\r' && data[i] == '\n') {
            return i + 1;
        }
    }
    return 0;
}

static long long parse_content_length(const char *head, size_t len)
{
    size_t i = 0;
    while (i < len) {
        size_t start = i;
        size_t end;
        while (i < len && !(head[i] == '\r' && i + 1 < len && head[i + 1] == '\n')) {
            i++;
        }
        end = i;
        i += 2;
        if (end - start > 15 && gw_strnicmp(head + start, "content-length:", 15) == 0) {
            char tmp[32];
            size_t vstart = start + 15;
            size_t n = 0;
            while (vstart < end && (head[vstart] == ' ' || head[vstart] == '\t')) {
                vstart++;
            }
            while (vstart < end && n + 1 < sizeof(tmp) && head[vstart] >= '0' && head[vstart] <= '9') {
                tmp[n++] = head[vstart++];
            }
            tmp[n] = '\0';
            return atoll(tmp);
        }
    }
    return 0;
}

static int read_response(gw_conn *c, gw_buf *head, gw_buf *body)
{
    char tmp[8192];
    size_t header_end = 0;
    long long content_length;

    gw_buf_reset(head);
    gw_buf_reset(body);
    for (;;) {
        gw_ssize_t n = gw_conn_read(c, tmp, sizeof(tmp));
        if (n <= 0) {
            return -1;
        }
        if (gw_buf_append(head, tmp, (size_t)n) != 0) {
            return -1;
        }
        header_end = find_header_end(head->data, head->len);
        if (header_end != 0) {
            break;
        }
        if (head->len > 256 * 1024) {
            return -1;
        }
    }
    content_length = parse_content_length(head->data, header_end);
    if (head->len > header_end) {
        gw_buf_append(body, head->data + header_end, head->len - header_end);
    }
    while ((long long)body->len < content_length) {
        gw_ssize_t n = gw_conn_read(c, tmp, sizeof(tmp));
        if (n <= 0) {
            return -1;
        }
        if (gw_buf_append(body, tmp, (size_t)n) != 0) {
            return -1;
        }
    }
    return head->data[9] == '2' ? 0 : 1;
}

static GW_THREAD_RET bench_thread(GW_THREAD_ARG arg)
{
    bench_worker *w = (bench_worker *)arg;
    gw_buf req, head, body;
    gw_conn conn;
    int i;
    char err[128];

    gw_buf_init(&req, 256);
    gw_buf_init(&head, 0);
    gw_buf_init(&body, 0);
    gw_buf_printf(&req,
                  "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: minigw-bench\r\n"
                  "Accept: */*\r\nConnection: %s\r\n\r\n",
                  w->path, w->host_header, w->keepalive ? "keep-alive" : "close");

    for (i = 0; i < w->requests; i++) {
        long long t0;
        int connected = 0;
        gw_socket_t fd;

        if (i == 0 || !w->keepalive) {
            fd = gw_tcp_connect(&w->addr, 2000, err, sizeof(err));
            if (fd == GW_INVALID_SOCKET) {
                w->failures++;
                continue;
            }
            gw_conn_init(&conn, fd, 5000);
            connected = 1;
        }
        t0 = gw_now_ms();
        if (gw_conn_write_all(&conn, req.data, req.len) != 0) {
            w->failures++;
            gw_conn_close(&conn);
            continue;
        }
        {
            int rc = read_response(&conn, &head, &body);
            if (rc == 0) {
                w->ok++;
            } else {
                w->failures++;
                if (connected) {
                    gw_conn_close(&conn);
                }
                continue;
            }
        }
        w->lat[i] = gw_now_ms() - t0;
        if (connected && !w->keepalive) {
            gw_conn_close(&conn);
        }
    }
    if (w->keepalive) {
        gw_conn_close(&conn);
    }
    gw_buf_free(&req);
    gw_buf_free(&head);
    gw_buf_free(&body);
    return (GW_THREAD_RET)0;
}

static int cmp_ll(const void *a, const void *b)
{
    long long x = *(const long long *)a;
    long long y = *(const long long *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

int main(int argc, char **argv)
{
    const char *host = "127.0.0.1";
    const char *path = "/";
    int port = 8080;
    int concurrency = 4;
    int requests = 1000;
    int keepalive = 1;
    int i;
    char addr_text[128];
    char err[256];
    gw_addr addr;
    bench_worker *workers;
    gw_thread *threads;
    long long *all;
    long long t0;
    int total_ok = 0;
    int total_fail = 0;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) {
            concurrency = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) {
            requests = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-H") == 0 && i + 1 < argc) {
            host = argv[++i];
        } else if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) {
            port = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-u") == 0 && i + 1 < argc) {
            path = argv[++i];
        } else if (strcmp(argv[i], "-k") == 0) {
            keepalive = 1;
        } else if (strcmp(argv[i], "--no-keepalive") == 0) {
            keepalive = 0;
        } else {
            fprintf(stderr,
                    "usage: %s [-c concurrency] [-n requests-per-worker] [-H host] "
                    "[-p port] [-u path] [-k|--no-keepalive]\n",
                    argv[0]);
            return 2;
        }
    }
    if (concurrency < 1) {
        concurrency = 1;
    }
    if (requests < 1) {
        requests = 1;
    }
    if (gw_net_init() != 0) {
        fprintf(stderr, "network init failed\n");
        return 1;
    }
    snprintf(addr_text, sizeof(addr_text), "%s:%d", host, port);
    if (gw_addr_parse(addr_text, port, &addr, err, sizeof(err)) != 0) {
        fprintf(stderr, "bad address: %s\n", err);
        return 1;
    }

    workers = (bench_worker *)calloc((size_t)concurrency, sizeof(bench_worker));
    threads = (gw_thread *)calloc((size_t)concurrency, sizeof(gw_thread));
    all = (long long *)calloc((size_t)concurrency * (size_t)requests, sizeof(long long));
    if (workers == NULL || threads == NULL || all == NULL) {
        fprintf(stderr, "out of memory\n");
        return 1;
    }
    t0 = gw_now_ms();
    for (i = 0; i < concurrency; i++) {
        workers[i].addr = addr;
        workers[i].host_header = host;
        workers[i].path = path;
        workers[i].requests = requests;
        workers[i].keepalive = keepalive;
        workers[i].lat = all + (size_t)i * (size_t)requests;
        gw_thread_start(&threads[i], bench_thread, &workers[i]);
    }
    for (i = 0; i < concurrency; i++) {
        gw_thread_join(&threads[i]);
        total_ok += workers[i].ok;
        total_fail += workers[i].failures;
    }
    {
        long long elapsed = gw_now_ms() - t0;
        int total = concurrency * requests;
        qsort(all, (size_t)total, sizeof(long long), cmp_ll);
        printf("requests : %d (ok %d, failed %d)\n", total, total_ok, total_fail);
        printf("elapsed  : %lld ms\n", elapsed);
        if (elapsed > 0) {
            printf("rps      : %.1f\n", (double)total_ok * 1000.0 / (double)elapsed);
        }
        printf("p50      : %lld ms\n", all[total / 2]);
        printf("p90      : %lld ms\n", all[(int)(total * 0.9)]);
        printf("p99      : %lld ms\n", all[(int)(total * 0.99)]);
    }

    free(workers);
    free(threads);
    free(all);
    gw_net_cleanup();
    return total_fail == 0 ? 0 : 1;
}
