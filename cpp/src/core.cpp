/* core.cpp - utilities, crypto, sockets, INI, HTTP and configuration. */
#include "gwx.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <sstream>

#if defined(_WIN32)
#include <mstcpip.h>

#else
#include <csignal>
#include <fcntl.h>
#include <sys/stat.h>
#endif

namespace gwx {

/* ------------------------------------------------------------- utilities */

std::string lower(std::string s)
{
    for (size_t i = 0; i < s.size(); ++i) {
        s[i] = (char)std::tolower((unsigned char)s[i]);
    }
    return s;
}

std::string trim(const std::string &s)
{
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) {
        return std::string();
    }
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

bool iequals(const std::string &a, const std::string &b)
{
    return a.size() == b.size() && lower(a) == lower(b);
}

bool starts_with(const std::string &s, const std::string &p)
{
    return s.size() >= p.size() && s.compare(0, p.size(), p) == 0;
}

std::vector<std::string> split(const std::string &s, char sep)
{
    std::vector<std::string> out;
    std::string cur;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == sep) {
            out.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(s[i]);
        }
    }
    out.push_back(cur);
    return out;
}

std::string join(const std::vector<std::string> &v, const std::string &sep)
{
    std::string out;
    for (size_t i = 0; i < v.size(); ++i) {
        if (i != 0) {
            out += sep;
        }
        out += v[i];
    }
    return out;
}

std::string random_hex(int bytes)
{
    static std::mutex mu;
    static std::mt19937_64 rng((unsigned long long)std::chrono::high_resolution_clock::now()
                                   .time_since_epoch()
                                   .count() ^
                               (unsigned long long)std::random_device()());
    static const char *digits = "0123456789abcdef";
    std::string out;
    std::lock_guard<std::mutex> lock(mu);
    for (int i = 0; i < bytes; ++i) {
        unsigned v = (unsigned)(rng() & 0xff);
        out.push_back(digits[v >> 4]);
        out.push_back(digits[v & 0xf]);
    }
    return out;
}

int64_t now_ms()
{
    return (int64_t)std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void sleep_ms(int ms)
{
#if defined(_WIN32)
    Sleep((DWORD)ms);
#else
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
#endif
}

std::string json_escape(const std::string &s)
{
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out.push_back((char)c);
            }
        }
    }
    return out;
}

/* ---------------------------------------------------------------- crypto */

namespace {

inline uint32_t rotr32(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

const uint32_t K256[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u,
    0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu,
    0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu,
    0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
    0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u,
    0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u,
    0xc67178f2u};

void sha256_block(uint32_t st[8], const unsigned char *p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    }
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = st[0], b = st[1], c = st[2], d = st[3];
    uint32_t e = st[4], f = st[5], g = st[6], h = st[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + s1 + ch + K256[i] + w[i];
        uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    st[0] += a;
    st[1] += b;
    st[2] += c;
    st[3] += d;
    st[4] += e;
    st[5] += f;
    st[6] += g;
    st[7] += h;
}

std::string sha256_raw(const std::string &data)
{
    uint32_t st[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                      0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    std::string msg = data;
    std::string padded = msg;
    uint64_t bits = (uint64_t)msg.size() * 8u;
    padded.push_back((char)0x80);
    while (padded.size() % 64 != 56) {
        padded.push_back((char)0);
    }
    for (int i = 7; i >= 0; --i) {
        padded.push_back((char)((bits >> (i * 8)) & 0xff));
    }
    for (size_t off = 0; off < padded.size(); off += 64) {
        sha256_block(st, (const unsigned char *)padded.data() + off);
    }
    std::string out;
    for (int i = 0; i < 8; ++i) {
        out.push_back((char)((st[i] >> 24) & 0xff));
        out.push_back((char)((st[i] >> 16) & 0xff));
        out.push_back((char)((st[i] >> 8) & 0xff));
        out.push_back((char)(st[i] & 0xff));
    }
    return out;
}

} /* namespace */

std::string sha256(const std::string &data)
{
    std::string raw = sha256_raw(data);
    static const char *hex = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < raw.size(); ++i) {
        unsigned char c = (unsigned char)raw[i];
        out.push_back(hex[c >> 4]);
        out.push_back(hex[c & 0xf]);
    }
    return out;
}

std::string hmachash(const std::string &key, const std::string &data, const std::string &alg)
{
    if (!iequals(alg, "sha256")) {
        return std::string(); /* only HS256 is supported by the ports */
    }
    std::string k = key;
    if (k.size() > 64) {
        k = sha256_raw(k);
    }
    k.resize(64, '\0');
    std::string inner(64, '\0');
    std::string outer(64, '\0');
    for (size_t i = 0; i < 64; ++i) {
        inner[i] = (char)((unsigned char)k[i] ^ 0x36);
        outer[i] = (char)((unsigned char)k[i] ^ 0x5c);
    }
    return sha256_raw(outer + sha256_raw(inner + data));
}

std::string base64_decode(const std::string &in)
{
    static int8_t table[256];
    static bool init = false;
    if (!init) {
        for (int i = 0; i < 256; ++i) {
            table[i] = -1;
        }
        const char *alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; ++i) {
            table[(unsigned char)alphabet[i]] = (int8_t)i;
        }
        table[(unsigned char)'-'] = 62;
        table[(unsigned char)'_'] = 63;
        init = true;
    }
    std::string out;
    int val = 0;
    int bits = -8;
    for (size_t i = 0; i < in.size(); ++i) {
        unsigned char c = (unsigned char)in[i];
        if (c == '=' || c == '\r' || c == '\n') {
            continue;
        }
        if (table[c] < 0) {
            return std::string();
        }
        val = (val << 6) + table[c];
        bits += 6;
        if (bits >= 0) {
            out.push_back((char)((val >> bits) & 0xff));
            bits -= 8;
        }
    }
    return out;
}

