/* server.cpp - routing, filters, proxying, static files, admin API and GC. */
#include "gwx.hpp"
#include "gwx_plugin.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <iterator>
#include <random>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#else
#include <csignal>
#include <dlfcn.h>
#include <sys/stat.h>
#endif

namespace gwx {

std::atomic<bool> g_reload_requested{false};

/* --------------------------------------------------------------- logging */

namespace {

FILE *g_log_fp = NULL;
std::mutex g_log_mu;
int g_log_level = 2; /* 0 error, 1 warn, 2 info, 3 debug */

int level_of(const std::string &name)
{
    if (name == "trace" || name == "debug") {
        return 3;
    }
    if (name == "info") {
        return 2;
    }
    if (name == "warn" || name == "warning") {
        return 1;
    }
    return 0;
}

void log_write(int level, const char *fmt, va_list ap)
{
    static const char *tags[4] = {"error", "warn", "info", "debug"};
    if (level > g_log_level) {
        return;
    }
    char body[2048];
    vsnprintf(body, sizeof(body), fmt, ap);
    char line[2200];
    int64_t ms = now_ms();
    snprintf(line, sizeof(line), "[%lld.%03d] %s %s\n", (long long)(ms / 1000), (int)(ms % 1000),
             tags[level < 0 ? 0 : (level > 3 ? 3 : level)], body);
    std::lock_guard<std::mutex> lock(g_log_mu);
    FILE *out = g_log_fp != NULL ? g_log_fp : stderr;
    fputs(line, out);
    fflush(out);
}

void logmsg(int level, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    log_write(level, fmt, ap);
    va_end(ap);
}

#define LOGE(...) logmsg(0, __VA_ARGS__)
#define LOGW(...) logmsg(1, __VA_ARGS__)
#define LOGI(...) logmsg(2, __VA_ARGS__)
#define LOGD(...) logmsg(3, __VA_ARGS__)

void log_open(const Config &cfg)
{
    g_log_level = level_of(cfg.log_level);
    if (!cfg.log_file.empty() && cfg.log_file != "stderr" && cfg.log_file != "-") {
        FILE *fp = fopen(cfg.log_file.c_str(), "a");
        if (fp != NULL) {
            g_log_fp = fp;
        }
    }
}

} /* namespace */

/* --------------------------------------------------------------- metrics */

void Metrics::inc(const std::string &key, long long by)
{
    std::lock_guard<std::mutex> lock(mu);
    counter[key] += by;
}

void Metrics::observe(int route_index, double ms)
{
    static const double buckets[] = {1, 5, 10, 25, 50, 100, 250, 500, 1000, 5000};
    std::lock_guard<std::mutex> lock(mu);
    std::string key = "route_" + std::to_string(route_index);
    histogram[key + "|count"] += 1;
    histogram[key + "|sum_ms"] += (long long)ms;
    for (size_t i = 0; i < sizeof(buckets) / sizeof(buckets[0]); ++i) {
        if (ms <= buckets[i]) {
            histogram[key + "|le" + std::to_string((int)buckets[i])] += 1;
        }
    }
}

std::string Metrics::render() const
{
    std::string out;
    long long uptime = started_ms > 0 ? (now_ms() - started_ms) / 1000 : 0;
    out += "# HELP minigw_requests_total Total requests handled per route and status.\n";
    out += "# TYPE minigw_requests_total counter\n";
    out.reserve(4096);
    std::map<std::string, long long> c;
    std::map<std::string, long long> h;
    {
        std::lock_guard<std::mutex> lock(const_cast<std::mutex &>(mu));
        c = counter;
        h = histogram;
    }
    for (std::map<std::string, long long>::const_iterator it = c.begin(); it != c.end(); ++it) {
        std::vector<std::string> parts = split(it->first, '|');
        if (parts.size() == 3 && parts[0] == "requests") {
            out += "minigw_requests_total{route=\"" + parts[1] + "\",status=\"" + parts[2] +
                   "\"} " + std::to_string(it->second) + "\n";
        } else {
            out += "minigw_" + it->first + " " + std::to_string(it->second) + "\n";
        }
    }
    out += "# HELP minigw_request_duration_ms Request duration histogram per route.\n";
    out += "# TYPE minigw_request_duration_ms histogram\n";
    for (std::map<std::string, long long>::const_iterator it = h.begin(); it != h.end(); ++it) {
        std::vector<std::string> parts = split(it->first, '|');
        if (parts.size() != 2) {
            continue;
        }
        std::string name = "minigw_request_duration_ms";
        if (starts_with(parts[1], "le")) {
            out += name + "_bucket{" + parts[0] + ",le=\"" + parts[1].substr(2) + "\"} " +
                   std::to_string(it->second) + "\n";
        } else if (parts[1] == "count") {
            out += name + "_count{" + parts[0] + "} " + std::to_string(it->second) + "\n";
        } else if (parts[1] == "sum_ms") {
            out += name + "_sum{" + parts[0] + "} " + std::to_string(it->second) + "\n";
        }
    }
    out += "# HELP minigw_uptime_seconds Process uptime.\n";
    out += "# TYPE minigw_uptime_seconds gauge\n";
    out += "minigw_uptime_seconds " + std::to_string(uptime) + "\n";
    return out;
}

/* ----------------------------------------------------------- rate limit */

namespace {

struct RlState {
    double tokens = 0;
    double leaky = 0;
    int64_t last_ms = 0;
    std::deque<int64_t> window;
};

std::mutex g_rl_mu;
std::map<std::string, RlState> g_rl;

bool rate_allow(const RouteConf &r, const std::string &ip, int *retry_after)
{
    if (!r.rate.enabled) {
        return true;
    }
    int64_t now = now_ms();
    std::string key = r.name + "|" + ip;
    std::lock_guard<std::mutex> lock(g_rl_mu);
    RlState &st = g_rl[key];
    if (st.last_ms == 0) {
        st.last_ms = now;
        st.tokens = r.rate.burst;
        st.leaky = 0;
    }
    double elapsed = (double)(now - st.last_ms) / 1000.0;
    st.last_ms = now;

    if (r.rate.algo == 0) { /* token bucket: burst tokens, refill rate per second */
        st.tokens = std::min(r.rate.burst, st.tokens + elapsed * r.rate.rate);
        if (st.tokens >= 1.0) {
            st.tokens -= 1.0;
            return true;
        }
        if (retry_after != NULL) {
            *retry_after = (int)((1.0 - st.tokens) / r.rate.rate) + 1;
        }
        return false;
    }
    if (r.rate.algo == 1) { /* leaky bucket: fixed drain rate */
        st.leaky = std::max(0.0, st.leaky - elapsed * r.rate.rate);
        if (st.leaky + 1.0 <= r.rate.burst) {
            st.leaky += 1.0;
            return true;
        }
        if (retry_after != NULL) {
            *retry_after = (int)(1.0 / r.rate.rate) + 1;
        }
        return false;
    }
    /* sliding window: at most burst requests per second */
    while (!st.window.empty() && st.window.front() < now - 1000) {
        st.window.pop_front();
    }
    if ((double)st.window.size() < r.rate.burst) {
        st.window.push_back(now);
        return true;
    }
    if (retry_after != NULL) {
        *retry_after = 1;
    }
    return false;
}

/* -------------------------------------------------------------- breaker */

struct BrState {
    int failures = 0;
    int64_t window_start = 0;
    int64_t open_until = 0;
};

std::mutex g_br_mu;
std::map<std::string, BrState> g_br;

bool breaker_allows(const RouteConf &r)
{
    if (!r.breaker.enabled) {
        return true;
    }
    int64_t now = now_ms();
    std::lock_guard<std::mutex> lock(g_br_mu);
    BrState &st = g_br[r.name];
    if (st.open_until > now) {
        return false;
    }
    if (st.open_until != 0 && st.open_until <= now) {
        st.open_until = 0;
        st.failures = 0;
        st.window_start = now;
    }
    return true;
}

void breaker_record(const RouteConf &r, bool ok)
{
    if (!r.breaker.enabled) {
        return;
    }
    int64_t now = now_ms();
    std::lock_guard<std::mutex> lock(g_br_mu);
    BrState &st = g_br[r.name];
    if (st.window_start == 0 || now - st.window_start > r.breaker.window_ms) {
        st.window_start = now;
        st.failures = 0;
    }
    if (ok) {
        st.failures = 0;
        return;
    }
    st.failures++;
    if (st.failures >= r.breaker.failures) {
        st.open_until = now + r.breaker.cooldown_ms;
        st.failures = 0;
        LOGW("breaker open for route %s for %d ms", r.name.c_str(), r.breaker.cooldown_ms);
    }
}

/* ------------------------------------------------------------------ jwt */

std::string json_field(const std::string &json, const std::string &key, bool numeric)
{
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) {
        return std::string();
    }
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) {
        return std::string();
    }
    pos++;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) {
        pos++;
    }
    if (!numeric) {
        if (pos >= json.size() || json[pos] != '"') {
            return std::string();
        }
        size_t end = json.find('"', pos + 1);
        if (end == std::string::npos) {
            return std::string();
        }
        return json.substr(pos + 1, end - pos - 1);
    }
    size_t end = pos;
    while (end < json.size() && (isdigit((unsigned char)json[end]) || json[end] == '-')) {
        end++;
    }
    return json.substr(pos, end - pos);
}

