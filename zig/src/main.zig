//! mini-api-gateway, Zig port.
//!
//! Same configuration format, endpoints and plugin ABI as the C/C++/Rust
//! implementations. Thread per connection, no third party dependencies.

const std = @import("std");
const config = @import("config.zig");
const http = @import("http.zig");
const crypto = @import("crypto.zig");
const util = @import("util.zig");

const Alloc = std.mem.Allocator;

// ------------------------------------------------------------- plugin ABI

const GwxResp = extern struct {
    ctx: ?*anyopaque,
    set_header: ?*const fn (?*anyopaque, [*:0]const u8, [*:0]const u8) callconv(.C) void,
    remove_header: ?*const fn (?*anyopaque, [*:0]const u8) callconv(.C) void,
    get_header: ?*const fn (?*anyopaque, [*:0]const u8) callconv(.C) ?[*:0]const u8,
    reply: ?*const fn (?*anyopaque, c_int, [*:0]const u8, [*:0]const u8, usize) callconv(.C) c_int,
};

const GwxPlugin = extern struct {
    abi_version: u32,
    name: [*:0]const u8,
    init: ?*const fn (?*?*anyopaque, [*:0]const u8, [*]u8, usize) callconv(.C) c_int,
    shutdown: ?*const fn (?*anyopaque) callconv(.C) void,
    on_request: ?*const fn (?*anyopaque, [*:0]const u8, [*:0]const u8, [*:0]const u8, *const GwxResp) callconv(.C) c_int,
    on_response: ?*const fn (?*anyopaque, *const GwxResp) callconv(.C) c_int,
};

const LoadedPlugin = struct {
    lib: std.DynLib,
    desc: *const GwxPlugin,
    user: ?*anyopaque = null,
    name: []const u8,
};

// ------------------------------------------------------------- shared state

const LbState = struct {
    counter: u64 = 0,
    current: []i64,
};

const RlState = struct {
    tokens: f64 = 0,
    leaky: f64 = 0,
    last_ms: i64 = 0,
    window: std.ArrayList(i64),
};

const BrState = struct {
    failures: u32 = 0,
    window_start: i64 = 0,
    open_until: i64 = 0,
};

const Gateway = struct {
    alloc: Alloc,
    conf: std.atomic.Value(*const config.Config),
    conf_path: []const u8,
    plugins: []LoadedPlugin,
    metrics: std.StringHashMap(u64),
    metrics_mu: std.Thread.Mutex = .{},
    rl: std.StringHashMap(*RlState),
    rl_mu: std.Thread.Mutex = .{},
    br: std.StringHashMap(*BrState),
    br_mu: std.Thread.Mutex = .{},
    lb: std.StringHashMap(*LbState),
    lb_mu: std.Thread.Mutex = .{},
    active: std.atomic.Value(usize),
    start_ms: i64,

    fn init(alloc: Alloc, cfg: *const config.Config, path: []const u8) !Gateway {
        var gw = Gateway{
            .alloc = alloc,
            .conf = std.atomic.Value(*const config.Config).init(cfg),
            .conf_path = path,
            .plugins = &.{},
            .metrics = std.StringHashMap(u64).init(alloc),
            .rl = std.StringHashMap(*RlState).init(alloc),
            .br = std.StringHashMap(*BrState).init(alloc),
            .lb = std.StringHashMap(*LbState).init(alloc),
            .active = std.atomic.Value(usize).init(0),
            .start_ms = util.nowMs(),
        };
        var list = std.ArrayList(LoadedPlugin).init(alloc);
        for (cfg.plugin_paths) |plugin_path| {
            var conf_text: []const u8 = "";
            for (cfg.plugins) |p| {
                if (std.mem.indexOf(u8, plugin_path, p.name) != null) conf_text = p.conf;
            }
            var lib = std.DynLib.open(plugin_path) catch |err| {
                std.debug.print("cannot load plugin {s}: {s}\n", .{ plugin_path, @errorName(err) });
                return err;
            };
            const entry = lib.lookup(*const fn () callconv(.C) *const GwxPlugin, "gwx_plugin_entry") orelse {
                std.debug.print("plugin {s} has no gwx_plugin_entry\n", .{plugin_path});
                return error.BadPlugin;
            };
            const desc = entry();
            if (desc.abi_version != 1) {
                std.debug.print(
                    "plugin {s}: abi_version {d} (expected 1), entry {*}\n",
                    .{ plugin_path, desc.abi_version, entry },
                );
                return error.BadPlugin;
            }
            var user: ?*anyopaque = null;
            if (desc.init) |init_fn| {
                const conf_z = try alloc.dupeZ(u8, conf_text);
                var err_buf = [_]u8{0} ** 256;
                if (init_fn(&user, conf_z.ptr, &err_buf, err_buf.len) != 0) {
                    std.debug.print("plugin init failed: {s}\n", .{std.mem.sliceTo(&err_buf, 0)});
                    return error.BadPlugin;
                }
            }
            try list.append(.{
                .lib = lib,
                .desc = desc,
                .user = user,
                .name = std.mem.span(desc.name),
            });
            std.debug.print("loaded plugin {s} from {s}\n", .{ std.mem.span(desc.name), plugin_path });
        }
        gw.plugins = try list.toOwnedSlice();
        return gw;
    }

    fn snapshot(self: *Gateway) *const config.Config {
        return self.conf.load(.acquire);
    }

    fn reload(self: *Gateway) !void {
        const fresh = try config.load(self.alloc, self.conf_path);
        const copy = try self.alloc.create(config.Config);
        copy.* = fresh;
        self.conf.store(copy, .release);
        std.debug.print("configuration reloaded from {s}\n", .{self.conf_path});
    }
};