std::string base64_encode(const std::string &in)
{
    static const char *alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    size_t i = 0;
    while (i + 2 < in.size()) {
        unsigned v = ((unsigned char)in[i] << 16) | ((unsigned char)in[i + 1] << 8) |
                     (unsigned char)in[i + 2];
        out.push_back(alphabet[(v >> 18) & 0x3f]);
        out.push_back(alphabet[(v >> 12) & 0x3f]);
        out.push_back(alphabet[(v >> 6) & 0x3f]);
        out.push_back(alphabet[v & 0x3f]);
        i += 3;
    }
    if (i + 1 == in.size()) {
        unsigned v = (unsigned char)in[i] << 16;
        out.push_back(alphabet[(v >> 18) & 0x3f]);
        out.push_back(alphabet[(v >> 12) & 0x3f]);
        out += "==";
    } else if (i + 2 == in.size()) {
        unsigned v = ((unsigned char)in[i] << 16) | ((unsigned char)in[i + 1] << 8);
        out.push_back(alphabet[(v >> 18) & 0x3f]);
        out.push_back(alphabet[(v >> 12) & 0x3f]);
        out.push_back(alphabet[(v >> 6) & 0x3f]);
        out.push_back('=');
    }
    return out;
}

bool const_time_eq(const std::string &a, const std::string &b)
{
    if (a.size() != b.size()) {
        return false;
    }
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        diff |= (unsigned char)(a[i] ^ b[i]);
    }
    return diff == 0;
}

/* ------------------------------------------------------------------- net */

namespace {

int last_socket_error()
{
#if defined(_WIN32)
    return WSAGetLastError();
#else
    return errno;
#endif
}

bool timeout_error(int e)
{
#if defined(_WIN32)
    return e == WSAETIMEDOUT || e == WSAEWOULDBLOCK || e == WSAEINPROGRESS;
#else
    return e == EAGAIN || e == EWOULDBLOCK || e == ETIMEDOUT || e == EINPROGRESS || e == EINTR;
#endif
}

} /* namespace */

bool net_init(std::string &err)
{
#if defined(_WIN32)
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        err = "WSAStartup failed";
        return false;
    }
#else
    err.clear();
#endif
    return true;
}

void net_cleanup()
{
#if defined(_WIN32)
    WSACleanup();
#endif
}

void close_socket(gwx_socket s)
{
    if (s == GWX_INVALID_SOCKET) {
        return;
    }
#if defined(_WIN32)
    closesocket(s);
#else
    close(s);
#endif
}

bool set_nonblock(gwx_socket s, bool on)
{
#if defined(_WIN32)
    u_long mode = on ? 1 : 0;
    return ioctlsocket(s, FIONBIO, &mode) == 0;
#else
    int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0) {
        return false;
    }
    if (on) {
        flags |= O_NONBLOCK;
    } else {
        flags &= ~O_NONBLOCK;
    }
    return fcntl(s, F_SETFL, flags) == 0;
#endif
}

bool set_timeouts(gwx_socket s, int recv_ms, int send_ms)
{
#if defined(_WIN32)
    DWORD rv = (DWORD)(recv_ms > 0 ? recv_ms : 0);
    DWORD sv = (DWORD)(send_ms > 0 ? send_ms : 0);
    return setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&rv, sizeof(rv)) == 0 &&
           setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&sv, sizeof(sv)) == 0;
#else
    struct timeval tv;
    tv.tv_sec = (recv_ms > 0 ? recv_ms : 0) / 1000;
    tv.tv_usec = (long)((recv_ms > 0 ? recv_ms : 0) % 1000) * 1000L;
    if (setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) != 0) {
        return false;
    }
    tv.tv_sec = (send_ms > 0 ? send_ms : 0) / 1000;
    tv.tv_usec = (long)((send_ms > 0 ? send_ms : 0) % 1000) * 1000L;
    return setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) == 0;
