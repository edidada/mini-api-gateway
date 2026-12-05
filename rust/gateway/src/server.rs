//! Gateway runtime: routing, filters, proxying, static files and admin API.

use std::collections::HashMap;
use std::fs;
use std::io::{Read, Write};
use std::net::{TcpListener, TcpStream, ToSocketAddrs};
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex, RwLock};
use std::thread;
use std::time::Duration;

use crate::config::{Config, Route, Upstream};
use crate::crypto::{base64_decode, ct_eq, hex, hmac_sha256};
use crate::http::*;
use crate::plugin;
use crate::util::*;

#[derive(Default)]
pub struct Metrics {
    pub requests: HashMap<String, i64>,
    pub hist_count: HashMap<String, i64>,
    pub hist_sum: HashMap<String, i64>,
}

impl Metrics {
    pub fn observe(&mut self, route: &str, ms: i64) {
        *self.hist_count.entry(route.to_string()).or_insert(0) += 1;
        *self.hist_sum.entry(route.to_string()).or_insert(0) += ms;
    }

    pub fn render(&self, uptime: i64) -> String {
        let mut out = String::new();
        out.push_str("# HELP minigw_requests_total Total requests per route and status.\n");
        out.push_str("# TYPE minigw_requests_total counter\n");
        let mut keys: Vec<&String> = self.requests.keys().collect();
        keys.sort();
        for key in keys {
            let parts: Vec<&str> = key.split('|').collect();
            if parts.len() == 3 {
                out.push_str(&format!(
                    "minigw_requests_total{{route=\"{}\",status=\"{}\"}} {}\n",
                    parts[1], parts[2], self.requests[key]
                ));
            }
        }
        out.push_str("# HELP minigw_request_duration_ms Request duration per route.\n");
        out.push_str("# TYPE minigw_request_duration_ms histogram\n");
        let mut routes: Vec<&String> = self.hist_count.keys().collect();
        routes.sort();
        for route in routes {
            out.push_str(&format!(
                "minigw_request_duration_ms_count{{route=\"{}\"}} {}\n",
                route, self.hist_count[route]
            ));
            out.push_str(&format!(
                "minigw_request_duration_ms_sum{{route=\"{}\"}} {}\n",
                route, self.hist_sum[route]
            ));
        }
        out.push_str("# HELP minigw_uptime_seconds Process uptime.\n");
        out.push_str("# TYPE minigw_uptime_seconds gauge\n");
        out.push_str(&format!("minigw_uptime_seconds {}\n", uptime));
        out
    }
}

pub struct LbState {
    pub counter: u64,
    pub current: Vec<i64>,
}

impl LbState {
    pub fn new() -> LbState {
        LbState {
            counter: 0,
            current: Vec::new(),
        }
    }
}

pub struct RlState {
    pub tokens: f64,
    pub leaky: f64,
    pub last_ms: i64,
    pub window: Vec<i64>,
}

impl RlState {
    pub fn new() -> RlState {
        RlState {
            tokens: 0.0,
            leaky: 0.0,
            last_ms: 0,
            window: Vec::new(),
        }
    }
}

pub struct BrState {
    pub failures: u32,
    pub window_start: i64,
    pub open_until: i64,
}

impl BrState {
    pub fn new() -> BrState {
        BrState {
            failures: 0,
            window_start: 0,
            open_until: 0,
        }
    }
}

pub struct App {
    pub conf_path: String,
    pub conf: RwLock<Arc<Config>>,
    pub metrics: Mutex<Metrics>,
    pub plugins: Vec<plugin::Loaded>,
    pub lb: Mutex<HashMap<String, LbState>>,
    pub rl: Mutex<HashMap<String, RlState>>,
    pub br: Mutex<HashMap<String, BrState>>,
    pub active: AtomicUsize,
    pub running: AtomicBool,
    pub start_ms: i64,
}

