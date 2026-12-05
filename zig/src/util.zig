//! Small helpers shared by the Zig port.

const std = @import("std");

pub fn nowMs() i64 {
    return std.time.milliTimestamp();
}

pub fn lower(alloc: std.mem.Allocator, s: []const u8) ![]u8 {
    const out = try alloc.alloc(u8, s.len);
    for (s, 0..) |c, i| out[i] = std.ascii.toLower(c);
    return out;
}

pub fn trim(s: []const u8) []const u8 {
    return std.mem.trim(u8, s, " \t\r\n");
}

pub fn ieq(a: []const u8, b: []const u8) bool {
    return std.ascii.eqlIgnoreCase(a, b);
}

pub fn startsWith(s: []const u8, prefix: []const u8) bool {
    return std.mem.startsWith(u8, s, prefix);
}

pub fn splitAlloc(alloc: std.mem.Allocator, s: []const u8, sep: u8) ![][]const u8 {
    var list = std.ArrayList([]const u8).init(alloc);
    defer list.deinit();
    var it = std.mem.splitScalar(u8, s, sep);
    while (it.next()) |part| try list.append(part);
    return list.toOwnedSlice();
}

pub fn jsonEscape(alloc: std.mem.Allocator, s: []const u8) ![]u8 {
    var out = std.ArrayList(u8).init(alloc);
    defer out.deinit();
    for (s) |c| {
        switch (c) {
            '"' => try out.appendSlice("\\\""),
            '\\' => try out.appendSlice("\\\\"),
            '\n' => try out.appendSlice("\\n"),
            '\r' => try out.appendSlice("\\r"),
            '\t' => try out.appendSlice("\\t"),
            else => {
                if (c < 0x20) {
                    try out.writer().print("\\u{x:0>4}", .{c});
                } else {
                    try out.append(c);
                }
            },
        }
    }
    return out.toOwnedSlice();
}

var rng_state: u64 = 0;

pub fn randomU64() u64 {
    if (rng_state == 0) {
        rng_state = @as(u64, @intCast(nowMs())) ^ 0x9e3779b97f4a7c15;
        if (rng_state == 0) rng_state = 0x2545f4914f6cdd1d;
    }
    var s = rng_state;
    s ^= s >> 12;
    s ^= s << 25;
    s ^= s >> 27;
    rng_state = s;
    return s *% 0x2545f4914f6cdd1d;
}

pub fn randomHex(alloc: std.mem.Allocator, bytes: usize) ![]u8 {
    const digits = "0123456789abcdef";
    const out = try alloc.alloc(u8, bytes * 2);
    var i: usize = 0;
    while (i < bytes) : (i += 1) {
        const v = randomU64();
        out[i * 2] = digits[@intCast((v >> 4) & 0xf)];
        out[i * 2 + 1] = digits[@intCast(v & 0xf)];
    }
    return out;
}

pub fn randFloat() f64 {
    const v = randomU64() >> 11;
    return @as(f64, @floatFromInt(v)) / @as(f64, @floatFromInt(@as(u64, 1) << 53));
}