bool jwt_verify(const std::string &token, const std::string &secret, bool require_exp,
                std::string &subject, std::string &err)
{
    std::vector<std::string> parts = split(token, '.');
    if (parts.size() != 3) {
        err = "malformed token";
        return false;
    }
    std::string header = base64_decode(parts[0]);
    std::string payload = base64_decode(parts[1]);
    std::string sig = base64_decode(parts[2]);
    if (header.empty() || payload.empty()) {
        err = "cannot decode token";
        return false;
    }
    std::string alg = lower(json_field(header, "alg", false));
    if (alg != "hs256") {
        err = "unsupported alg " + alg;
        return false;
    }
    std::string expected = hmachash(secret, parts[0] + "." + parts[1], "sha256");
    if (!const_time_eq(expected, sig)) {
        err = "bad signature";
        return false;
    }
    std::string exp = json_field(payload, "exp", true);
    if (exp.empty()) {
        if (require_exp) {
            err = "exp claim required";
            return false;
        }
    } else {
        long long exp_ms = std::atoll(exp.c_str()) * 1000;
        if (exp_ms < now_ms()) {
            err = "token expired";
            return false;
        }
    }
    subject = json_field(payload, "sub", false);
    return true;
}

/* --------------------------------------------------------------- plugins */

const char *bridge_get_header(void *ctx, const char *name)
{
    Response *resp = (Response *)ctx;
    static thread_local std::string value;
    const std::string *found = resp->header(name);
    if (found == NULL) {
        return NULL;
    }
    value = *found;
    return value.c_str();
}