// --------------------------------------------------------------- vtable

fn vtSetHeader(ctx: ?*anyopaque, name: [*:0]const u8, value: [*:0]const u8) callconv(.C) void {
    const resp: *http.Response = @ptrCast(@alignCast(ctx.?));
    resp.setHeader(std.mem.span(name), std.mem.span(value)) catch {};
}

fn vtRemoveHeader(ctx: ?*anyopaque, name: [*:0]const u8) callconv(.C) void {
    const resp: *http.Response = @ptrCast(@alignCast(ctx.?));
    resp.removeHeader(std.mem.span(name));
}

fn vtGetHeader(ctx: ?*anyopaque, name: [*:0]const u8) callconv(.C) ?[*:0]const u8 {
    const resp: *http.Response = @ptrCast(@alignCast(ctx.?));
    const found = resp.header(std.mem.span(name)) orelse return null;
    return @ptrCast(found.ptr);
}

fn vtReply(ctx: ?*anyopaque, status: c_int, content_type: [*:0]const u8, body: [*:0]const u8, len: usize) callconv(.C) c_int {
    const resp: *http.Response = @ptrCast(@alignCast(ctx.?));
    resp.status = @intCast(status);
    const text = std.mem.span(body);
    resp.body = text[0..@min(len, text.len)];
    resp.setHeader("Content-Type", std.mem.span(content_type)) catch {};
    return 0;
}

fn makeVtable(resp: *http.Response) GwxResp {
    return .{
        .ctx = @ptrCast(resp),
        .set_header = &vtSetHeader,
        .remove_header = &vtRemoveHeader,
        .get_header = &vtGetHeader,
        .reply = &vtReply,
    };
}

// --------------------------------------------------------------- helpers

fn eql(a: []const u8, b: []const u8) bool {
    return std.mem.eql(u8, a, b);
}

fn logWarn(comptime fmt: []const u8, args: anytype) void {
    std.debug.print(fmt ++ "\n", args);
}

fn cidrMatch(cidr: []const u8, ip: []const u8) bool {
    var net_text = cidr;
    var bits: u32 = 32;
    if (std.mem.indexOfScalar(u8, cidr, '/')) |p| {
        net_text = cidr[0..p];
        bits = std.fmt.parseInt(u32, cidr[p + 1 ..], 10) catch 32;
    }
    const toU32 = struct {
        fn parse(text: []const u8) ?u32 {
            var parts = std.mem.splitScalar(u8, text, '.');
            var v: u32 = 0;
            var count: usize = 0;
            while (parts.next()) |part| {
                const octet = std.fmt.parseInt(u32, part, 10) catch return null;
                v = (v << 8) | octet;
                count += 1;
            }
            if (count != 4) return null;
            return v;
        }
    }.parse;
    const net = toU32(net_text) orelse return false;
    const addr = toU32(ip) orelse return false;
    const mask: u32 = if (bits == 0) 0 else @as(u32, 0xffffffff) << @intCast(32 - @min(bits, 32));
    return (net & mask) == (addr & mask);
}

fn jsonField(alloc: Alloc, json: []const u8, key: []const u8, numeric: bool) ![]const u8 {
    const needle = try std.fmt.allocPrint(alloc, "\"{s}\"", .{key});
    const pos = std.mem.indexOf(u8, json, needle) orelse return "";
    const rest = json[pos + needle.len ..];
    const colon = std.mem.indexOfScalar(u8, rest, ':') orelse return "";
    const value = util.trim(rest[colon + 1 ..]);
    if (numeric) {
        var end: usize = 0;
        while (end < value.len and (std.ascii.isDigit(value[end]) or value[end] == '-')) end += 1;
        return value[0..end];
    }
    if (value.len >= 2 and value[0] == '"') {
        if (std.mem.indexOfScalar(u8, value[1..], '"')) |close| return value[1 .. 1 + close];
    }
    return "";
}

fn jwtVerify(alloc: Alloc, token: []const u8, secret: []const u8, require_exp: bool) ![]const u8 {
    var parts = std.mem.splitScalar(u8, token, '.');
    const h64 = parts.next() orelse return error.BadToken;
    const p64 = parts.next() orelse return error.BadToken;
    const s64 = parts.next() orelse return error.BadToken;
    const header = try crypto.base64Decode(alloc, h64);
    const payload = try crypto.base64Decode(alloc, p64);
    const signature = try crypto.base64Decode(alloc, s64);
    const alg = try jsonField(alloc, header, "alg", false);
    if (!std.ascii.eqlIgnoreCase(alg, "HS256")) return error.UnsupportedAlg;
    const signing = try std.fmt.allocPrint(alloc, "{s}.{s}", .{ h64, p64 });
    var expected: [32]u8 = undefined;
    crypto.hmacSha256(secret, signing, &expected);
    if (!crypto.ctEq(&expected, signature)) return error.BadSignature;
    const exp = try jsonField(alloc, payload, "exp", true);
    if (exp.len == 0) {
        if (require_exp) return error.ExpRequired;
    } else {
        const value = std.fmt.parseInt(i64, exp, 10) catch 0;
        if (value * 1000 < util.nowMs()) return error.Expired;
    }
    return jsonField(alloc, payload, "sub", false);
}

