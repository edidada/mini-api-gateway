[![ci](https://github.com/edidada/mini-api-gateway/actions/workflows/ci.yml/badge.svg)](https://github.com/edidada/mini-api-gateway/actions/workflows/ci.yml)

七、从零开发一个 Mini Gateway
结合你之前使用 C + libevent 开发 HTTP REST 服务的经验，可以进一步开发一个独立的 API Gateway 项目，复用已有网络编程、JSON 解析、配置管理和统一日志方面的技术积累。

建议 GitHub 仓库名称：mini-api-gateway。
工程目录设计
mini-api-gateway/
├── include/              # 对外 API
├── internal/             # 内部头文件
├── src/
│   ├── core/             # 网关核心
│   ├── network/          # 网络通信
│   ├── http/             # HTTP 协议处理
│   ├── router/           # 路由匹配
│   ├── upstream/         # 上游服务管理
│   ├── proxy/            # 反向代理
│   ├── loadbalance/      # 负载均衡
│   ├── connection_pool/  # 连接池
│   ├── ratelimit/        # 限流
│   ├── circuitbreaker/   # 熔断
│   ├── auth/             # 身份认证
│   ├── acl/              # 访问控制
│   ├── plugin/           # 插件机制
│   ├── healthcheck/      # 健康检查
│   ├── discovery/        # 服务发现
│   ├── config/           # 配置管理
│   ├── metrics/          # 指标采集
│   ├── tracing/          # 链路追踪
│   ├── logging/          # 日志管理
│   └── main.c
├── plugins/
├── conf/
├── tests/
├── benchmark/
├── examples/
├── deploy/
│   ├── docker/
│   └── kubernetes/
├── docs/
│   ├── architecture/
│   ├── detailed-design/
│   ├── adr/
│   └── performance/
└── CMakeLists.txt


技术栈选型
模块	推荐技术
开发语言	C11 / C17
网络库	libevent
TLS	OpenSSL
JSON	Jansson
配置文件	inih
日志	spdlog + C 接口封装
动态配置	etcd
指标采集	Prometheus
单元测试	cmocka
性能测试	wrk、JMeter
构建工具	CMake + Conan
操作系统	Windows、Linux、macOS

分阶段研发路线
Phase 1

基础反向代理

HTTP Server、HTTP Client、静态路由、请求转发、统一日志



Phase 2

负载均衡

轮询、加权轮询、一致性哈希、连接池、健康检查



Phase 3

流量治理

令牌桶、漏桶、滑动窗口、熔断、超时、重试



Phase 4

安全体系

HTTPS、JWT、API Key、ACL、IP 黑白名单



Phase 5

可编程网关

插件生命周期、动态库加载、Filter Chain



Phase 6

云原生网关

etcd 动态配置、服务发现、Prometheus、K8s 部署



Phase 7

工业级工程优化

多线程、内存池、零拷贝优化、故障注入、性能压测

---

## 实现状态

7 个 Phase 全部实现，零第三方运行时依赖（平台层、INI、JSON、SHA-2/HMAC/Base64、
测试框架均在仓库内实现），TLS 通过 `-DMINIGW_WITH_TLS=ON` 可选开启。
与上面规划的差异：`benchmark/` 用 `bench/`，不引入 libevent/Jansson/inih/spdlog/cmocka，
核心编译为共享库 `minigw_core` 以便插件在 Windows 上也能正常链接。

| Phase | 已实现 |
| --- | --- |
| 1 反向代理 | HTTP/1.1 解析与序列化（chunked、keep-alive）、精确/前缀路由、`strip_prefix`/`rewrite`、统一日志与访问日志 |
| 2 负载均衡 | 轮询、加权轮询、一致性哈希（128 虚节点）、最少连接、随机；连接池；主动健康检查 + 被动摘除 |
| 3 流量治理 | 令牌桶、漏桶、滑动窗口、每路由熔断、超时、幂等重试、故障注入 |
| 4 安全体系 | OpenSSL TLS、HS256/384/512 JWT、API Key、IP/CIDR 黑白名单 |
| 5 可编程网关 | 版本化插件 ABI、`dlopen`/`LoadLibrary` 加载、per-route Filter Chain、两个示例插件 |
| 6 云原生 | etcd v3 服务发现、Prometheus 指标、`/healthz` `/readyz`、Docker 与 K8s 清单 |
| 7 工程优化 | worker 线程池、arena 内存池、`writev`/`sendfile`/`TransmitFile` 零拷贝、压测工具、ASAN CI |

## 构建

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

产物在 `build/bin/`：`minigw`、`minigw_core`（`libminigw.so` / `libminigw.dylib` /
`minigw.dll`）、两个插件、单元测试与 `minigw-bench`。
CI 在 Windows / macOS / Linux / FreeBSD 四平台自动编译并跑全部测试，
另有两个 Linux job 覆盖 TLS 与 ASAN/UBSAN（见 `.github/workflows/ci.yml`）。
编译与测试只在 GitHub Actions 云端执行，本地不参与构建。

| 平台 | 状态 | 说明 |
| --- | --- | --- |
| Linux (glibc) | 通过 | 含 TLS（OpenSSL 3）与 ASAN/UBSAN 两个额外 job |
| macOS (arm64) | 通过 | BSD socket 语义，`sendfile` 走 `SF_NODISKIO` 分支 |
| FreeBSD 14 | 通过 | `vmactions/freebsd-vm` 中真实编译并跑 CTest |
| Windows (x64, MSVC) | 通过 | Winsock + `TransmitFile`，共享库用 `WINDOWS_EXPORT_ALL_SYMBOLS` |

移植性要点：BSD 与 Windows 的 `accept()` 会继承监听套接字的 `O_NONBLOCK`，
Linux 不会，因此 accept 后显式清除非阻塞位；跨 DLL 的日志宏走函数
`gw_log_printf`，不引用数据符号。

## 多语言实现（cpp / rust / zig）

同一份配置格式、同一套 HTTP 行为、同一个插件 ABI，分别用 C++、Rust、Zig 重新实现，
每个实现有独立 workflow，都在 Ubuntu / macOS / Windows 上编译并跑同一份集成测试
（`tests/integration_test.py`）。

| 目录 | 构建 | 工作流 | 说明 |
| --- | --- | --- | --- |
| `cpp/` | CMake ≥ 3.16，C++17，零第三方依赖 | `.github/workflows/cpp.yml` | 插件 `.so/.dylib/.dll` 由 CMake `MODULE` 目标产出 |
| `rust/` | Cargo workspace，仅 `std`（无 crate 依赖） | `.github/workflows/rust.yml` | 插件是 `cdylib` crate，CI 重命名为 `header_plugin.<ext>` |
| `zig/` | Zig 0.14.1，`zig build_artifacts.py` | `.github/workflows/zig.yml` | 插件由 `build-lib -dynamic` 产出，CI 重命名为 `header_plugin.<ext>` |

三者与 C 版本共享的验收标准：代理与 `strip_prefix`、加权负载均衡、令牌桶/漏桶/滑动窗口限流、
熔断、故障注入、API Key 与 HS256 JWT、静态文件（含目录穿越拦截）、插件响应头、
管理接口（`/healthz` `/readyz` `/metrics` `/routes` `/upstreams` `/plugins` `/reload`）、
keep-alive 复用、HEAD。

差异（明文记录，避免误判）：三种移植版只支持 HS256（C 版本另含 HS384/HS512）；
三种移植版以“每连接一线程 + 每请求新建上游连接”实现，未做连接池与零拷贝；
etcd 服务发现、TLS、压测工具与部署清单仍只在 C 版本中提供。

插件 ABI 头：`cpp/include/gwx_plugin.h`（其余两种实现按同一布局、
`#[repr(C)]` / `extern struct` 复刻，可跨语言互相加载）。

```sh
# C++
cmake -S cpp -B build-cpp -DCMAKE_BUILD_TYPE=Release && cmake --build build-cpp --parallel

# Rust
cargo build --release --manifest-path rust/Cargo.toml

# Zig
cd zig && zig build -Doptimize=ReleaseSafe      # 本地开发
python zig/build_artifacts.py                   # CI 使用的等价命令
```

Zig 的 CI 用 `zig/build_artifacts.py` 直接驱动编译器而不是 `zig build`：macOS 运行机
自带 Xcode 26（SDK 26.x），而 Zig 0.14.1 内置的 libSystem 描述文件不含该版本，
`zig build` 连构建脚本都无法链接，因此脚本固定 `-target <arch>-macos.14.0`
并用编译器自带的 SDK 完成链接；Linux / Windows 上两者等价。

## 运行

```sh
./build/bin/minigw -t -c conf/gateway.conf   # 只校验配置
./build/bin/minigw -c conf/gateway.conf      # 前台运行，8080 业务 / 9090 管理
```

管理接口：`/healthz`、`/readyz`、`/metrics`、`/routes`、`/upstreams`、`/plugins`、
`/stats`、`/config`、`POST /reload`、`POST /discovery/sync`。
POSIX 下 `kill -HUP <pid>` 同样触发 reload。

## 文档

- `docs/configuration.md` — 全量配置项
- `docs/architecture/overview.md` — 模块地图、线程模型、请求生命周期、平台矩阵
- `docs/plugins.md` — 插件 ABI 与开发指南
- `docs/adr/` — 三项关键取舍：零依赖、线程池模型、共享核心 + 插件模块
- `docs/performance.md` — 压测方法与调优清单

## 已知限制

- reload 不重建指标数组，路由数量变化后 `route` 标签的索引可能错位，重启即恢复。
- 请求体会完整缓冲（上限 `max_body_bytes`），大文件上传场景需要调大该值或改为流式。
- TLS 仅支持服务端；上游连接为明文 HTTP。
