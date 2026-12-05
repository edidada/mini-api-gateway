//! INI configuration model for the Zig port (same keys as the C gateway).

const std = @import("std");
const util = @import("util.zig");

pub const Kv = struct { key: []const u8, value: []const u8 };

pub const Section = struct {
    name: []const u8,
    arg: []const u8,
    kv: std.ArrayList(Kv),

    pub fn get(self: Section, key: []const u8, default: []const u8) []const u8 {
        for (self.kv.items) |item| {
            if (util.ieq(item.key, key)) return item.value;
        }
        return default;
    }

    pub fn getAll(self: Section, alloc: std.mem.Allocator, key: []const u8) ![][]const u8 {
        var list = std.ArrayList([]const u8).init(alloc);
        defer list.deinit();
        for (self.kv.items) |item| {
            if (util.ieq(item.key, key)) try list.append(item.value);
        }
        return list.toOwnedSlice();
    }
};

pub const Ini = struct {
    sections: []Section,

    pub fn find(self: Ini, name: []const u8) ?Section {
        for (self.sections) |s| {
            if (util.ieq(s.name, name)) return s;
        }
        return null;
    }

    pub fn findAll(self: Ini, alloc: std.mem.Allocator, name: []const u8) ![]Section {
        var list = std.ArrayList(Section).init(alloc);
        defer list.deinit();
        for (self.sections) |s| {
            if (util.ieq(s.name, name)) try list.append(s);
        }
        return list.toOwnedSlice();
    }
};

pub fn parseIni(alloc: std.mem.Allocator, text: []const u8) !Ini {
    var sections = std.ArrayList(Section).init(alloc);
    var current: ?usize = null;
    var it = std.mem.splitScalar(u8, text, '\n');
    while (it.next()) |raw| {
        const line = util.trim(raw);
        if (line.len == 0 or line[0] == '#' or line[0] == ';') continue;
        if (line[0] == '[') {
            const close = std.mem.indexOfScalar(u8, line, ']') orelse return error.BadConfig;
            const body = util.trim(line[1..close]);
            var name = body;
            var arg: []const u8 = "";
            if (std.mem.indexOfAny(u8, body, " \t")) |sp| {
                name = util.trim(body[0..sp]);
                arg = util.trim(body[sp + 1 ..]);
                if (arg.len >= 2 and arg[0] == '"' and arg[arg.len - 1] == '"') {
                    arg = arg[1 .. arg.len - 1];
                }
            }
            try sections.append(.{ .name = name, .arg = arg, .kv = std.ArrayList(Kv).init(alloc) });
            current = sections.items.len - 1;
            continue;
        }
        const eq = std.mem.indexOfScalar(u8, line, '=') orelse return error.BadConfig;
        const idx = current orelse return error.BadConfig;
        try sections.items[idx].kv.append(.{
            .key = util.trim(line[0..eq]),
            .value = util.trim(line[eq + 1 ..]),
        });
    }
    return Ini{ .sections = try sections.toOwnedSlice() };
}

pub const UpstreamServer = struct {
    host: []const u8,
    port: u16,
    weight: i64,
};

pub const Upstream = struct {
    name: []const u8,
    strategy: []const u8,
    servers: []UpstreamServer,
    connect_timeout_ms: u32,
    read_timeout_ms: u32,
    max_retries: u32,
    retry_on: []u16,
};

pub const RateSpec = struct {
    algo: u8,
    rate: f64,
    burst: f64,
};

pub const FaultSpec = struct {
    probability: f64,
    status: u16,
};

pub const BreakerSpec = struct {
    failures: u32,
    window_ms: i64,
    cooldown_ms: i64,
};

pub const Route = struct {
    name: []const u8,
    path: []const u8,
    prefix: bool,
    strip_prefix: []const u8,
    rewrite: []const u8,
    upstream: []const u8,
    auth: []const u8,
    api_keys: []const u8,
    jwt_secret: []const u8,
    jwt_require_exp: bool,
    plugins: [][]const u8,
    static_root: []const u8,
    rate: ?RateSpec,
    fault: ?FaultSpec,
    breaker: ?BreakerSpec,
    ip_allow: [][]const u8,
    ip_deny: [][]const u8,
};