// --------------------------------------------------------------- proxy

const UpstreamReply = struct {
    status: u16,
    headers: []http.Header,
    body: []const u8,
};

fn pickServer(gw: *Gateway, up: *const config.Upstream) usize {
    const count = up.servers.len;
    if (count <= 1) return 0;
    gw.lb_mu.lock();
    defer gw.lb_mu.unlock();
    const gop = gw.lb.getOrPut(up.name) catch return 0;
    if (!gop.found_existing) {
        const st = gw.alloc.create(LbState) catch return 0;
        st.* = .{ .current = gw.alloc.alloc(i64, count) catch &[_]i64{} };
        for (st.current) |*c| c.* = 0;
        gop.value_ptr.* = st;
    }
    const st = gop.value_ptr.*;
    if (st.current.len != count) {
        st.current = gw.alloc.alloc(i64, count) catch return 0;
        for (st.current) |*c| c.* = 0;
    }
    if (eql(up.strategy, "weighted_round_robin") or eql(up.strategy, "weighted")) {
        var total: i64 = 0;
        var best: usize = 0;
        for (up.servers, 0..) |srv, i| {
            st.current[i] += srv.weight;
            total += srv.weight;
            if (st.current[i] > st.current[best]) best = i;
        }
        st.current[best] -= total;
        return best;
    }
    if (eql(up.strategy, "random")) {
        return @intCast(util.randomU64() % count);
    }
    st.counter +%= 1;
    return @intCast(st.counter % count);
}

fn rewriteTarget(alloc: Alloc, route: *const config.Route, req: *const http.Request) ![]const u8 {
    var path = req.path;
    if (route.strip_prefix.len > 0 and std.mem.startsWith(u8, path, route.strip_prefix)) {
        path = path[route.strip_prefix.len..];
        if (path.len == 0) path = "/";
    }
    if (route.rewrite.len > 0) path = route.rewrite;
    if (req.query.len > 0) return std.fmt.allocPrint(alloc, "{s}?{s}", .{ path, req.query });
    return path;
}

fn readUpstream(alloc: Alloc, conn: *http.Conn) !UpstreamReply {
    var head_end: usize = 0;
    while (true) {
        if (std.mem.indexOf(u8, conn.buf.items, "\r\n\r\n")) |p| {
            head_end = p;
            break;
        }
        if (conn.buf.items.len > 65536) return error.HeaderTooLarge;
        if (try conn.fill() == 0) return error.ConnectionClosed;
    }
    const head = try alloc.dupe(u8, conn.buf.items[0..head_end]);
    conn.consume(head_end + 4);
    var parsed = try http.parseStatusAndHeaders(alloc, head);

    var chunked = false;
    var content_length: ?usize = null;
    for (parsed.headers.items) |h| {
        if (std.ascii.eqlIgnoreCase(h.name, "Transfer-Encoding") and
            std.ascii.indexOfIgnoreCase(h.value, "chunked") != null)
        {
            chunked = true;
        }
        if (std.ascii.eqlIgnoreCase(h.name, "Content-Length")) {
            content_length = std.fmt.parseInt(usize, util.trim(h.value), 10) catch null;
        }
    }

    var body = std.ArrayList(u8).init(alloc);
    if (chunked) {
        while (true) {
            var pos: usize = 0;
            while (true) {
                if (std.mem.indexOf(u8, conn.buf.items, "\r\n")) |p| {
                    pos = p;
                    break;
                }
                if (try conn.fill() == 0) return error.ConnectionClosed;
            }
            const line = try alloc.dupe(u8, conn.buf.items[0..pos]);
            conn.consume(pos + 2);
            var size_text = line;
            if (std.mem.indexOfScalar(u8, line, ';')) |semi| size_text = line[0..semi];
            const size = std.fmt.parseInt(usize, util.trim(size_text), 16) catch 0;
            if (size == 0) break;
            try conn.ensure(size + 2);
            try body.appendSlice(conn.buf.items[0..size]);
            conn.consume(size + 2);
        }
    } else if (content_length) |len| {
        try conn.ensure(len);
        try body.appendSlice(conn.buf.items[0..len]);
        conn.consume(len);
    } else {
        while (true) {
            if (try conn.fill() == 0) break;
        }
        try body.appendSlice(conn.buf.items);
    }
    return UpstreamReply{
        .status = parsed.status,
        .headers = try parsed.headers.toOwnedSlice(),
        .body = try body.toOwnedSlice(),
    };
}

