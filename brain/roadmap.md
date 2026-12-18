---
slug: roadmap
title: Roadmap
role: milestones
updated: "2026-12-18T17:10:05"
---

# Roadmap

## 里程碑

```mermaid
gantt
  title Roadmap
  dateFormat YYYY-MM-DD
  section v2.7.x — 质量与嵌入
  性能基准更新与优化        :done, b1, 2026-08-21, 1d
  ci-fuzz 修复（C11对齐）  :done, b1b, 2026-08-25, 1d
  嵌入验证第二轮            :done, a3, 2026-08-25, 3d
  性能回归门禁建设          :done, b0, 2026-08-26, 1d
  代码评审缺陷修复          :done, b5, 2026-09-07, 1d
  section v2.8.x — 性能与平台
  新嵌入者接入              :done, a4, 2026-08-27, 1d
  v2.8.0 发布               :done, b6, 2026-09-23, 1d
  回归门禁改同机配对        :done, b7, 2026-09-28, 1d
  v2.8.1 补丁发布与收尾     :done, b8, 2026-09-29, 3d
  io_uring 静态文件路径     :cancelled, b2, after b8, 21d
  section v2.9.x — 生态
  文档多语言完善            :done, c1, after b2, 14d
  Fuzz 测试增强            :done, c4, after b2, 14d
  社区贡献指南             :done, c4b, after c4, 3d
  测试基建清理              :done, c4c, after c4b, 1d
  section v3.0.0（原 v2.10.x）— API 原子化与正交化（特性冻结）
  router 迁移致路由全丢（修复） :done, d1, 2026-10-09, 2d
  配置静默失效全线（14 字段）  :done, d2, after d1, 4d
  删内置限流 + request filter 接缝 :done, d3, after d2, 3d
  set_body 原子性 + cache setter 校验 :done, d4, after d3, 2d
  构造/释放原子化              :done, d5, after d4, 5d
  所有权进类型 + builder 收敛   :done, d6, after d5, 5d
  子模块独立生命周期            :cancelled, d7, after d6, 7d
  API 参考与示例同步           :done, d8, after d7, 3d
```

### v2.7.x — 质量巩固与嵌入验证（2026 Q3）

| 目标 | 优先级 | 状态 | 说明 |
|------|--------|------|------|
| TLS 会话缓存 | P0 | ✅ 已完成 | 重新启用 session cache，默认 2048 条目/24h 超时 |
| 代码质量修复 | P1 | ✅ 已完成 | 修复 L3-L5：gzip 缓存开销追踪、set_max_entries 扩容、注释拼写 |
| 性能基准更新 | P2 | ✅ 已完成 | 10 轮多轮测试，稳态 15K RPS (Silver)，峰值 33K RPS (Gold) |
| ci-fuzz 修复 | P0 | ✅ 已完成 | C11 对齐 + 链接补齐 + fuzz_request 移除 |
| 嵌入验证第二轮 | P1 | ✅ 已完成 | add_subdirectory 集成验证，CMake 依赖可见性修复 |
| 性能回归门禁 | P0 | ✅ 已完成 | v2.7.1 初版为绝对 RPS 阈值；v2.8.x 已替换为同机 head/base 配对（见 v2.8.x 表） |
| 代码评审缺陷修复 | P1 | ✅ 已完成 | 34 项缺陷修复（13 P0/P1 + 21 P2/P3），v2.7.2 |

### v2.8.x — 性能优化与平台扩展（2026 Q4）