void bridge_set_header(void *ctx, const char *name, const char *value)
{
    ((Response *)ctx)->set_header(name != NULL ? name : "", value != NULL ? value : "");
}

void bridge_remove_header(void *ctx, const char *name)
{
    ((Response *)ctx)->remove_header(name != NULL ? name : "");
}

int bridge_reply(void *ctx, int status, const char *content_type, const char *body, size_t len)
{
    Response *resp = (Response *)ctx;
    resp->status = status;
    resp->body.assign(body != NULL ? body : "", body != NULL ? len : 0);
    if (content_type != NULL) {
        resp->set_header("Content-Type", content_type);
    }
    return 0;
}

gwx_resp make_vtable(Response *resp)
{
    gwx_resp v;
    v.ctx = resp;
    v.set_header = bridge_set_header;
    v.remove_header = bridge_remove_header;
    v.get_header = bridge_get_header;
    v.reply = bridge_reply;
    return v;
}

} /* namespace */

/* ------------------------------------------------------------------- lb */

int LbState::next(const UpstreamConf &up, int64_t now)
{
    std::vector<int> alive;
    {
        std::lock_guard<std::mutex> lock(health_mu);
        for (size_t i = 0; i < up.servers.size(); ++i) {
            std::string key = up.servers[i].host + ":" + std::to_string(up.servers[i].port);
            std::map<std::string, int64_t>::iterator it = down_until.find(key);
            if (it == down_until.end() || it->second <= now) {
                alive.push_back((int)i);
            }
        }
    }
    if (alive.empty()) {
        alive.resize(up.servers.size());
        for (size_t i = 0; i < up.servers.size(); ++i) {
            alive[i] = (int)i;
        }
    }
    if (alive.size() == 1) {
        return alive[0];
    }
    if (up.strategy == "weighted_round_robin" || up.strategy == "weighted") {
        std::lock_guard<std::mutex> lock(mu);
        if (current.size() != up.servers.size()) {
            current.assign(up.servers.size(), 0);
        }
        long long total = 0;
        int best = alive[0];
        for (size_t k = 0; k < alive.size(); ++k) {
            int i = alive[k];
            current[i] += up.servers[i].weight;
            total += up.servers[i].weight;
        }
        for (size_t k = 1; k < alive.size(); ++k) {
            if (current[alive[k]] > current[best]) {
                best = alive[k];
            }
        }
        current[best] -= total;
        return best;
    }
    if (up.strategy == "random") {
        static thread_local std::mt19937 rng((unsigned)std::random_device()());
        std::uniform_int_distribution<size_t> dist(0, alive.size() - 1);
        return alive[dist(rng)];
    }
    unsigned long long n = counter.fetch_add(1);
    return alive[(size_t)(n % alive.size())];
}