fn proxyRequest(gw: *Gateway, up: *const config.Upstream, route: *const config.Route, req: *http.Request, alloc: Alloc) !UpstreamReply {
    var last: anyerror = error.NoUpstream;
    const attempts = up.max_retries + 1;
    var attempt: u32 = 0;
    while (attempt < attempts) : (attempt += 1) {
        const idx = pickServer(gw, up);
        const srv = up.servers[idx];
        const stream = std.net.tcpConnectToHost(alloc, srv.host, srv.port) catch |err| {
            last = err;
            continue;
        };
        defer stream.close();

        const target = try rewriteTarget(alloc, route, req);
        var out = std.ArrayList(u8).init(alloc);
        try out.writer().print("{s} {s} HTTP/1.1\r\n", .{ req.method, target });
        var has_host = false;
        for (req.headers.items) |h| {
            if (std.ascii.eqlIgnoreCase(h.name, "Connection") or
                std.ascii.eqlIgnoreCase(h.name, "Keep-Alive") or
                std.ascii.eqlIgnoreCase(h.name, "Transfer-Encoding") or
                std.ascii.eqlIgnoreCase(h.name, "Content-Length")) continue;
            if (std.ascii.eqlIgnoreCase(h.name, "Host")) {
                has_host = true;
                try out.writer().print("Host: {s}:{d}\r\n", .{ srv.host, srv.port });
                continue;
            }
            try out.writer().print("{s}: {s}\r\n", .{ h.name, h.value });
        }
        if (!has_host) try out.writer().print("Host: {s}:{d}\r\n", .{ srv.host, srv.port });
        try out.writer().print("X-Forwarded-For: {s}\r\n", .{req.client_ip});
        try out.appendSlice("Connection: close\r\n");
        if (req.body.len > 0) try out.writer().print("Content-Length: {d}\r\n", .{req.body.len});
        try out.appendSlice("\r\n");
        try out.appendSlice(req.body);
        stream.writeAll(out.items) catch |err| {
            last = err;
            continue;
        };
        var up_conn = http.Conn.init(alloc, stream);
        defer up_conn.deinit();
        const reply = readUpstream(alloc, &up_conn) catch |err| {
            last = err;
            continue;
        };
        var should_retry = false;
        if (attempt + 1 < attempts) {
            for (up.retry_on) |code| {
                if (code == reply.status) should_retry = true;
            }
        }
        if (should_retry) {
            last = error.RetryStatus;
            continue;
        }
        return reply;
    }
    return error.UpstreamFailed;
}

// -------------------------------------------------------------- static

fn contentType(path: []const u8) []const u8 {
    const dot = std.mem.lastIndexOfScalar(u8, path, '.') orelse return "application/octet-stream";
    const ext = path[dot + 1 ..];
    if (std.ascii.eqlIgnoreCase(ext, "html") or std.ascii.eqlIgnoreCase(ext, "htm")) return "text/html; charset=utf-8";
    if (std.ascii.eqlIgnoreCase(ext, "css")) return "text/css; charset=utf-8";
    if (std.ascii.eqlIgnoreCase(ext, "js")) return "application/javascript";
    if (std.ascii.eqlIgnoreCase(ext, "json")) return "application/json";
    if (std.ascii.eqlIgnoreCase(ext, "png")) return "image/png";
    if (std.ascii.eqlIgnoreCase(ext, "jpg") or std.ascii.eqlIgnoreCase(ext, "jpeg")) return "image/jpeg";
    if (std.ascii.eqlIgnoreCase(ext, "svg")) return "image/svg+xml";
    if (std.ascii.eqlIgnoreCase(ext, "ico")) return "image/x-icon";
    if (std.ascii.eqlIgnoreCase(ext, "txt") or std.ascii.eqlIgnoreCase(ext, "md")) return "text/plain; charset=utf-8";
    return "application/octet-stream";
}

fn serveStatic(alloc: Alloc, route: *const config.Route, req: *const http.Request, resp: *http.Response) !void {
    var path = req.path;
    if (route.strip_prefix.len > 0 and std.mem.startsWith(u8, path, route.strip_prefix)) {
        path = path[route.strip_prefix.len..];
    }
    if (path.len == 0 or eql(path, "/")) path = "/index.html";
    var it = std.mem.splitScalar(u8, path, '/');
    while (it.next()) |seg| {
        if (eql(seg, "..")) {
            resp.setText(403, "forbidden\n", "text/plain; charset=utf-8");
            return;
        }
    }
    const full = try std.fmt.allocPrint(alloc, "{s}{s}", .{ route.static_root, path });
    const file = std.fs.cwd().openFile(full, .{}) catch {
        resp.setText(404, "not found\n", "text/plain; charset=utf-8");
        return;
    };
    defer file.close();
    const data = try file.readToEndAlloc(alloc, 16 * 1024 * 1024);
    resp.status = 200;
    resp.body = data;
    try resp.setHeader("Content-Type", contentType(full));
}

// ------------------------------------------------------------- metrics

fn metricInc(gw: *Gateway, alloc: Alloc, key: []const u8) void {
    gw.metrics_mu.lock();
    defer gw.metrics_mu.unlock();
    if (gw.metrics.getPtr(key)) |v| {
        v.* += 1;
        return;
    }
    const owned = alloc.dupe(u8, key) catch return;
    gw.metrics.put(owned, 1) catch {};
}

