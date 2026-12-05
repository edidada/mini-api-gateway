//! INI configuration model for the Rust port (same keys as the C gateway).

use std::fs;

use crate::util::{ieq, lower, split, trim};

#[derive(Clone, Debug)]
pub struct Section {
    pub name: String,
    pub arg: String,
    pub kv: Vec<(String, String)>,
}

impl Section {
    pub fn get(&self, key: &str, default: &str) -> String {
        for (k, v) in &self.kv {
            if ieq(k, key) {
                return v.clone();
            }
        }
        default.to_string()
    }

    pub fn get_all(&self, key: &str) -> Vec<String> {
        self.kv
            .iter()
            .filter(|(k, _)| ieq(k, key))
            .map(|(_, v)| v.clone())
            .collect()
    }
}

#[derive(Clone, Debug)]
pub struct Ini {
    pub sections: Vec<Section>,
}

impl Ini {
    pub fn parse(path: &str) -> Result<Ini, String> {
        let text = fs::read_to_string(path).map_err(|e| format!("cannot read {}: {}", path, e))?;
        let mut sections: Vec<Section> = Vec::new();
        for (idx, raw) in text.lines().enumerate() {
            let line = trim(raw);
            if line.is_empty() || line.starts_with('#') || line.starts_with(';') {
                continue;
            }
            if line.starts_with('[') {
                let close = line
                    .find(']')
                    .ok_or_else(|| format!("line {}: unterminated section", idx + 1))?;
                let body = trim(&line[1..close]);
                let mut parts = body.splitn(2, |c: char| c == ' ' || c == '\t');
                let name = parts.next().unwrap_or("").to_string();
                let mut arg = parts.next().unwrap_or("").trim().to_string();
                if arg.len() >= 2
                    && ((arg.starts_with('"') && arg.ends_with('"'))
                        || (arg.starts_with('\'') && arg.ends_with('\'')))
                {
                    arg = arg[1..arg.len() - 1].to_string();
                }
                sections.push(Section {
                    name,
                    arg,
                    kv: Vec::new(),
                });
                continue;
            }
            let eq = line
                .find('=')
                .ok_or_else(|| format!("line {}: expected key = value", idx + 1))?;
            let cur = sections
                .last_mut()
                .ok_or_else(|| format!("line {}: key outside of a section", idx + 1))?;
            cur.kv.push((
                trim(&line[..eq]).to_string(),
                trim(&line[eq + 1..]).to_string(),
            ));
        }
        Ok(Ini { sections })
    }

    pub fn find(&self, name: &str) -> Option<&Section> {
        self.sections.iter().find(|s| ieq(&s.name, name))
    }

    pub fn find_arg(&self, name: &str, arg: &str) -> Option<&Section> {
        self.sections
            .iter()
            .find(|s| ieq(&s.name, name) && s.arg == arg)
    }

    pub fn find_all(&self, name: &str) -> Vec<&Section> {
        self.sections.iter().filter(|s| ieq(&s.name, name)).collect()
    }
}

#[derive(Clone, Debug)]
pub struct UpstreamServer {
    pub host: String,
    pub port: u16,
    pub weight: i64,
}

#[derive(Clone, Debug)]
pub struct Upstream {
    pub name: String,
    pub strategy: String,
    pub servers: Vec<UpstreamServer>,
    pub connect_timeout_ms: u64,
    pub read_timeout_ms: u64,
    pub max_retries: usize,
    pub retry_on: Vec<u16>,
}

#[derive(Clone, Debug)]
pub struct RateSpec {
    pub algo: u8, // 0 token, 1 leaky, 2 sliding
    pub rate: f64,
    pub burst: f64,
}

#[derive(Clone, Debug)]
pub struct FaultSpec {
    pub probability: f64,
    pub status: u16,
}

#[derive(Clone, Debug)]
pub struct BreakerSpec {
    pub failures: u32,
    pub window_ms: i64,
    pub cooldown_ms: i64,
}

#[derive(Clone, Debug)]
pub struct Route {
    pub name: String,
    pub path: String,
    pub prefix: bool,
    pub strip_prefix: String,
    pub rewrite: String,
    pub upstream: String,
    pub auth: String,
    pub api_keys: String,
    pub jwt_secret: String,
    pub jwt_require_exp: bool,
    pub plugins: Vec<String>,
    pub static_root: String,
    pub rate: Option<RateSpec>,
    pub fault: Option<FaultSpec>,
    pub breaker: Option<BreakerSpec>,
    pub ip_allow: Vec<String>,
    pub ip_deny: Vec<String>,
}

#[derive(Clone, Debug)]
pub struct PluginConf {
    pub name: String,
    pub conf: String,
}

