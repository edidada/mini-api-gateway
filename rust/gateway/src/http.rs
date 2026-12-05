//! HTTP/1.1 parsing and serialisation.

use std::io::{ErrorKind, Read, Write};
use std::net::TcpStream;

use crate::util::{ieq, json_escape, lower, random_hex, split, trim};

#[derive(Clone, Debug)]
pub struct Header {
    pub name: String,
    pub value: String,
}

#[derive(Clone, Debug, Default)]
pub struct Request {
    pub method: String,
    pub target: String,
    pub path: String,
    pub query: String,
    pub version: String,
    pub headers: Vec<Header>,
    pub body: Vec<u8>,
    pub client_ip: String,
    pub request_id: String,
    pub jwt_subject: String,
    pub keep_alive: bool,
}

impl Request {
    pub fn header(&self, name: &str) -> Option<&str> {
        self.headers
            .iter()
            .find(|h| ieq(&h.name, name))
            .map(|h| h.value.as_str())
    }

    pub fn set_header(&mut self, name: &str, value: &str) {
        if let Some(h) = self.headers.iter_mut().find(|h| ieq(&h.name, name)) {
            h.value = value.to_string();
            return;
        }
        self.headers.push(Header {
            name: name.to_string(),
            value: value.to_string(),
        });
    }

    pub fn remove_header(&mut self, name: &str) {
        self.headers.retain(|h| !ieq(&h.name, name));
    }
}

#[derive(Clone, Debug)]
pub struct Response {
    pub status: u16,
    pub headers: Vec<Header>,
    pub body: Vec<u8>,
    pub head_only: bool,
    pub close_after: bool,
}

impl Default for Response {
    fn default() -> Self {
        Response {
            status: 200,
            headers: Vec::new(),
            body: Vec::new(),
            head_only: false,
            close_after: false,
        }
    }
}

impl Response {
    pub fn new() -> Response {
        Response::default()
    }

    pub fn header(&self, name: &str) -> Option<&str> {
        self.headers
            .iter()
            .find(|h| ieq(&h.name, name))
            .map(|h| h.value.as_str())
    }

    pub fn set_header(&mut self, name: &str, value: &str) {
        if let Some(h) = self.headers.iter_mut().find(|h| ieq(&h.name, name)) {
            h.value = value.to_string();
            return;
        }
        self.headers.push(Header {
            name: name.to_string(),
            value: value.to_string(),
        });
    }

    pub fn remove_header(&mut self, name: &str) {
        self.headers.retain(|h| !ieq(&h.name, name));
    }

    pub fn set_text(&mut self, status: u16, text: &str, content_type: &str) {
        self.status = status;
        self.body = text.as_bytes().to_vec();
        self.set_header("Content-Type", content_type);
    }

    pub fn set_json(&mut self, status: u16, json: &str) {
        self.set_text(status, json, "application/json");
    }
}

pub fn status_text(status: u16) -> &'static str {
    match status {
        200 => "OK",
        201 => "Created",
        204 => "No Content",
        301 => "Moved Permanently",
        302 => "Found",
        304 => "Not Modified",
        400 => "Bad Request",
        401 => "Unauthorized",
        403 => "Forbidden",
        404 => "Not Found",
        405 => "Method Not Allowed",
        408 => "Request Timeout",
        413 => "Payload Too Large",
        429 => "Too Many Requests",
        500 => "Internal Server Error",
        502 => "Bad Gateway",
        503 => "Service Unavailable",
        504 => "Gateway Timeout",
        _ => "OK",
    }
}

pub struct Conn {
    pub stream: TcpStream,
    pub buf: Vec<u8>,
}

impl Conn {
    pub fn new(stream: TcpStream) -> Conn {
        Conn {
            stream,
            buf: Vec::new(),
        }
    }

    /// Read more bytes. Ok(0) means the peer closed the connection.
    pub fn fill(&mut self) -> std::io::Result<usize> {
        let mut tmp = [0u8; 8192];
        match self.stream.read(&mut tmp) {
            Ok(0) => Ok(0),
            Ok(n) => {
                self.buf.extend_from_slice(&tmp[..n]);
                Ok(n)
            }
            Err(e) if e.kind() == ErrorKind::WouldBlock || e.kind() == ErrorKind::TimedOut => {
                Err(std::io::Error::new(ErrorKind::TimedOut, "timeout"))
            }
            Err(e) => Err(e),
        }
    }

