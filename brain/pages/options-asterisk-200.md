---
id: options-asterisk-200
title: "OPTIONS * 由服务器回 200"
category: decision
status: active
tags: [request, http, rfc9110, router]
created: "2026-12-18T21:58:48"
updated: "2026-12-18T21:58:48"
---

<!-- compiled_truth -->
# OPTIONS * 由服务器回 200

## 问题

`OPTIONS * HTTP/1.1` 的 request-target 是 asterisk-form，语义上针对整个
服务器（RFC 9110 §9.3.7）。此前 "*" 被当作普通路径交给 router，没有名为
"*" 的路由，于是永远 404。

## 修复（d0722ac）

`on_message_complete` 在 router 分派前判断
`method == UVHTTP_OPTIONS && url == "*"`，直接应答：

- `200 OK`
- `Allow: OPTIONS`
- `Content-Type: text/plain`，空 body（自动 `Content-Length: 0`）

`Allow` 只列 OPTIONS 是刻意的：router 不跟踪自己支持哪些方法，遍历 trie +
array 两条存储去汇总不值得，而且会漏掉 ANY 路由。短而真的列表好过编造的。

## 测试

`test/unit/test_http_response_semantics.cpp` 的 `OptionsAsteriskGets200Not404`：
真实 socket 发 `OPTIONS *`，断言 200、`Allow: OPTIONS`、无 404。
变异负控：删除该分支 → 用例红。

## 验证

默认 140/140、Release 150/150、minimal 103/103、ASan 150/150。


## Timeline

- time: 2026-12-18T21:58:48
  kind: decision
  summary: "Created this page: OPTIONS * 由服务器回 200"
  source: "2026-12-18 巡检：真实 socket 探测"
  affects: [options-asterisk-200]

- time: 2026-12-18T21:58:48
  kind: decision
  summary: "asterisk-form OPTIONS 在 router 前应答 200 + Allow: OPTIONS"
  source: d0722ac
  affects: [options-asterisk-200]

- time: 2026-12-18T21:58:48
  kind: decision
  summary: "OPTIONS * 在 router 前回 200 + Allow: OPTIONS；线级测试 + 变异负控"
  source: d0722ac
  affects: [options-asterisk-200]