fn renderMetrics(gw: *Gateway, alloc: Alloc) ![]u8 {
    var out = std.ArrayList(u8).init(alloc);
    try out.appendSlice("# HELP minigw_requests_total Total requests per route and status.\n");
    try out.appendSlice("# TYPE minigw_requests_total counter\n");
    gw.metrics_mu.lock();
    var it = gw.metrics.iterator();
    while (it.next()) |entry| {
        const key = entry.key_ptr.*;
        var parts = std.mem.splitScalar(u8, key, '|');
        const kind = parts.next() orelse continue;
        const route = parts.next() orelse continue;
        const status = parts.next() orelse continue;
        if (std.mem.eql(u8, kind, "requests")) {
            out.writer().print("minigw_requests_total{{route=\"{s}\",status=\"{s}\"}} {d}\n", .{ route, status, entry.value_ptr.* }) catch {};
        }
    }
    gw.metrics_mu.unlock();
    const uptime = @divTrunc(util.nowMs() - gw.start_ms, 1000);
    try out.appendSlice("# HELP minigw_uptime_seconds Process uptime.\n");
    try out.appendSlice("# TYPE minigw_uptime_seconds gauge\n");
    try out.writer().print("minigw_uptime_seconds {d}\n", .{uptime});
    return out.toOwnedSlice();
}

// ------------------------------------------------------------- handlers

fn handleRequest(gw: *Gateway, cfg: *const config.Config, alloc: Alloc, req: *http.Request, resp: *http.Response, peer: []const u8) !void {
    const route = config.matchRoute(cfg, req.path) orelse {
        const text = try std.fmt.allocPrint(alloc, "no route for {s}\n", .{req.path});
        resp.setText(404, text, "text/plain; charset=utf-8");
        return;
    };
    try resp.setHeader("X-Request-Id", req.request_id);

    var allowed = true;
    if (route.ip_allow.len > 0 or route.ip_deny.len > 0) {
        var match = route.ip_allow.len == 0;
        for (route.ip_allow) |cidr| {
            if (cidrMatch(cidr, peer)) match = true;
        }
        for (route.ip_deny) |cidr| {
            if (cidrMatch(cidr, peer)) match = false;
        }
        if (!match) {
            resp.setText(403, "forbidden\n", "text/plain; charset=utf-8");
            allowed = false;
        }
    }

    if (allowed and util.ieq(route.auth, "api_key")) {
        const provided = req.header("X-API-Key") orelse "";
        var ok = false;
        var keys = std.mem.splitScalar(u8, route.api_keys, ',');
        while (keys.next()) |key| {
            if (crypto.ctEq(util.trim(key), provided)) ok = true;
        }
        if (!ok) {
            resp.setText(401, "invalid api key\n", "text/plain; charset=utf-8");
            allowed = false;
        }
    }

    if (allowed and util.ieq(route.auth, "jwt")) {
        const auth = req.header("Authorization") orelse "";
        if (!std.mem.startsWith(u8, auth, "Bearer ")) {
            resp.setText(401, "unauthorized: missing bearer token\n", "text/plain; charset=utf-8");
            allowed = false;
        } else {
            const subject = jwtVerify(alloc, auth[7..], route.jwt_secret, route.jwt_require_exp) catch {
                resp.setText(401, "unauthorized: invalid token\n", "text/plain; charset=utf-8");
                allowed = false;
                return finish(gw, alloc, route, req, resp, allowed);
            };
            if (subject.len > 0) {
                req.jwt_subject = subject;
                try req.setHeader("X-JWT-Subject", subject);
            }
        }
    }

    if (allowed) {
        if (route.rate) |spec| {
            const retry = try rateAllow(gw, alloc, route.name, peer, spec);
            if (retry) |after| {
                resp.setText(429, "rate limit exceeded\n", "text/plain; charset=utf-8");
                const value = try std.fmt.allocPrint(alloc, "{d}", .{after});
                try resp.setHeader("Retry-After", value);
                allowed = false;
            }
        }
    }

    if (allowed) {
        if (route.breaker) |spec| {
            if (!breakerAllows(gw, alloc, route.name, spec)) {
                resp.setText(503, "circuit breaker open\n", "text/plain; charset=utf-8");
                allowed = false;
            }
        }
    }

    if (allowed) {
        if (route.fault) |fault| {
            if (util.randFloat() < fault.probability) {
                resp.setText(fault.status, "injected fault\n", "text/plain; charset=utf-8");
                allowed = false;
            }
        }
    }

    if (allowed and route.plugins.len > 0) {
        for (route.plugins) |name| {
            if (findPlugin(gw, name)) |pl| {
                if (pl.desc.on_request) |cb| {
                    const method = try alloc.dupeZ(u8, req.method);
                    const path = try alloc.dupeZ(u8, req.path);
                    const query = try alloc.dupeZ(u8, req.query);
                    var vtable = makeVtable(resp);
                    if (cb(pl.user, method.ptr, path.ptr, query.ptr, &vtable) == 1) {
                        if (resp.status == 200 and resp.body.len == 0) resp.status = 403;
                        allowed = false;
                    }
                }
            }
        }
    }

    if (allowed) {
        if (route.static_root.len > 0) {
            try serveStatic(alloc, route, req, resp);
        } else if (config.findUpstream(cfg, route.upstream)) |up| {
            if (proxyRequest(gw, up, route, req, alloc)) |reply| {
                resp.status = reply.status;
                resp.body = reply.body;
                for (reply.headers) |h| {
                    if (std.ascii.eqlIgnoreCase(h.name, "Connection") or
                        std.ascii.eqlIgnoreCase(h.name, "Keep-Alive") or
                        std.ascii.eqlIgnoreCase(h.name, "Transfer-Encoding") or
                        std.ascii.eqlIgnoreCase(h.name, "Content-Length")) continue;
                    try resp.setHeader(h.name, h.value);
                }
                try resp.setHeader("X-Upstream", up.name);
                breakerRecord(gw, alloc, route.name, reply.status < 500);
            } else |err| {
                const text = try std.fmt.allocPrint(alloc, "bad gateway: {s}\n", .{@errorName(err)});
                resp.setText(502, text, "text/plain; charset=utf-8");
                breakerRecord(gw, alloc, route.name, false);
            }
        } else {
            resp.setText(502, "route has no upstream\n", "text/plain; charset=utf-8");
        }
    }

    return finish(gw, alloc, route, req, resp, allowed);
}