#endif
}

void set_nodelay(gwx_socket s)
{
    int one = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, (gwx_socklen_t)sizeof(one));
}

bool listen_tcp(const std::string &host, int port, gwx_socket &out, std::string &err)
{
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    char service[16];
    std::memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    std::snprintf(service, sizeof(service), "%d", port);
    if (getaddrinfo(host.empty() ? NULL : host.c_str(), service, &hints, &res) != 0 || res == NULL) {
        err = "cannot resolve listen address " + host;
        return false;
    }
    bool ok = false;
    for (struct addrinfo *ai = res; ai != NULL && !ok; ai = ai->ai_next) {
        gwx_socket s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == GWX_INVALID_SOCKET) {
            continue;
        }
        int one = 1;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, (gwx_socklen_t)sizeof(one));
#if defined(SO_REUSEPORT) && !defined(_WIN32)
        setsockopt(s, SOL_SOCKET, SO_REUSEPORT, (const char *)&one, (gwx_socklen_t)sizeof(one));
#endif
        if (bind(s, ai->ai_addr, (gwx_socklen_t)ai->ai_addrlen) == 0 && listen(s, 256) == 0) {
            set_nonblock(s, true);
            out = s;
            ok = true;
        } else {
            err = "bind/listen failed on " + host + ":" + service;
            close_socket(s);
        }
    }
    freeaddrinfo(res);
    return ok;
}

gwx_socket connect_tcp(const std::string &host, int port, int timeout_ms, std::string &err)
{
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    char service[16];
    std::memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    std::snprintf(service, sizeof(service), "%d", port);
    if (getaddrinfo(host.c_str(), service, &hints, &res) != 0 || res == NULL) {
        err = "cannot resolve " + host;
        return GWX_INVALID_SOCKET;
    }
    gwx_socket s = GWX_INVALID_SOCKET;
    for (struct addrinfo *ai = res; ai != NULL; ai = ai->ai_next) {
        s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == GWX_INVALID_SOCKET) {
            continue;
        }
        set_nonblock(s, true);
        int rc = connect(s, ai->ai_addr, (gwx_socklen_t)ai->ai_addrlen);
        if (rc == 0) {
            break;
        }
        if (timeout_error(last_socket_error())) {
            fd_set wfds;
            fd_set efds;
            struct timeval tv;
            FD_ZERO(&wfds);
            FD_ZERO(&efds);
            FD_SET(s, &wfds);
            FD_SET(s, &efds);
            tv.tv_sec = timeout_ms / 1000;
            tv.tv_usec = (long)(timeout_ms % 1000) * 1000L;
#if defined(_WIN32)
            int sel = select(0, NULL, &wfds, &efds, &tv);
#else
            int sel = select(s + 1, NULL, &wfds, &efds, &tv);
#endif
            if (sel > 0) {
                int so_error = 0;
                gwx_socklen_t len = (gwx_socklen_t)sizeof(so_error);
                getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&so_error, &len);
                if (so_error == 0) {
                    break;
                }
            }
        }
        close_socket(s);
        s = GWX_INVALID_SOCKET;
    }
    freeaddrinfo(res);
    if (s == GWX_INVALID_SOCKET) {
        err = "connect failed to " + host + ":" + service;
        return GWX_INVALID_SOCKET;
    }
    set_nonblock(s, false);
    set_timeouts(s, timeout_ms, timeout_ms);
    set_nodelay(s);
    return s;
}

int recv_some(gwx_socket s, char *buf, int len)
{
    int n = (int)recv(s, buf, len, 0);
    if (n > 0) {
        return n;
    }
    if (n == 0) {
        return 0;
    }
    int e = last_socket_error();
    if (timeout_error(e)) {
        return -2;
    }
    return -1;
}

bool send_all(gwx_socket s, const char *data, size_t len)
{
    size_t off = 0;
    while (off < len) {
        int chunk = (int)((len - off) > 65536 ? 65536 : (len - off));
#if defined(_WIN32)
        int n = send(s, data + off, chunk, 0);
#else
        int n = (int)send(s, data + off, (size_t)chunk, MSG_NOSIGNAL);
#endif
        if (n <= 0) {
            if (n < 0 && timeout_error(last_socket_error())) {
                continue;
            }
            return false;
        }
        off += (size_t)n;
    }
    return true;
}

bool wait_readable(gwx_socket s, int timeout_ms)
{
    fd_set rfds;
    struct timeval tv;
    FD_ZERO(&rfds);
    FD_SET(s, &rfds);
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (long)(timeout_ms % 1000) * 1000L;
#if defined(_WIN32)
    return select(0, &rfds, NULL, NULL, &tv) > 0;
#else
    return select(s + 1, &rfds, NULL, NULL, &tv) > 0;
#endif
}

