/* gwx.hpp - shared declarations for the C++ port of mini-api-gateway. */
#ifndef GWX_HPP
#define GWX_HPP

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET gwx_socket;
typedef int gwx_socklen_t;
#define GWX_INVALID_SOCKET INVALID_SOCKET
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
typedef int gwx_socket;
typedef socklen_t gwx_socklen_t;
#define GWX_INVALID_SOCKET (-1)
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#endif

namespace gwx {

/* ------------------------------------------------------------- utilities */
std::string lower(std::string s);
std::string trim(const std::string &s);
bool iequals(const std::string &a, const std::string &b);
bool starts_with(const std::string &s, const std::string &p);
std::vector<std::string> split(const std::string &s, char sep);
std::string join(const std::vector<std::string> &v, const std::string &sep);
std::string random_hex(int bytes);
int64_t now_ms();
void sleep_ms(int ms);
std::string json_escape(const std::string &s);

/* Set by SIGHUP (POSIX) so the accept loop can reload the configuration. */
extern std::atomic<bool> g_reload_requested;

/* --------------------------------------------------------------- crypto */
std::string sha256(const std::string &data);
std::string hmachash(const std::string &key, const std::string &data,
                     const std::string &alg); /* sha256 | sha384 | sha512 */
std::string base64_decode(const std::string &in);
std::string base64_encode(const std::string &in);
bool const_time_eq(const std::string &a, const std::string &b);

/* ------------------------------------------------------------------ net */
bool net_init(std::string &err);
void net_cleanup();
bool listen_tcp(const std::string &host, int port, gwx_socket &out, std::string &err);
gwx_socket connect_tcp(const std::string &host, int port, int timeout_ms, std::string &err);
void close_socket(gwx_socket s);
bool set_nonblock(gwx_socket s, bool on);
bool set_timeouts(gwx_socket s, int recv_ms, int send_ms);
void set_nodelay(gwx_socket s);
int recv_some(gwx_socket s, char *buf, int len); /* >0 data, 0 eof, -1 error, -2 timeout */
bool send_all(gwx_socket s, const char *data, size_t len);
bool wait_readable(gwx_socket s, int timeout_ms);
std::string peer_ip(gwx_socket s);
bool parse_addr(const std::string &text, int def_port, std::string &host, int &port);
bool cidr_match(const std::string &cidr, const std::string &ip);

/* ------------------------------------------------------------------ ini */
struct IniSection {
    std::string name;
    std::string arg;
    std::vector<std::pair<std::string, std::string> > kv;
};
struct Ini {
    std::vector<IniSection> sections;
    const IniSection *find(const std::string &name, const std::string &arg = "") const;
    std::vector<const IniSection *> find_all(const std::string &name) const;
    static bool parse_file(const std::string &path, Ini &out, std::string &err);
    static std::string get(const IniSection *s, const std::string &key,
                           const std::string &def = "");
    static std::vector<std::string> get_all(const IniSection *s, const std::string &key);
};

/* ----------------------------------------------------------------- http */
struct Header {
    std::string name;
    std::string value;
};

struct Request {
    std::string method;
    std::string target;
    std::string path;
    std::string query;
    std::string version;
    std::vector<Header> headers;
    std::string body;
    std::string client_ip;
    std::string request_id;
    std::string jwt_subject;
    bool keep_alive = true;

    const std::string *header(const std::string &name) const;
    void set_header(const std::string &name, const std::string &value);
    void remove_header(const std::string &name);
};

struct Response {
    int status = 200;
    std::vector<Header> headers;
    std::string body;
    bool head_only = false;
    bool close_after = false;