fn finish(gw: *Gateway, alloc: Alloc, route: *const config.Route, req: *http.Request, resp: *http.Response, allowed: bool) !void {
    _ = allowed;
    for (route.plugins) |name| {
        if (findPlugin(gw, name)) |pl| {
            if (pl.desc.on_response) |cb| {
                var vtable = makeVtable(resp);
                _ = cb(pl.user, &vtable);
            }
        }
    }
    const key = try std.fmt.allocPrint(alloc, "requests|{s}|{d}", .{ route.name, resp.status });
    metricInc(gw, gw.alloc, key);
    _ = req;
}

fn findPlugin(gw: *Gateway, name: []const u8) ?*LoadedPlugin {
    for (gw.plugins) |*pl| {
        if (eql(pl.name, name)) return pl;
    }
    return null;
}

fn rateAllow(gw: *Gateway, alloc: Alloc, route: []const u8, peer: []const u8, spec: config.RateSpec) !?u64 {
    // The lookup key lives in the per-request arena, so a copy owned by the
    // gateway allocator has to be stored in the map; otherwise the map keeps a
    // dangling slice once the request is finished.
    const probe = try std.fmt.allocPrint(alloc, "{s}|{s}", .{ route, peer });
    gw.rl_mu.lock();
    defer gw.rl_mu.unlock();
    const state = gw.rl.getPtr(probe) orelse blk: {
        const owned = try gw.alloc.dupe(u8, probe);
        const fresh = try gw.alloc.create(RlState);
        fresh.* = .{ .window = std.ArrayList(i64).init(gw.alloc) };
        try gw.rl.put(owned, fresh);
        break :blk gw.rl.getPtr(owned).?;
    };
    const st = state;
    const now = util.nowMs();
    if (st.last_ms == 0) {
        st.last_ms = now;
        st.tokens = spec.burst;
    }
    const elapsed = @as(f64, @floatFromInt(now - st.last_ms)) / 1000.0;
    st.last_ms = now;
    switch (spec.algo) {
        0 => {
            st.tokens = @min(spec.burst, st.tokens + elapsed * spec.rate);
            if (st.tokens >= 1.0) {
                st.tokens -= 1.0;
                return null;
            }
            return @as(u64, @intFromFloat(@floor((1.0 - st.tokens) / spec.rate) + 1));
        },
        1 => {
            st.leaky = @max(0.0, st.leaky - elapsed * spec.rate);
            if (st.leaky + 1.0 <= spec.burst) {
                st.leaky += 1.0;
                return null;
            }
            return @as(u64, @intFromFloat(@floor(1.0 / spec.rate) + 1));
        },
        else => {
            var i: usize = 0;
            while (i < st.window.items.len) {
                if (st.window.items[i] < now - 1000) {
                    _ = st.window.orderedRemove(i);
                } else {
                    i += 1;
                }
            }
            if (@as(f64, @floatFromInt(st.window.items.len)) < spec.burst) {
                try st.window.append(now);
                return null;
            }
            return 1;
        },
    }
}

fn breakerAllows(gw: *Gateway, alloc: Alloc, route: []const u8, spec: config.BreakerSpec) bool {
    gw.br_mu.lock();
    defer gw.br_mu.unlock();
    const gop = gw.br.getOrPut(route) catch return true;
    if (!gop.found_existing) {
        const st = gw.alloc.create(BrState) catch return true;
        st.* = .{};
        gop.value_ptr.* = st;
    }
    const st = gop.value_ptr.*;
    const now = util.nowMs();
    if (st.open_until > now) return false;
    if (st.open_until != 0 and st.open_until <= now) {
        st.open_until = 0;
        st.failures = 0;
        st.window_start = now;
    }
    _ = spec;
    return true;
}