impl App {
    pub fn new(cfg: Config, path: String) -> Result<Arc<App>, String> {
        let mut plugins = Vec::new();
        for plugin_path in &cfg.plugin_paths {
            let conf = cfg
                .plugins
                .iter()
                .find(|p| plugin_path.contains(&p.name))
                .map(|p| p.conf.clone())
                .unwrap_or_default();
            let loaded = plugin::load(plugin_path, &conf)?;
            log_info(&format!("loaded plugin {} from {}", loaded.name, plugin_path));
            plugins.push(loaded);
        }
        Ok(Arc::new(App {
            conf_path: path,
            conf: RwLock::new(Arc::new(cfg)),
            metrics: Mutex::new(Metrics::default()),
            plugins,
            lb: Mutex::new(HashMap::new()),
            rl: Mutex::new(HashMap::new()),
            br: Mutex::new(HashMap::new()),
            active: AtomicUsize::new(0),
            running: AtomicBool::new(false),
            start_ms: now_ms(),
        }))
    }

    pub fn conf(&self) -> Arc<Config> {
        self.conf.read().unwrap().clone()
    }

    pub fn reload(&self) -> Result<(), String> {
        let fresh = Config::load(&self.conf_path)?;
        let mut slot = self.conf.write().unwrap();
        *slot = Arc::new(fresh);
        log_info(&format!("configuration reloaded from {}", self.conf_path));
        Ok(())
    }
}

/* --------------------------------------------------------------- logging */

fn log_line(level: &str, message: &str) {
    let ts = now_ms();
    eprintln!("[{}.{:03}] {} {}", ts / 1000, ts % 1000, level, message);
}

pub fn log_info(message: &str) {
    log_line("info", message);
}

pub fn log_warn(message: &str) {
    log_line("warn", message);
}

/* ------------------------------------------------------------------- lb */

fn pick_server(app: &App, up: &Upstream) -> usize {
    let now = now_ms();
    let alive: Vec<usize> = (0..up.servers.len()).collect();
    let _ = now;
    if alive.len() == 1 {
        return alive[0];
    }
    let mut guard = app.lb.lock().unwrap();
    let state = guard
        .entry(up.name.clone())
        .or_insert_with(LbState::new);
    if state.current.len() != up.servers.len() {
        state.current = vec![0; up.servers.len()];
    }
    if up.strategy == "weighted_round_robin" || up.strategy == "weighted" {
        let mut total = 0i64;
        let mut best = alive[0];
        for &i in &alive {
            state.current[i] += up.servers[i].weight;
            total += up.servers[i].weight;
        }
        for &i in alive.iter().skip(1) {
            if state.current[i] > state.current[best] {
                best = i;
            }
        }
        state.current[best] -= total;
        return best;
    }
    if up.strategy == "random" {
        return alive[(rand_u64() % alive.len() as u64) as usize];
    }
    state.counter = state.counter.wrapping_add(1);
    alive[(state.counter % alive.len() as u64) as usize]
}

/* --------------------------------------------------------------- limits */

fn rate_allow(app: &App, route: &Route, ip: &str) -> Option<u64> {
    let spec = route.rate.as_ref()?;
    let now = now_ms();
    let key = format!("{}|{}", route.name, ip);
    let mut guard = app.rl.lock().unwrap();
    let st = guard.entry(key).or_insert_with(RlState::new);
    if st.last_ms == 0 {
        st.last_ms = now;
        st.tokens = spec.burst;
    }
    let elapsed = (now - st.last_ms) as f64 / 1000.0;
    st.last_ms = now;
    match spec.algo {
        0 => {
            st.tokens = (st.tokens + elapsed * spec.rate).min(spec.burst);
            if st.tokens >= 1.0 {
                st.tokens -= 1.0;
                None
            } else {
                Some(((1.0 - st.tokens) / spec.rate) as u64 + 1)
            }
        }
        1 => {
            st.leaky = (st.leaky - elapsed * spec.rate).max(0.0);
            if st.leaky + 1.0 <= spec.burst {
                st.leaky += 1.0;
                None
            } else {
                Some((1.0 / spec.rate) as u64 + 1)
            }
        }
        _ => {
            st.window.retain(|t| *t >= now - 1000);
            if (st.window.len() as f64) < spec.burst {
                st.window.push(now);
                None
            } else {
                Some(1)
            }
        }
    }
}

fn breaker_allows(app: &App, route: &Route) -> bool {
    let spec = match route.breaker.as_ref() {
        Some(s) => s,
        None => return true,
    };
    let now = now_ms();
    let mut guard = app.br.lock().unwrap();
    let st = guard
        .entry(route.name.clone())
        .or_insert_with(BrState::new);
    if st.open_until > now {
        return false;
    }
    if st.open_until != 0 && st.open_until <= now {
        st.open_until = 0;
        st.failures = 0;
        st.window_start = now;
    }
    let _ = spec;
    true
}

