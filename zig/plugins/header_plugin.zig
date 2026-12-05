//! Reference plugin for the Zig port: adds a configurable response header.
//! Implements the same plain C ABI as cpp/include/gwx_plugin.h.

const std = @import("std");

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

const State = struct {
    header: [:0]const u8,
    value: [:0]const u8,
};

fn init(
    user: ?*?*anyopaque,
    conf: [*:0]const u8,
    err: [*]u8,
    errlen: usize,
) callconv(.C) c_int {
    const alloc = std.heap.page_allocator;
    var header: []const u8 = "X-Powered-By";
    var value: []const u8 = "mini-api-gateway";

    const text = std.mem.span(conf);
    var it = std.mem.splitScalar(u8, text, '\n');
    while (it.next()) |raw| {
        const line = std.mem.trim(u8, raw, " \t\r");
        const eq = std.mem.indexOfScalar(u8, line, '=') orelse continue;
        const key = std.mem.trim(u8, line[0..eq], " \t");
        const val = std.mem.trim(u8, line[eq + 1 ..], " \t");
        if (std.mem.eql(u8, key, "response_header") and val.len > 0) header = val;
        if (std.mem.eql(u8, key, "response_value")) value = val;
    }

    const header_z = alloc.dupeZ(u8, header) catch return fail(err, errlen, "out of memory");
    const value_z = alloc.dupeZ(u8, value) catch return fail(err, errlen, "out of memory");
    const state = alloc.create(State) catch return fail(err, errlen, "out of memory");
    state.* = .{ .header = header_z, .value = value_z };
    if (user) |ptr| ptr.* = @ptrCast(state);
    return 0;
}

fn fail(err: [*]u8, errlen: usize, message: []const u8) c_int {
    const n = @min(message.len, errlen - 1);
    @memcpy(err[0..n], message[0..n]);
    err[n] = 0;
    return -1;
}

fn shutdown(user: ?*anyopaque) callconv(.C) void {
    if (user) |ptr| {
        const state: *State = @ptrCast(@alignCast(ptr));
        std.heap.page_allocator.destroy(state);
    }
}

fn onRequest(
    user: ?*anyopaque,
    method: [*:0]const u8,
    path: [*:0]const u8,
    query: [*:0]const u8,
    resp: *const GwxResp,
) callconv(.C) c_int {
    _ = user;
    _ = method;
    _ = path;
    _ = query;
    _ = resp;
    return 0;
}

fn onResponse(user: ?*anyopaque, resp: *const GwxResp) callconv(.C) c_int {
    const ptr = user orelse return 0;
    const state: *State = @ptrCast(@alignCast(ptr));
    if (resp.set_header) |set| {
        set(resp.ctx, state.header.ptr, state.value.ptr);
    }
    return 0;
}

const DESC = GwxPlugin{
    .abi_version = 1,
    .name = "header_plugin",
    .init = &init,
    .shutdown = &shutdown,
    .on_request = &onRequest,
    .on_response = &onResponse,
};

export fn gwx_plugin_entry() callconv(.C) *const GwxPlugin {
    return &DESC;
}
