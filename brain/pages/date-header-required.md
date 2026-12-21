---
id: date-header-required
title: "每个非 1xx 响应必须有 Date"
category: decision
status: active
tags: [response, http, rfc9110, caching]
created: "2026-12-18T21:54:05"
updated: "2026-12-21T05:54:19"
---

<!-- compiled_truth -->
# 每个非 1xx 响应必须有 Date

## 问题

`build_response_headers` 从不生成 `Date`，全库只有 static/conditional 用
`Last-Modified`。RFC 9110 §6.6.1 要求 origin server 在除 1xx 外的所有响应里
带 `Date`（有钟的前提下）。缺它影响缓存 Age 计算与启发式新鲜度，也让抓包/
日志少一个时间基准。

## 修复（a30c390）

`src/uvhttp_response.c`：

- header 循环里识别调用方设置的 `Date`（按名字长度 4 分派，与
  Content-Type/Content-Length/Connection 同一套 length-first 模式）。
- 未设置且状态不是 1xx 时追加 `Date: <IMF-fixdate>`；格式
  `"%a, %d %b %Y %H:%M:%S GMT"` 是 RFC 9110 §5.6.7 的首选格式。
- `gmtime_r` 失败或 `time()` 返回 -1 时静默不补（无钟场景）。

## 测试

`test/unit/test_http_response_semantics.cpp` 三个线级用例：

- `DateHeaderIsSentOnceInImfFixdate`：长度 29、以 GMT 结尾、只出现一次。
- `CallerDateIsKeptNotDuplicated`：handler 设固定 Date，断言原值且不重复。
- `InformationalResponseHasNoDate`：101 响应无 Date。

变异负控：删掉自动补 Date 的代码块 → 第一个用例红。

## 验证

默认 140/140、Release 150/150、minimal 103/103、ASan 150/150。

## 遗留

Date 每秒可变，当前每响应跑一次 time/gmtime_r/strftime；若基准显示成本
可观，可按秒缓存。


## Timeline

- time: 2026-12-18T21:54:05
  kind: decision
  summary: "Created this page: 每个非 1xx 响应必须有 Date"
  source: "2026-12-18 巡检：响应头合规面"
  affects: [date-header-required]

- time: 2026-12-18T21:54:05
  kind: decision
  summary: "自动补 IMF-fixdate Date；1xx 不补；调用方的保留"
  source: a30c390
  affects: [date-header-required]

- time: 2026-12-18T21:54:05
  kind: decision
  summary: "自动补 Date（IMF-fixdate），1xx 除外，调用方优先；3 条线级测试 + 变异负控"
  source: a30c390
  affects: [date-header-required]

- time: 2026-12-19T07:00:51
  kind: evidence
  summary: "503 拒绝响应也补 Date：静态常量改为与 uv_write_t 同块的堆缓冲区（967503c）；连接上限用例断言 Date，删掉后红"
  source: 967503c
  affects: [date-header-required]

- time: 2026-12-19T09:49:41
  kind: evidence
  summary: "Date 引入的跨秒抖动：test_zerocopy_threshold_wire 的 header 等值比较改为同时归一化 Date（5307bfe）；MALLOC_PERTURB_ 并行跑时复现"
  source: 5307bfe
  affects: [date-header-required]

- time: 2026-12-21T05:54:19
  kind: decision
  summary: "遗留关闭：实测 Date 生成 126 ns/响应（time+gmtime_r+strftime，2000 万次），按秒缓存版 3 ns；以每请求 45.7 µs 计约 0.28%，远低于 10% 的基准门禁和 runner 方差，不做缓存。同轮 TSAN 全量 154/154、0 warnings"
  source: "2026-12-21 本机测量"
  affects: [date-header-required]
