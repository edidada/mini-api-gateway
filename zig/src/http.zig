//! HTTP/1.1 parsing and serialisation for the Zig port.

const std = @import("std");
const util = @import("util.zig");

pub const Header = struct {
    name: []const u8,
    value: []const u8,
};

pub const Request = struct {
    alloc: std.mem.Allocator,
    method: []const u8 = "",
    target: []const u8 = "",
    path: []const u8 = "",
    query: []const u8 = "",
    version: []const u8 = "",
    headers: std.ArrayList(Header),
    body: []const u8 = "",
    client_ip: []const u8 = "",
    request_id: []const u8 = "",
    jwt_subject: []const u8 = "",
    keep_alive: bool = true,

    pub fn init(alloc: std.mem.Allocator) Request {
        return .{ .alloc = alloc, .headers = std.ArrayList(Header).init(alloc) };
    }

    pub fn deinit(self: *Request) void {
        self.headers.deinit();
    }

    pub fn header(self: *const Request, name: []const u8) ?[]const u8 {
        for (self.headers.items) |h| {
            if (util.ieq(h.name, name)) return h.value;
        }
        return null;
    }

    pub fn setHeader(self: *Request, name: []const u8, value: []const u8) !void {
        for (self.headers.items) |*h| {
            if (util.ieq(h.name, name)) {
                h.value = value;
                return;
            }
        }
        try self.headers.append(.{ .name = name, .value = value });
    }

    pub fn removeHeader(self: *Request, name: []const u8) void {
        var i: usize = 0;
        while (i < self.headers.items.len) {
            if (util.ieq(self.headers.items[i].name, name)) {
                _ = self.headers.orderedRemove(i);
            } else {
                i += 1;
            }
        }
    }
};

pub const Response = struct {
    alloc: std.mem.Allocator,
    status: u16 = 200,
    headers: std.ArrayList(Header),
    body: []const u8 = "",
    head_only: bool = false,
    close_after: bool = false,

    pub fn init(alloc: std.mem.Allocator) Response {
        return .{ .alloc = alloc, .headers = std.ArrayList(Header).init(alloc) };
    }

    pub fn deinit(self: *Response) void {
        self.headers.deinit();
    }

    pub fn header(self: *const Response, name: []const u8) ?[]const u8 {
        for (self.headers.items) |h| {
            if (util.ieq(h.name, name)) return h.value;
        }
        return null;
    }

    pub fn setHeader(self: *Response, name: []const u8, value: []const u8) !void {
        for (self.headers.items) |*h| {
            if (util.ieq(h.name, name)) {
                h.value = value;
                return;
            }
        }
        try self.headers.append(.{ .name = name, .value = value });
    }

    pub fn removeHeader(self: *Response, name: []const u8) void {
        var i: usize = 0;
        while (i < self.headers.items.len) {
            if (util.ieq(self.headers.items[i].name, name)) {
                _ = self.headers.orderedRemove(i);
            } else {
                i += 1;
            }
        }
    }

    pub fn setText(self: *Response, status: u16, text: []const u8, content_type: []const u8) void {
        self.status = status;
        self.body = text;
        self.setHeader("Content-Type", content_type) catch {};
    }

    pub fn setJSON(self: *Response, status: u16, json: []const u8) void {
        self.setText(status, json, "application/json");
    }
};

pub const Conn = struct {
    alloc: std.mem.Allocator,
    stream: std.net.Stream,
    buf: std.ArrayList(u8),

    pub fn init(alloc: std.mem.Allocator, stream: std.net.Stream) Conn {
        return .{ .alloc = alloc, .stream = stream, .buf = std.ArrayList(u8).init(alloc) };
    }

    pub fn deinit(self: *Conn) void {
        self.buf.deinit();
    }

    /// Returns the number of bytes appended, 0 on orderly shutdown.
    pub fn fill(self: *Conn) !usize {
        var tmp: [8192]u8 = undefined;
        const n = try self.stream.read(&tmp);
        if (n == 0) return 0;
        try self.buf.appendSlice(tmp[0..n]);
        return n;
    }

    pub fn ensure(self: *Conn, need: usize) !void {
        while (self.buf.items.len < need) {
            const n = try self.fill();
            if (n == 0) return error.ConnectionClosed;
        }
    }

    pub fn consume(self: *Conn, n: usize) void {
        std.mem.copyForwards(u8, self.buf.items[0 .. self.buf.items.len - n], self.buf.items[n..]);
        self.buf.shrinkRetainingCapacity(self.buf.items.len - n);
    }
};

fn indexOf(haystack: []const u8, needle: []const u8) ?usize {
    return std.mem.indexOf(u8, haystack, needle);
}

fn decodeChunked(alloc: std.mem.Allocator, conn: *Conn) ![]u8 {
    var out = std.ArrayList(u8).init(alloc);
    errdefer out.deinit();
    while (true) {
        var pos: usize = 0;
        while (true) {
            if (indexOf(conn.buf.items, "\r\n")) |p| {
                pos = p;
                break;
            }
            if (try conn.fill() == 0) return error.ConnectionClosed;
        }
        const line = try alloc.dupe(u8, conn.buf.items[0..pos]);
        conn.consume(pos + 2);
        var size_text = line;
        if (indexOf(line, ";")) |semi| size_text = line[0..semi];
        const size = std.fmt.parseInt(usize, util.trim(size_text), 16) catch return error.BadChunk;
        if (size == 0) {
            while (true) {
                var tpos: usize = 0;
                while (true) {
                    if (indexOf(conn.buf.items, "\r\n")) |p| {
                        tpos = p;
                        break;
                    }
                    if (try conn.fill() == 0) return error.ConnectionClosed;
                }
                const empty = tpos == 0;
                conn.consume(tpos + 2);
                if (empty) return out.toOwnedSlice();
            }
        }
        try conn.ensure(size + 2);
        try out.appendSlice(conn.buf.items[0..size]);
        conn.consume(size + 2);
    }
}

