---
id: lru-eviction-early-exit-tests
title: "LRU 淘汰循环两处早退的回归测试与变异负控"
category: project
status: active
tags: [test, lru_cache, eviction, mutation]
created: "2026-12-15T23:52:40"
updated: "2026-12-16T04:44:55"
---

<!-- compiled_truth -->
# LRU 淘汰循环两处早退：测试 + 变异负控

`uvhttp_lru_cache_put` 的淘汰循环有两个"所需空间无法通过淘汰获得"的返回
（`src/uvhttp_lru_cache.c`）：

1. `lru_tail == NULL`：缓存已空仍超预算。
2. `evicted_this_batch == 0`：整批一条都淘汰不掉（全部条目被 priority 阈值保护）。

两者此前都无测试；第 2 处缺失会让 put 在不可满足条件下**无限循环**。

## 测试（test/unit/test_lru_cache_capacity.cpp）

- `PutOnEmptyCacheStillOverBudgetReturnsOom`：空缓存 + 单条目超 0.9×预算。
- `PutWhenEveryEntryIsProtectedReturnsOom`：先放一条 64B 条目并设 priority 200、
  阈值 10、开启 priority 淘汰，再 put 2KB 内容（单独放得进 0.9×预算，合计超），
  断言返回 OUT_OF_MEMORY、受保护条目仍在。

## 关键坑：测试必须真正进入淘汰循环

put 在循环之前有预检 `memory_usage > 0.9*max_memory_usage` 直接返回 OOM。
最初用 8KB 内容时命中预检，循环根本没跑：删掉第 2 处的早退后测试仍通过。
改成 2KB（可过预检、与已有条目合计超预算）后才暴露该分支。

## 变异负控

把 `if (evicted_this_batch == 0)` 改为 `if (0)`：受保护场景**挂死**，
10s timeout 后 exit 124。恢复后通过。

## 验证

- `build_static`（static files ON）全量 ctest 149/149。
- ASan+UBSan（static files ON，Debug）：test_lru_cache_capacity 16/16。
- 提交 `3092d64`。


## Timeline

- time: 2026-12-15T23:52:40
  kind: decision
  summary: "Created this page: LRU 淘汰循环两处早退的回归测试与变异负控"
  source: "2026-12-15 Quadra 任务 / test_lru_cache_capacity"
  affects: [lru-eviction-early-exit-tests]

- time: 2026-12-15T23:52:51
  kind: decision
  summary: "覆盖 put 淘汰循环两处早退；受保护场景变异后挂死（exit 124）"
  source: "2026-12-15 Quadra 任务"
  affects: [lru-eviction-early-exit-tests]

- time: 2026-12-15T23:52:51
  kind: decision
  summary: "新增 2 个测试；2KB 而非 8KB 是必须的（8KB 命中循环前预检，变异负控不会变红）；删早退后挂死 exit 124"
  source: "2026-12-15 build_static ctest 149/149 + ASan 16/16"
  affects: [lru-eviction-early-exit-tests]

- time: 2026-12-15T23:59:35
  kind: decision
  summary: "同一批工作另补 TTL 写点校验：lru/gzip set_cache_ttl 拒绝负值并告警（0 仍是合法的永不过期）。可观察测试走公开 get_config 读回；变异负控删掉守卫后该测试变红。gzip 侧测试不可观察（无 TTL 读回、时间不可注入），只做同规则实现。"
  source: "2026-12-15 build_static ctest 149/149 + ASan 17/17"
  affects: [lru-eviction-early-exit-tests]

- time: 2026-12-16T00:16:21
  kind: evidence
  summary: "static cache TTL 0 语义已端到端钉住：1s TTL 填缓存 → 等 2s → set_cache_config(...,0) → 再请求命中数 +1；把 >= 0 改成 > 0 后测试变红。build_static 149/149。提交 54a7ccb"
  source: "2026-12-16 Quadra 任务 / test_e2e_automated"
  affects: [lru-eviction-early-exit-tests]

- time: 2026-12-16T00:42:43
  kind: decision
  summary: "静态文件缓存命中路径忽略 set_body 返回值：body 超限/OOM 时仍发 200 无 body。已改为 500；冷路径同处理。测试在默认 1MB 上限下窗口为空（须低于 64KB sendfile 阈值），故显式 SKIP，并验证 -DUVHTTP_MAX_BODY_SIZE=1024 构建下测试通过、回退修复后变红。149/149。提交 3fa8a3b"
  source: "2026-12-16 Quadra 任务 / test_e2e_automated"
  affects: [lru-eviction-early-exit-tests]

- time: 2026-12-16T01:01:54
  kind: evidence
  summary: "static 运行时 max_file_size 已端到端钉住：默认 200 → 设为 1024 并清缓存后 413 → 设回 0 再 200；让 setter 不写 config 后测试变红。build_static 149/149。提交 8ae3577"
  source: "2026-12-16 Quadra 任务 / test_e2e_automated"
  affects: [lru-eviction-early-exit-tests]

- time: 2026-12-16T01:18:08
  kind: evidence
  summary: "gzip 缓存 TTL 语义已钉住：1s TTL 跨秒即淘汰，0 表示永不过期；把 expiry 判据改成恒真后测试变红。build_static 149/149。提交见 git log"
  source: "2026-12-16 Quadra 任务 / test_gzip_cache"
  affects: [lru-eviction-early-exit-tests]

- time: 2026-12-16T02:07:39
  kind: evidence
  summary: "simple_server 示例曾打印 banner 即退出：listen 不跑 loop，唯一的 uv_run 被注释。恢复后三个路由 200，并把端口做成可选参数。build_static 149/149"
  source: "2026-12-16 Quadra 任务 / examples"
  affects: [lru-eviction-early-exit-tests]

- time: 2026-12-16T02:34:41
  kind: evidence
  summary: "01_hello_world 示例端口改为可选参数（默认 8080）；8080 被占时示例以 -101 失败。18086 下 GET / 返回 200。build_static 149/149"
  source: "2026-12-16 Quadra 任务 / examples"
  affects: [lru-eviction-early-exit-tests]

- time: 2026-12-16T04:20:15
  kind: evidence
  summary: "TLS1.3 套件 setter 与 early data setter 曾是静默 no-op（恒返回 OK）。现套件按名字解析并生效、未知名字拒绝，early data 明确返回 NOT_SUPPORTED。149/149"
  source: "2026-12-16 Quadra 任务 / tls"
  affects: [lru-eviction-early-exit-tests]

- time: 2026-12-16T04:26:43
  kind: evidence
  summary: "verify_depth setter 曾是静默 no-op；mbedTLS 3.6 无此旋钮，现 depth>0 明确返回 NOT_SUPPORTED，0 为 OK，负值 INVALID_PARAM。149/149"
  source: "2026-12-16 Quadra 任务 / tls"
  affects: [lru-eviction-early-exit-tests]

- time: 2026-12-16T04:44:55
  kind: evidence
  summary: "uvhttp_parse_http_date 曾接受 00 日/31 Feb/25:61:61（strptime 不校验，timegm 归一化）。现校验范围并按月份含闰年检查日数，测试覆盖越界与合法形式。149/149"
  source: "2026-12-16 Quadra 任务 / conditional"
  affects: [lru-eviction-early-exit-tests]