fn breakerRecord(gw: *Gateway, alloc: Alloc, route: []const u8, ok: bool) void {
    const cfg = gw.snapshot();
    var spec: ?config.BreakerSpec = null;
    for (cfg.routes) |r| {
        if (eql(r.name, route)) spec = r.breaker;
    }
    const br = spec orelse return;
    gw.br_mu.lock();
    defer gw.br_mu.unlock();
    const gop = gw.br.getOrPut(route) catch return;
    if (!gop.found_existing) {
        const st = gw.alloc.create(BrState) catch return;
        st.* = .{};
        gop.value_ptr.* = st;
    }
    const st = gop.value_ptr.*;
    const now = util.nowMs();
    if (st.window_start == 0 or now - st.window_start > br.window_ms) {
        st.window_start = now;
        st.failures = 0;
    }
    if (ok) {
        st.failures = 0;
        return;
    }
    st.failures += 1;
    if (st.failures >= br.failures) {
        st.open_until = now + br.cooldown_ms;
        st.failures = 0;
        logWarn("breaker open for route {s}", .{route});
    }
}

// ---------------------------------------------------------------- admin

fn handleAdmin(gw: *Gateway, alloc: Alloc, req: *http.Request, resp: *http.Response) !void {
    const cfg = gw.snapshot();
    if (eql(req.path, "/healthz")) {
        resp.setText(200, "ok\n", "text/plain; charset=utf-8");
    } else if (eql(req.path, "/readyz")) {
        resp.setText(200, "ready\n", "text/plain; charset=utf-8");
    } else if (eql(req.path, "/metrics")) {
        const text = try renderMetrics(gw, alloc);
        resp.setText(200, text, "text/plain; version=0.0.4");
    } else if (eql(req.path, "/routes")) {
        var out = std.ArrayList(u8).init(alloc);
        try out.append('[');
        for (cfg.routes, 0..) |r, i| {
            if (i > 0) try out.append(',');
            const name = try util.jsonEscape(alloc, r.name);
            const path = try util.jsonEscape(alloc, r.path);
            const upstream = try util.jsonEscape(alloc, r.upstream);
            try out.writer().print(
                "{{\"name\":\"{s}\",\"path\":\"{s}{s}\",\"upstream\":\"{s}\"}}",
                .{ name, path, if (r.prefix) "*" else "", upstream },
            );
        }
        try out.append(']');
        resp.setJSON(200, try out.toOwnedSlice());
    } else if (eql(req.path, "/upstreams")) {
        var out = std.ArrayList(u8).init(alloc);
        try out.append('[');
        for (cfg.upstreams, 0..) |u, i| {
            if (i > 0) try out.append(',');
            const name = try util.jsonEscape(alloc, u.name);
            try out.writer().print("{{\"name\":\"{s}\",\"servers\":[", .{name});
            for (u.servers, 0..) |srv, k| {
                if (k > 0) try out.append(',');
                try out.writer().print(
                    "{{\"host\":\"{s}\",\"port\":{d},\"weight\":{d}}}",
                    .{ srv.host, srv.port, srv.weight },
                );
            }
            try out.appendSlice("]}");
        }
        try out.append(']');
        resp.setJSON(200, try out.toOwnedSlice());
    } else if (eql(req.path, "/plugins")) {
        var out = std.ArrayList(u8).init(alloc);
        try out.append('[');
        for (gw.plugins, 0..) |pl, i| {
            if (i > 0) try out.append(',');
            const name = try util.jsonEscape(alloc, pl.name);
            try out.writer().print("{{\"name\":\"{s}\"}}", .{name});
        }
        try out.append(']');
        resp.setJSON(200, try out.toOwnedSlice());
    } else if (eql(req.path, "/config")) {
        resp.setText(200, cfg.raw, "text/plain; charset=utf-8");
    } else if (eql(req.path, "/reload")) {
        if (gw.reload()) |_| {
            resp.setJSON(200, "{\"reloaded\":true}");
        } else |err| {
            const msg = try std.fmt.allocPrint(alloc, "{{\"reloaded\":false,\"error\":\"{s}\"}}", .{@errorName(err)});
            resp.setJSON(500, msg);
        }
    } else if (eql(req.path, "/stats")) {
        const uptime = @divTrunc(util.nowMs() - gw.start_ms, 1000);
        const text = try std.fmt.allocPrint(alloc, "{{\"uptime_seconds\":{d},\"connections\":{d}}}", .{ uptime, gw.active.load(.monotonic) });
        resp.setJSON(200, text);
    } else {
        resp.setText(404, "not found\n", "text/plain; charset=utf-8");
    }
}

// ------------------------------------------------------------- serving

// Peer address without the ephemeral port: rate limiting, IP allow lists and
// X-Forwarded-For must key on the client address, not the source port.
fn peerIpOnly(alloc: Alloc, addr: std.net.Address) []const u8 {
    const full = std.fmt.allocPrint(alloc, "{}", .{addr}) catch return "0.0.0.0";
    var end = full.len;
    while (end > 0 and std.ascii.isDigit(full[end - 1])) end -= 1;
    if (end > 0 and full[end - 1] == ':') end -= 1;
    var ip = full[0..end];
    if (ip.len >= 2 and ip[0] == '[' and ip[ip.len - 1] == ']') ip = ip[1 .. ip.len - 1];
    return ip;
}