std::string peer_ip(gwx_socket s)
{
    struct sockaddr_storage ss;
    gwx_socklen_t len = (gwx_socklen_t)sizeof(ss);
    std::memset(&ss, 0, sizeof(ss));
    if (getpeername(s, (struct sockaddr *)&ss, &len) != 0) {
        return "0.0.0.0";
    }
    char buf[64];
    if (ss.ss_family == AF_INET) {
        struct sockaddr_in *in = (struct sockaddr_in *)&ss;
        if (inet_ntop(AF_INET, &in->sin_addr, buf, sizeof(buf)) == NULL) {
            return "0.0.0.0";
        }
        return std::string(buf);
    }
    if (ss.ss_family == AF_INET6) {
        struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&ss;
        if (inet_ntop(AF_INET6, &in6->sin6_addr, buf, sizeof(buf)) == NULL) {
            return "::";
        }
        return std::string(buf);
    }
    return "0.0.0.0";
}

bool parse_addr(const std::string &text, int def_port, std::string &host, int &port)
{
    std::string t = trim(text);
    size_t colon = t.rfind(':');
    if (colon == std::string::npos) {
        host = t;
        port = def_port;
        return !host.empty();
    }
    host = t.substr(0, colon);
    if (host.size() > 2 && host[0] == '[') {
        host = host.substr(1, host.size() - 2);
    }
    port = std::atoi(t.substr(colon + 1).c_str());
    return !host.empty() && port > 0 && port < 65536;
}

bool cidr_match(const std::string &cidr, const std::string &ip)
{
    std::string net = cidr;
    int bits = 32;
    size_t slash = cidr.find('/');
    if (slash != std::string::npos) {
        net = cidr.substr(0, slash);
        bits = std::atoi(cidr.substr(slash + 1).c_str());
        if (bits < 0 || bits > 32) {
            return false;
        }
    }
    struct in_addr a;
    struct in_addr b;
    if (inet_pton(AF_INET, net.c_str(), &a) != 1 || inet_pton(AF_INET, ip.c_str(), &b) != 1) {
        return false;
    }
    uint32_t mask = bits == 0 ? 0u : (0xffffffffu << (32 - bits));
    return (ntohl(a.s_addr) & mask) == (ntohl(b.s_addr) & mask);
}

/* ------------------------------------------------------------------- ini */

const IniSection *Ini::find(const std::string &name, const std::string &arg) const
{
    for (size_t i = 0; i < sections.size(); ++i) {
        if (iequals(sections[i].name, name) && (arg.empty() || sections[i].arg == arg)) {
            return &sections[i];
        }
    }
    return NULL;
}

std::vector<const IniSection *> Ini::find_all(const std::string &name) const
{
    std::vector<const IniSection *> out;
    for (size_t i = 0; i < sections.size(); ++i) {
        if (iequals(sections[i].name, name)) {
            out.push_back(&sections[i]);
        }
    }
    return out;
}

std::string Ini::get(const IniSection *s, const std::string &key, const std::string &def)
{
    if (s == NULL) {
        return def;
    }
    for (size_t i = 0; i < s->kv.size(); ++i) {
        if (iequals(s->kv[i].first, key)) {
            return s->kv[i].second;
        }
    }
    return def;
}

std::vector<std::string> Ini::get_all(const IniSection *s, const std::string &key)
{
    std::vector<std::string> out;
    if (s == NULL) {
        return out;
    }
    for (size_t i = 0; i < s->kv.size(); ++i) {
        if (iequals(s->kv[i].first, key)) {
            out.push_back(s->kv[i].second);
        }
    }
    return out;
}

bool Ini::parse_file(const std::string &path, Ini &out, std::string &err)
{
    std::ifstream fp(path.c_str());
    if (!fp) {
        err = "cannot open config " + path;
        return false;
    }
    IniSection *cur = NULL;
    std::string line;
    int lineno = 0;
    while (std::getline(fp, line)) {
        lineno++;
        if (!line.empty() && line[line.size() - 1] == '\r') {
            line.erase(line.size() - 1);
        }
        std::string t = trim(line);
        if (t.empty() || t[0] == '#' || t[0] == ';') {
            continue;
        }
        if (t[0] == '[') {
            size_t close = t.find(']');
            if (close == std::string::npos) {
                err = "config line " + std::to_string(lineno) + ": unterminated section";
                return false;
            }
            std::string body = trim(t.substr(1, close - 1));
            IniSection sec;
            size_t sp = body.find_first_of(" \t");
            if (sp == std::string::npos) {
                sec.name = body;
            } else {
                sec.name = body.substr(0, sp);
                std::string rest = trim(body.substr(sp + 1));
                if (rest.size() >= 2 && (rest[0] == '"' || rest[0] == '\'')) {
                    rest = rest.substr(1, rest.size() - 2);
                }
                sec.arg = rest;
            }
            out.sections.push_back(sec);
            cur = &out.sections.back();
            continue;
        }
        size_t eq = t.find('=');
        if (eq == std::string::npos) {
            err = "config line " + std::to_string(lineno) + ": expected key = value";
            return false;
        }
        if (cur == NULL) {
            err = "config line " + std::to_string(lineno) + ": key outside of a section";
            return false;
        }
        cur->kv.push_back(std::make_pair(trim(t.substr(0, eq)), trim(t.substr(eq + 1))));
    }
    return true;
}

