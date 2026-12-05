//! SHA-256, HMAC-SHA256 and Base64 for the Zig port (zero dependencies).

const std = @import("std");

const K = [64]u32{
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

pub fn sha256(data: []const u8, out: *[32]u8) void {
    var h = [8]u32{
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab,
        0x5be0cd19,
    };
    const padded_len = ((data.len + 9 + 63) / 64) * 64;
    const padded = std.heap.page_allocator.alloc(u8, padded_len) catch return;
    defer std.heap.page_allocator.free(padded);
    @memset(padded, 0);
    @memcpy(padded[0..data.len], data);
    padded[data.len] = 0x80;
    const bits: u64 = @as(u64, @intCast(data.len)) * 8;
    var j: usize = 0;
    while (j < 8) : (j += 1) {
        padded[padded_len - 8 + j] = @truncate(bits >> @intCast((7 - j) * 8));
    }
    var pos: usize = 0;
    while (pos < padded_len) : (pos += 64) compress(&h, padded[pos .. pos + 64]);
    for (0..8) |i| {
        out[i * 4] = @truncate(h[i] >> 24);
        out[i * 4 + 1] = @truncate(h[i] >> 16);
        out[i * 4 + 2] = @truncate(h[i] >> 8);
        out[i * 4 + 3] = @truncate(h[i]);
    }
}

fn compress(h: *[8]u32, block: []const u8) void {
    var w = [64]u32{0} ** 64;
    for (0..16) |i| {
        w[i] = (@as(u32, block[i * 4]) << 24) | (@as(u32, block[i * 4 + 1]) << 16) |
            (@as(u32, block[i * 4 + 2]) << 8) | @as(u32, block[i * 4 + 3]);
    }
    for (16..64) |i| {
        const s0 = std.math.rotr(u32, w[i - 15], 7) ^ std.math.rotr(u32, w[i - 15], 18) ^ (w[i - 15] >> 3);
        const s1 = std.math.rotr(u32, w[i - 2], 17) ^ std.math.rotr(u32, w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] +% s0 +% w[i - 7] +% s1;
    }
    var a = h[0];
    var b = h[1];
    var c = h[2];
    var d = h[3];
    var e = h[4];
    var f = h[5];
    var g = h[6];
    var hh = h[7];
    for (0..64) |i| {
        const s1 = std.math.rotr(u32, e, 6) ^ std.math.rotr(u32, e, 11) ^ std.math.rotr(u32, e, 25);
        const ch = (e & f) ^ ((~e) & g);
        const t1 = hh +% s1 +% ch +% K[i] +% w[i];
        const s0 = std.math.rotr(u32, a, 2) ^ std.math.rotr(u32, a, 13) ^ std.math.rotr(u32, a, 22);
        const maj = (a & b) ^ (a & c) ^ (b & c);
        const t2 = s0 +% maj;
        hh = g;
        g = f;
        f = e;
        e = d +% t1;
        d = c;
        c = b;
        b = a;
        a = t1 +% t2;
    }
    h[0] +%= a;
    h[1] +%= b;
    h[2] +%= c;
    h[3] +%= d;
    h[4] +%= e;
    h[5] +%= f;
    h[6] +%= g;
    h[7] +%= hh;
}

pub fn hmacSha256(key: []const u8, data: []const u8, out: *[32]u8) void {
    var block = [_]u8{0} ** 64;
    if (key.len > 64) {
        var digest: [32]u8 = undefined;
        sha256(key, &digest);
        @memcpy(block[0..32], &digest);
    } else {
        @memcpy(block[0..key.len], key);
    }
    var inner = std.ArrayList(u8).init(std.heap.page_allocator);
    defer inner.deinit();
    for (block) |c| inner.append(c ^ 0x36) catch {};
    inner.appendSlice(data) catch {};
    var inner_hash: [32]u8 = undefined;
    sha256(inner.items, &inner_hash);

    var outer = std.ArrayList(u8).init(std.heap.page_allocator);
    defer outer.deinit();
    for (block) |c| outer.append(c ^ 0x5c) catch {};
    outer.appendSlice(&inner_hash) catch {};
    sha256(outer.items, out);
}

pub fn hexAlloc(alloc: std.mem.Allocator, data: []const u8) ![]u8 {
    const digits = "0123456789abcdef";
    const out = try alloc.alloc(u8, data.len * 2);
    for (data, 0..) |b, i| {
        out[i * 2] = digits[b >> 4];
        out[i * 2 + 1] = digits[b & 0xf];
    }
    return out;
}

fn b64Value(c: u8) ?u8 {
    return switch (c) {
        'A'...'Z' => c - 'A',
        'a'...'z' => c - 'a' + 26,
        '0'...'9' => c - '0' + 52,
        '+', '-' => 62,
        '/', '_' => 63,
        else => null,
    };
}

pub fn base64Decode(alloc: std.mem.Allocator, input: []const u8) ![]u8 {
    var out = std.ArrayList(u8).init(alloc);
    errdefer out.deinit();
    var acc: u32 = 0;
    var bits: i32 = -8;
    for (input) |c| {
        if (c == '=' or c == '\r' or c == '\n') continue;
        const v = b64Value(c) orelse return error.BadBase64;
        acc = (acc << 6) | v;
        bits += 6;
        if (bits >= 0) {
            try out.append(@truncate(acc >> @intCast(bits)));
            bits -= 8;
        }
    }
    return out.toOwnedSlice();
}

pub fn base64Encode(alloc: std.mem.Allocator, data: []const u8) ![]u8 {
    const table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    var out = std.ArrayList(u8).init(alloc);
    errdefer out.deinit();
    var i: usize = 0;
    while (i + 2 < data.len) : (i += 3) {
        const v = (@as(u32, data[i]) << 16) | (@as(u32, data[i + 1]) << 8) | data[i + 2];
        try out.append(table[@intCast((v >> 18) & 0x3f)]);
        try out.append(table[@intCast((v >> 12) & 0x3f)]);
        try out.append(table[@intCast((v >> 6) & 0x3f)]);
        try out.append(table[@intCast(v & 0x3f)]);
    }
    if (i + 1 == data.len) {
        const v = @as(u32, data[i]) << 16;
        try out.append(table[@intCast((v >> 18) & 0x3f)]);
        try out.append(table[@intCast((v >> 12) & 0x3f)]);
        try out.appendSlice("==");
    } else if (i + 2 == data.len) {
        const v = (@as(u32, data[i]) << 16) | (@as(u32, data[i + 1]) << 8);
        try out.append(table[@intCast((v >> 18) & 0x3f)]);
        try out.append(table[@intCast((v >> 12) & 0x3f)]);
        try out.append(table[@intCast((v >> 6) & 0x3f)]);
        try out.append('=');
    }
    return out.toOwnedSlice();
}

pub fn ctEq(a: []const u8, b: []const u8) bool {
    if (a.len != b.len) return false;
    var diff: u8 = 0;
    for (a, b) |x, y| diff |= x ^ y;
    return diff == 0;
}
