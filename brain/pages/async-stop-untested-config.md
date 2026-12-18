---
id: async-stop-untested-config
title: "ENABLE_ASYNC_STOP 从未进 CI，mock 不支持 uv_async"
category: project
status: active
tags: [ci, test, mock, async]
created: "2026-12-19T01:10:24"
updated: "2026-12-19T01:10:24"
---

<!-- compiled_truth -->
# ENABLE_ASYNC_STOP 从未进 CI，mock 不支持 uv_async

## 现象

`ENABLE_ASYNC_STOP` 默认 OFF（CMakeLists.txt:75），`.github/workflows`
里没有任何配置打开它。于是 `UVHTTP_FEATURE_ASYNC_STOP` 保护的代码
（`on_async_stop`、`uvhttp_server_async_stop`、`uvhttp_server_release_handle_cb`）
从未在任何门禁里编译或运行。

本地 `-DENABLE_ASYNC_STOP=ON` 构建：编译通过，但
`test_connection_libuv_fail`、`test_server_accept_mock` 立即 SEGV。

## 根因

mock 的 `uv_loop_init` 返回 0 但不初始化真实 loop；ASYNC_STOP 的
`uvhttp_server_new` 调用真实的 `uv_async_init`，它往未初始化的
`loop->async_handles` 队列插节点（gdb 栈：`uv__queue_insert_tail` ←
`uv_async_init` ← `uvhttp_server_new`）。mock 也没有 wrap
`uv_async_init`/`uv_async_send`。

## 修复（da0034a）

- `test/mock/libuv_mock.c` 增加 `__wrap_uv_async_init` /
  `__wrap_uv_async_send`（计数 + 可配置返回值 + next_error），mock 测试
  链接参数加对应 `--wrap`。
- `.github/workflows/ci-pr.yml` build-matrix 增加 `async-stop`（编译）。
- `.github/workflows/ci-release-gate.yml` build-matrix 增加 `async-stop`
  且 `run-tests: true`。

## 验证

- ENABLE_ASYNC_STOP=ON：ctest 143/143（修复前两个 mock 二进制 SEGV）
- 默认 143/143、ASan 153/153、minimal 106/106

## 教训

opt-in 开关「存在」不等于「有效」：没有 CI 配置打开它，就只是源码里的
一段死路径。CMake option 与 CI matrix 应逐项对照。


## Timeline

- time: 2026-12-19T01:10:24
  kind: decision
  summary: "Created this page: ENABLE_ASYNC_STOP 从未进 CI，mock 不支持 uv_async"
  source: "2026-12-19 巡检：CMake 开关与 CI matrix 对照"
  affects: [async-stop-untested-config]

- time: 2026-12-19T01:10:24
  kind: decision
  summary: "mock 支持 uv_async；PR/release-gate 增加 async-stop 配置"
  source: da0034a
  affects: [async-stop-untested-config]

- time: 2026-12-19T01:10:24
  kind: decision
  summary: "ASYNC_STOP 配置进 PR/release-gate；mock 补 uv_async wrap；143/143"
  source: da0034a
  affects: [async-stop-untested-config]
