---
id: request-framing-smuggling-tests
title: "歧义分帧的拒绝测试（请求走私向量）"
category: project
status: active
tags: [request, http, security, test]
created: "2026-12-19T00:27:13"
updated: "2026-12-19T00:27:13"
---

<!-- compiled_truth -->
# 歧义分帧的拒绝测试（请求走私向量）

## 问题

Content-Length 的多种写法、重复 CL、TE+CL、TE 重复或未知编码、obs-fold
是经典请求走私向量：两个 HTTP 实现若对同一段字节采用不同分帧，夹在中
间的那条请求就被走私。此前没有测试显式钉住这些输入的行为。

## 探测结果（当前实现）

对运行中的 server 逐条发送：全部得到 `400 Bad Request` +
`Connection: close`。llhttp 严格模式拒绝：

- CL 列表 `5, 5`、`+5`、`0x5`、`-1`
- 重复 CL（值相同也拒绝）
- TE + CL 同时出现
- TE: identity / `chunked, chunked` / 两个 TE: chunked
- obs-fold（头续行）
- trailer 里的 Content-Length

合法的 `Content-Length:  5 `（值两侧 OWS）与合法 chunked 正常处理。

## 测试（afd4158，test/unit/test_request_framing.cpp）

真实监听 server + raw socket：

- `AmbiguousFramingIsRejected`：11 种歧义输入，断言 400 +
  `Connection: close` 且绝无 200。
- `ValidChunkedBodyIsAccepted`：正向对照，合法 chunked + 流水线 GET
  得到两个 200，防止「一律拒绝」也能过测试。

## 变异负控

`llhttp_set_lenient_chunked_length(parser, 1)` 后第一条红（TE+CL 被接受）。

## 验证

默认 143/143、ASan 153/153、minimal 106/106。


## Timeline

- time: 2026-12-19T00:27:13
  kind: decision
  summary: "Created this page: 歧义分帧的拒绝测试（请求走私向量）"
  source: "2026-12-19 巡检：分帧探测"
  affects: [request-framing-smuggling-tests]

- time: 2026-12-19T00:27:13
  kind: decision
  summary: "11 种歧义分帧输入断言 400+close，另设合法 chunked 正向对照"
  source: afd4158
  affects: [request-framing-smuggling-tests]

- time: 2026-12-19T00:27:13
  kind: decision
  summary: "11 种歧义分帧拒绝 + 合法 chunked 对照；lenient_chunked_length 变异后红"
  source: afd4158
  affects: [request-framing-smuggling-tests]