/* ------------------------------------------------------------------ http */

const std::string *Request::header(const std::string &name) const
{
    for (size_t i = 0; i < headers.size(); ++i) {
        if (iequals(headers[i].name, name)) {
            return &headers[i].value;
        }
    }
    return NULL;
}

void Request::set_header(const std::string &name, const std::string &value)
{
    for (size_t i = 0; i < headers.size(); ++i) {
        if (iequals(headers[i].name, name)) {
            headers[i].value = value;
            return;
        }
    }
    Header h;
    h.name = name;
    h.value = value;
    headers.push_back(h);
}

void Request::remove_header(const std::string &name)
{
    for (size_t i = 0; i < headers.size();) {
        if (iequals(headers[i].name, name)) {
            headers.erase(headers.begin() + (long)i);
        } else {
            ++i;
        }
    }
}

const std::string *Response::header(const std::string &name) const
{
    for (size_t i = 0; i < headers.size(); ++i) {
        if (iequals(headers[i].name, name)) {
            return &headers[i].value;
        }
    }
    return NULL;
}

void Response::set_header(const std::string &name, const std::string &value)
{
    for (size_t i = 0; i < headers.size(); ++i) {
        if (iequals(headers[i].name, name)) {
            headers[i].value = value;
            return;
        }
    }
    Header h;
    h.name = name;
    h.value = value;
    headers.push_back(h);
}

void Response::remove_header(const std::string &name)
{
    for (size_t i = 0; i < headers.size();) {
        if (iequals(headers[i].name, name)) {
            headers.erase(headers.begin() + (long)i);
        } else {
            ++i;
        }
    }
}

void Response::set_text(int code, const std::string &text, const std::string &content_type)
{
    status = code;
    body = text;
    set_header("Content-Type", content_type);
}

void Response::set_json(int code, const std::string &json)
{
    set_text(code, json, "application/json");
}

int Reader::fill(std::string &err)
{
    char tmp[8192];
    int n = recv_some(fd, tmp, (int)sizeof(tmp));
    if (n > 0) {
        buf.append(tmp, (size_t)n);
        return 1;
    }
    if (n == 0) {
        eof = true;
        err = "connection closed";
        return 0;
    }
    err = n == -2 ? "read timeout" : "read error";
    return n == -2 ? -2 : -1;
}

bool Reader::have(const std::string &needle) const
{
    return buf.find(needle) != std::string::npos;
}

const char *status_text(int status)
{
    switch (status) {
    case 200: return "OK";
    case 201: return "Created";
    case 204: return "No Content";
    case 301: return "Moved Permanently";
    case 302: return "Found";
    case 304: return "Not Modified";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 413: return "Payload Too Large";
    case 429: return "Too Many Requests";
    case 500: return "Internal Server Error";
    case 502: return "Bad Gateway";
    case 503: return "Service Unavailable";
    case 504: return "Gateway Timeout";
    default: return "OK";
    }
}

namespace {

bool ensure_bytes(Reader &r, size_t need, std::string &err)
{
    while (r.buf.size() < need) {
        int rc = r.fill(err);
        if (rc != 1) {
            if (err.empty()) {
                err = "unexpected end of stream";
            }
            return false;
        }
    }
    return true;
}

bool decode_chunked(Reader &r, std::string &out, std::string &err)
{
    for (;;) {
        size_t pos;
        while ((pos = r.buf.find("\r\n")) == std::string::npos) {
            int rc = r.fill(err);
            if (rc != 1) {
                return false;
            }
        }
        std::string line = r.buf.substr(0, pos);
        r.buf.erase(0, pos + 2);
        size_t semi = line.find(';');
        if (semi != std::string::npos) {
            line = line.substr(0, semi);
        }
        long size = std::strtol(trim(line).c_str(), NULL, 16);
        if (size < 0) {
            err = "bad chunk size";
            return false;
        }
        if (size == 0) {
            /* trailers until an empty line */
            for (;;) {
                size_t tpos;
                while ((tpos = r.buf.find("\r\n")) == std::string::npos) {
                    int rc = r.fill(err);
                    if (rc != 1) {
                        return false;
                    }
                }
                std::string tline = r.buf.substr(0, tpos);
                r.buf.erase(0, tpos + 2);
                if (tline.empty()) {
                    return true;
                }
            }
        }
        if (!ensure_bytes(r, (size_t)size + 2, err)) {
            return false;
        }
        out += r.buf.substr(0, (size_t)size);
        r.buf.erase(0, (size_t)size + 2);
    }
}

} /* namespace */