    pub fn ensure(&mut self, need: usize) -> Result<(), String> {
        while self.buf.len() < need {
            match self.fill() {
                Ok(0) => return Err("connection closed".into()),
                Ok(_) => {}
                Err(e) if e.kind() == ErrorKind::TimedOut => return Err("read timeout".into()),
                Err(e) => return Err(format!("read error: {}", e)),
            }
        }
        Ok(())
    }

    pub fn consume(&mut self, n: usize) {
        self.buf.drain(..n);
    }
}

fn find_sub(haystack: &[u8], needle: &[u8]) -> Option<usize> {
    if needle.is_empty() || haystack.len() < needle.len() {
        return None;
    }
    haystack
        .windows(needle.len())
        .position(|window| window == needle)
}

fn decode_chunked(conn: &mut Conn, out: &mut Vec<u8>) -> Result<(), String> {
    loop {
        let pos = loop {
            if let Some(p) = find_sub(&conn.buf, b"\r\n") {
                break p;
            }
            match conn.fill() {
                Ok(0) => return Err("chunked body truncated".into()),
                Ok(_) => {}
                Err(_) => return Err("chunked read timeout".into()),
            }
        };
        let line = String::from_utf8_lossy(&conn.buf[..pos]).to_string();
        conn.consume(pos + 2);
        let size_text = line.split(';').next().unwrap_or("0").trim().to_string();
        let size = usize::from_str_radix(&size_text, 16).map_err(|_| "bad chunk size".to_string())?;
        if size == 0 {
            loop {
                let p = loop {
                    if let Some(p) = find_sub(&conn.buf, b"\r\n") {
                        break p;
                    }
                    match conn.fill() {
                        Ok(0) => return Err("chunked trailer truncated".into()),
                        Ok(_) => {}
                        Err(_) => return Err("chunked trailer timeout".into()),
                    }
                };
                let empty = p == 0;
                conn.consume(p + 2);
                if empty {
                    return Ok(());
                }
            }
        }
        conn.ensure(size + 2)?;
        out.extend_from_slice(&conn.buf[..size]);
        conn.consume(size + 2);
    }
}

pub fn read_request(conn: &mut Conn) -> Result<Request, String> {
    let end = loop {
        if let Some(p) = find_sub(&conn.buf, b"\r\n\r\n") {
            break p;
        }
        if conn.buf.len() > 65536 {
            return Err("request header too large".into());
        }
        match conn.fill() {
            Ok(0) => return Err("connection closed".into()),
            Ok(_) => {}
            Err(e) if e.kind() == ErrorKind::TimedOut => return Err("read timeout".into()),
            Err(e) => return Err(format!("read error: {}", e)),
        }
    };
    let head = String::from_utf8_lossy(&conn.buf[..end]).to_string();
    conn.consume(end + 4);

    let mut req = Request {
        keep_alive: true,
        ..Default::default()
    };
    let mut lines = head.split("\r\n");
    let start = lines.next().ok_or_else(|| "empty request".to_string())?;
    let parts: Vec<&str> = start.split(' ').collect();
    if parts.len() < 3 {
        return Err("malformed request line".into());
    }
    req.method = parts[0].to_string();
    req.target = parts[1].to_string();
    req.version = parts[2].to_string();
    match req.target.find('?') {
        Some(p) => {
            req.path = req.target[..p].to_string();
            req.query = req.target[p + 1..].to_string();
        }
        None => req.path = req.target.clone(),
    }
    for line in lines {
        if line.is_empty() {
            continue;
        }
        if let Some(colon) = line.find(':') {
            req.headers.push(Header {
                name: trim(&line[..colon]).to_string(),
                value: trim(&line[colon + 1..]).to_string(),
            });
        }
    }

    let http11 = req.version == "HTTP/1.1";
    req.keep_alive = http11;
    if let Some(conn_hdr) = req.header("Connection") {
        if ieq(conn_hdr, "close") {
            req.keep_alive = false;
        } else if ieq(conn_hdr, "keep-alive") {
            req.keep_alive = true;
        }
    }

    let chunked = req
        .header("Transfer-Encoding")
        .map(|v| lower(v).contains("chunked"))
        .unwrap_or(false);
    if chunked {
        let mut body = Vec::new();
        decode_chunked(conn, &mut body)?;
        req.body = body;
    } else if let Some(cl) = req.header("Content-Length") {
        let len: usize = cl.trim().parse().map_err(|_| "bad content-length".to_string())?;
        if len > 64 * 1024 * 1024 {
            return Err("request body too large".into());
        }
        conn.ensure(len)?;
        req.body = conn.buf[..len].to_vec();
        conn.consume(len);
    }

    match req.header("X-Request-Id") {
        Some(id) if !id.is_empty() => req.request_id = id.to_string(),
        _ => {
            let id = random_hex(8);
            req.set_header("X-Request-Id", &id);
            req.request_id = id;
        }
    }
    Ok(req)
}