fn breaker_record(app: &App, route: &Route, ok: bool) {
    let spec = match route.breaker.as_ref() {
        Some(s) => s,
        None => return,
    };
    let now = now_ms();
    let mut guard = app.br.lock().unwrap();
    let st = guard
        .entry(route.name.clone())
        .or_insert_with(BrState::new);
    if st.window_start == 0 || now - st.window_start > spec.window_ms {
        st.window_start = now;
        st.failures = 0;
    }
    if ok {
        st.failures = 0;
        return;
    }
    st.failures += 1;
    if st.failures >= spec.failures {
        st.open_until = now + spec.cooldown_ms;
        st.failures = 0;
        log_warn(&format!("breaker open for route {}", route.name));
    }
}

/* ------------------------------------------------------------------ jwt */

fn json_field(json: &str, key: &str, numeric: bool) -> String {
    let needle = format!("\"{}\"", key);
    let pos = match json.find(&needle) {
        Some(p) => p,
        None => return String::new(),
    };
    let rest = &json[pos + needle.len()..];
    let colon = match rest.find(':') {
        Some(p) => p,
        None => return String::new(),
    };
    let value = trim(&rest[colon + 1..]);
    if numeric {
        let end = value
            .find(|c: char| !c.is_ascii_digit() && c != '-')
            .unwrap_or(value.len());
        value[..end].to_string()
    } else if value.starts_with('"') {
        match value[1..].find('"') {
            Some(end) => value[1..1 + end].to_string(),
            None => String::new(),
        }
    } else {
        String::new()
    }
}

fn jwt_verify(token: &str, secret: &str, require_exp: bool) -> Result<String, String> {
    let parts: Vec<&str> = token.split('.').collect();
    if parts.len() != 3 {
        return Err("malformed token".into());
    }
    let header = base64_decode(parts[0]).ok_or("cannot decode header")?;
    let payload = base64_decode(parts[1]).ok_or("cannot decode payload")?;
    let signature = base64_decode(parts[2]).ok_or("cannot decode signature")?;
    let header_text = String::from_utf8_lossy(&header).to_string();
    let alg = lower(&json_field(&header_text, "alg", false));
    if alg != "hs256" {
        return Err(format!("unsupported alg {}", alg));
    }
    let signing_input = format!("{}.{}", parts[0], parts[1]);
    let expected = hmac_sha256(secret.as_bytes(), signing_input.as_bytes());
    if !ct_eq(&expected, &signature) {
        return Err("bad signature".into());
    }
    let payload_text = String::from_utf8_lossy(&payload).to_string();
    let exp = json_field(&payload_text, "exp", true);
    if exp.is_empty() {
        if require_exp {
            return Err("exp claim required".into());
        }
    } else {
        let exp: i64 = exp.parse().unwrap_or(0);
        if exp * 1000 < now_ms() {
            return Err("token expired".into());
        }
    }
    Ok(json_field(&payload_text, "sub", false))
}

/* ---------------------------------------------------------------- proxy */

struct UpstreamReply {
    status: u16,
    headers: Vec<Header>,
    body: Vec<u8>,
}

fn rewrite_target(route: &Route, req: &Request) -> String {
    let mut path = req.path.clone();
    if !route.strip_prefix.is_empty() && path.starts_with(&route.strip_prefix) {
        path = path[route.strip_prefix.len()..].to_string();
        if path.is_empty() {
            path = "/".to_string();
        }
    }
    if !route.rewrite.is_empty() {
        path = route.rewrite.clone();
    }
    if !req.query.is_empty() {
        path.push('?');
        path.push_str(&req.query);
    }
    path
}