bool read_request(Reader &r, Request &req, std::string &err)
{
    size_t end;
    while ((end = r.buf.find("\r\n\r\n")) == std::string::npos) {
        if (r.buf.size() > 65536) {
            err = "request header too large";
            return false;
        }
        int rc = r.fill(err);
        if (rc != 1) {
            if (err.empty()) {
                err = "connection closed";
            }
            return false;
        }
    }
    std::string head = r.buf.substr(0, end);
    r.buf.erase(0, end + 4);

    size_t eol = head.find("\r\n");
    std::string line = eol == std::string::npos ? head : head.substr(0, eol);
    std::vector<std::string> parts = split(line, ' ');
    if (parts.size() < 3) {
        err = "malformed request line";
        return false;
    }
    req.method = parts[0];
    req.target = parts[1];
    req.version = parts[2];

    size_t query = req.target.find('?');
    if (query == std::string::npos) {
        req.path = req.target;
        req.query.clear();
    } else {
        req.path = req.target.substr(0, query);
        req.query = req.target.substr(query + 1);
    }

    size_t start = eol == std::string::npos ? head.size() : eol + 2;
    while (start < head.size()) {
        size_t next = head.find("\r\n", start);
        std::string hline = next == std::string::npos ? head.substr(start) : head.substr(start, next - start);
        size_t colon = hline.find(':');
        if (colon != std::string::npos) {
            Header h;
            h.name = trim(hline.substr(0, colon));
            h.value = trim(hline.substr(colon + 1));
            if (!h.name.empty()) {
                req.headers.push_back(h);
            }
        }
        if (next == std::string::npos) {
            break;
        }
        start = next + 2;
    }

    /* keep-alive decision, refined further below for HTTP/1.0 */
    const std::string *conn = req.header("Connection");
    bool http11 = req.version == "HTTP/1.1";
    req.keep_alive = http11;
    if (conn != NULL) {
        if (iequals(*conn, "close")) {
            req.keep_alive = false;
        } else if (iequals(*conn, "keep-alive")) {
            req.keep_alive = true;
        }
    }

    const std::string *te = req.header("Transfer-Encoding");
    const std::string *cl = req.header("Content-Length");
    if (te != NULL && lower(*te).find("chunked") != std::string::npos) {
        if (!decode_chunked(r, req.body, err)) {
            return false;
        }
    } else if (cl != NULL) {
        long long len = std::atoll(cl->c_str());
        if (len < 0) {
            err = "negative content length";
            return false;
        }
        if (len > 64 * 1024 * 1024) {
            err = "request body too large";
            return false;
        }
        if (!ensure_bytes(r, (size_t)len, err)) {
            return false;
        }
        req.body = r.buf.substr(0, (size_t)len);
        r.buf.erase(0, (size_t)len);
    }
    if (req.request_id.empty()) {
        const std::string *rid = req.header("X-Request-Id");
        if (rid != NULL && !rid->empty()) {
            req.request_id = *rid;
        } else {
            req.request_id = random_hex(8);
            req.set_header("X-Request-Id", req.request_id);
        }
    }
    return true;
}

std::string serialize_response(const Request &req, Response &resp, bool keep_alive)
{
    resp.remove_header("Content-Length");
    resp.remove_header("Transfer-Encoding");
    resp.remove_header("Connection");
    if (resp.header("Server") == NULL) {
        resp.set_header("Server", "minigw-cpp");
    }
    if (!resp.body.empty() && resp.header("Content-Type") == NULL) {
        resp.set_header("Content-Type", "text/plain; charset=utf-8");
    }
    resp.set_header("Content-Length", std::to_string(resp.body.size()));
    resp.set_header("Connection", keep_alive ? "keep-alive" : "close");

    std::string out = "HTTP/1.1 " + std::to_string(resp.status) + " " + status_text(resp.status) +
                      "\r\n";
    for (size_t i = 0; i < resp.headers.size(); ++i) {
        out += resp.headers[i].name + ": " + resp.headers[i].value + "\r\n";
    }
    out += "\r\n";
    if (!resp.head_only) {
        out += resp.body;
    }
    return out;
}

/* ---------------------------------------------------------------- config */