namespace {

std::map<std::string, std::unique_ptr<LbState> > g_lb;
std::mutex g_lb_mu;

LbState &lb_for(const std::string &name)
{
    std::lock_guard<std::mutex> lock(g_lb_mu);
    std::unique_ptr<LbState> &slot = g_lb[name];
    if (!slot) {
        slot.reset(new LbState());
    }
    return *slot;
}

void mark_down(const UpstreamConf &up, int index, int ms)
{
    LbState &lb = lb_for(up.name);
    std::lock_guard<std::mutex> lock(lb.health_mu);
    std::string key = up.servers[index].host + ":" + std::to_string(up.servers[index].port);
    lb.down_until[key] = now_ms() + ms;
}

/* ---------------------------------------------------------------- proxy */

struct UpstreamResponse {
    int status = 502;
    std::vector<Header> headers;
    std::string body;
};

bool read_upstream_response(Reader &r, UpstreamResponse &out, std::string &err)
{
    size_t end;
    while ((end = r.buf.find("\r\n\r\n")) == std::string::npos) {
        if (r.buf.size() > 65536) {
            err = "upstream header too large";
            return false;
        }
        int rc = r.fill(err);
        if (rc != 1) {
            if (err.empty()) {
                err = "upstream closed before headers";
            }
            return false;
        }
    }
    std::string head = r.buf.substr(0, end);
    r.buf.erase(0, end + 4);
    std::vector<std::string> lines = split(head, '\n');
    if (lines.empty()) {
        err = "empty upstream response";
        return false;
    }
    std::string status_line = trim(lines[0]);
    std::vector<std::string> parts = split(status_line, ' ');
    if (parts.size() < 2) {
        err = "malformed status line";
        return false;
    }
    out.status = std::atoi(parts[1].c_str());
    for (size_t i = 1; i < lines.size(); ++i) {
        std::string line = trim(lines[i]);
        if (line.empty()) {
            continue;
        }
        size_t colon = line.find(':');
        if (colon == std::string::npos) {
            continue;
        }
        Header h;
        h.name = trim(line.substr(0, colon));
        h.value = trim(line.substr(colon + 1));
        out.headers.push_back(h);
    }
    bool chunked = false;
    long long clen = -1;
    for (size_t i = 0; i < out.headers.size(); ++i) {
        if (iequals(out.headers[i].name, "Transfer-Encoding") &&
            lower(out.headers[i].value).find("chunked") != std::string::npos) {
            chunked = true;
        } else if (iequals(out.headers[i].name, "Content-Length")) {
            clen = std::atoll(out.headers[i].value.c_str());
        }
    }
    if (chunked) {
        std::string decoded;
        /* reuse the same decoder the server side uses via a temporary reader */
        Reader tmp;
        tmp.buf = r.buf;
        tmp.fd = GWX_INVALID_SOCKET;
        for (;;) {
            size_t pos;
            while ((pos = tmp.buf.find("\r\n")) == std::string::npos) {
                char buf[8192];
                int n = recv_some(r.fd, buf, (int)sizeof(buf));
                if (n <= 0) {
                    err = "chunked read failed";
                    return false;
                }
                tmp.buf.append(buf, (size_t)n);
            }
            std::string line = tmp.buf.substr(0, pos);
            tmp.buf.erase(0, pos + 2);
            size_t semi = line.find(';');
            if (semi != std::string::npos) {
                line = line.substr(0, semi);
            }
            long size = std::strtol(trim(line).c_str(), NULL, 16);
            if (size <= 0) {
                break;
            }
            while ((long)tmp.buf.size() < size + 2) {
                char buf[8192];
                int n = recv_some(r.fd, buf, (int)sizeof(buf));
                if (n <= 0) {
                    err = "chunked body truncated";
                    return false;
                }
                tmp.buf.append(buf, (size_t)n);
            }
            decoded += tmp.buf.substr(0, (size_t)size);
            tmp.buf.erase(0, (size_t)size + 2);
        }
        out.body = decoded;
        return true;
    }
    if (clen >= 0) {
        while ((long long)r.buf.size() < clen) {
            int rc = r.fill(err);
            if (rc != 1) {
                err = "upstream body truncated";
                return false;
            }
        }
        out.body = r.buf.substr(0, (size_t)clen);
        return true;
    }
    /* no length: read until the upstream closes */
    for (;;) {
        int rc = r.fill(err);
        if (rc == 1) {
            continue;
        }
        if (rc == 0) {
            break;
        }
        err = "upstream read error";
        return false;
    }
    out.body = r.buf;
    r.buf.clear();
    return true;
}

bool is_retry_status(const UpstreamConf &up, int status)
{
    for (size_t i = 0; i < up.retry_on.size(); ++i) {
        if (up.retry_on[i] == status) {
            return true;
        }
    }
    return false;
}

std::string rewrite_target(const RouteConf &r, const Request &req)
{
    std::string path = req.path;
    if (!r.strip_prefix.empty() && starts_with(path, r.strip_prefix)) {
        path = path.substr(r.strip_prefix.size());
        if (path.empty()) {
            path = "/";
        }
    }
    if (!r.rewrite.empty()) {
        path = r.rewrite;
    }
    if (!req.query.empty()) {
        path += "?" + req.query;
    }
    return path;
}

bool proxy_forward(const UpstreamConf &up, const RouteConf &r, Request &req, Response &resp,
                   std::string &err)
{
    UpstreamResponse ur;
    int attempts = up.max_retries + 1;
    for (int attempt = 0; attempt < attempts; ++attempt) {
        LbState &lb = lb_for(up.name);
        int idx = lb.next(up, now_ms());
        const UpstreamServer &srv = up.servers[(size_t)idx];
        std::string terr;
        gwx_socket fd = connect_tcp(srv.host, srv.port, up.connect_timeout_ms, terr);
        if (fd == GWX_INVALID_SOCKET) {
            LOGW("upstream %s server %s:%d unreachable: %s", up.name.c_str(), srv.host.c_str(),
                 srv.port, terr.c_str());
            mark_down(up, idx, 5000);
            err = terr;
            continue;
        }
        set_timeouts(fd, up.read_timeout_ms, up.read_timeout_ms);
        std::string target = rewrite_target(r, req);
        std::string out = req.method + " " + target + " HTTP/1.1\r\n";
        bool has_host = false;
        for (size_t i = 0; i < req.headers.size(); ++i) {
            const Header &h = req.headers[i];
            if (iequals(h.name, "Connection") || iequals(h.name, "Keep-Alive") ||
                iequals(h.name, "Transfer-Encoding") || iequals(h.name, "Content-Length")) {
                continue;
            }
            if (iequals(h.name, "Host")) {
                has_host = true;
                out += "Host: " + srv.host + ":" + std::to_string(srv.port) + "\r\n";
                continue;
            }
            out += h.name + ": " + h.value + "\r\n";
        }
        if (!has_host) {
            out += "Host: " + srv.host + ":" + std::to_string(srv.port) + "\r\n";
        }
        out += "X-Forwarded-For: " + req.client_ip + "\r\n";
        out += "Connection: close\r\n";
        if (!req.body.empty()) {
            out += "Content-Length: " + std::to_string(req.body.size()) + "\r\n";
        }
        out += "\r\n";
        out += req.body;
        if (!send_all(fd, out.data(), out.size())) {
            close_socket(fd);
            err = "failed to send request upstream";
            mark_down(up, idx, 5000);
            continue;
        }
        Reader rd;
        rd.fd = fd;
        ur = UpstreamResponse();
        if (!read_upstream_response(rd, ur, err)) {
            close_socket(fd);
            LOGW("upstream %s response error: %s", up.name.c_str(), err.c_str());
            mark_down(up, idx, 5000);
            continue;
        }
        close_socket(fd);
        if (is_retry_status(up, ur.status) && attempt + 1 < attempts) {
            LOGD("retrying %s after upstream status %d", req.path.c_str(), ur.status);
            continue;
        }
        resp.status = ur.status;
        resp.body = ur.body;
        for (size_t i = 0; i < ur.headers.size(); ++i) {
            const Header &h = ur.headers[i];
            if (iequals(h.name, "Connection") || iequals(h.name, "Keep-Alive") ||
                iequals(h.name, "Transfer-Encoding") || iequals(h.name, "Content-Length")) {
                continue;
            }
            resp.set_header(h.name, h.value);
        }
        resp.set_header("X-Upstream", up.name);
        return true;
    }
    err = err.empty() ? "all upstream attempts failed" : err;
    return false;
}

/* --------------------------------------------------------------- static */

const char *content_type_for(const std::string &path)
{
    size_t dot = path.rfind('.');
    std::string ext = dot == std::string::npos ? "" : lower(path.substr(dot + 1));
    if (ext == "html" || ext == "htm") return "text/html; charset=utf-8";
    if (ext == "css") return "text/css; charset=utf-8";
    if (ext == "js") return "application/javascript";
    if (ext == "json") return "application/json";
    if (ext == "png") return "image/png";
    if (ext == "jpg" || ext == "jpeg") return "image/jpeg";
    if (ext == "svg") return "image/svg+xml";
    if (ext == "ico") return "image/x-icon";
    if (ext == "txt" || ext == "md") return "text/plain; charset=utf-8";
    return "application/octet-stream";
}

bool serve_static(const RouteConf &r, const Request &req, Response &resp)
{
    std::string path = req.path;
    if (!r.strip_prefix.empty() && starts_with(path, r.strip_prefix)) {
        path = path.substr(r.strip_prefix.size());
    }
    if (path.empty() || path == "/") {
        path = "/index.html";
    }
    std::vector<std::string> segs = split(path, '/');
    for (size_t i = 0; i < segs.size(); ++i) {
        if (segs[i] == "..") {
            resp.set_text(403, "forbidden\n");
            return true;
        }
    }
    std::string full = r.static_root + path;
    std::ifstream fp(full.c_str(), std::ios::binary);
    if (!fp) {
        resp.set_text(404, "not found\n");
        return true;
    }
    std::string data((std::istreambuf_iterator<char>(fp)), std::istreambuf_iterator<char>());
    resp.set_text(200, data, content_type_for(full));
    return true;
}

} /* namespace */