pub const PluginConf = struct {
    name: []const u8,
    conf: []const u8,
};

pub const Config = struct {
    listen_host: []const u8,
    listen_port: u16,
    admin_host: []const u8,
    admin_port: u16,
    max_connections: usize,
    read_timeout_ms: u32,
    write_timeout_ms: u32,
    keepalive_timeout_ms: u32,
    max_keepalive_requests: usize,
    log_level: []const u8,
    access_log: []const u8,
    upstreams: []Upstream,
    routes: []Route,
    plugin_paths: [][]const u8,
    plugins: []PluginConf,
    raw: []const u8,
};

pub fn parseAddr(text: []const u8, default_port: u16) ?struct { host: []const u8, port: u16 } {
    const t = util.trim(text);
    if (t.len == 0) return null;
    if (std.mem.lastIndexOfScalar(u8, t, ':')) |pos| {
        var host = t[0..pos];
        if (host.len >= 2 and host[0] == '[' and host[host.len - 1] == ']') host = host[1 .. host.len - 1];
        const port = std.fmt.parseInt(u16, t[pos + 1 ..], 10) catch return null;
        if (host.len == 0 or port == 0) return null;
        return .{ .host = host, .port = port };
    }
    return .{ .host = t, .port = default_port };
}

fn kvPairs(alloc: std.mem.Allocator, spec: []const u8) ![]Kv {
    var list = std.ArrayList(Kv).init(alloc);
    var it = std.mem.splitScalar(u8, spec, ',');
    while (it.next()) |item| {
        const text = util.trim(item);
        const eq = std.mem.indexOfScalar(u8, text, '=') orelse continue;
        try list.append(.{ .key = util.trim(text[0..eq]), .value = util.trim(text[eq + 1 ..]) });
    }
    return list.toOwnedSlice();
}

fn kvGet(items: []const Kv, key: []const u8) ?[]const u8 {
    for (items) |item| {
        if (util.ieq(item.key, key)) return item.value;
    }
    return null;
}

pub fn parseRate(alloc: std.mem.Allocator, spec: []const u8) !?RateSpec {
    const parts = try util.splitAlloc(alloc, spec, ':');
    if (parts.len < 3) return null;
    const algo: u8 = if (util.ieq(parts[0], "token_bucket"))
        0
    else if (util.ieq(parts[0], "leaky_bucket"))
        1
    else if (util.ieq(parts[0], "sliding_window"))
        2
    else
        return null;
    const rate = std.fmt.parseFloat(f64, parts[1]) catch return null;
    const burst = std.fmt.parseFloat(f64, parts[2]) catch return null;
    if (rate <= 0 or burst <= 0) return null;
    return RateSpec{ .algo = algo, .rate = rate, .burst = burst };
}

pub fn parseFault(alloc: std.mem.Allocator, spec: []const u8) !?FaultSpec {
    const items = try kvPairs(alloc, spec);
    var probability: f64 = 0;
    var status: u16 = 503;
    if (kvGet(items, "error_probability")) |v| probability = std.fmt.parseFloat(f64, v) catch 0;
    if (kvGet(items, "error_status")) |v| status = std.fmt.parseInt(u16, v, 10) catch 503;
    if (probability <= 0) return null;
    return FaultSpec{ .probability = probability, .status = status };
}

