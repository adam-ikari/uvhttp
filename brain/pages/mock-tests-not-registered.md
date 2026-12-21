---
id: mock-tests-not-registered
title: "mock 测试只编译不运行，已腐烂到崩溃"
category: project
status: active
tags: [test, mock, ctest, libuv]
created: "2026-12-18T22:29:40"
updated: "2026-12-18T22:29:40"
---

<!-- compiled_truth -->
# mock 测试只编译不运行，已腐烂到崩溃

## 现象

`test_connection_libuv_fail`、`test_server_accept_mock` 等 mock 测试被
CMake 的 mock 循环编译成二进制，但**从未 add_test**。对照 `ctest -N`：
`build/dist/bin` 里有这些二进制，ctest 列表里没有。于是：

- 直接运行 `test_connection_libuv_fail`：第一个用例就
  `free(): double free detected in tcache 2`。
- `test_server_accept_mock`：同样 double free。
- `test_tls_want_write_mock`：build 目录里的旧二进制，源码已不存在
  （glob 不会自动重跑），1 个用例失败。

## 根因

`test/mock/libuv_mock.c` 的 `__wrap_uv_close` 同步调用 close 回调，而真实
libuv 在下一次 `uv_run` 才执行。server 的延迟释放依赖这个顺序：

1. `uvhttp_server_free` → `close_listen_handle` → `uv_close(on_listen_close)`
2. mock 立即调 `on_listen_close` → `release_ref` 把引用计数降到 0 →
   `server_destroy` 释放 server
3. 回到 `uvhttp_server_free`，它再 `release_ref` 一次 → double free

`__wrap_uv_write` 同样从不调用完成回调，503 响应路径的 `uv_write_t`
（192 字节）因此泄漏，只有 LeakSanitizer 能看到。

## 修复（0a15a28）

- mock 里 `uv_close`/`uv_write` 的回调改为排队，`uv_run` 时统一 drain；
  close 回调可能再 close 别的句柄，按批次清空。队列满时退化为立即回调，
  不丢回调（丢回调会泄漏句柄）。
- CMake mock 循环补 `add_test`，这些二进制真正进入 ctest。

## 验证

- 默认 142/142（原 140）
- Release 152/152
- minimal 105/105
- ASan+LeakSanitizer 152/152（503 泄漏消失）

## 教训

「二进制存在 ≠ 测试存在」：只要没有 add_test，测试就可以静默腐烂到
崩溃。mock 必须模仿真实库的**时序**，不只是返回值。


## Timeline

- time: 2026-12-18T22:29:40
  kind: decision
  summary: "Created this page: mock 测试只编译不运行，已腐烂到崩溃"
  source: "2026-12-18 巡检：ctest 列表与 mock 二进制对照"
  affects: [mock-tests-not-registered]

- time: 2026-12-18T22:29:40
  kind: decision
  summary: "mock 的 uv_close/uv_write 同步回调失真已修；mock 测试注册进 ctest"
  source: 0a15a28
  affects: [mock-tests-not-registered]

- time: 2026-12-18T22:29:40
  kind: decision
  summary: "mock close/write 回调延迟到 uv_run；mock 测试注册进 ctest；默认 142/142、ASan 152/152"
  source: 0a15a28
  affects: [mock-tests-not-registered]
