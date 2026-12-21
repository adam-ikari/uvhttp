# UVHTTP

<div align="center">

![uvhttp](https://img.shields.io/badge/uvhttp-4.0.0-blue.svg)
![License](https://img.shields.io/badge/license-MIT-green.svg)
![Build](https://img.shields.io/badge/build-passing-brightgreen.svg)
![Platform](https://img.shields.io/badge/platform-linux%20%7C%2032--bit-orange.svg)
![Tests](https://img.shields.io/badge/tests-140%2F140%20passing-success.svg)
[![ASan](https://img.shields.io/badge/ASan-clean-success.svg)](https://github.com/adam-ikari/uvhttp/actions/workflows/ci-nightly.yml)
[![UBSan](https://img.shields.io/badge/UBSan-clean-success.svg)](https://github.com/adam-ikari/uvhttp/actions/workflows/ci-nightly.yml)
![Performance](https://img.shields.io/badge/performance-~83K%20RPS%20(CI)-brightgreen.svg)

**内存安全已验证的 C HTTP/1.1 与 WebSocket 服务器库**

轻量可嵌入 • 32 位支持 • 零拷贝 • ASan/UBSan 验证生产级

</div>

## 🎯 概述

UVHTTP 是一个基于 libuv 的生产级事件驱动 HTTP 服务器库，专为现代 C 应用设计。它在极低资源消耗下提供卓越性能，既适用于高性能服务器，也适用于嵌入式系统。

### 关键指标 (v3.2.0, GitHub CI 基准)

性能基准在 **GitHub Actions `ubuntu-latest` runner** 上测量，以确保硬件一致性。此前的本地基准（v2.6.x，约 20K RPS）在开发者硬件上测量，受 CPU 热降频影响方差高达 40%+。CI runner 消除了这一方差（CV 0.4–2.4%），提供了权威的、可复现的基线。

| 指标 | 数值 | 说明 |
|--------|-------|-------|
| **峰值吞吐量** | ~83K RPS | HTTP/1.1，10 连接，GitHub CI runner |
| **高并发** | ~55K RPS | 1000 并发连接 |
| **静态文件** | 8.8K RPS | ~100KB body，`benchmark_unified`，零拷贝 writev |
| **API 路由** | 81K RPS | JSON 端点 |
| **平均延迟** | ~117µs | P50，10 连接 |
| **错误率** | 0% | 负载下零 socket 错误（10 连接） |
| **测试套件** | 140/140 通过 | 默认构建；全特性 150/150；ASan + UBSan 干净 |

## 🌍 平台支持

| 平台 | 状态 | 架构 |
|----------|--------|--------------|
| **Linux** | ✅ 完全支持 | x86_64, x86 (32 位) |
| **macOS** | ✅ GitHub runner 构建通过（非阻塞） | x86_64, ARM64 |
| **Windows** | 📋 计划中 | x86_64 |
| **FreeBSD** | 📋 计划中 | x86_64 |
| **WebAssembly** | 📋 计划中 | wasm32, wasm64 |

### 32 位嵌入式系统
UVHTTP 完整支持 32 位架构，针对资源受限环境进行了优化，适用于嵌入式设备和物联网应用。

## ✨ 核心特性

### 性能
- ⚡ **卓越性能**：GitHub CI runner 上 83K RPS（Platinum 层级），10 轮测试方差仅 0.4–2.4%
- 💾 **零拷贝传输**：原生 sendfile 集成，支持大文件（>1MB）
- 🧠 **智能缓存**：LRU 缓存与自动预热机制
- 🚀 **Keep-Alive 优化**：通过连接重用实现约 1000 倍性能提升

### 架构
- 🔧 **模块化设计**：编译期特性选择，支持 WebSocket、静态文件、TLS
- ⚙️ **零开销抽象**：所有抽象均为编译期宏，无运行时成本
- 📐 **事件驱动**：基于 libuv 事件循环的非阻塞 I/O
- 🎯 **直接 API 调用**：应用层与 libuv 之间无中间抽象层

### 安全
- 🔒 **安全优先**：全面的缓冲区溢出防护和输入验证
- 🛡️ **TLS 1.2/1.3 支持**：通过 mbedtls 集成实现加密
- ✅ **内存安全**：完整测试套件（默认 140 项）在 AddressSanitizer（无泄漏、无 use-after-free、无溢出）和 UndefinedBehaviorSanitizer 下验证通过
- 🚨 **资源限制**：可配置的连接数、头部大小和请求体大小限制

### 开发者体验
- 📘 **专业 API**：一致的命名约定和直观设计
- 📝 **全面文档**：详尽的指南、API 参考和示例
- 🔍 **精细错误处理**：统一的错误系统，提供诊断和恢复指导
- 🧪 **零编译警告**：严格的代码质量标准

### 高级特性
- 🔄 **连接管理**：连接池、超时检测、心跳监控
- 📊 **请求过滤器**：分派前接缝，限流与准入策略由调用方实现
- 🌐 **WebSocket**：全双工通信，支持 Ping/Pong
- ⚙️ **高度可配置**：27 个编译期选项，适应不同部署场景
- 🎛️ **内存优化**：可选 mimalloc 实现更快的分配

## 🚀 快速开始

### 构建系统

UVHTTP 使用 **CMake** 作为构建系统，**Make** 作为命令入口。`Makefile` 封装了 CMake，使用你熟悉的 make 目标——无需额外工具。

#### 方式一：Make（推荐）

```bash
# 克隆仓库
git clone --recurse-submodules https://github.com/adam-ikari/uvhttp.git
cd uvhttp

# 构建（Debug）
make build

# 运行测试
make test

# 验证内存安全（ASan + UBSan）
make verify-memory-safety

# 清理构建产物
make clean
```

**优势：**
- ✅ 通用——预装于几乎所有 Linux/macOS 系统
- ✅ 嵌入式 C 开发者熟悉
- ✅ 零额外依赖
- ✅ 直接封装 CMake——透明、可调试
- ✅ 跨平台（Linux、macOS、WSL）

#### 方式二：直接使用 CMake

适用于 CI 脚本或自定义工作流：

```bash
# 克隆仓库
git clone --recurse-submodules https://github.com/adam-ikari/uvhttp.git
cd uvhttp

# 配置
mkdir build && cd build
cmake ..

# 构建
cmake --build . -j$(nproc)

# 运行测试
ctest --output-on-failure

# 安装（可选）
sudo cmake --install .
```

### 构建示例

```bash
# 构建 UVHTTP 后，轻松编译示例
cd examples
make -f Makefile.examples

# 运行示例
export LD_LIBRARY_PATH=../build/dist/lib:$LD_LIBRARY_PATH
./bin/simple_server
```

### 前置依赖

- **Just 命令运行器**：可选，偏好 `just` 的开发者（`cargo install just` 或参见 [just.systems](https://just.systems））
- **C 编译器**：GCC 4.8+ 或 Clang 3.4+，支持 C99
- **CMake**：3.10 或更高版本
- **构建工具**：make、git
- **可选**：mimalloc 用于提升内存性能
- **Node.js**（用于 llhttp）：从源码构建 llhttp 所需

### 构建 llhttp

构建 UVHTTP 前，需要先构建 llhttp 库：

```bash
# 方式一：使用 npm（推荐）
cd deps/llhttp
npm install
npm run build

# 方式二：使用 make（如 npm 不可用）
cd deps/llhttp
make build/libllhttp.a

# 返回项目根目录
cd ../..
```

**注意**：llhttp 库在首次构建后会被缓存，只需构建一次。

### 高级构建选项

```bash
# 启用 mimalloc 分配器
cmake -DBUILD_WITH_MIMALLOC=ON ..

# 使用调试符号构建
cmake -DCMAKE_BUILD_TYPE=Debug ..

# 启用代码覆盖率
cmake -DENABLE_COVERAGE=ON ..

# 禁用 WebSocket 支持
cmake -DBUILD_WITH_WEBSOCKET=OFF ..

# 32 位嵌入式构建
cmake -DCMAKE_C_FLAGS="-m32" ..
```

### 基本用法

```c
#include <uvhttp.h>
#include <uv.h>
#include <string.h>

// 请求处理函数
int hello_handler(uvhttp_request_t* req, uvhttp_response_t* res) {
    (void)req;
    /* 一次原子调用：校验 status/type/body 后直接发送。 */
    return uvhttp_respond(res, 200, "text/plain", "Hello from UVHTTP v4.0.0!", 24);
}

int main() {
    // 创建事件循环
    uv_loop_t* loop = uv_default_loop();

    // 一次原子调用：创建 server + router + 路由，然后开始监听。
    // 任一步失败时 *server 保持 NULL，无需手写回滚，也不存在 router
    // 所有权何时转移的歧义。
    uvhttp_route_t routes[] = {{"/hello", UVHTTP_ANY, hello_handler}};
    uvhttp_server_t* server = NULL;
    uvhttp_error_t result = uvhttp_server_listen_routes(
        loop, routes, 1, "0.0.0.0", 8080, &server);
    if (result != UVHTTP_OK) {
        fprintf(stderr, "服务器启动失败: %s\n", uvhttp_error_string(result));
        return 1;
    }

    printf("服务器监听在 http://0.0.0.0:8080\n");
    uv_run(loop, UV_RUN_DEFAULT);

    return 0;
}
```

**编译和运行**（在仓库根目录下）：
```bash
gcc -o server server.c \
    -I./include -Ideps/libuv/include -Ideps/uthash/src \
    -Ideps/llhttp/include -Ideps/mbedtls/include \
    -L./build/dist/lib -Ldeps/libuv/build -Ldeps/mbedtls/build/library \
    -Ldeps/llhttp/build -Ldeps/xxhash \
    -luvhttp -luv -lmbedtls -lmbedx509 -lmbedcrypto \
    -lxxhash -lllhttp -lminiz -lpthread -lm -ldl
./server
```

### 获取帮助

- **Make 目标**：`make help`（显示所有可用目标）
- **CMake 选项**：`make cmake-options`（显示所有 CMake 构建选项）
- **快速开始指南**：参见 [docs/guide/getting-started.md](docs/guide/getting-started.md)
- **示例 Makefile**：`make -f examples/Makefile.examples help`
- **文档**：参见 [docs/guide/getting-started.md](docs/guide/getting-started.md)

## 🏗️ 架构

UVHTTP 采用模块化、事件驱动的架构，兼顾性能与灵活性：

```
┌─────────────────────────────────────────────────────────┐
│                    应用层                                 │
│  ┌───────────────────────────────────────────────────┐  │
│  │  业务逻辑与请求处理函数                              │  │
│  │  - 认证                                            │  │
│  │  - 数据处理                                        │  │
│  │  - 响应生成                                        │  │
│  └───────────────────────────────────────────────────┘  │
└─────────────────────┬───────────────────────────────────┘
                      │
┌─────────────────────▼───────────────────────────────────┐
│                 UVHTTP 框架层                            │
│  ┌──────────┐  ┌──────────┐  ┌──────────┐            │  │
│  │ 路由器   │  │ 中间件   │  │WebSocket │            │  │
│  │ O(1)     │  │ 流水线   │  │ 支持    │            │  │
│  └──────────┘  └──────────┘  └──────────┘            │  │
│  ┌──────────┐  ┌──────────┐  ┌──────────┐            │  │
│  │ 静态文件 │  │ 过滤器   │  │  TLS    │            │  │
│  │         │  │         │  │ 支持    │            │  │
│  └──────────┘  └──────────┘  └──────────┘            │  │
└─────────────────────┬───────────────────────────────────┘
                      │
┌─────────────────────▼───────────────────────────────────┐
│                   libuv 事件循环                         │
│  ┌──────────┐  ┌──────────┐  ┌──────────┐            │  │
│  │ I/O 事件 │  │ 定时器   │  │ 信号    │            │  │
│  │         │  │ 事件     │  │ 事件    │            │  │
│  └──────────┘  └──────────┘  └──────────┘            │  │
└─────────────────────────────────────────────────────────┘
```

### 关键设计原则

1. **零全局变量**：所有状态通过 libuv 数据指针管理
2. **零开销抽象**：编译期宏，无运行时成本
3. **模块化设计**：编译期特性选择
4. **直接 libuv 集成**：无中间抽象层
5. **资源安全**：全面的错误处理和内存管理

## 📚 文档

### 用户指南
- **[快速开始](docs/guide/getting-started.md)** - 5 分钟快速入门
- **[API 参考](docs/api/introduction.md)** - 完整 API 文档
- **[构建指南](docs/guide/CMAKE_CONFIGURATION.md)** - 构建系统配置
- **[性能基准](docs/guide/performance.md)** - 性能分析和指标

### 开发者资源
- **[架构设计](docs/dev/ARCHITECTURE.md)** - 系统架构与设计决策
- **[开发者指南](docs/guide/DEVELOPER_GUIDE.md)** - 开发最佳实践
- **[测试标准](docs/dev/TESTING_STANDARDS.md)** - 测试指南与覆盖率
- **[迁移指南（LRU 缓存）](docs/guide/MIGRATION_GUIDE_LRU_CACHE.md)** - 升级到 LRU 缓存

### 高级主题
- **[WebSocket 指南](docs/guide/websocket.md)** - 实时通信
- **[静态文件服务器](docs/guide/STATIC_FILE_SERVER.md)** - 文件服务优化
- **[请求过滤器 API](docs/guide/REQUEST_FILTER_API.md)** - 分派前准入策略（限流、黑白名单）

## 🏗️ 项目结构

```
uvhttp/
├── include/              # 公共 API 头文件（29 个文件）
│   ├── uvhttp.h         # 主头文件
│   ├── uvhttp_*.h       # 模块头文件
│   └── uvhttp_features.h # 特性配置
├── src/                 # 实现（22 个 .c 文件）
│   ├── uvhttp_*.c       # 核心模块
│   └── uvhttp_websocket.c # WebSocket 实现
├── docs/                # 文档
│   ├── api/             # API 文档
│   ├── guide/           # 用户指南
│   └── dev/             # 开发者文档
├── examples/            # 示例程序（按主题分类）
│   ├── 01_basics/       # 基础示例
│   ├── 02_routing/      # 路由示例
│   └── 05_websocket/    # WebSocket 示例
├── test/                # 测试套件
│   ├── unit/            # 单元测试（155 个测试文件）
│   └── fuzz/            # libFuzzer harness（5 个）
├── benchmark/           # 性能基准测试
├── deps/                # 第三方依赖（子模块）
│   ├── libuv/           # 异步 I/O
│   ├── llhttp/          # HTTP 解析器
│   ├── mbedtls/         # TLS/SSL
│   └── mimalloc/        # 内存分配器
└── CMakeLists.txt       # 构建配置
```

## 🧪 测试与质量保证

### 测试覆盖
- **测试套件**：默认构建 140 个 CTest 目标（全特性 150），全部通过
- **内存安全**：完整套件在 AddressSanitizer（无泄漏、无 use-after-free、无缓冲区溢出）和 UndefinedBehaviorSanitizer（无未定义行为）下验证通过
- **CI/CD**：多平台自动化测试；每夜 ASan + UBSan 作业
- **代码质量**：零编译警告，严格 lint（`-Werror`）

### 运行测试

```bash
# 运行所有测试
make test

# 运行测试并生成覆盖率报告
make coverage

# 运行特定测试
cd build
./uvhttp_unit_tests --gtest_filter=TestSuite.TestName

# 内存安全验证（AddressSanitizer，含泄漏检测）
cmake -B build_asan -DCMAKE_BUILD_TYPE=Debug -DENABLE_ASAN=ON
cmake --build build_asan -j$(nproc)
cd build_asan && ctest --output-on-failure

# 未定义行为验证（UBSan）
cmake -B build_ubsan -DCMAKE_BUILD_TYPE=Debug -DENABLE_UBSAN=ON
cmake --build build_ubsan -j$(nproc)
cd build_ubsan && ctest --output-on-failure
```

### 性能测试

```bash
# 启动性能测试服务器（内置端点：/simple /json /large ...）
./build/dist/bin/test_performance_e2e 8080
#   或统一基准测试服务器：
./build/dist/bin/benchmark_unified 8080

# 运行 wrk 基准测试
wrk -t4 -c100 -d30s http://localhost:8080/simple

# 运行 Apache Bench
ab -n 10000 -c 100 http://localhost:8080/
```

## 🤝 贡献指南

欢迎贡献！请遵循以下指南：

1. 阅读 [CONTRIBUTING.md](CONTRIBUTING.md) 了解贡献规范
2. 遵循代码风格：C99 标准，4 空格缩进，K&R 大括号
3. 确保所有测试通过：`make test`
4. 零编译警告：已启用 `-Werror`
5. 为新功能添加测试
6. 为 API 变更更新文档

### 拉取请求流程

1. Fork 仓库
2. 创建特性分支：`git checkout -b feature/amazing-feature`
3. 提交变更：`git commit -m 'feat: Add amazing feature'`
4. 推送到分支：`git push origin feature/amazing-feature`
5. 打开 Pull Request

## 📄 许可证

本项目采用 MIT 许可证 - 详见 [LICENSE](LICENSE) 文件。

### 许可证摘要

- ✅ 可免费用于商业和个人用途
- ✅ 无需署名（但感谢）
- ✅ 可修改和分发
- ✅ 不提供任何担保

## 🙏 致谢

UVHTTP 基于以下优秀的开源项目构建：

- **[libuv](https://github.com/libuv/libuv)** - 异步 I/O 库
- **[llhttp](https://github.com/nodejs/llhttp)** - HTTP 解析器
- **[mbedtls](https://github.com/Mbed-TLS/mbedtls)** - TLS/SSL 库
- **[mimalloc](https://github.com/microsoft/mimalloc)** - 内存分配器
- **[xxHash](https://github.com/Cyan4973/xxHash)** - 快速哈希算法
- **[Google Test](https://github.com/google/googletest)** - 测试框架

## 📞 支持与社区

### 获取帮助
- **GitHub Issues**: [https://github.com/adam-ikari/uvhttp/issues](https://github.com/adam-ikari/uvhttp/issues)
- **讨论区**: [https://github.com/adam-ikari/uvhttp/discussions](https://github.com/adam-ikari/uvhttp/discussions)
- **文档站**: [https://adam-ikari.github.io/uvhttp](https://adam-ikari.github.io/uvhttp)

### 社区
- 在 [GitHub](https://github.com/adam-ikari/uvhttp) 上给我们 Star
- Fork 并参与贡献
- 分享您使用 UVHTTP 的项目
- 报告 Bug 和提出新特性

## 🗺️ 路线图

### v2.7.0（已发布 2026-08-21）
- [x] TLS 会话缓存（2048 条目，24h 超时）
- [x] CI 性能基准工作流
- [x] 代码质量修复（L3-L5）
- [x] Brain 知识库文档
- [x] Platinum 层级基线（CI 上 83K RPS）

### v2.7.1（已发布 2026-08-26）
- [x] CI fuzz 修复（C11 对齐，PR #364）
- [x] 嵌入构建 CMake 依赖可见性（PR #365）
- [x] 性能回归门禁（10% RPS 阈值，PR #366）

### v2.7.2（已发布 2026-09-07）
- [x] 34 项代码评审缺陷修复（P0-P3）：query string 路由匹配、MAX_PARAMS 边界、WS 短写截帧、If-Modified-Since 时区/日期格式、accept 下溢
- [x] 大响应零拷贝 writev —— /large RPS 5.1K → 8.8K
- [x] TLS EINTR 重试、If-None-Match weak/多值 ETag、目录列表 TOCTOU 修复
- [x] 默认不信任 X-Forwarded-For（`trust_proxy_headers` 可选开启）、listen 参数校验、`server_stop` 幂等

### v3.1.1（已发布 2026-09-29）
- [x] 零拷贝 writev 增加 `UVHTTP_ZEROCOPY_MIN_BODY` 阈值（默认 4096）——小响应回到拷贝路径（`/` +23.4%、`/json` +27.6%，`/large` 增益不变）（PR #387）
- [x] 基准回归门禁改为同机配对比较（head 18081 vs base 18082，10 轮交替，比值中位数 + 多数规则）；绝对 RPS 基线降级为报告信息（PR #388）

### v2.8.0（已发布 2026-09-23）
- [x] 大响应零拷贝 writev —— /large RPS 5.1K → 8.8K，消除每请求 200KB memcpy（PR #378）
- [x] 第二轮代码评审修复 —— 17 项缺陷：LRU OOM use-after-free、config 双重释放、错误码映射、gzip 预算绕过、JSON 转义（PR #380）
- [x] 公共 API / 构建系统修复 —— install 不再发布第三方产物、特性宏 PUBLIC 传播、`find_package`/pkg-config 全链路可用（PR #381）
- [x] 基准测试覆盖 SSE / 流式 / WebSocket（PR #379）
- [x] `BUILD_TESTS` 编译选项、真实 PR 门禁、examples 纳入 CI 编译（PR #376/#377/#385）

### v3.0.0（发布于 2026-10-18）
- [x] API 原子化：删除 14 个死 config 字段、builder 层、内置限流器；`take_*` 所有权命名
- [x] 新增 `uvhttp_server_listen_routes` 与 `uvhttp_server_set_request_filter`
- [x] `set_body` 原子替换与 cache setter 校验

### v3.0.1（发布于 2026-11-23）
- [x] 安全与正确性补丁：响应 header 堆溢出、目录列表 XSS、流水线 UAF、静态 TOCTOU、304 条件响应

### v3.1.0（发布于 2026-11-26）
- [x] API 原子化收尾：`uvhttp_respond` / `_with_headers` / `response_prepare` 取代公共 setter
- [x] 配置单通道（`take_config` / `get_config`）、统计、排水、错误观测器、可选 async stop
- [x] RFC 正确性：HEAD 无 body、`Connection: close`、请求体超限 413、sendfile keep-alive 顺序、WS 合并首帧
- [x] mbedTLS 3.6.8；32-bit 阻塞 CI 门禁；生产 embedder 示例 + Web 管理台

### v4.0.0（发布于 2026-12-21）
- [x] MAJOR：删除 `uvhttp_server_new_with_loop`，事件循环归调用方
- [x] 协议加固：Host 校验、CONNECT 501、asterisk-form、%00/混合编码穿越、WS control 帧/Close 码/UTF-8
- [x] TLS 1.3 开关保留 1.2、CRL 生效、RFC 6125 主机名校验；静态协商与前置条件；IPv6 监听

### v3.2.0（发布于 2026-12-15）
- [x] HTTP 原语：100-continue、Cookie、条件请求助手、流式 body、multipart、静态 Range
- [x] 部署形态：Unix socket 监听、TLS SNI、SO_REUSEPORT、WebSocket 子协议
- [x] 响应头构建提速（每请求指令数 -26%）；覆盖率地板门禁；custom-alloc CI 配置

### v3.1.2（发布于 2026-11-27）
- [x] 示例可达性：Makefile.examples 自动发现全部 52 个示例，README 按真实命令重写
- [x] umbrella header 暴露日志宏；清理过时 API 字符串与 LD_LIBRARY_PATH 提示

### v3.1.1（发布于 2026-11-26）
- [x] TLS WANT_WRITE 死锁修复；自定义升级首帧保留（ownership 回调携带 buffered 字节）
- [x] 响应体长度 CI 门禁；所有示例改用字节数

## 📊 版本历史

| 版本 | 日期 | 亮点 |
|---------|------|------------|
| **v4.0.0** | 2026-12-21 | MAJOR：事件循环归调用方 / 协议加固 / IPv6 监听 |
| **v3.2.0** | 2026-12-15 | HTTP 原语（Range/100-continue/Cookie/multipart/流式 body）/ Unix socket / SNI / 响应头提速 -26% |
| **v3.1.2** | 2026-11-27 | 示例可达性（52 个 make 目标）/ 日志接口 umbrella 暴露 / 过时 API 字符串清理 |
| **v3.1.1** | 2026-11-26 | TLS WANT_WRITE 死锁修复、自定义升级首帧保留、响应体长度门禁 |
| **v3.1.0** | 2026-11-26 | API 原子化收尾 / 生产接缝 / RFC 正确性 / mbedTLS 3.6.8 / 32-bit CI |
| **v3.0.1** | 2026-11-23 | 安全与正确性补丁：header 溢出 / 目录列表 XSS / 流水线 UAF / TOCTOU / 304 |
| **v3.0.0** | 2026-10-18 | API 原子化破坏性升级：删 14 死字段 / builder / 限流器，新增 listen_routes 与 request filter |
| **v2.8.1** | 2026-09-29 | 零拷贝阈值 `UVHTTP_ZEROCOPY_MIN_BODY` 恢复小响应吞吐（PR #387）、基准门禁改为同机配对比较（PR #388） |
| **v2.8.0** | 2026-09-23 | 大响应零拷贝 writev（/large 5.1K→8.8K RPS，PR #378）、第二轮评审 17 项缺陷修复（PR #380）、公共 API/构建系统修复（PR #381）、SSE/流式/WebSocket 基准（PR #379） |
| **v2.7.2** | 2026-09-07 | 34 项代码评审缺陷修复：query string 路由匹配、MAX_PARAMS 边界、WS 短写截帧、If-Modified-Since 时区/3 种日期格式、accept 下溢等；/large 零拷贝 writev（5.1K→8.8K RPS） |
| **v2.7.1** | 2026-08-26 | CI fuzz 修复（C11 对齐，PR #364）、嵌入 CMake 依赖可见性（PR #365）、性能回归门禁（10% RPS 阈值，PR #366） |
| **v2.7.0** | 2026-08-21 | TLS 会话缓存重新启用、CI 基准工作流 (ci-benchmark.yml)、代码质量修复 (L3-L5)、Brain 文档、Platinum 层级基线（CI 上 83K RPS） |
| **v2.6.2** | 2026-08-17 | 连接上限内存安全修复（accept 失败时 uv_close）、WebSocket RFC 6455/内存安全修复（PR #336）、uv_strerror_r 一致性 |
| **v2.6.0** | 2026-07-31 | 健康检查端点、SSE 示例、mock 测试基础设施、Makefile 构建入口 |
| **v2.5.1** | 2026-07-27 | 覆盖率 86% 行 / 99% 函数，135/135 测试 |
| **v2.5.0** | 2026-03-15 | 32 位嵌入式支持，压缩特性 |
| **v2.4.4** | 2026-01-28 | 性能优化，代码清理 |
| **v2.3.0** | 2026-02-10 | 连接清理性能修复 |
| **v2.2.0** | 2026-01-27 | 重大重构，零开销抽象 |

详见 [CHANGELOG.md](docs/guide/CHANGELOG.md) 发布说明。

---

<div align="center">

**为高性能应用而生**

[⬆ 返回顶部](#uvhttp)

</div>