/* ---------------------------------------------------------- gateway impl */

Gateway::Gateway(Config cfg, std::string path) : path_(path)
{
    snapshot_ = std::make_shared<Config>(cfg);
    metrics_.started_ms = now_ms();
    start_ms_ = metrics_.started_ms;
}

Gateway::~Gateway()
{
    stop();
    std::lock_guard<std::mutex> lock(plugins_mu_);
    for (size_t i = 0; i < plugins_.size(); ++i) {
        const gwx_plugin *desc = (const gwx_plugin *)plugins_[i].desc;
        if (desc != NULL && desc->shutdown != NULL && plugins_[i].user != NULL) {
            desc->shutdown(plugins_[i].user);
        }
        if (plugins_[i].handle != NULL) {
#if defined(_WIN32)
            FreeLibrary((HMODULE)plugins_[i].handle);
#else
            dlclose(plugins_[i].handle);
#endif
        }
    }
}

bool Gateway::load_plugins(std::string &err)
{
    const Config &cfg = *snapshot_;
    if (cfg.plugin_paths.empty() && cfg.plugins.empty()) {
        return true;
    }
    for (size_t i = 0; i < cfg.plugin_paths.size(); ++i) {
        const std::string &path = cfg.plugin_paths[i];
        PluginInstance inst;
        inst.name = path;
#if defined(_WIN32)
        HMODULE handle = LoadLibraryA(path.c_str());
        if (handle == NULL) {
            err = "cannot load plugin " + path;
            return false;
        }
        inst.handle = (void *)handle;
        const gwx_plugin *(*entry)(void) =
            (const gwx_plugin * (*)(void)) GetProcAddress(handle, "gwx_plugin_entry");
#else
        void *handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (handle == NULL) {
            err = std::string("cannot load plugin ") + path + ": " + dlerror();
            return false;
        }
        inst.handle = handle;
        const gwx_plugin *(*entry)(void) =
            (const gwx_plugin * (*)(void)) dlsym(handle, "gwx_plugin_entry");
#endif
        if (entry == NULL) {
            err = "plugin " + path + " has no gwx_plugin_entry";
            return false;
        }
        const gwx_plugin *desc = entry();
        if (desc == NULL || desc->abi_version != GWX_PLUGIN_ABI_VERSION) {
            err = "plugin " + path + " ABI mismatch";
            return false;
        }
        std::string conf;
        for (size_t k = 0; k < cfg.plugins.size(); ++k) {
            if (cfg.plugins[k].name == desc->name) {
                conf = cfg.plugins[k].conf;
                break;
            }
        }
        inst.desc = desc;
        inst.name = desc->name != NULL ? desc->name : path;
        if (desc->init != NULL) {
            char perr[256];
            perr[0] = '\0';
            if (desc->init(&inst.user, conf.c_str(), perr, sizeof(perr)) != 0) {
                err = "plugin " + inst.name + " init failed: " + perr;
                return false;
            }
        }
        LOGI("loaded plugin %s from %s", inst.name.c_str(), path.c_str());
        plugins_.push_back(inst);
    }
    return true;
}

