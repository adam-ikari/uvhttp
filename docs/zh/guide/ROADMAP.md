# UVHTTP 路线图

## 愿景

C 写的 HTTP/1.1 服务器库，直接架在 libuv 上，中间没有隐藏的抽象层。轻量是约束，生产可用是目标。

## 职责边界

下面这些事本库不做。每一条都是评估之后排除的；协议层的理由写在 [PHILOSOPHY](../PHILOSOPHY.md) 里。

| 关注点 | 不在本库范围内的原因 |
|---|---|
| HTTP/2 | 多路复用与 libuv「每连接透明复用」的事件模型不兼容 |
| HTTP/3（QUIC） | 需要完全不同的传输层，超出轻量级 C 库的范围 |
| IPv6 **监听** | 网关 / 网络栈职责。客户端侧 IPv6 地址提取**已支持** |
| YAML/JSON 配置文件 | 嵌入本库的框架或应用自行拥有其配置格式 |
| 每用户 / 每 IP 限流 | 网关 / 反向代理职责。全局令牌桶已于 v3.0.0 删除，改由分派前请求过滤器实现 |
| 可观测性（指标、追踪、仪表盘） | Prometheus / OpenTelemetry 的领域 |
| 认证、DDoS 防护、证书管理 | 网关 / 安全层职责 |
| 插件系统、微服务、云原生、serverless | 基础设施。能力需求由编译期裁剪（27 个 CMake 选项）覆盖 |
| 热重载 | 进程 / 监管者职责 |

## 当前状态（v3.2.0）

### 已交付

- **HTTP/1.1** —— CI runner 上约 85K RPS（配对门禁实测）
- **WebSocket** —— 全双工、RFC 6455、带心跳的 Ping/Pong，支持子协议协商
- **TLS 1.2/1.3** —— 经 mbedtls，含会话缓存（2048 条目 / 24h）
- **静态文件** —— `sendfile` 零拷贝 + 分块回退；路径解析经 fuzz 验证；所有发送路径支持单字节范围（206/416、If-Range）
- **gzip** 压缩 + LRU 缓存
- **请求过滤器** —— 分派前接缝，限流等准入策略由调用方实现
- **中间件** —— 编译期实现，零运行时开销
- **32 位嵌入式**支持
- **27 个编译期选项**用于能力裁剪
- **3.x API**：原子响应（`uvhttp_respond` 系列）、配置单通道、统计/排水/错误观测器、`Expect: 100-continue`、Cookie 助手、条件响应助手、流式请求体与 multipart 解析、SO_REUSEPORT 监听、Unix domain socket 监听、多证书 TLS SNI、静态字节范围、WebSocket 子协议协商

### 质量基础设施

- 默认配置 140 个 CTest 目标（全特性 150、最小裁剪 103），全绿
- ASan 在预发布门禁中运行；UBSan、压力测试与覆盖率夜间跑
- 覆盖率地板门禁（79% 行 / 93% 函数 / 71% 分支；基线 80.4 / 94.8 / 72.5）
- `make verify-release-gate` 本地镜像发布门禁的六个配置
- 5 个 libFuzzer harness（router / request / websocket / static-path / multipart）
- 同 runner 配对性能门禁：head vs base，10% 阈值，fail-closed
- cppcheck 静态分析，零告警
- CI `GITHUB_TOKEN` 最小化为 `contents: read`

## 待办工作

3.x 的 backlog 已交付；决策记录在项目 brain 的 roadmap 里。剩下的是按需或外部事项：

- **性能**：同 runner 配对基准门禁负责防回归。每请求分配优化实测仅
  0.026%（低于 runner 噪声），已关闭；刻意不使用绝对 RPS 目标。连接池属于
  客户端问题——这是服务器库，keep-alive 复用已经在连接路径上。
- **文档**：架构见 [ARCHITECTURE](../dev/ARCHITECTURE.md)，指标、优化建议与
  调优见[性能](performance.md)。
- **平台**：macOS 在 GitHub macOS runner 上构建（非阻塞门禁）；FreeBSD 无排期，
  按需推进。

## 技术栈

| 层 | 选型 |
|---|---|
| 核心 | C99、libuv 1.52、llhttp |
| TLS | mbedtls |
| 内存 | mimalloc（可选） |
| 哈希 | xxHash |
| JSON | cJSON（可选） |
| 测试 | Google Test、libFuzzer |

## 实测性能

取自配对门禁（同 runner，head vs base，10 轮交替测量）：

| 端点 | RPS | 说明 |
|---|---|---|
| `/` | 约 85K | 内存响应 |
| `/json` | 约 85K | JSON 序列化 |
| `/large` | 约 9.6K | 100KB body |

绝对值在共享 runner 上跨 run 漂移约 40%，只有配对比值能看。门禁的判据是配对比值中位数低于 90%，同时多数单轮配对也低于 90%；拿绝对 RPS 设阈值，测到的是机器状态，不是代码。