fn serveAdmin(gw: *Gateway, stream: std.net.Stream, peer: []const u8) void {
    _ = peer;
    defer stream.close();
    var arena = std.heap.ArenaAllocator.init(std.heap.page_allocator);
    defer arena.deinit();
    const alloc = arena.allocator();
    var conn = http.Conn.init(alloc, stream);
    defer conn.deinit();
    var req = http.readRequest(alloc, &conn) catch return;
    defer req.deinit();
    var resp = http.Response.init(alloc);
    defer resp.deinit();
    resp.head_only = eql(req.method, "HEAD");
    handleAdmin(gw, alloc, &req, &resp) catch {};
    const bytes = http.serialize(alloc, &req, &resp, false) catch return;
    stream.writeAll(bytes) catch {};
}

fn serveConn(gw: *Gateway, stream: std.net.Stream, peer: []const u8) void {
    defer stream.close();
    var conn_arena = std.heap.ArenaAllocator.init(std.heap.page_allocator);
    defer conn_arena.deinit();
    var conn = http.Conn.init(conn_arena.allocator(), stream);
    defer conn.deinit();

    var req_arena = std.heap.ArenaAllocator.init(std.heap.page_allocator);
    defer req_arena.deinit();

    var served: usize = 0;
    while (true) {
        _ = req_arena.reset(.retain_capacity);
        const alloc = req_arena.allocator();
        const cfg = gw.snapshot();
        if (served >= cfg.max_keepalive_requests) break;
        var req = http.readRequest(alloc, &conn) catch break;
        req.client_ip = peer;
        var resp = http.Response.init(alloc);
        resp.head_only = eql(req.method, "HEAD");
        handleRequest(gw, cfg, alloc, &req, &resp, peer) catch {
            resp.setText(500, "internal error\n", "text/plain; charset=utf-8");
        };
        const keep = req.keep_alive and !resp.close_after and served + 1 < cfg.max_keepalive_requests;
        const bytes = http.serialize(alloc, &req, &resp, keep) catch break;
        stream.writeAll(bytes) catch break;
        served += 1;
        if (!keep) break;
    }
    _ = gw.active.fetchSub(1, .monotonic);
}

fn adminLoop(gw: *Gateway, server: *std.net.Server) void {
    while (true) {
        const conn = server.accept() catch {
            std.time.sleep(20 * std.time.ns_per_ms);
            continue;
        };
        const peer = peerIpOnly(gw.alloc, conn.address);
        const thread = std.Thread.spawn(.{}, serveAdmin, .{ gw, conn.stream, peer }) catch {
            conn.stream.close();
            continue;
        };
        thread.detach();
    }
}

pub fn main() !void {
    var arena = std.heap.ArenaAllocator.init(std.heap.page_allocator);
    defer arena.deinit();
    const alloc = arena.allocator();

    const args = try std.process.argsAlloc(alloc);
    var conf_path: []const u8 = "conf/gateway.conf";
    var check_only = false;
    var i: usize = 1;
    while (i < args.len) : (i += 1) {
        const arg = args[i];
        if (eql(arg, "-c") or eql(arg, "--config")) {
            i += 1;
            if (i >= args.len) return error.MissingArgument;
            conf_path = args[i];
        } else if (eql(arg, "-t") or eql(arg, "--test")) {
            check_only = true;
        } else if (eql(arg, "-h") or eql(arg, "--help")) {
            std.debug.print("usage: minigw -c <config> [-t]\n", .{});
            return;
        } else {
            std.debug.print("unknown argument: {s}\n", .{arg});
            return error.BadArgument;
        }
    }

    const loaded = config.load(alloc, conf_path) catch |err| {
        std.debug.print("config error: {s} ({s})\n", .{ conf_path, @errorName(err) });
        std.debug.print("hint: pass -c <path> and run from the repository root\n", .{});
        return err;
    };
    const cfg = try alloc.create(config.Config);
    cfg.* = loaded;

    if (check_only) {
        std.debug.print("configuration {s} is valid ({d} routes, {d} upstreams)\n", .{ conf_path, cfg.routes.len, cfg.upstreams.len });
        return;
    }

    var gw = try Gateway.init(alloc, cfg, conf_path);

    const listen_addr = try std.net.Address.parseIp(cfg.listen_host, cfg.listen_port);
    var server = try listen_addr.listen(.{ .reuse_address = true, .kernel_backlog = 128 });

    var admin_server: ?*std.net.Server = null;
    if (cfg.admin_port > 0) {
        const admin_addr = try std.net.Address.parseIp(cfg.admin_host, cfg.admin_port);
        const srv_ptr = try alloc.create(std.net.Server);
        srv_ptr.* = try admin_addr.listen(.{ .reuse_address = true, .kernel_backlog = 64 });
        admin_server = srv_ptr;
        const thread = try std.Thread.spawn(.{}, adminLoop, .{ &gw, admin_server.? });
        thread.detach();
    }

    std.debug.print("listening on {s}:{d} (admin {s}:{d})\n", .{ cfg.listen_host, cfg.listen_port, cfg.admin_host, cfg.admin_port });

    while (true) {
        const conn = server.accept() catch {
            std.time.sleep(5 * std.time.ns_per_ms);
            continue;
        };
        _ = gw.active.fetchAdd(1, .monotonic);
        const peer = peerIpOnly(gw.alloc, conn.address);
        const thread = std.Thread.spawn(.{}, serveConn, .{ &gw, conn.stream, peer }) catch {
            conn.stream.close();
            _ = gw.active.fetchSub(1, .monotonic);
            continue;
        };
        thread.detach();
    }
}