bool Gateway::start(std::string &err)
{
    log_open(*snapshot_);
    if (!load_plugins(err)) {
        return false;
    }
    if (!listen_tcp(snapshot_->listen_host, snapshot_->listen_port, listener_, err)) {
        return false;
    }
    if (snapshot_->admin_port > 0) {
        if (!listen_tcp(snapshot_->admin_host, snapshot_->admin_port, admin_listener_, err)) {
            return false;
        }
    }
    running_.store(true);
    LOGI("listening on %s:%d (admin %s:%d)", snapshot_->listen_host.c_str(),
         snapshot_->listen_port, snapshot_->admin_host.c_str(), snapshot_->admin_port);
    return true;
}

void Gateway::stop()
{
    bool was = running_.exchange(false);
    if (listener_ != GWX_INVALID_SOCKET) {
        close_socket(listener_);
        listener_ = GWX_INVALID_SOCKET;
    }
    if (admin_listener_ != GWX_INVALID_SOCKET) {
        close_socket(admin_listener_);
        admin_listener_ = GWX_INVALID_SOCKET;
    }
    if (was) {
        for (int i = 0; i < 30 && active_.load() > 0; ++i) {
            sleep_ms(100);
        }
    }
}

void Gateway::run()
{
    if (admin_listener_ != GWX_INVALID_SOCKET) {
        std::thread admin([this]() { admin_loop(); });
        admin.detach();
    }
    accept_loop();
}

void Gateway::accept_loop()
{
    int served = 0;
    while (running_.load()) {
        if (g_reload_requested.exchange(false)) {
            std::string rerr;
            if (!reload(rerr)) {
                LOGE("reload failed: %s", rerr.c_str());
            }
        }
        gwx_socket fd = accept(listener_, NULL, NULL);
        if (fd == GWX_INVALID_SOCKET) {
            sleep_ms(5);
            continue;
        }
        if (active_.load() >= snapshot_->max_connections) {
            static const char busy[] =
                "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            send_all(fd, busy, sizeof(busy) - 1);
            close_socket(fd);
            continue;
        }
        set_nonblock(fd, false); /* BSD and Windows inherit O_NONBLOCK */
        set_timeouts(fd, snapshot_->read_timeout_ms, snapshot_->write_timeout_ms);
        set_nodelay(fd);
        std::string ip = peer_ip(fd);
        served++;
        active_.fetch_add(1);
        std::thread worker([this, fd, ip]() {
            handle_connection(fd, ip);
            active_.fetch_sub(1);
        });
        worker.detach();
    }
}

