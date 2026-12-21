---
id: nobody-statuses-suppress-body
title: "1xx/204/205/304 不许带 body 与 Content-Length"
category: decision
status: active
tags: [response, rfc9110, content-length, keep-alive]
created: "2026-12-18T21:31:01"
updated: "2026-12-21T04:10:50"
---

<!-- compiled_truth -->
# 1xx/204/205/304 不许带 body 与 Content-Length

## 问题

`uvhttp_response_send` 之前只对 HEAD 抑制 body（`head_request`），
`build_response_headers` 无条件补 `Content-Length`。handler 给 204/304/101
设了 body 时，线上实际是：

    HTTP/1.1 204 No Content
    Content-Type: text/plain
    Content-Length: 5
    Connection: keep-alive
    ...
    hello

客户端按状态码判定无 body，`hello` 就被当成下一个响应的开头；101 更糟，
多出的字节会被升级后的协议（WebSocket）当帧解析。keep-alive 下这是分帧错位。

## 判据（RFC 9110）

- §6.4.1：1xx、204、304 不含内容；§15.3.6：205 也不得生成内容。
- §8.6：1xx/204 禁止 Content-Length；304 允许它描述所选表示；205 必须
  表明零长度（CL: 0 / 零长 chunk / 关连接）。

## 修复（09ea677）

`src/uvhttp_response.c`：

- `status_forbids_body`：1xx/204/205/304。`prepare_wire` 末尾与 HEAD 一起
  把 body 置空；压缩也跳过（不为不发送的 body 做 gzip / 写缓存）。
- `status_forbids_content_length`：1xx/204。header 循环里直接丢弃调用方
  设置的 Content-Length，默认补 CL 的逻辑对这些状态也跳过。
- 205 单独补 `Content-Length: 0`；304 一个都不补。
- `get_status_text` 补 205 "Reset Content"。

## 测试

`test/unit/test_http_response_semantics.cpp` 新增 3 个线级用例：
`/n204`、`/n304`、`/n205` 各接一个流水线 GET，断言第一个 header 块之后
紧跟 `HTTP/1.1 200 OK` 而不是 body 字节；204 还断言无 Content-Length，
205 断言 CL: 0。

旧用例 `BuildData_NoBody_IncludesContentLengthZero`（204 断言 CL: 0）与
`ResponseBuildDataNoBody` 按 RFC 改正为断言无 Content-Length。

变异负控（已执行）：
- 去掉 body 抑制 → 204/304 两个用例红；
- 恢复默认 CL → 204 用例红。

## 验证

- 默认构建 ctest 140/140
- minimal（四特性全关）103/103
- ASan+LeakSanitizer 全特性 150/150
- valgrind 跑 test_http_response_semantics：14/14，无错误

## 遗留

解析错误（超长 URL/header、重复 CL、TE+CL）仍是静默关连接，不发
400/414/431；这是既有设计，未在本次范围内。


## Timeline

- time: 2026-12-18T21:31:01
  kind: decision
  summary: "Created this page: 1xx/204/205/304 不许带 body 与 Content-Length"
  source: "2026-12-18 巡检：nobody_server 线级探测"
  affects: [nobody-statuses-suppress-body]

- time: 2026-12-18T21:31:14
  kind: decision
  summary: "无 body 状态码统一抑制 body 与 Content-Length；205 例外保留 CL:0"
  source: 09ea677
  affects: [nobody-statuses-suppress-body]

- time: 2026-12-18T21:31:14
  kind: decision
  summary: "修复：无 body 状态码统一抑制 body 与 CL；205 保留 CL:0；测试+变异负控通过"
  source: 09ea677
  affects: [nobody-statuses-suppress-body]

- time: 2026-12-21T04:10:50
  kind: reversal
  summary: "「解析错误静默关连接」的遗留作废：parse-error-400-before-close 已实现（400/414/431/500 状态行先发再关，754f80e + 8f435c4），并有流水线顺序测试"
  source: "2026-12-21 巡检"
  affects: [nobody-statuses-suppress-body]
