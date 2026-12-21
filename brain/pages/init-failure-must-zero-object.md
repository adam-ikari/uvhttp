---
id: init-failure-must-zero-object
title: "init 失败也必须留下可安全 cleanup 的对象"
category: decision
status: active
tags: [api, memory-safety, lto, test]
created: "2026-12-19T01:51:53"
updated: "2026-12-19T02:29:48"
---

<!-- compiled_truth -->
# init 失败也必须留下可安全 cleanup 的对象

## 问题

`ENABLE_LTO=ON` 的 Release 构建里 `test_utils_api_coverage` 的
`SendErrorResponseNullMessage` 在 cleanup 时 `free(): double free`。
非 LTO 构建一直绿。

## 根因

`uvhttp_response_init` 先检查 `client`，再 `memset`。`client == NULL`
时直接返回，调用方栈上的 `uvhttp_response_t` 仍是未初始化内容；随后
`uvhttp_response_cleanup` 去 free `body` / `headers_extra` 里的栈垃圾。
非 LTO 只是碰巧栈上是 0；LTO 改变布局后就炸。`uvhttp_request_init`
是同样的顺序。

## 判据

init 的契约不是「成功时可用」，而是「无论成败，对象都处于 cleanup
安全的状态」。失败路径返回前必须已经把对象置为可识别的空状态。

## 修复（de1c76f）

- `uvhttp_response_init` / `uvhttp_request_init`：先 `memset`，再校验
  `client`。
- 测试：结构体先填 `0xA5`，init 失败后 `ASSERT_EQ` 各指针为 NULL，再
  cleanup。旧实现下断言即红，不会真的 free 垃圾。
- `ci-release-gate.yml` matrix 增加 `lto`（run-tests: true）。

## 验证

- LTO Release：143/143（修复前 test_utils_api_coverage aborted）
- 默认 143/143、ASan 153/153、minimal 106/106

## 教训

未初始化内存的 bug 依赖栈布局，普通构建可能永远不显示。LTO 是一个便宜的
布局扰动器；把它纳入 release 门禁，比等待偶发崩溃可靠。


## Timeline

- time: 2026-12-19T01:51:53
  kind: decision
  summary: "Created this page: init 失败也必须留下可安全 cleanup 的对象"
  source: "2026-12-19 巡检：LTO 配置"
  affects: [init-failure-must-zero-object]

- time: 2026-12-19T01:51:53
  kind: decision
  summary: "init 先 memset 再校验；LTO 暴露的 double free 已修"
  source: de1c76f
  affects: [init-failure-must-zero-object]

- time: 2026-12-19T01:51:53
  kind: decision
  summary: "init 先清零再校验；0xA5 毒化测试；LTO 进 release-gate"
  source: de1c76f
  affects: [init-failure-must-zero-object]

- time: 2026-12-19T02:16:58
  kind: decision
  summary: "推广到 out 参数：server_new/context_create/static_create/lru_cache_create/gzip_cache_create 失败时 *out=NULL；毒化测试 + 变异负控（05ddd5e）"
  source: 05ddd5e
  affects: [init-failure-must-zero-object]

- time: 2026-12-19T02:29:48
  kind: evidence
  summary: "契约写进公共头文件注释（context/static/lru/gzip），request-api.md 同步 431/414/absolute-form/OPTIONS */400（1152ceb）"
  source: 1152ceb
  affects: [init-failure-must-zero-object]