namespace {

RateSpec parse_rate(const std::string &spec)
{
    RateSpec r;
    std::vector<std::string> parts = split(spec, ':');
    if (parts.empty() || trim(parts[0]) == "off" || parts[0].empty()) {
        return r;
    }
    std::string algo = lower(trim(parts[0]));
    if (algo == "token_bucket") {
        r.algo = 0;
    } else if (algo == "leaky_bucket") {
        r.algo = 1;
    } else if (algo == "sliding_window") {
        r.algo = 2;
    } else {
        return r;
    }
    if (parts.size() < 3) {
        return r;
    }
    r.rate = std::atof(parts[1].c_str());
    r.burst = std::atof(parts[2].c_str());
    r.enabled = r.rate > 0 && r.burst > 0;
    return r;
}

FaultSpec parse_fault(const std::string &spec)
{
    FaultSpec f;
    std::vector<std::string> parts = split(spec, ',');
    for (size_t i = 0; i < parts.size(); ++i) {
        std::string p = trim(parts[i]);
        size_t eq = p.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        std::string k = lower(trim(p.substr(0, eq)));
        std::string v = trim(p.substr(eq + 1));
        if (k == "error_probability") {
            f.error_probability = std::atof(v.c_str());
        } else if (k == "error_status") {
            f.error_status = std::atoi(v.c_str());
        }
    }
    f.enabled = f.error_probability > 0;
    return f;
}

BreakerSpec parse_breaker(const std::string &spec)
{
    BreakerSpec b;
    if (trim(spec).empty() || trim(spec) == "off") {
        return b;
    }
    std::vector<std::string> parts = split(spec, ',');
    for (size_t i = 0; i < parts.size(); ++i) {
        std::string p = trim(parts[i]);
        size_t eq = p.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        std::string k = lower(trim(p.substr(0, eq)));
        int v = std::atoi(trim(p.substr(eq + 1)).c_str());
        if (k == "failures" || k == "threshold") {
            b.failures = v;
        } else if (k == "window_ms") {
            b.window_ms = v;
        } else if (k == "cooldown_ms") {
            b.cooldown_ms = v;
        }
    }
    b.enabled = b.failures > 0;
    return b;
}

std::vector<int> parse_int_list(const std::string &spec)
{
    std::vector<int> out;
    std::vector<std::string> parts = split(spec, ',');
    for (size_t i = 0; i < parts.size(); ++i) {
        std::string p = trim(parts[i]);
        if (!p.empty()) {
            out.push_back(std::atoi(p.c_str()));
        }
    }
    return out;
}

std::vector<std::string> parse_str_list(const std::string &spec)
{
    std::vector<std::string> out;
    std::vector<std::string> parts = split(spec, ',');
    for (size_t i = 0; i < parts.size(); ++i) {
        std::string p = trim(parts[i]);
        if (!p.empty()) {
            out.push_back(p);
        }
    }
    return out;
}

std::string section_text(const IniSection *s)
{
    std::string out;
    if (s == NULL) {
        return out;
    }
    for (size_t i = 0; i < s->kv.size(); ++i) {
        out += s->kv[i].first + "=" + s->kv[i].second + "\n";
    }
    return out;
}

} /* namespace */