void Gateway::handle_connection(gwx_socket fd, const std::string &ip)
{
    Reader reader;
    reader.fd = fd;
    int served = 0;
    int max_requests = snapshot_->max_keepalive_requests;
    bool keep = true;
    while (keep && running_.load() && served < max_requests) {
        Request req;
        Response resp;
        std::string err;
        req.client_ip = ip;
        int64_t started = now_ms();
        int rc = 0;
        int fill = reader.fill(err);
        if (fill == 0 || fill == -1) {
            break;
        }
        if (fill == -2) {
            break; /* idle keep-alive timeout */
        }
        rc = read_request(reader, req, err) ? 1 : 0;
        if (rc != 1) {
            resp.close_after = true;
            resp.set_text(400, "bad request: " + err + "\n");
            std::string out = serialize_response(req, resp, false);
            send_all(fd, out.data(), out.size());
            break;
        }
        served++;
        resp.head_only = req.method == "HEAD";
        std::shared_ptr<Config> snap;
        {
            std::lock_guard<std::mutex> slock(snapshot_mu_);
            snap = snapshot_;
        }
        const RouteConf *route = snap->match_route(req.path);
        if (route == NULL) {
            resp.set_text(404, "no route for " + req.path + "\n");
        } else {
            resp.set_header("X-Request-Id", req.request_id);
            bool allowed = true;
            /* ip acl */
            if (!route->ip_deny.empty() || !route->ip_allow.empty()) {
                bool matched_allow = route->ip_allow.empty();
                for (size_t i = 0; i < route->ip_allow.size(); ++i) {
                    if (cidr_match(route->ip_allow[i], ip)) {
                        matched_allow = true;
                    }
                }
                for (size_t i = 0; i < route->ip_deny.size(); ++i) {
                    if (cidr_match(route->ip_deny[i], ip)) {
                        matched_allow = false;
                    }
                }
                if (!matched_allow) {
                    resp.set_text(403, "forbidden\n");
                    allowed = false;
                }
            }
            /* auth */
            if (allowed && route->auth == "api_key") {
                const std::string *key = req.header("X-API-Key");
                std::vector<std::string> keys = split(route->api_keys, ',');
                bool ok = false;
                if (key != NULL) {
                    for (size_t i = 0; i < keys.size(); ++i) {
                        if (const_time_eq(trim(keys[i]), *key)) {
                            ok = true;
                        }
                    }
                }
                if (!ok) {
                    resp.set_text(401, "invalid api key\n");
                    allowed = false;
                }
            } else if (allowed && route->auth == "jwt") {
                const std::string *auth = req.header("Authorization");
                bool ok = false;
                std::string subject;
                std::string jerr = "missing bearer token";
                if (auth != NULL && starts_with(*auth, "Bearer ")) {
                    ok = jwt_verify(auth->substr(7), route->jwt_secret, route->jwt_require_exp,
                                    subject, jerr);
                }
                if (!ok) {
                    resp.set_text(401, "unauthorized: " + jerr + "\n");
                    allowed = false;
                } else if (!subject.empty()) {
                    req.jwt_subject = subject;
                    req.set_header("X-JWT-Subject", subject);
                }
            }
            /* rate limit */
            if (allowed && route->rate.enabled) {
                int retry_after = 1;
                if (!rate_allow(*route, ip, &retry_after)) {
                    resp.set_text(429, "rate limit exceeded\n");
                    resp.set_header("Retry-After", std::to_string(retry_after));
                    allowed = false;
                }
            }
            /* breaker */
            if (allowed && !breaker_allows(*route)) {
                resp.set_text(503, "circuit breaker open\n");
                allowed = false;
            }
            /* fault injection */
            if (allowed && route->fault.enabled) {
                double sample = (double)(std::rand() % 10000) / 10000.0;
                if (sample < route->fault.error_probability) {
                    resp.set_text(route->fault.error_status, "injected fault\n");
                    allowed = false;
                }
            }
            /* plugin on_request */
            if (allowed && !route->plugins.empty()) {
                for (size_t i = 0; i < route->plugins.size() && allowed; ++i) {
                    for (size_t k = 0; k < plugins_.size(); ++k) {
                        if (plugins_[k].name != route->plugins[i]) {
                            continue;
                        }
                        const gwx_plugin *desc = (const gwx_plugin *)plugins_[k].desc;
                        if (desc == NULL || desc->on_request == NULL) {
                            continue;
                        }
                        gwx_resp vt = make_vtable(&resp);
                        int rv = desc->on_request(plugins_[k].user, req.method.c_str(),
                                                  req.path.c_str(), req.query.c_str(), &vt);
                        if (rv == GWX_STOP) {
                            if (resp.status == 200 && resp.body.empty()) {
                                resp.status = 403;
                            }
                            allowed = false;
                        }
                    }
                }
            }
            /* static or proxy */
            if (allowed) {
                if (!route->static_root.empty()) {
                    serve_static(*route, req, resp);
                } else {
                    const UpstreamConf *up = snap->upstream(route->upstream);
                    if (up == NULL) {
                        resp.set_text(502, "route has no upstream\n");
                        breaker_record(*route, false);
                    } else {
                        std::string perr;
                        if (!proxy_forward(*up, *route, req, resp, perr)) {
                            if (resp.status == 200) {
                                resp.set_text(502, "bad gateway: " + perr + "\n");
                            }
                            breaker_record(*route, false);
                        } else {
                            breaker_record(*route, resp.status < 500);
                        }
                    }
                }
            }
            /* plugin on_response */
            if (!route->plugins.empty()) {
                for (size_t i = 0; i < route->plugins.size(); ++i) {
                    for (size_t k = 0; k < plugins_.size(); ++k) {
                        if (plugins_[k].name != route->plugins[i]) {
                            continue;
                        }
                        const gwx_plugin *desc = (const gwx_plugin *)plugins_[k].desc;
                        if (desc == NULL || desc->on_response == NULL) {
                            continue;
                        }
                        gwx_resp vt = make_vtable(&resp);
                        desc->on_response(plugins_[k].user, &vt);
                    }
                }
            }
            metrics_.inc("requests|" + route->name + "|" + std::to_string(resp.status));
            metrics_.observe((int)(route - snap->routes.data()), (double)(now_ms() - started));
        }
        keep = req.keep_alive && !resp.close_after && served < max_requests && running_.load();
        std::string out = serialize_response(req, resp, keep);
        if (!send_all(fd, out.data(), out.size())) {
            break;
        }
        if (!snapshot_->access_log.empty()) {
            log_access(req, resp, started);
        }
        if (keep) {
            set_timeouts(fd, snapshot_->keepalive_timeout_ms, snapshot_->write_timeout_ms);
        }
    }
    close_socket(fd);
}

