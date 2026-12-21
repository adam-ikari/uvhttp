---
id: mimalloc-config-untested
title: "mimalloc 分配器配置从未进 CI，测试依赖 glibc 残留"
category: project
status: active
tags: [allocator, mimalloc, ci, test]
created: "2026-12-19T07:26:33"
updated: "2026-12-19T08:51:01"
---

<!-- compiled_truth -->
# mimalloc 分配器配置从未进 CI，测试依赖 glibc 残留

## 现象

`UVHTTP_ALLOCATOR_TYPE=1`（mimalloc，`BUILD_WITH_MIMALLOC=ON`）在
`.github/workflows` 里从未出现。本地打开后
`test_connection_close` 的 `AlreadyClosingHandleIsCountedSeparately`
SEGV。

## 根因

1. 用例手动 `uv_close(timeout_timer, ...)`，这个句柄不在
   `uvhttp_connection_close` 的计数里。idle/tcp 的完成回调把
   `close_pending` 减到 0 时释放 connection，而 timeout_timer 还在
   libuv 的 closing 队列中 → use-after-free。
2. glibc 的 tcache 在 free 后保留原内容，队列指针仍然有效，所以
   一直「通过」；mimalloc 会改写/复用内存，立刻崩溃。

## 处置

- `ci-pr.yml` build-matrix 与 `ci-release-gate.yml` matrix 增加
  mimalloc 配置（release-gate `run-tests: true`）。
- 该用例删除（457315f）：手动 close 的句柄没有任何库回调能通知完成，
  既不能安全释放 connection 也无法避免泄漏。旧用例只能靠未定义行为
  通过。分支保留为防御性代码并加注释。

## 验证

mimalloc 配置 143/143、默认 143/143、valgrind test_connection_close
0 errors。

## 教训

分配器是栈布局之外另一个「隐式的测试依赖」：glibc 的残留内容会让
use-after-free 看起来通过。换分配器跑一遍是便宜的探测手段。


## Timeline

- time: 2026-12-19T07:26:33
  kind: decision
  summary: "Created this page: mimalloc 分配器配置从未进 CI，测试依赖 glibc 残留"
  source: "2026-12-18/19 巡检：CMake option 与 CI matrix 对照"
  affects: [mimalloc-config-untested]

- time: 2026-12-19T07:26:33
  kind: decision
  summary: "mimalloc 配置已入门禁；test_connection_close 的句柄计数已补"
  source: 9544d55
  affects: [mimalloc-config-untested]

- time: 2026-12-19T07:26:33
  kind: decision
  summary: "mimalloc 配置进 CI；test_connection_close 手动 close 计入计数（9544d55）"
  source: 9544d55
  affects: [mimalloc-config-untested]

- time: 2026-12-19T08:51:01
  kind: decision
  summary: "mimalloc 配置已入门禁；不可安全收尾的用例已删除"
  source: 457315f
  affects: [mimalloc-config-untested]

- time: 2026-12-19T08:51:01
  kind: reversal
  summary: "用例不是修复而是删除：手动 close 的句柄无回调可等，保留只会依赖 UB（457315f）"
  source: 457315f
  affects: [mimalloc-config-untested]