fn read_upstream(conn: &mut Conn) -> Result<UpstreamReply, String> {
    let end = loop {
        if let Some(p) = find_crlf_crlf(&conn.buf) {
            break p;
        }
        if conn.buf.len() > 65536 {
            return Err("upstream header too large".into());
        }
        match conn.fill() {
            Ok(0) => return Err("upstream closed before headers".into()),
            Ok(_) => {}
            Err(e) => return Err(format!("upstream read error: {}", e)),
        }
    };
    let head = String::from_utf8_lossy(&conn.buf[..end]).to_string();
    conn.consume(end + 4);
    let (status, headers) = parse_header_block(&head);

    let chunked = headers
        .iter()
        .any(|h| ieq(&h.name, "Transfer-Encoding") && lower(&h.value).contains("chunked"));
    let content_length: Option<usize> = headers
        .iter()
        .find(|h| ieq(&h.name, "Content-Length"))
        .and_then(|h| h.value.trim().parse().ok());

    let mut body = Vec::new();
    if chunked {
        loop {
            let pos = loop {
                if let Some(p) = find_crlf(&conn.buf) {
                    break p;
                }
                match conn.fill() {
                    Ok(0) => return Err("chunked body truncated".into()),
                    Ok(_) => {}
                    Err(e) => return Err(format!("chunked read error: {}", e)),
                }
            };
            let line = String::from_utf8_lossy(&conn.buf[..pos]).to_string();
            conn.consume(pos + 2);
            let size_text = line.split(';').next().unwrap_or("0").trim().to_string();
            let size = usize::from_str_radix(&size_text, 16).unwrap_or(0);
            if size == 0 {
                break;
            }
            conn.ensure(size + 2)?;
            body.extend_from_slice(&conn.buf[..size]);
            conn.consume(size + 2);
        }
    } else if let Some(len) = content_length {
        conn.ensure(len)?;
        body.extend_from_slice(&conn.buf[..len]);
        conn.consume(len);
    } else {
        loop {
            match conn.fill() {
                Ok(0) => break,
                Ok(_) => {}
                Err(_) => break,
            }
        }
        body.extend_from_slice(&conn.buf);
        conn.buf.clear();
    }
    Ok(UpstreamReply {
        status,
        headers,
        body,
    })
}

fn find_crlf(buf: &[u8]) -> Option<usize> {
    buf.windows(2).position(|w| w == b"\r\n")
}

fn find_crlf_crlf(buf: &[u8]) -> Option<usize> {
    buf.windows(4).position(|w| w == b"\r\n\r\n")
}

fn proxy_request(app: &App, up: &Upstream, route: &Route, req: &mut Request) -> Result<UpstreamReply, String> {
    let mut last = String::from("no upstream attempt");
    let attempts = up.max_retries + 1;
    for attempt in 0..attempts {
        let idx = pick_server(app, up);
        let srv = &up.servers[idx];
        let addr_text = format!("{}:{}", srv.host, srv.port);
        let addrs: Vec<_> = match addr_text.to_socket_addrs() {
            Ok(list) => list.collect(),
            Err(e) => {
                last = format!("cannot resolve {}: {}", addr_text, e);
                continue;
            }
        };
        let mut stream: Option<TcpStream> = None;
        for addr in addrs {
            match TcpStream::connect_timeout(&addr, Duration::from_millis(up.connect_timeout_ms)) {
                Ok(s) => {
                    stream = Some(s);
                    break;
                }
                Err(e) => last = format!("connect {} failed: {}", addr, e),
            }
        }
        let stream = match stream {
            Some(s) => s,
            None => continue,
        };
        stream.set_read_timeout(Some(Duration::from_millis(up.read_timeout_ms))).ok();
        stream.set_write_timeout(Some(Duration::from_millis(up.read_timeout_ms))).ok();
        stream.set_nodelay(true).ok();

        let target = rewrite_target(route, req);
        let mut out = format!("{} {} HTTP/1.1\r\n", req.method, target);
        let mut has_host = false;
        for h in &req.headers {
            if ieq(&h.name, "Connection")
                || ieq(&h.name, "Keep-Alive")
                || ieq(&h.name, "Transfer-Encoding")
                || ieq(&h.name, "Content-Length")
            {
                continue;
            }
            if ieq(&h.name, "Host") {
                has_host = true;
                out.push_str(&format!("Host: {}:{}\r\n", srv.host, srv.port));
                continue;
            }
            out.push_str(&format!("{}: {}\r\n", h.name, h.value));
        }
        if !has_host {
            out.push_str(&format!("Host: {}:{}\r\n", srv.host, srv.port));
        }
        out.push_str(&format!("X-Forwarded-For: {}\r\n", req.client_ip));
        out.push_str("Connection: close\r\n");
        if !req.body.is_empty() {
            out.push_str(&format!("Content-Length: {}\r\n", req.body.len()));
        }
        out.push_str("\r\n");

        let mut writer = stream.try_clone().map_err(|e| e.to_string())?;
        if writer.write_all(out.as_bytes()).is_err() || writer.write_all(&req.body).is_err() {
            last = "failed to send request upstream".to_string();
            continue;
        }
        let mut conn = Conn::new(stream);
        match read_upstream(&mut conn) {
            Ok(reply) => {
                if up.retry_on.contains(&reply.status) && attempt + 1 < attempts {
                    last = format!("upstream status {}", reply.status);
                    continue;
                }
                return Ok(reply);
            }
            Err(e) => {
                last = e;
                continue;
            }
        }
    }
    Err(last)
}