pub fn serialize_response(req: &Request, resp: &mut Response, keep_alive: bool) -> Vec<u8> {
    resp.remove_header("Content-Length");
    resp.remove_header("Transfer-Encoding");
    resp.remove_header("Connection");
    if resp.header("Server").is_none() {
        resp.set_header("Server", "minigw-rust");
    }
    if !resp.body.is_empty() && resp.header("Content-Type").is_none() {
        resp.set_header("Content-Type", "text/plain; charset=utf-8");
    }
    let len = resp.body.len();
    resp.set_header("Content-Length", &len.to_string());
    resp.set_header("Connection", if keep_alive { "keep-alive" } else { "close" });

    let mut out = Vec::with_capacity(len + 256);
    out.extend_from_slice(
        format!("HTTP/1.1 {} {}\r\n", resp.status, status_text(resp.status)).as_bytes(),
    );
    for h in &resp.headers {
        out.extend_from_slice(format!("{}: {}\r\n", h.name, h.value).as_bytes());
    }
    out.extend_from_slice(b"\r\n");
    if !resp.head_only && req.method != "HEAD" {
        out.extend_from_slice(&resp.body);
    }
    out
}

pub fn write_response(
    conn: &mut Conn,
    req: &Request,
    resp: &mut Response,
    keep_alive: bool,
) -> std::io::Result<()> {
    let data = serialize_response(req, resp, keep_alive);
    conn.stream.write_all(&data)
}

pub fn json_string(s: &str) -> String {
    format!("\"{}\"", json_escape(s))
}

pub fn server_error(err: &str) -> Response {
    let mut r = Response::new();
    r.set_text(502, &format!("bad gateway: {}\n", err), "text/plain; charset=utf-8");
    r
}

pub fn header_pairs(headers: &[Header]) -> Vec<(String, String)> {
    headers
        .iter()
        .map(|h| (h.name.clone(), h.value.clone()))
        .collect()
}

pub fn split_target(target: &str) -> (String, String) {
    match target.find('?') {
        Some(p) => (target[..p].to_string(), target[p + 1..].to_string()),
        None => (target.to_string(), String::new()),
    }
}

pub fn parse_header_block(text: &str) -> (u16, Vec<Header>) {
    let mut lines = text.split("\r\n");
    let status_line = lines.next().unwrap_or("");
    let parts: Vec<&str> = status_line.split(' ').collect();
    let status = parts
        .get(1)
        .and_then(|s| s.parse::<u16>().ok())
        .unwrap_or(502);
    let mut headers = Vec::new();
    for line in lines {
        if line.is_empty() {
            continue;
        }
        if let Some(colon) = line.find(':') {
            headers.push(Header {
                name: trim(&line[..colon]).to_string(),
                value: trim(&line[colon + 1..]).to_string(),
            });
        }
    }
    (status, headers)
}

pub fn header_list(csv: &str) -> Vec<String> {
    split(csv, ',')
        .into_iter()
        .map(|s| trim(&s).to_string())
        .filter(|s| !s.is_empty())
        .collect()
}
