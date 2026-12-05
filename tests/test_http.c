/* test_http.c - request/response parsing and serialisation. */

#include "gw_test.h"

#include "gw_http.h"

static void test_simple_request(void)
{
    const char *raw = "GET /api/users?id=7 HTTP/1.1\r\nHost: example.com\r\n"
                      "User-Agent: test\r\nContent-Length: 5\r\n\r\nhello";
    gw_reader r;
    gw_request req;
    gw_http_limits lim = {32768, 64, 1024 * 1024};

    gw_reader_init_mem(raw, strlen(raw), &r);
    CHECK_INT(gw_http_read_request(&r, &req, &lim, NULL, 0), 0);
    CHECK_STR(req.method, "GET");
    CHECK_STR(req.path, "/api/users");
    CHECK_STR(req.query, "id=7");
    CHECK_STR(gw_req_header_value(&req, "host"), "example.com");
    CHECK_INT(req.body_len, 5);
    CHECK_STR(req.body, "hello");
    CHECK_INT(req.keep_alive, 1);
    CHECK_STR(req.client_ip, "0.0.0.0");
    gw_request_free(&req);
}

static void test_keepalive_rules(void)
{
    const char *http10 = "GET / HTTP/1.0\r\n\r\n";
    const char *http10_ka = "GET / HTTP/1.0\r\nConnection: keep-alive\r\n\r\n";
    const char *http11_close = "GET / HTTP/1.1\r\nConnection: close\r\n\r\n";
    gw_http_limits lim = {32768, 64, 1024};
    gw_reader r;
    gw_request req;

    gw_reader_init_mem(http10, strlen(http10), &r);
    CHECK_INT(gw_http_read_request(&r, &req, &lim, NULL, 0), 0);
    CHECK_INT(req.keep_alive, 0);
    gw_request_free(&req);

    gw_reader_init_mem(http10_ka, strlen(http10_ka), &r);
    CHECK_INT(gw_http_read_request(&r, &req, &lim, NULL, 0), 0);
    CHECK_INT(req.keep_alive, 1);
    gw_request_free(&req);

    gw_reader_init_mem(http11_close, strlen(http11_close), &r);
    CHECK_INT(gw_http_read_request(&r, &req, &lim, NULL, 0), 0);
    CHECK_INT(req.keep_alive, 0);
    gw_request_free(&req);
}

static void test_chunked_request(void)
{
    const char *raw = "POST /upload HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n"
                      "5\r\nhello\r\n6\r\n world\r\n0\r\n\r\n";
    gw_reader r;
    gw_request req;
    gw_http_limits lim = {32768, 64, 1024 * 1024};

    gw_reader_init_mem(raw, strlen(raw), &r);
    CHECK_INT(gw_http_read_request(&r, &req, &lim, NULL, 0), 0);
    CHECK_INT(req.chunked, 1);
    CHECK_INT(req.body_len, 11);
    CHECK_STR(req.body, "hello world");
    gw_request_free(&req);
}

static void test_response_parse(void)
{
    const char *raw = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 5\r\n"
                      "Connection: close\r\n\r\nhello";
    gw_reader r;
    gw_response resp;

    gw_reader_init_mem(raw, strlen(raw), &r);
    CHECK_INT(gw_http_read_response(&r, &resp, 4096, 0, NULL, 0), 0);
    CHECK_INT(resp.status, 200);
    CHECK_STR(gw_resp_header_value(&resp, "Content-Type"), "text/plain");
    CHECK_INT(resp.body.len, 5);
    CHECK_STR(resp.body.data, "hello");
    gw_response_free(&resp);
}

static void test_response_chunked(void)
{
    const char *raw = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                      "4\r\nwiki\r\n5\r\npedia\r\n0\r\n\r\n";
    gw_reader r;
    gw_response resp;

    gw_reader_init_mem(raw, strlen(raw), &r);
    CHECK_INT(gw_http_read_response(&r, &resp, 4096, 0, NULL, 0), 0);
    CHECK_INT(resp.body.len, 9);
    CHECK_STR(resp.body.data, "wikipedia");
    gw_response_free(&resp);
}

static void test_url_helpers(void)
{
    char out[64];
    CHECK(gw_url_decode("/a%20b/%2F", out, sizeof(out)) > 0);
    CHECK_STR(out, "/a b//");
    CHECK(gw_url_encode("a b", out, sizeof(out)) > 0);
    CHECK_STR(out, "a%20b");
    CHECK_STR(gw_http_status_text(429), "Too Many Requests");
    CHECK_INT(gw_http_method_bit("PATCH"), GW_METHOD_PATCH);
    CHECK_INT(gw_http_is_idempotent("PUT"), 1);
    CHECK_INT(gw_http_is_idempotent("POST"), 0);
}

static void test_bad_requests(void)
{
    const char *bad = "GARBAGE\r\n\r\n";
    const char *no_host = "GET / HTTP/1.1\r\n\r\n";
    gw_reader r;
    gw_request req;
    gw_http_limits lim = {32768, 64, 1024};

    gw_reader_init_mem(bad, strlen(bad), &r);
    CHECK(gw_http_read_request(&r, &req, &lim, NULL, 0) != 0);
    gw_request_free(&req);

    gw_reader_init_mem(no_host, strlen(no_host), &r);
    CHECK_INT(gw_http_read_request(&r, &req, &lim, NULL, 0), 0);
    gw_request_free(&req);
}

int main(void)
{
    TEST_BEGIN();
    test_simple_request();
    test_keepalive_rules();
    test_chunked_request();
    test_response_parse();
    test_response_chunked();
    test_url_helpers();
    test_bad_requests();
    TEST_REPORT();
}