/* --------------------------------------------------------------- static */

fn content_type(path: &str) -> &'static str {
    let ext = path
        .rsplit('.')
        .next()
        .map(|e| lower(e))
        .unwrap_or_default();
    match ext.as_str() {
        "html" | "htm" => "text/html; charset=utf-8",
        "css" => "text/css; charset=utf-8",
        "js" => "application/javascript",
        "json" => "application/json",
        "png" => "image/png",
        "jpg" | "jpeg" => "image/jpeg",
        "svg" => "image/svg+xml",
        "ico" => "image/x-icon",
        "txt" | "md" => "text/plain; charset=utf-8",
        _ => "application/octet-stream",
    }
}

fn serve_static(route: &Route, req: &Request, resp: &mut Response) {
    let mut path = req.path.clone();
    if !route.strip_prefix.is_empty() && path.starts_with(&route.strip_prefix) {
        path = path[route.strip_prefix.len()..].to_string();
    }
    if path.is_empty() || path == "/" {
        path = "/index.html".to_string();
    }
    if path.split('/').any(|seg| seg == "..") {
        resp.set_text(403, "forbidden\n", "text/plain; charset=utf-8");
        return;
    }
    let full = format!("{}{}", route.static_root, path);
    match fs::read(&full) {
        Ok(data) => {
            resp.status = 200;
            resp.body = data;
            let ct = content_type(&full).to_string();
            resp.set_header("Content-Type", &ct);
        }
        Err(_) => resp.set_text(404, "not found\n", "text/plain; charset=utf-8"),
    }
}

/* ------------------------------------------------------------- filtering */

fn ip_allowed(route: &Route, ip: &str) -> bool {
    let mut allowed = route.ip_allow.is_empty();
    for cidr in &route.ip_allow {
        if cidr_match(cidr, ip) {
            allowed = true;
        }
    }
    for cidr in &route.ip_deny {
        if cidr_match(cidr, ip) {
            allowed = false;
        }
    }
    allowed
}

fn cidr_match(cidr: &str, ip: &str) -> bool {
    let (net, bits) = match cidr.find('/') {
        Some(p) => (
            &cidr[..p],
            cidr[p + 1..].parse::<u32>().unwrap_or(32),
        ),
        None => (cidr, 32),
    };
    let to_u32 = |text: &str| -> Option<u32> {
        let parts: Vec<&str> = text.split('.').collect();
        if parts.len() != 4 {
            return None;
        }
        let mut v = 0u32;
        for p in parts {
            v = (v << 8) | p.parse::<u32>().ok()?;
        }
        Some(v)
    };
    let net = match to_u32(net) {
        Some(v) => v,
        None => return false,
    };
    let addr = match to_u32(ip) {
        Some(v) => v,
        None => return false,
    };
    let mask = if bits == 0 { 0 } else { u32::MAX << (32 - bits.min(32)) };
    (net & mask) == (addr & mask)
}

fn plugin_by_name<'a>(app: &'a App, name: &str) -> Option<&'a plugin::Loaded> {
    app.plugins.iter().find(|p| p.name == name)
}

/* --------------------------------------------------------------- handlers */