| 目标 | 优先级 | 状态 | 说明 |
|------|--------|------|------|
| 新嵌入者接入 | P1 | ✅ 已完成 | 完整嵌入式集成文档（英/中）+ 独立示例 `examples/embedding/` |
| v2.8.0 发布 | P0 | ✅ 已完成 | 零拷贝 writev（/large +72.7%）、第二轮评审 17 项修复、公共 API/构建系统修复（2026-09-23） |
| 回归门禁改造为同机配对 | P0 | ✅ 已完成 | 绝对 RPS 阈值 gate 的是 runner 跨 run 方差（~40%）；改为同 runner head/base 交替 10 轮 + 中位数与多数规则 + fail closed（PR #388） |
| 零拷贝小 body 阈值 | P0 | ✅ 已完成 | writev 对 body < 4096 是负优化（−14%），新增 `UVHTTP_ZEROCOPY_MIN_BODY`（PR #387）；配对门禁实测 `/` +23.4%、`/json` +27.6% |
| 门禁 base 解析排除 nightly | P0 | ✅ 已完成 | nightly 预发布构建自移动中的 main，作 base 会让 head/base ≈ 100% 空测绿灯（PR #391） |
| v2.8.1 补丁发布 | P0 | ✅ 已完成 | tag `b26e9ac`，设为 Latest；v2.8.0 保持 pre-release 不回退。配对门禁实测 vs v2.8.0：`/` +27.7%、`/json` +21.5%、`/large` +1.2% |
| 零拷贝阈值边界测试 | P1 | ✅ 已完成 | 4095/4096/4097 wire 等价性（PR #393），含提前退出与 fd 泄漏修复（PR #396） |
| trend 推送竞态修复 | P1 | ✅ 已完成 | concurrency group + rebase-retry，三次失败 exit 1 而非静默通过（PR #394） |
| brain lint 空占位守卫 | P1 | ✅ 已完成 | `scripts/check-brain.sh` 检查占位/空 compiled_truth/断链，挂 doc-sync-check（PR #394） |
| io_uring 探索 | P2 | ❌ 已关闭（架构不可达） | libuv 1.52 不覆盖 sendfile，uvhttp 静态文件热路径全走 sendfile+线程池；要受益需绕过 libuv 自管 ring fd，属架构重构。基准门禁 3 端点均为内存 body 也验证不到。见 [[io-uring-evaluation]] |
| 内存分配优化 | P2 | ❌ 已关闭（实测收益过低） | keep-alive 3 次分配/请求且无泄漏；唯一可省的 1024B scratch 上限 **0.026%**（12ns ÷ 45.7µs），远低于 runner 方差 ~40%，不做。见 [[alloc-hotpath-measured]] |

### v2.9.x — 生态扩展（2026 Q4 — 2027 Q1）

| 目标 | 优先级 | 状态 | 说明 |
|------|--------|------|------|
| 文档完善 | P1 | ✅ 已完成 | v2.8.0/v2.8.1 release notes、CHANGELOG 双语、API 参考版本头均已同步 |
| Fuzz 测试增强 | P1 | ✅ 已完成 | `fuzz_static_path` 补路径解析面（#408）——变异验证证明 harness 有牙齿（移除包含检查后 1s 抓逃逸），60s 自由 fuzz 未发现可利用穿越；`lru_cache` dead-store 修复（#409）让四 harness 在 CI 稳定跑 |
| 社区贡献指南 | P1 | ✅ 已完成 | 代码审查清单 + 测试形态选择（#401）；补 integration 真相、assert 在 Release 下失效、本地构建盲区（#410） |
| 测试基建清理 | P2 | ✅ 已完成 | `test/integration/` 19 个文件移到 `manual/`，删 4 个纯 assert 文件（42 处断言在 NDEBUG 下全失效，exit=0 是虚假绿灯）；CMake glob 同步（#411） |
| 行为测试补全 | P1 | ✅ 已完成 | 11 组 132 个测试（v2.9.2）：JSON 错误转义、连接 close、TLS 证书三 PR（#461-#463） |
| 测试有效性治理 | P0 | ✅ 已完成 | 静默跳过 101 → 18（#453-#456）；恒绿零验证修复（#457）；TLS 覆盖率 60.3% → 67.9%（#461-#463）；PR 测试移至 pre-release 门禁（#465） |
| Sanitizer 盲区修复 | P0 | ✅ 已完成 | STATIC_FILES（#449）与 ROUTER_CACHE（#468）纳入 ASan/UBSan/coverage——此前 feature 默认 OFF 致守卫源文件整文件不编译 |

### v3.0.0（原 v2.10.x）— API 原子化与正交化（特性冻结）

**方向已定：不加新特性。** 详见 [[api-atomization-orthogonalization]]。
理由：性能、测试、CI 三条抓手在 v2.9.x 已各自走到实测收益为零或治理完毕，
剩下唯一有价值的抓手是 API 自身的形状。