    const std::string *header(const std::string &name) const;
    void set_header(const std::string &name, const std::string &value);
    void remove_header(const std::string &name);
    void set_text(int code, const std::string &text,
                  const std::string &content_type = "text/plain; charset=utf-8");
    void set_json(int code, const std::string &json);
};

struct Reader {
    gwx_socket fd = GWX_INVALID_SOCKET;
    std::string buf;
    bool eof = false;
    int fill(std::string &err); /* 1 ok, 0 eof, -1 error, -2 timeout */
    bool have(const std::string &needle) const;
};

const char *status_text(int status);
bool read_request(Reader &r, Request &req, std::string &err);
std::string serialize_response(const Request &req, Response &resp, bool keep_alive);

/* --------------------------------------------------------------- config */
struct UpstreamServer {
    std::string host;
    int port = 0;
    int weight = 1;
};

struct UpstreamConf {
    std::string name;
    std::string strategy = "round_robin";
    std::vector<UpstreamServer> servers;
    int connect_timeout_ms = 1000;
    int read_timeout_ms = 5000;
    int max_retries = 0;
    std::vector<int> retry_on;
    std::string health_check_path;
    int health_check_interval_ms = 0;
};

struct RateSpec {
    bool enabled = false;
    int algo = 0; /* 0 token bucket, 1 leaky bucket, 2 sliding window */
    double rate = 0;
    double burst = 0;
};

struct FaultSpec {
    bool enabled = false;
    double error_probability = 0;
    int error_status = 503;
};

struct BreakerSpec {
    bool enabled = false;
    int failures = 5;
    int window_ms = 10000;
    int cooldown_ms = 30000;
};

struct RouteConf {
    std::string name;
    std::string path;
    bool prefix = false;
    std::string strip_prefix;
    std::string rewrite;
    std::string upstream;
    int timeout_ms = 0;
    std::string auth = "none";
    std::string api_keys;
    std::string jwt_secret;
    bool jwt_require_exp = true;
    std::vector<std::string> plugins;
    std::string static_root;
    RateSpec rate;
    FaultSpec fault;
    BreakerSpec breaker;
    std::vector<std::string> ip_allow;
    std::vector<std::string> ip_deny;
};

struct PluginConf {
    std::string name;
    std::string conf;
};

struct Config {
    std::string listen_host = "127.0.0.1";
    int listen_port = 8080;
    std::string admin_host = "127.0.0.1";
    int admin_port = 0;
    int max_connections = 4096;
    int read_timeout_ms = 30000;
    int write_timeout_ms = 30000;
    int keepalive_timeout_ms = 60000;
    int max_keepalive_requests = 1000;
    std::string log_level = "info";
    std::string log_file = "stderr";
    std::string access_log;
    std::vector<UpstreamConf> upstreams;
    std::vector<RouteConf> routes;
    std::vector<PluginConf> plugins;
    std::vector<std::string> plugin_paths;
    std::string raw;

    static bool load(const std::string &path, Config &out, std::string &err);
    const UpstreamConf *upstream(const std::string &name) const;
    const RouteConf *match_route(const std::string &path) const;
};

/* ------------------------------------------------------------- runtime */
struct Metrics {
    std::mutex mu;
    std::map<std::string, long long> counter;
    std::map<std::string, long long> histogram;
    long long started_ms = 0;

    void inc(const std::string &key, long long by = 1);
    void observe(int route_index, double ms);
    std::string render() const;
};

struct PluginInstance {
    std::string name;
    void *handle = nullptr;
    void *user = nullptr;
    const void *desc = nullptr;
    std::string conf;
};

struct LbState {
    std::mutex mu;
    std::vector<long long> current;
    std::atomic<unsigned long long> counter{0};
    std::mutex health_mu;
    std::map<std::string, int64_t> down_until;
    int next(const UpstreamConf &up, int64_t now);
};

class Gateway {
public:
    Gateway(Config cfg, std::string path);
    ~Gateway();
    bool start(std::string &err);
    void run();
    void stop();
    bool reload(std::string &err);

    const Config &config() const { return *snapshot_; }
    Metrics &metrics() { return metrics_; }
    std::string config_path() const { return path_; }

private:
    void accept_loop();
    void admin_loop();
    void handle_connection(gwx_socket fd, const std::string &ip);
    void handle_admin(gwx_socket fd, const std::string &ip);
    bool load_plugins(std::string &err);
    void log_access(const Request &req, const Response &resp, int64_t started);

    Config *config_mut() { return snapshot_.get(); }

    std::string path_;
    std::shared_ptr<Config> snapshot_;
    std::mutex snapshot_mu_;
    std::atomic<bool> running_{false};
    std::atomic<int> active_{0};
    gwx_socket listener_ = GWX_INVALID_SOCKET;
    gwx_socket admin_listener_ = GWX_INVALID_SOCKET;
    std::vector<PluginInstance> plugins_;
    std::mutex plugins_mu_;
    std::map<std::string, std::unique_ptr<LbState> > lb_;
    std::mutex lb_mu_;
    Metrics metrics_;
    int64_t start_ms_ = 0;
};

} /* namespace gwx */

#endif /* GWX_HPP */