fn handle_request(app: &Arc<App>, cfg: &Config, req: &mut Request, resp: &mut Response) {
    let route = match cfg.match_route(&req.path) {
        Some(r) => r,
        None => {
            resp.set_text(404, &format!("no route for {}\n", req.path), "text/plain; charset=utf-8");
            return;
        }
    };
    resp.set_header("X-Request-Id", &req.request_id);
    let ip = req.client_ip.clone();

    if !ip_allowed(route, &ip) {
        resp.set_text(403, "forbidden\n", "text/plain; charset=utf-8");
        return;
    }

    if route.auth == "api_key" {
        let provided = req.header("X-API-Key").unwrap_or("").to_string();
        let ok = header_list(&route.api_keys)
            .iter()
            .any(|k| ct_eq(k.as_bytes(), provided.as_bytes()));
        if !ok {
            resp.set_text(401, "invalid api key\n", "text/plain; charset=utf-8");
            return;
        }
    } else if route.auth == "jwt" {
        let auth = req.header("Authorization").unwrap_or("").to_string();
        let token = auth.strip_prefix("Bearer ").unwrap_or("");
        match jwt_verify(token, &route.jwt_secret, route.jwt_require_exp) {
            Ok(subject) => {
                if !subject.is_empty() {
                    req.jwt_subject = subject.clone();
                    req.set_header("X-JWT-Subject", &subject);
                }
            }
            Err(e) => {
                resp.set_text(401, &format!("unauthorized: {}\n", e), "text/plain; charset=utf-8");
                return;
            }
        }
    }

    if let Some(retry_after) = rate_allow(app, route, &ip) {
        resp.set_text(429, "rate limit exceeded\n", "text/plain; charset=utf-8");
        resp.set_header("Retry-After", &retry_after.to_string());
        return;
    }

    if !breaker_allows(app, route) {
        resp.set_text(503, "circuit breaker open\n", "text/plain; charset=utf-8");
        return;
    }

    if let Some(fault) = route.fault.as_ref() {
        if rand_f64() < fault.probability {
            resp.set_text(fault.status, "injected fault\n", "text/plain; charset=utf-8");
            return;
        }
    }

    for name in &route.plugins {
        if let Some(pl) = plugin_by_name(app, name) {
            if pl.on_request(req, resp) == plugin::STOP {
                if resp.status == 200 && resp.body.is_empty() {
                    resp.status = 403;
                }
                return;
            }
        }
    }

    if !route.static_root.is_empty() {
        serve_static(route, req, resp);
    } else {
        match cfg.upstream(&route.upstream) {
            Some(up) => match proxy_request(app, up, route, req) {
                Ok(reply) => {
                    resp.status = reply.status;
                    resp.body = reply.body;
                    for h in &reply.headers {
                        if ieq(&h.name, "Connection")
                            || ieq(&h.name, "Keep-Alive")
                            || ieq(&h.name, "Transfer-Encoding")
                            || ieq(&h.name, "Content-Length")
                        {
                            continue;
                        }
                        resp.set_header(&h.name, &h.value);
                    }
                    resp.set_header("X-Upstream", &up.name);
                    breaker_record(app, route, reply.status < 500);
                }
                Err(e) => {
                    resp.set_text(502, &format!("bad gateway: {}\n", e), "text/plain; charset=utf-8");
                    breaker_record(app, route, false);
                }
            },
            None => {
                resp.set_text(502, "route has no upstream\n", "text/plain; charset=utf-8");
                breaker_record(app, route, false);
            }
        }
    }

    for name in &route.plugins {
        if let Some(pl) = plugin_by_name(app, name) {
            pl.on_response(resp);
        }
    }

    let mut metrics = app.metrics.lock().unwrap();
    *metrics
        .requests
        .entry(format!("requests|{}|{}", route.name, resp.status))
        .or_insert(0) += 1;
}