pub fn readRequest(alloc: std.mem.Allocator, conn: *Conn) !Request {
    var header_end: usize = 0;
    while (true) {
        if (indexOf(conn.buf.items, "\r\n\r\n")) |p| {
            header_end = p;
            break;
        }
        if (conn.buf.items.len > 65536) return error.HeaderTooLarge;
        if (try conn.fill() == 0) return error.ConnectionClosed;
    }
    const head = try alloc.dupe(u8, conn.buf.items[0..header_end]);
    conn.consume(header_end + 4);

    var req = Request.init(alloc);
    var lines = std.mem.splitScalar(u8, head, '\n');
    const start = lines.next() orelse return error.BadRequest;
    const start_trimmed = util.trim(start);
    var parts = std.mem.splitScalar(u8, start_trimmed, ' ');
    req.method = parts.next() orelse return error.BadRequest;
    req.target = parts.next() orelse return error.BadRequest;
    req.version = parts.next() orelse return error.BadRequest;
    if (indexOf(req.target, "?")) |q| {
        req.path = req.target[0..q];
        req.query = req.target[q + 1 ..];
    } else {
        req.path = req.target;
    }
    while (lines.next()) |raw| {
        const line = util.trim(raw);
        if (line.len == 0) continue;
        const colon = indexOf(line, ":") orelse continue;
        try req.headers.append(.{
            .name = util.trim(line[0..colon]),
            .value = util.trim(line[colon + 1 ..]),
        });
    }

    req.keep_alive = std.mem.eql(u8, req.version, "HTTP/1.1");
    if (req.header("Connection")) |conn_hdr| {
        if (util.ieq(conn_hdr, "close")) {
            req.keep_alive = false;
        } else if (util.ieq(conn_hdr, "keep-alive")) {
            req.keep_alive = true;
        }
    }

    var chunked = false;
    if (req.header("Transfer-Encoding")) |te| {
        if (std.ascii.indexOfIgnoreCase(te, "chunked") != null) chunked = true;
    }
    if (chunked) {
        req.body = try decodeChunked(alloc, conn);
    } else if (req.header("Content-Length")) |cl| {
        const len = std.fmt.parseInt(usize, util.trim(cl), 10) catch return error.BadRequest;
        if (len > 64 * 1024 * 1024) return error.BodyTooLarge;
        try conn.ensure(len);
        req.body = try alloc.dupe(u8, conn.buf.items[0..len]);
        conn.consume(len);
    }

    if (req.header("X-Request-Id")) |id| {
        if (id.len > 0) {
            req.request_id = id;
        } else {
            req.request_id = try util.randomHex(alloc, 8);
            try req.setHeader("X-Request-Id", req.request_id);
        }
    } else {
        req.request_id = try util.randomHex(alloc, 8);
        try req.setHeader("X-Request-Id", req.request_id);
    }
    return req;
}

pub fn statusText(status: u16) []const u8 {
    return switch (status) {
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
        else => "OK",
    };
}

pub fn serialize(alloc: std.mem.Allocator, req: *const Request, resp: *Response, keep_alive: bool) ![]u8 {
    resp.removeHeader("Content-Length");
    resp.removeHeader("Transfer-Encoding");
    resp.removeHeader("Connection");
    if (resp.header("Server") == null) try resp.setHeader("Server", "minigw-zig");
    if (resp.body.len > 0 and resp.header("Content-Type") == null) {
        try resp.setHeader("Content-Type", "text/plain; charset=utf-8");
    }
    const length = try std.fmt.allocPrint(alloc, "{d}", .{resp.body.len});
    try resp.setHeader("Content-Length", length);
    try resp.setHeader("Connection", if (keep_alive) "keep-alive" else "close");

    var out = std.ArrayList(u8).init(alloc);
    errdefer out.deinit();
    try out.writer().print("HTTP/1.1 {d} {s}\r\n", .{ resp.status, statusText(resp.status) });
    for (resp.headers.items) |h| {
        try out.writer().print("{s}: {s}\r\n", .{ h.name, h.value });
    }
    try out.appendSlice("\r\n");
    if (!resp.head_only and !std.mem.eql(u8, req.method, "HEAD")) {
        try out.appendSlice(resp.body);
    }
    return out.toOwnedSlice();
}

pub fn parseStatusAndHeaders(alloc: std.mem.Allocator, head: []const u8) !struct { status: u16, headers: std.ArrayList(Header) } {
    var headers = std.ArrayList(Header).init(alloc);
    var lines = std.mem.splitScalar(u8, head, '\n');
    const status_line = util.trim(lines.next() orelse "");
    var parts = std.mem.splitScalar(u8, status_line, ' ');
    _ = parts.next();
    var status: u16 = 502;
    if (parts.next()) |code| {
        status = std.fmt.parseInt(u16, util.trim(code), 10) catch 502;
    }
    while (lines.next()) |raw| {
        const line = util.trim(raw);
        if (line.len == 0) continue;
        const colon = indexOf(line, ":") orelse continue;
        try headers.append(.{
            .name = util.trim(line[0..colon]),
            .value = util.trim(line[colon + 1 ..]),
        });
    }
    return .{ .status = status, .headers = headers };
}