pub fn parseBreaker(alloc: std.mem.Allocator, spec: []const u8) !?BreakerSpec {
    const items = try kvPairs(alloc, spec);
    var failures: u32 = 0;
    var window_ms: i64 = 10000;
    var cooldown_ms: i64 = 30000;
    if (kvGet(items, "failures")) |v| failures = std.fmt.parseInt(u32, v, 10) catch 0;
    if (kvGet(items, "threshold")) |v| failures = std.fmt.parseInt(u32, v, 10) catch 0;
    if (kvGet(items, "window_ms")) |v| window_ms = std.fmt.parseInt(i64, v, 10) catch 10000;
    if (kvGet(items, "cooldown_ms")) |v| cooldown_ms = std.fmt.parseInt(i64, v, 10) catch 30000;
    if (failures == 0) return null;
    return BreakerSpec{ .failures = failures, .window_ms = window_ms, .cooldown_ms = cooldown_ms };
}

fn strList(alloc: std.mem.Allocator, spec: []const u8) ![][]const u8 {
    var list = std.ArrayList([]const u8).init(alloc);
    var it = std.mem.splitScalar(u8, spec, ',');
    while (it.next()) |item| {
        const text = util.trim(item);
        if (text.len > 0) try list.append(text);
    }
    return list.toOwnedSlice();
}

