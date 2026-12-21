---
id: ws-empty-first-fragment
title: "WS 空首片段：状态不能从重组缓冲区指针推断"
category: project
status: active
tags: [websocket, protocol, fragment, defect]
created: "2026-12-17T14:43:27"
updated: "2026-12-17T14:43:35"
---

<!-- compiled_truth -->
# 空首片段：分片状态不能从重组缓冲区指针推断

## 现象

合法序列 `TEXT FIN=0 len=0` → `CONTINUATION FIN=1 "hi"` 返回
`UVHTTP_ERROR_INVALID_PARAM`，消息不投递。

## 根因

`uvhttp_ws_fragment_append` 只在「所需空间大于剩余容量」时分配，首片段
载荷为 0 时 `0 > 0` 为假，`fragmented_message` 保持 NULL；而状态机的
「消息进行中」判据正是 `fragmented_message != NULL`，于是续帧走了
「无首片段的续帧」错误分支（src/uvhttp_websocket.c）。

RFC 6455 §5.4 允许零长度分片，状态与载荷大小无关。

## 修复

首片段（`fragmented_message == NULL`）无条件进入分配路径，容量取
`required ? required : 1`：空首片段也占 1 字节，指针非空即状态已记录。

## 验证

- test_websocket_boost_coverage 新增 3 例：
  `ProcessData_EmptyFirstFragmentThenContinuation`、
  `ProcessData_EmptyFragmentedMessageIsDelivered`、
  `ProcessData_FragmentStateResetsAfterCompletion`。
- 修复前前两例为红（`process_data` 返回 -1、消息未投递），修复后全绿；
  第三个用例在修复前后都绿，防止修复后状态不复位。
- 默认构建 ctest 140/140；ASan 与 UBSan 构建下该测试 72/72。

## 教训

用「缓冲区指针非空」编码状态机状态，会把「载荷为空」和「状态不存在」
混为一谈。状态判据要与载荷解耦；若为 ABI 不改结构体，就得保证分配在
状态转移时必然发生。


## Timeline

- time: 2026-12-17T14:43:27
  kind: decision
  summary: "Created this page: WS 空首片段：状态不能从重组缓冲区指针推断"
  source: "2026-12-17 分片状态机审查与新增回归测试"
  affects: [ws-empty-first-fragment]

- time: 2026-12-17T14:43:35
  kind: decision
  summary: "空首片段被误判为无首片段：以至少 1 字节分配记录进行中状态"
  source: "2026-12-17 提交 814014c"
  affects: [ws-empty-first-fragment]