fn handle_admin(app: &Arc<App>, req: &Request) -> Response {
    let mut resp = Response::new();
    let cfg = app.conf();
    match req.path.as_str() {
        "/healthz" => resp.set_text(200, "ok\n", "text/plain; charset=utf-8"),
        "/readyz" => resp.set_text(200, "ready\n", "text/plain; charset=utf-8"),
        "/metrics" => {
            let uptime = (now_ms() - app.start_ms) / 1000;
            let text = app.metrics.lock().unwrap().render(uptime);
            resp.set_text(200, &text, "text/plain; version=0.0.4");
        }
        "/routes" => {
            let mut json = String::from("[");
            for (i, r) in cfg.routes.iter().enumerate() {
                if i > 0 {
                    json.push(',');
                }
                json.push_str(&format!(
                    "{{\"name\":\"{}\",\"path\":\"{}{}\",\"upstream\":\"{}\",\"auth\":\"{}\"}}",
                    json_escape(&r.name),
                    json_escape(&r.path),
                    if r.prefix { "*" } else { "" },
                    json_escape(&r.upstream),
                    json_escape(&r.auth)
                ));
            }
            json.push(']');
            resp.set_json(200, &json);
        }
        "/upstreams" => {
            let mut json = String::from("[");
            for (i, u) in cfg.upstreams.iter().enumerate() {
                if i > 0 {
                    json.push(',');
                }
                json.push_str(&format!(
                    "{{\"name\":\"{}\",\"strategy\":\"{}\",\"servers\":[",
                    json_escape(&u.name),
                    json_escape(&u.strategy)
                ));
                for (k, s) in u.servers.iter().enumerate() {
                    if k > 0 {
                        json.push(',');
                    }
                    json.push_str(&format!(
                        "{{\"host\":\"{}\",\"port\":{},\"weight\":{}}}",
                        json_escape(&s.host),
                        s.port,
                        s.weight
                    ));
                }
                json.push_str("]}");
            }
            json.push(']');
            resp.set_json(200, &json);
        }
        "/plugins" => {
            let mut json = String::from("[");
            for (i, p) in app.plugins.iter().enumerate() {
                if i > 0 {
                    json.push(',');
                }
                json.push_str(&format!("{{\"name\":\"{}\"}}", json_escape(&p.name)));
            }
            json.push(']');
            resp.set_json(200, &json);
        }
        "/config" => resp.set_text(200, &cfg.raw, "text/plain; charset=utf-8"),
        "/stats" => {
            let uptime = (now_ms() - app.start_ms) / 1000;
            resp.set_json(
                200,
                &format!(
                    "{{\"uptime_seconds\":{},\"connections\":{}}}",
                    uptime,
                    app.active.load(Ordering::Relaxed)
                ),
            );
        }
        "/reload" => match app.reload() {
            Ok(()) => resp.set_json(200, "{\"reloaded\":true}"),
            Err(e) => resp.set_json(
                500,
                &format!("{{\"reloaded\":false,\"error\":\"{}\"}}", json_escape(&e)),
            ),
        },
        _ => resp.set_text(404, "not found\n", "text/plain; charset=utf-8"),
    }
    resp
}

fn serve_admin(app: Arc<App>, stream: TcpStream, ip: String) {
    // BSD and Windows inherit O_NONBLOCK from a non-blocking listener; all
    // reads here are blocking with timeouts.
    stream.set_nonblocking(false).ok();
    stream.set_read_timeout(Some(Duration::from_millis(10000))).ok();
    stream.set_write_timeout(Some(Duration::from_millis(10000))).ok();
    let mut conn = Conn::new(stream);
    let mut req = match read_request(&mut conn) {
        Ok(r) => r,
        Err(_) => return,
    };
    req.client_ip = ip;
    let mut resp = handle_admin(&app, &req);
    resp.head_only = req.method == "HEAD";
    let _ = write_response(&mut conn, &req, &mut resp, false);
}

fn serve_connection(app: Arc<App>, stream: TcpStream, ip: String) {
    stream.set_nonblocking(false).ok();
    stream.set_nodelay(true).ok();
    stream.set_write_timeout(Some(Duration::from_millis(30000))).ok();
    let mut conn = Conn::new(stream);
    let mut served = 0usize;
    loop {
        if !app.running.load(Ordering::Relaxed) {
            break;
        }
        let cfg = app.conf();
        let timeout = if served == 0 {
            cfg.read_timeout_ms
        } else {
            cfg.keepalive_timeout_ms
        };
        conn.stream
            .set_read_timeout(Some(Duration::from_millis(timeout)))
            .ok();
        let mut req = match read_request(&mut conn) {
            Ok(r) => r,
            Err(e) => {
                if served == 0 && e != "read timeout" && e != "connection closed" {
                    let mut resp = Response::new();
                    resp.set_text(400, &format!("bad request: {}\n", e), "text/plain; charset=utf-8");
                    let dummy = Request::default();
                    let _ = write_response(&mut conn, &dummy, &mut resp, false);
                }
                break;
            }
        };
        served += 1;
        req.client_ip = ip.clone();
        let mut resp = Response::new();
        resp.head_only = req.method == "HEAD";
        handle_request(&app, &cfg, &mut req, &mut resp);
        let keep = req.keep_alive
            && !resp.close_after
            && served < cfg.max_keepalive_requests
            && app.running.load(Ordering::Relaxed);
        if write_response(&mut conn, &req, &mut resp, keep).is_err() {
            break;
        }
        if !keep {
            break;
        }
    }
}

