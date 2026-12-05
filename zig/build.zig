const std = @import("std");

pub fn build(b: *std.Build) void {
    const target = b.standardTargetOptions(.{});
    const optimize = b.standardOptimizeOption(.{});

    const exe = b.addExecutable(.{
        .name = "minigw",
        .root_source_file = b.path("src/main.zig"),
        .target = target,
        .optimize = optimize,
    });
    exe.linkLibC();
    b.installArtifact(exe);

    const plugin = b.addSharedLibrary(.{
        .name = "header_plugin",
        .root_source_file = b.path("plugins/header_plugin.zig"),
        .target = target,
        .optimize = optimize,
    });
    plugin.linkLibC();
    b.installArtifact(plugin);

    const run_cmd = b.addRunArtifact(exe);
    run_cmd.step.dependOn(b.getInstallStep());
    const run_step = b.step("run", "Run the gateway");
    run_step.dependOn(&run_cmd.step);
}