#[derive(Clone, Debug)]
pub struct Config {
    pub listen_host: String,
    pub listen_port: u16,
    pub admin_host: String,
    pub admin_port: u16,
    pub max_connections: usize,
    pub read_timeout_ms: u64,
    pub write_timeout_ms: u64,
    pub keepalive_timeout_ms: u64,
    pub max_keepalive_requests: usize,
    pub log_level: String,
    pub log_file: String,
    pub access_log: String,
    pub upstreams: Vec<Upstream>,
    pub routes: Vec<Route>,
    pub plugins: Vec<PluginConf>,
    pub plugin_paths: Vec<String>,
    pub raw: String,
}

pub fn parse_addr(text: &str, default_port: u16) -> Option<(String, u16)> {
    let t = trim(text);
    match t.rfind(':') {
        None => {
            if t.is_empty() {
                None
            } else {
                Some((t.to_string(), default_port))
            }
        }
        Some(pos) => {
            let mut host = t[..pos].to_string();
            if host.starts_with('[') && host.ends_with(']') {
                host = host[1..host.len() - 1].to_string();
            }
            let port: u16 = t[pos + 1..].parse().ok()?;
            if host.is_empty() || port == 0 {
                None
            } else {
                Some((host, port))
            }
        }
    }
}

fn parse_rate(spec: &str) -> Option<RateSpec> {
    let parts = split(spec, ':');
    if parts.len() < 3 {
        return None;
    }
    let algo = match lower(&parts[0]).as_str() {
        "token_bucket" => 0,
        "leaky_bucket" => 1,
        "sliding_window" => 2,
        _ => return None,
    };
    let rate: f64 = parts[1].trim().parse().ok()?;
    let burst: f64 = parts[2].trim().parse().ok()?;
    if rate <= 0.0 || burst <= 0.0 {
        return None;
    }
    Some(RateSpec { algo, rate, burst })
}

fn kv_pairs(spec: &str) -> Vec<(String, String)> {
    split(spec, ',')
        .iter()
        .filter_map(|item| {
            let item = trim(item);
            let eq = item.find('=')?;
            Some((
                lower(trim(&item[..eq])),
                trim(&item[eq + 1..]).to_string(),
            ))
        })
        .collect()
}

fn parse_fault(spec: &str) -> Option<FaultSpec> {
    let mut probability = 0.0;
    let mut status = 503u16;
    for (k, v) in kv_pairs(spec) {
        match k.as_str() {
            "error_probability" => probability = v.parse().unwrap_or(0.0),
            "error_status" => status = v.parse().unwrap_or(503),
            _ => {}
        }
    }
    if probability > 0.0 {
        Some(FaultSpec { probability, status })
    } else {
        None
    }
}

fn parse_breaker(spec: &str) -> Option<BreakerSpec> {
    let mut failures = 0u32;
    let mut window_ms = 10000i64;
    let mut cooldown_ms = 30000i64;
    for (k, v) in kv_pairs(spec) {
        match k.as_str() {
            "failures" | "threshold" => failures = v.parse().unwrap_or(0),
            "window_ms" => window_ms = v.parse().unwrap_or(10000),
            "cooldown_ms" => cooldown_ms = v.parse().unwrap_or(30000),
            _ => {}
        }
    }
    if failures == 0 {
        None
    } else {
        Some(BreakerSpec {
            failures,
            window_ms,
            cooldown_ms,
        })
    }
}

fn parse_str_list(spec: &str) -> Vec<String> {
    split(spec, ',')
        .into_iter()
        .map(|s| trim(&s).to_string())
        .filter(|s| !s.is_empty())
        .collect()
}