pub fn load(alloc: std.mem.Allocator, path: []const u8) !Config {
    const file = try std.fs.cwd().openFile(path, .{});
    defer file.close();
    const text = try file.readToEndAlloc(alloc, 4 * 1024 * 1024);
    const ini = try parseIni(alloc, text);
    const server = ini.find("server") orelse return error.MissingServer;
    const listen = parseAddr(server.get("listen", "127.0.0.1:8080"), 8080) orelse return error.BadConfig;
    const admin_text = server.get("admin_listen", "");
    var admin_host: []const u8 = "127.0.0.1";
    var admin_port: u16 = 0;
    if (admin_text.len > 0) {
        const parsed = parseAddr(admin_text, 0) orelse return error.BadConfig;
        admin_host = parsed.host;
        admin_port = parsed.port;
    }

    var cfg = Config{
        .listen_host = listen.host,
        .listen_port = listen.port,
        .admin_host = admin_host,
        .admin_port = admin_port,
        .max_connections = std.fmt.parseInt(usize, server.get("max_connections", "4096"), 10) catch 4096,
        .read_timeout_ms = std.fmt.parseInt(u32, server.get("read_timeout_ms", "30000"), 10) catch 30000,
        .write_timeout_ms = std.fmt.parseInt(u32, server.get("write_timeout_ms", "30000"), 10) catch 30000,
        .keepalive_timeout_ms = std.fmt.parseInt(u32, server.get("keepalive_timeout_ms", "60000"), 10) catch 60000,
        .max_keepalive_requests = std.fmt.parseInt(usize, server.get("max_keepalive_requests", "1000"), 10) catch 1000,
        .log_level = server.get("log_level", "info"),
        .access_log = server.get("access_log", ""),
        .upstreams = &.{},
        .routes = &.{},
        .plugin_paths = &.{},
        .plugins = &.{},
        .raw = text,
    };

    var upstreams = std.ArrayList(Upstream).init(alloc);
    for (try ini.findAll(alloc, "upstream")) |sec| {
        if (sec.arg.len == 0) return error.BadConfig;
        var servers = std.ArrayList(UpstreamServer).init(alloc);
        for (try sec.getAll(alloc, "server")) |entry| {
            var host_text = entry;
            var weight: i64 = 1;
            if (std.mem.indexOf(u8, entry, "weight=")) |pos| {
                weight = std.fmt.parseInt(i64, util.trim(entry[pos + 7 ..]), 10) catch 1;
                host_text = util.trim(entry[0..pos]);
            }
            const addr = parseAddr(host_text, 80) orelse return error.BadConfig;
            try servers.append(.{
                .host = addr.host,
                .port = addr.port,
                .weight = if (weight > 0) weight else 1,
            });
        }
        if (servers.items.len == 0) return error.BadConfig;
        var retry_on = std.ArrayList(u16).init(alloc);
        for (try strList(alloc, sec.get("retry_on", "502,503"))) |item| {
            const code = std.fmt.parseInt(u16, item, 10) catch continue;
            try retry_on.append(code);
        }
        try upstreams.append(.{
            .name = sec.arg,
            .strategy = sec.get("strategy", "round_robin"),
            .servers = try servers.toOwnedSlice(),
            .connect_timeout_ms = std.fmt.parseInt(u32, sec.get("connect_timeout_ms", "1000"), 10) catch 1000,
            .read_timeout_ms = std.fmt.parseInt(u32, sec.get("read_timeout_ms", "5000"), 10) catch 5000,
            .max_retries = std.fmt.parseInt(u32, sec.get("max_retries", "0"), 10) catch 0,
            .retry_on = try retry_on.toOwnedSlice(),
        });
    }
    cfg.upstreams = try upstreams.toOwnedSlice();

    var routes = std.ArrayList(Route).init(alloc);
    for (try ini.findAll(alloc, "route")) |sec| {
        if (sec.arg.len == 0) return error.BadConfig;
        var route_path = sec.get("path", "");
        if (route_path.len == 0) return error.BadConfig;
        const prefix = route_path[route_path.len - 1] == '*';
        if (prefix) route_path = route_path[0 .. route_path.len - 1];
        const upstream = sec.get("upstream", "");
        const static_root = sec.get("static_root", "");
        if (upstream.len == 0 and static_root.len == 0) return error.BadConfig;
        if (upstream.len > 0) {
            var found = false;
            for (cfg.upstreams) |u| {
                if (std.mem.eql(u8, u.name, upstream)) found = true;
            }
            if (!found) return error.BadConfig;
        }
        try routes.append(.{
            .name = sec.arg,
            .path = route_path,
            .prefix = prefix,
            .strip_prefix = sec.get("strip_prefix", ""),
            .rewrite = sec.get("rewrite", ""),
            .upstream = upstream,
            .auth = sec.get("auth", "none"),
            .api_keys = sec.get("api_keys", ""),
            .jwt_secret = sec.get("jwt_secret", ""),
            .jwt_require_exp = !std.mem.eql(u8, sec.get("jwt_require_exp", "1"), "0"),
            .plugins = try strList(alloc, sec.get("plugins", "")),
            .static_root = static_root,
            .rate = try parseRate(alloc, sec.get("rate_limit", "")),
            .fault = try parseFault(alloc, sec.get("fault", "")),
            .breaker = try parseBreaker(alloc, sec.get("breaker", "")),
            .ip_allow = try strList(alloc, sec.get("ip_allow", "")),
            .ip_deny = try strList(alloc, sec.get("ip_deny", "")),
        });
    }
    cfg.routes = try routes.toOwnedSlice();

    if (ini.find("plugins")) |sec| cfg.plugin_paths = try sec.getAll(alloc, "load");

    var plugins = std.ArrayList(PluginConf).init(alloc);
    for (try ini.findAll(alloc, "plugin")) |sec| {
        var conf = std.ArrayList(u8).init(alloc);
        for (sec.kv.items) |item| {
            try conf.appendSlice(item.key);
            try conf.append('=');
            try conf.appendSlice(item.value);
            try conf.append('\n');
        }
        try plugins.append(.{ .name = sec.arg, .conf = try conf.toOwnedSlice() });
    }
    cfg.plugins = try plugins.toOwnedSlice();
    return cfg;
}

pub fn findUpstream(cfg: *const Config, name: []const u8) ?*const Upstream {
    for (cfg.upstreams) |*u| {
        if (std.mem.eql(u8, u.name, name)) return u;
    }
    return null;
}

pub fn matchRoute(cfg: *const Config, path: []const u8) ?*const Route {
    var best: ?*const Route = null;
    for (cfg.routes) |*r| {
        if (r.prefix) {
            if (std.mem.startsWith(u8, path, r.path)) {
                if (best == null or r.path.len > best.?.path.len) best = r;
            }
        } else if (std.mem.eql(u8, path, r.path)) {
            return r;
        }
    }
    return best;
}