| 目标 | 优先级 | 状态 | 说明 |
|------|--------|------|------|
| router 迁移致路由全丢 | P0 | ✅ 已完成（2026-10-09，`84707d7`） | 原缺陷：`migrate_to_trie` 中途失败（`child_indices[12]` 撞顶）时 detach 并 free 整张 array 路由表，而 `use_trie` 仍为 0 —— 已注册路由静默全丢、整站 404 且无报错。改为**原子迁移**：要么全迁成，要么什么都不变（保留 array 表、`use_trie` 保持 0，仅触发迁移的那条注册失败）。测试：`test/unit/test_router_child_limit.cpp` 的 `RouterMigrationAtomicity` 6 用例（默认构建 + ASan 16/16）。brain 页 10-09 之后未同步，本次仅更正状态 |
| 配置静默失效全线 | P0 | ✅ 已完成（2026-10-11，PR #472 `d257c92`） | 原诊断：`uvhttp_config_t` 26 字段中 14 个从不被执行路径读取（3 个「仅写不读」+ 11 个零读点），`update_size_limits` / `set_max_body_size` 返回 `UVHTTP_OK` 并打 INFO 日志，实际执行用编译期常量 —— 零应用且报告成功。已按「不留兼容层」的决定整刀删除：14 字段 + 4 个假旋钮 API。现结构体 12 字段全部有执行路径读取，判据写在 `include/uvhttp_config.h` 的结构体注释里 —— 需要这些旋钮时，连同读取它的代码一起加回来 |
| set_body 原子性 | P1 | ✅ 已完成（2026-10-11，PR #473 `886b73f`） | 原问题：先 `free` 旧 body 再 `alloc`，OOM 时旧值不可恢复，而同对象上 `set_header` 因 `uvhttp_realloc` 失败保留原块而天然原子 —— 两个 setter 失败语义不一致。现改为先分配新块、成功后才释放旧块，与 `set_header` 对齐 |
| cache setter 入参校验 | P2 | ✅ 已完成（2026-10-11 PR #473 `886b73f`；TTL 由 `aa97883` 补齐） | 不变量已在写点建立：`lru_cache_set_max_entries` 拒绝非正值并告警（与 create 同一规则）、`lru_cache_set_batch_eviction_size` 对 <1 告警并回退默认 2、`gzip_cache_set_max_entries` 拒绝非正值并按新上限收缩数组。TTL 也已收口：`lru_cache_set_cache_ttl` 与 `gzip_cache_set_cache_ttl` 拒绝负值并告警，0 仍表示永不过期（与文档一致） |
| 限流语义修正 | P0 | ✅ 已完成（2026-10-18，走第三条路） | 原诊断成立（签名 per-client、实现 per-server 单计数，A 打满连带 429 B；白名单走 `sockaddr_in`，IPv6 进不了键），但两条预设路线都没选：真 per-client 要新增一张按 IP 的表 + 淘汰策略 + 内存上限，是**新特性**，与本轮特性冻结矛盾；改签名承认 per-server 则保留一个没人敢用的 API。改为**整块删除内置限流**（7 个 API + 8 个 server 字段 + `UVHTTP_FEATURE_RATE_LIMIT`），只留一个分派前接缝 `uvhttp_server_set_request_filter()`，窗口/维度/存储/淘汰全归调用方。原动机（全站连坐）由「按 key 计数是调用方的代码」解决。详见 [[request-filter-seam-replaces-rate-limiter]] |
| 构造/释放原子化 | P1 | ✅ 已完成 | 原问题（`uvhttp_server_create` 错误回滚逐步手工置 `server->config/router = NULL`）先由 #475 改成「局部持有 + 单一移交点」，该入口随后被 #479 整体删除 —— 载体已不存在，范式保留在 `listen_routes` |
| 所有权进类型 + builder 收敛 | P1 | ✅ 已完成（2026-12-18） | 后半截（#479，**破坏性**移除 builder 层：`uvhttp_server_builder_t` / `server_create` / `uvhttp_get|post|put|delete|any` / `set_max_connections` / `server_run` / `stop_simple` / `simple_free` / `uvhttp_serve`，`uvhttp_delete` 的命名空间污染随之消失）。前半截已收口：`take_router` / `take_context` 的 `take_` 前缀就是方向页允许的「明确标注」；改成 `**` 会禁止 take 之后继续用 router 注册路由的既有合法用法，也防不住同一对象交给两个 server 的双持有，不改 |
| 子模块独立生命周期 | P2 | ❌ 已关闭（2026-12-18，重新评估） | TLS / WS / 压缩的状态已是独立堆对象（`uvhttp_tls_context_t`、`ws_connection_manager_t`、`uvhttp_gzip_cache_t`，各有 create/free），`server` struct 只存指针 + `tls_enabled`；搬进 modules struct 只多一次间接访问，不改变生命周期。inline 的 tcp/async/unix handle 属 server 自身。限流已随 d3 删除 |
| 构造入口收敛 | P2 | ✅ 已完成（2026-12-18） | 第二个入口 `uvhttp_server_new_with_loop` 已删：库不再拥有事件循环，`loop` 一律归调用方，`uvhttp_server_new(loop, ...)` 是唯一入口。依据是「uvhttp 是库不是框架」，不再为罕见场景加参数。`owns_loop` 字段（保留 4 字节 padding 维持 cache 布局）与 `server_free` 内的关循环分支一并清除；simple_server 改用 `uv_default_loop()`。docs/spec 与 API_REFERENCE 同步。验证：默认 140/140、coverage 150/150、UBSan 150/150、ASan 150/150，BUILD_EXAMPLES=ON 编译通过，`make check-docs` 通过 |
| API 参考与示例同步 | P1 | ✅ 已完成（2026-12-18） | API_REFERENCE 版本头/已删构造入口/loop 所有权；request、error、config、build-system、test-coverage 规格对齐；README、ROADMAP、FAQ、introduction 的数字与平台状态；simple_server 版本号。examples 在 release-gate examples 配置下全部编译。历史 CHANGELOG/release notes 保持原样 |