bool Config::load(const std::string &path, Config &out, std::string &err)
{
    Ini ini;
    if (!Ini::parse_file(path, ini, err)) {
        return false;
    }
    {
        std::ifstream fp(path.c_str());
        std::stringstream ss;
        ss << fp.rdbuf();
        out.raw = ss.str();
    }
    const IniSection *server = ini.find("server");
    if (server == NULL) {
        err = "config: missing [server] section";
        return false;
    }
    std::string listen = Ini::get(server, "listen", "127.0.0.1:8080");
    if (!parse_addr(listen, 8080, out.listen_host, out.listen_port)) {
        err = "config: invalid listen address " + listen;
        return false;
    }
    std::string admin = Ini::get(server, "admin_listen");
    if (!admin.empty() && !parse_addr(admin, 0, out.admin_host, out.admin_port)) {
        err = "config: invalid admin_listen address " + admin;
        return false;
    }
    out.max_connections = std::atoi(Ini::get(server, "max_connections", "4096").c_str());
    out.read_timeout_ms = std::atoi(Ini::get(server, "read_timeout_ms", "30000").c_str());
    out.write_timeout_ms = std::atoi(Ini::get(server, "write_timeout_ms", "30000").c_str());
    out.keepalive_timeout_ms = std::atoi(Ini::get(server, "keepalive_timeout_ms", "60000").c_str());
    out.max_keepalive_requests =
        std::atoi(Ini::get(server, "max_keepalive_requests", "1000").c_str());
    out.log_level = lower(Ini::get(server, "log_level", "info"));
    out.log_file = Ini::get(server, "log_file", "stderr");
    out.access_log = Ini::get(server, "access_log");

    std::vector<const IniSection *> ups = ini.find_all("upstream");
    for (size_t i = 0; i < ups.size(); ++i) {
        UpstreamConf u;
        u.name = ups[i]->arg;
        if (u.name.empty()) {
            err = "config: [upstream] section requires a name";
            return false;
        }
        u.strategy = lower(Ini::get(ups[i], "strategy", "round_robin"));
        u.connect_timeout_ms = std::atoi(Ini::get(ups[i], "connect_timeout_ms", "1000").c_str());
        u.read_timeout_ms = std::atoi(Ini::get(ups[i], "read_timeout_ms", "5000").c_str());
        u.max_retries = std::atoi(Ini::get(ups[i], "max_retries", "0").c_str());
        u.retry_on = parse_int_list(Ini::get(ups[i], "retry_on", "502,503"));
        u.health_check_path = Ini::get(ups[i], "health_check_path");
        u.health_check_interval_ms =
            std::atoi(Ini::get(ups[i], "health_check_interval_ms", "0").c_str());
        std::vector<std::string> servers = Ini::get_all(ups[i], "server");
        for (size_t j = 0; j < servers.size(); ++j) {
            std::string text = servers[j];
            UpstreamServer srv;
            size_t wpos = text.find("weight=");
            if (wpos != std::string::npos) {
                srv.weight = std::atoi(text.substr(wpos + 7).c_str());
                text = trim(text.substr(0, wpos));
            }
            if (!parse_addr(text, 80, srv.host, srv.port)) {
                err = "config: invalid upstream server " + servers[j];
                return false;
            }
            if (srv.weight <= 0) {
                srv.weight = 1;
            }
            u.servers.push_back(srv);
        }
        if (u.servers.empty()) {
            err = "config: upstream " + u.name + " has no server=";
            return false;
        }
        out.upstreams.push_back(u);
    }

    const IniSection *defaults = ini.find("route_defaults");
    std::vector<const IniSection *> routes = ini.find_all("route");
    for (size_t i = 0; i < routes.size(); ++i) {
        RouteConf r;
        r.name = routes[i]->arg;
        r.path = Ini::get(routes[i], "path");
        if (r.name.empty() || r.path.empty()) {
            err = "config: [route] needs a name and path=";
            return false;
        }
        if (!r.path.empty() && r.path[r.path.size() - 1] == '*') {
            r.prefix = true;
            r.path.erase(r.path.size() - 1);
        }
        r.strip_prefix = Ini::get(routes[i], "strip_prefix");
        r.rewrite = Ini::get(routes[i], "rewrite");
        r.upstream = Ini::get(routes[i], "upstream");
        r.timeout_ms = std::atoi(
            Ini::get(routes[i], "timeout_ms", Ini::get(defaults, "timeout_ms", "0")).c_str());
        r.auth = lower(Ini::get(routes[i], "auth", Ini::get(defaults, "auth", "none")));
        r.api_keys = Ini::get(routes[i], "api_keys");
        r.jwt_secret = Ini::get(routes[i], "jwt_secret");
        r.jwt_require_exp = Ini::get(routes[i], "jwt_require_exp", "1") != "0";
        r.plugins = parse_str_list(Ini::get(routes[i], "plugins"));
        r.static_root = Ini::get(routes[i], "static_root");
        r.rate = parse_rate(Ini::get(routes[i], "rate_limit"));
        r.fault = parse_fault(Ini::get(routes[i], "fault"));
        r.breaker = parse_breaker(Ini::get(routes[i], "breaker"));
        r.ip_allow = parse_str_list(Ini::get(routes[i], "ip_allow"));
        r.ip_deny = parse_str_list(Ini::get(routes[i], "ip_deny"));
        if (!r.upstream.empty() && out.upstream(r.upstream) == NULL) {
            err = "config: route " + r.name + " references unknown upstream " + r.upstream;
            return false;
        }
        if (r.upstream.empty() && r.static_root.empty()) {
            err = "config: route " + r.name + " needs upstream= or static_root=";
            return false;
        }
        out.routes.push_back(r);
    }

    const IniSection *plugins = ini.find("plugins");
    out.plugin_paths = Ini::get_all(plugins, "load");
    std::vector<const IniSection *> psecs = ini.find_all("plugin");
    for (size_t i = 0; i < psecs.size(); ++i) {
        PluginConf p;
        p.name = psecs[i]->arg;
        p.conf = section_text(psecs[i]);
        out.plugins.push_back(p);
    }
    return true;
}

const UpstreamConf *Config::upstream(const std::string &name) const
{
    for (size_t i = 0; i < upstreams.size(); ++i) {
        if (upstreams[i].name == name) {
            return &upstreams[i];
        }
    }
    return NULL;
}

const RouteConf *Config::match_route(const std::string &path) const
{
    const RouteConf *best = NULL;
    for (size_t i = 0; i < routes.size(); ++i) {
        const RouteConf &r = routes[i];
        if (r.prefix) {
            if (starts_with(path, r.path)) {
                if (best == NULL || r.path.size() > best->path.size()) {
                    best = &r;
                }
            }
        } else if (path == r.path) {
            return &r;
        }
    }
    return best;
}

} /* namespace gwx */