/* ------------------------------------------------------------------ main */

#[cfg(unix)]
static RELOAD_REQUESTED: AtomicBool = AtomicBool::new(false);

#[cfg(unix)]
extern "C" fn on_sighup(_sig: std::os::raw::c_int) {
    RELOAD_REQUESTED.store(true, Ordering::Relaxed);
}

#[cfg(unix)]
fn install_sighup() {
    extern "C" {
        fn signal(sig: std::os::raw::c_int, handler: usize) -> usize;
    }
    const SIGHUP: std::os::raw::c_int = 1;
    unsafe {
        signal(SIGHUP, on_sighup as usize);
    }
}

pub fn run(app: Arc<App>) -> Result<(), String> {
    let cfg = app.conf();
    let listener = TcpListener::bind((cfg.listen_host.as_str(), cfg.listen_port))
        .map_err(|e| format!("bind {}:{}: {}", cfg.listen_host, cfg.listen_port, e))?;
    listener.set_nonblocking(true).map_err(|e| e.to_string())?;

    let mut admin_listener: Option<TcpListener> = None;
    if cfg.admin_port > 0 {
        let l = TcpListener::bind((cfg.admin_host.as_str(), cfg.admin_port))
            .map_err(|e| format!("bind admin: {}", e))?;
        l.set_nonblocking(true).map_err(|e| e.to_string())?;
        admin_listener = Some(l);
    }
    #[cfg(unix)]
    install_sighup();

    app.running.store(true, Ordering::Relaxed);
    log_info(&format!(
        "listening on {}:{} (admin {}:{})",
        cfg.listen_host, cfg.listen_port, cfg.admin_host, cfg.admin_port
    ));

    if let Some(admin) = admin_listener {
        let admin_app = app.clone();
        thread::spawn(move || loop {
            if !admin_app.running.load(Ordering::Relaxed) {
                break;
            }
            match admin.accept() {
                Ok((stream, addr)) => {
                    let app = admin_app.clone();
                    let ip = addr.ip().to_string();
                    thread::spawn(move || serve_admin(app, stream, ip));
                }
                Err(ref e) if e.kind() == std::io::ErrorKind::WouldBlock => {
                    thread::sleep(Duration::from_millis(20))
                }
                Err(_) => thread::sleep(Duration::from_millis(50)),
            }
        });
    }

    loop {
        if !app.running.load(Ordering::Relaxed) {
            break;
        }
        #[cfg(unix)]
        if RELOAD_REQUESTED.swap(false, Ordering::Relaxed) {
            if let Err(e) = app.reload() {
                log_warn(&format!("reload failed: {}", e));
            }
        }
        match listener.accept() {
            Ok((stream, addr)) => {
                if app.active.load(Ordering::Relaxed) >= app.conf().max_connections {
                    drop(stream);
                    continue;
                }
                app.active.fetch_add(1, Ordering::Relaxed);
                let app2 = app.clone();
                let ip = addr.ip().to_string();
                thread::spawn(move || {
                    serve_connection(app2.clone(), stream, ip);
                    app2.active.fetch_sub(1, Ordering::Relaxed);
                });
            }
            Err(ref e) if e.kind() == std::io::ErrorKind::WouldBlock => {
                thread::sleep(Duration::from_millis(5))
            }
            Err(_) => thread::sleep(Duration::from_millis(20)),
        }
    }
    Ok(())
}

pub fn shutdown(app: &Arc<App>) {
    app.running.store(false, Ordering::Relaxed);
    for _ in 0..50 {
        if app.active.load(Ordering::Relaxed) == 0 {
            break;
        }
        thread::sleep(Duration::from_millis(50));
    }
}

pub fn read_all_stdin() -> Vec<u8> {
    let mut buf = Vec::new();
    let _ = std::io::stdin().read_to_end(&mut buf);
    buf
}