impl Config {
    pub fn load(path: &str) -> Result<Config, String> {
        let ini = Ini::parse(path)?;
        let raw = fs::read_to_string(path).unwrap_or_default();
        let server = ini
            .find("server")
            .ok_or_else(|| "config: missing [server] section".to_string())?;
        let (listen_host, listen_port) = parse_addr(&server.get("listen", "127.0.0.1:8080"), 8080)
            .ok_or_else(|| "config: invalid listen address".to_string())?;
        let admin_raw = server.get("admin_listen", "");
        let (admin_host, admin_port) = if admin_raw.is_empty() {
            ("127.0.0.1".to_string(), 0u16)
        } else {
            parse_addr(&admin_raw, 0).ok_or_else(|| "config: invalid admin_listen".to_string())?
        };

        let mut cfg = Config {
            listen_host,
            listen_port,
            admin_host,
            admin_port,
            max_connections: server.get("max_connections", "4096").parse().unwrap_or(4096),
            read_timeout_ms: server.get("read_timeout_ms", "30000").parse().unwrap_or(30000),
            write_timeout_ms: server.get("write_timeout_ms", "30000").parse().unwrap_or(30000),
            keepalive_timeout_ms: server
                .get("keepalive_timeout_ms", "60000")
                .parse()
                .unwrap_or(60000),
            max_keepalive_requests: server
                .get("max_keepalive_requests", "1000")
                .parse()
                .unwrap_or(1000),
            log_level: lower(&server.get("log_level", "info")),
            log_file: server.get("log_file", "stderr"),
            access_log: server.get("access_log", ""),
            upstreams: Vec::new(),
            routes: Vec::new(),
            plugins: Vec::new(),
            plugin_paths: Vec::new(),
            raw,
        };

        for sec in ini.find_all("upstream") {
            if sec.arg.is_empty() {
                return Err("config: [upstream] requires a name".into());
            }
            let mut servers = Vec::new();
            for entry in sec.get_all("server") {
                let mut text = entry.clone();
                let mut weight = 1i64;
                if let Some(pos) = text.find("weight=") {
                    weight = text[pos + 7..].trim().parse().unwrap_or(1);
                    text = trim(&text[..pos]).to_string();
                }
                let (host, port) = parse_addr(&text, 80)
                    .ok_or_else(|| format!("config: invalid upstream server {}", entry))?;
                servers.push(UpstreamServer {
                    host,
                    port,
                    weight: if weight > 0 { weight } else { 1 },
                });
            }
            if servers.is_empty() {
                return Err(format!("config: upstream {} has no server=", sec.arg));
            }
            let retry_on: Vec<u16> = parse_str_list(&sec.get("retry_on", "502,503"))
                .iter()
                .filter_map(|v| v.parse().ok())
                .collect();
            cfg.upstreams.push(Upstream {
                name: sec.arg.clone(),
                strategy: lower(&sec.get("strategy", "round_robin")),
                servers,
                connect_timeout_ms: sec.get("connect_timeout_ms", "1000").parse().unwrap_or(1000),
                read_timeout_ms: sec.get("read_timeout_ms", "5000").parse().unwrap_or(5000),
                max_retries: sec.get("max_retries", "0").parse().unwrap_or(0),
                retry_on,
            });
        }

        let defaults = ini.find("route_defaults");
        let default_auth = defaults.map(|s| s.get("auth", "none")).unwrap_or_else(|| "none".into());
        for sec in ini.find_all("route") {
            if sec.arg.is_empty() {
                return Err("config: [route] requires a name".into());
            }
            let mut path = sec.get("path", "");
            if path.is_empty() {
                return Err(format!("config: route {} needs path=", sec.arg));
            }
            let prefix = path.ends_with('*');
            if prefix {
                path.pop();
            }
            let upstream = sec.get("upstream", "");
            let static_root = sec.get("static_root", "");
            if upstream.is_empty() && static_root.is_empty() {
                return Err(format!("config: route {} needs upstream= or static_root=", sec.arg));
            }
            if !upstream.is_empty() && !cfg.upstreams.iter().any(|u| u.name == upstream) {
                return Err(format!(
                    "config: route {} references unknown upstream {}",
                    sec.arg, upstream
                ));
            }
            cfg.routes.push(Route {
                name: sec.arg.clone(),
                path,
                prefix,
                strip_prefix: sec.get("strip_prefix", ""),
                rewrite: sec.get("rewrite", ""),
                upstream,
                auth: lower(&sec.get("auth", &default_auth)),
                api_keys: sec.get("api_keys", ""),
                jwt_secret: sec.get("jwt_secret", ""),
                jwt_require_exp: sec.get("jwt_require_exp", "1") != "0",
                plugins: parse_str_list(&sec.get("plugins", "")),
                static_root,
                rate: parse_rate(&sec.get("rate_limit", "")),
                fault: parse_fault(&sec.get("fault", "")),
                breaker: parse_breaker(&sec.get("breaker", "")),
                ip_allow: parse_str_list(&sec.get("ip_allow", "")),
                ip_deny: parse_str_list(&sec.get("ip_deny", "")),
            });
        }

        if let Some(sec) = ini.find("plugins") {
            cfg.plugin_paths = sec.get_all("load");
        }
        for sec in ini.find_all("plugin") {
            let mut conf = String::new();
            for (k, v) in &sec.kv {
                conf.push_str(k);
                conf.push('=');
                conf.push_str(v);
                conf.push('\n');
            }
            cfg.plugins.push(PluginConf {
                name: sec.arg.clone(),
                conf,
            });
        }
        Ok(cfg)
    }

    pub fn upstream(&self, name: &str) -> Option<&Upstream> {
        self.upstreams.iter().find(|u| u.name == name)
    }

    pub fn match_route(&self, path: &str) -> Option<&Route> {
        let mut best: Option<&Route> = None;
        for r in &self.routes {
            if r.prefix {
                if path.starts_with(&r.path) {
                    if best.map(|b| r.path.len() > b.path.len()).unwrap_or(true) {
                        best = Some(r);
                    }
                }
            } else if path == r.path {
                return Some(r);
            }
        }
        best
    }
}