> 完整的原子性判据、12 条违约点与清理清单见 [[api-atomicity-audit]]。

> ✅ **兼容策略已定：直接破坏性改（B）**（2026-10-09）。不留 deprecated 兼容层，
> 不做新旧 API 并行 —— 双份测试与"哪个是新的"心智负担正是本轮要消灭的东西。
> 一次改干净，窗口内容就是干净的新 API。**跳号豁免已撤销**（2026-10-18）：本窗口
> 按 `docs/release-strategy.md` 的 MAJOR 判号发布为 **v3.0.0**，因为里面没有一条属于
> 「向后兼容的新功能」。策略 B 仍然有效的部分是「不留 deprecated 兼容层、不做新旧
> API 并行」—— 见 [[release-v300]]。

### 最低优先级（长期 / 按需）

> macOS / FreeBSD 平台支持已降级为最低优先级：不进入近期里程碑排期，按需推进。
> 在 API 原子化完成前，平台适配会放大改动面，故排在后面。

| 目标 | 优先级 | 状态 | 说明 |
|------|--------|------|------|
| macOS 支持 | 最低 | 📋 待办（无排期） | kqueue 适配、sendfile 兼容、CI 测试；按需推进 |
| FreeBSD 支持 | 最低 | 📋 待办（无排期） | kqueue 已有经验，适配 FreeBSD 差异；按需推进 |

### 完成项（v2.6.x ~ v2.9.x）

- ✅ HTTP/1.1 服务器（CI 记录基线 ~83K RPS；绝对值仅作趋势记录，不当门禁）
- ✅ WebSocket 全双工通信（RFC 6455）
- ✅ TLS 1.2/1.3（mbedtls）
- ✅ TLS 会话缓存（默认 2048 条目/24h，可配置）
- ✅ 零拷贝静态文件（sendfile）
- ✅ LRU 缓存（静态文件 + 压缩）
- ✅ gzip 压缩（RFC 1952）
- ✅ 32-bit 嵌入式支持
- ~~✅ 限流（令牌桶 + 白名单）~~ **已于 v3.0.0 整块删除**（路线 d3）：实现是 per-server 单计数、白名单只支持 IPv4，库改为只提供分派前接缝 `uvhttp_server_set_request_filter()`，策略归调用方 —— 见 [[request-filter-seam-replaces-rate-limiter]]
- ✅ ASan/UBSan CI 门禁（101/101 测试通过）
- ✅ 编译时裁剪（36 个选项）