void Gateway::log_access(const Request &req, const Response &resp, int64_t started)
{
    char line[1024];
    snprintf(line, sizeof(line), "%s \"%s %s %s\" %d %lldms\n", req.client_ip.c_str(),
             req.method.c_str(), req.target.c_str(), req.version.c_str(), resp.status,
             (long long)(now_ms() - started));
    std::lock_guard<std::mutex> lock(g_log_mu);
    FILE *fp = fopen(snapshot_->access_log.c_str(), "a");
    if (fp != NULL) {
        fputs(line, fp);
        fclose(fp);
    }
}

/* ---------------------------------------------------------------- admin */

namespace {

std::string routes_json(const Config &cfg)
{
    std::string out = "[";
    for (size_t i = 0; i < cfg.routes.size(); ++i) {
        const RouteConf &r = cfg.routes[i];
        if (i != 0) {
            out += ",";
        }
        out += "{\"name\":\"" + json_escape(r.name) + "\",\"path\":\"" + json_escape(r.path) +
               (r.prefix ? "*" : "") + "\",\"upstream\":\"" + json_escape(r.upstream) +
               "\",\"auth\":\"" + json_escape(r.auth) + "\"}";
    }
    out += "]";
    return out;
}

std::string upstreams_json(const Config &cfg)
{
    std::string out = "[";
    for (size_t i = 0; i < cfg.upstreams.size(); ++i) {
        const UpstreamConf &u = cfg.upstreams[i];
        if (i != 0) {
            out += ",";
        }
        out += "{\"name\":\"" + json_escape(u.name) + "\",\"strategy\":\"" +
               json_escape(u.strategy) + "\",\"servers\":[";
        for (size_t k = 0; k < u.servers.size(); ++k) {
            if (k != 0) {
                out += ",";
            }
            out += "{\"host\":\"" + json_escape(u.servers[k].host) + "\",\"port\":" +
                   std::to_string(u.servers[k].port) + ",\"weight\":" +
                   std::to_string(u.servers[k].weight) + "}";
        }
        out += "]}";
    }
    out += "]";
    return out;
}

} /* namespace */

void Gateway::handle_admin(gwx_socket fd, const std::string &ip)
{
    Reader reader;
    reader.fd = fd;
    Request req;
    Response resp;
    std::string err;
    req.client_ip = ip;
    if (reader.fill(err) != 1 || !read_request(reader, req, err)) {
        resp.set_text(400, "bad request\n");
        std::string out = serialize_response(req, resp, false);
        send_all(fd, out.data(), out.size());
        close_socket(fd);
        return;
    }
    resp.head_only = req.method == "HEAD";
    if (req.path == "/healthz") {
        resp.set_text(200, "ok\n");
    } else if (req.path == "/readyz") {
        resp.set_text(200, "ready\n");
    } else if (req.path == "/metrics") {
        resp.set_text(200, metrics_.render(), "text/plain; version=0.0.4");
    } else if (req.path == "/routes") {
        resp.set_json(200, routes_json(*snapshot_));
    } else if (req.path == "/upstreams") {
        resp.set_json(200, upstreams_json(*snapshot_));
    } else if (req.path == "/plugins") {
        std::string out = "[";
        for (size_t i = 0; i < plugins_.size(); ++i) {
            if (i != 0) {
                out += ",";
            }
            out += "{\"name\":\"" + json_escape(plugins_[i].name) + "\"}";
        }
        out += "]";
        resp.set_json(200, out);
    } else if (req.path == "/config") {
        resp.set_text(200, snapshot_->raw, "text/plain; charset=utf-8");
    } else if (req.path == "/stats") {
        std::string out = "{\"uptime_seconds\":" + std::to_string((now_ms() - start_ms_) / 1000) +
                          ",\"connections\":" + std::to_string(active_.load()) + "}";
        resp.set_json(200, out);
    } else if (req.path == "/reload" && (req.method == "POST" || req.method == "GET")) {
        std::string rerr;
        if (reload(rerr)) {
            resp.set_json(200, "{\"reloaded\":true}");
        } else {
            resp.set_json(500, "{\"reloaded\":false,\"error\":\"" + json_escape(rerr) + "\"}");
        }
    } else {
        resp.set_text(404, "not found\n");
    }
    std::string out = serialize_response(req, resp, false);
    send_all(fd, out.data(), out.size());
    close_socket(fd);
}

void Gateway::admin_loop()
{
    while (running_.load()) {
        gwx_socket fd = accept(admin_listener_, NULL, NULL);
        if (fd == GWX_INVALID_SOCKET) {
            sleep_ms(20);
            continue;
        }
        set_nonblock(fd, false);
        set_timeouts(fd, 10000, 10000);
        std::string ip = peer_ip(fd);
        std::thread worker([this, fd, ip]() { handle_admin(fd, ip); });
        worker.detach();
    }
}

bool Gateway::reload(std::string &err)
{
    Config fresh;
    if (!Config::load(path_, fresh, err)) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(snapshot_mu_);
        snapshot_ = std::make_shared<Config>(fresh);
    }
    g_log_level = level_of(fresh.log_level);
    LOGI("configuration reloaded from %s (%d routes)", path_.c_str(), (int)fresh.routes.size());
    return true;
}

} /* namespace gwx */
